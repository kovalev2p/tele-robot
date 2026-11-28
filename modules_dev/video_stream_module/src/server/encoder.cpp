#include "server/encoder.hpp"
#include "common/logger.hpp"
#include <stdexcept>
#include <cstring>
#include <algorithm>

Encoder::Encoder(int width, int height, int bitrate_kbps, int fps, int start_preset_idx,
                 int min_preset_idx_from_config,
                 ThreadSafeQueue<AVFrame*>& input_queue,
                 ThreadSafeQueue<AVPacket*>& output_queue,
                 bool force_global_header)
    : input_width_(width), input_height_(height),
      width_(width), height_(height), bitrate_kbps_(bitrate_kbps), fps_(fps),
      min_preset_idx_from_config_(min_preset_idx_from_config),
      force_global_header_(force_global_header),
      in_queue_(input_queue), out_queue_(output_queue), running_(false) 
{
#ifdef ENABLE_LIBX264
    LOG_WARN("\n============================================================\n"
             "  BUILD WITH GPL (libx264) ENABLED.\n"
             "  Local testing only!\n"
             "  Binaries built with this flag MUST NOT be distributed.\n"
             "============================================================");
#endif

    // Определяем минимальный по индексу (то есть самый качественный) пресет,
    // который не требует апскейла относительно фактического разрешения камеры.
    // Пресеты отсортированы от большего разрешения к меньшему, поэтому
    // берём первый, чьи размеры не превышают входные. Если даже самый
    // маленький пресет больше входного (не должно случаться на практике),
    // оставляем последний.
    min_preset_idx_for_input_ = (int)kPresets.size() - 1;
    for (int i = 0; i < (int)kPresets.size(); ++i) {
        if (kPresets[i].width <= input_width_ && kPresets[i].height <= input_height_) {
            min_preset_idx_for_input_ = i;
            break;
        }
    }

    // Стартуем с переданного пресета (обычно 720p, kDefaultStartPresetIndex).
    // Если камера или конфиг ограничивают нас снизу (например, 640x480 →
    // min_preset_idx_for_input_ = 2, или MIN_PRESET_INDEX = 2), старт будет
    // с наивысшего доступного — max берёт большее из двух. При этом
    // min_preset_index() возвращает объединённое ограничение: адаптация
    // сможет поднять пресет только до потолка, заданного конфигом и камерой.
    current_preset_idx_ = std::max(min_preset_index(), start_preset_idx);
    target_preset_idx_ = -1;

    // Клампим стартовый битрейт в диапазон СТАРТОВОГО пресета (не минимального
    // по индексу). Это важно: при камере 1080p и старте с 720p диапазон будет
    // 550..2200, а не 2200..5000 (FullHD).
    if (bitrate_kbps < kPresets[current_preset_idx_].bitrate_kbps_min)
        bitrate_kbps = kPresets[current_preset_idx_].bitrate_kbps_min;
    if (bitrate_kbps > kPresets[current_preset_idx_].bitrate_kbps_max)
        bitrate_kbps = kPresets[current_preset_idx_].bitrate_kbps_max;
    bitrate_kbps_ = bitrate_kbps;
    current_bitrate_kbps_ = bitrate_kbps;
    target_bitrate_kbps_ = bitrate_kbps;

    if (min_preset_idx_for_input_ > 0) {
        LOG_INFO("Camera is " + std::to_string(input_width_) + "x" +
                 std::to_string(input_height_) + ", limiting presets to index >= " +
                 std::to_string(min_preset_idx_for_input_) + " (would upscale otherwise)");
    }
    if (min_preset_idx_from_config_ > min_preset_idx_for_input_) {
        LOG_INFO("Config MIN_PRESET_INDEX limits presets to index >= " +
                 std::to_string(min_preset_idx_from_config_) + " (" +
                 std::to_string(kPresets[min_preset_idx_from_config_].width) + "x" +
                 std::to_string(kPresets[min_preset_idx_from_config_].height) + ")");
    }
    LOG_INFO("Encoder starting preset " + std::to_string(current_preset_idx_) +
             " (" + std::to_string(kPresets[current_preset_idx_].width) + "x" +
             std::to_string(kPresets[current_preset_idx_].height) + "), bitrate " +
             std::to_string(current_bitrate_kbps_.load()) + " kbps");
}

Encoder::~Encoder() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
    if (converted_frame_) av_frame_free(&converted_frame_);
}

void Encoder::applyRateControl(int64_t br) {
    // Параметры rate control, применяемые при открытии кодека и при
    // изменении битрейта на лету. Держим их в одном месте, чтобы
    // не дублировать код и
    // не рассинхронизировать bit_rate / rc_max_rate / gop_size между потоками.
    //
    // bit_rate задаёт среднее, но без ограничения сверху VP9 может выдать
    // keyframe в разы больше среднего — такой кадр не пролезет через узкий
    // канал с небольшим burst и потеряется целиком.
    //   rc_max_rate   = 2 × bit_rate   (потолок мгновенного битрейта)
    //   rc_buffer_size = bit_rate * k (VBV-буфер, пока не задаём)
    //   gop_size       = fps * KEYFRAMES_PER_SECOND (частота keyframe'ов)
    // P.S.: если видео не идёт даже при хорошей сети (lo), можно повысить
    // rc_buffer_size или отключить его.
    codec_ctx_->bit_rate = br;
    codec_ctx_->rc_max_rate = br * 2;
    // codec_ctx_->rc_buffer_size = static_cast<int>(br * 1.5f);
    constexpr int KEYFRAMES_PER_SECOND = 1;
    codec_ctx_->gop_size = fps_ * KEYFRAMES_PER_SECOND;
}

bool Encoder::tryOpenEncoder(const char* name, StreamCodec type) {
    const AVCodec* codec = avcodec_find_encoder_by_name(name);
    if (!codec) return false;

    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;

    // Временно подменяем codec_ctx_, чтобы applyRateControl() писал в новый контекст
    AVCodecContext* prev_ctx = codec_ctx_;
    codec_ctx_ = ctx;

    codec_ctx_->width = width_;
    codec_ctx_->height = height_;
    codec_ctx_->time_base = av_make_q(1, fps_);
    codec_ctx_->framerate = av_make_q(fps_, 1);
    codec_ctx_->pix_fmt = AV_PIX_FMT_YUV420P;
    applyRateControl(static_cast<int64_t>(current_bitrate_kbps_.load()) * 1000);
    codec_ctx_->flags |= AV_CODEC_FLAG_QSCALE;
    if (force_global_header_) {
        codec_ctx_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    codec_ctx_->thread_count = 0;

    // Специфичные опции — только для тех кодеров, которые их понимают.
    // Энкодер проигнорирует незнакомые ключи, но лучше не передавать лишнего.
    AVDictionary* opts = nullptr;
    if (type == StreamCodec::VP9) {
        av_dict_set(&opts, "deadline", "realtime", 0);
        av_dict_set(&opts, "lag-in-frames", "0", 0);
        av_dict_set(&opts, "auto-alt-ref", "0", 0);
        av_dict_set(&opts, "cpu-used", "5", 0);
        av_dict_set(&opts, "row-mt", "1", 0);
    } else if (strcmp(name, "libx264") == 0) {
        // GPL-сборка для локальных тестов: быстрый preset и zero-latency
        av_dict_set(&opts, "preset", "ultrafast", 0);
        av_dict_set(&opts, "tune", "zerolatency", 0);
    }
    // h264_v4l2m2m не принимает дополнительных опций — оставляем opts пустым.

    int ret = avcodec_open2(codec_ctx_, codec, &opts);
    av_dict_free(&opts);

    if (ret < 0) {
        LOG_WARN(std::string("Failed to open encoder '") + name + "', skipping");
        codec_ctx_ = prev_ctx;      // откатываем — вдруг выше по стеку что-то использует
        avcodec_free_context(&ctx);
        return false;
    }

    // Успех: фиксируем выбор. prev_ctx уже закрыт вызывающим (при смене пресета).
    if (prev_ctx && prev_ctx != ctx) avcodec_free_context(&prev_ctx);
    stream_codec_ = type;
    LOG_INFO("Encoder: " + std::string(name));
    LOG_INFO("Encoder thread_count=" + std::to_string(codec_ctx_->thread_count) +
             " (requested 0=auto)");
    return true;
}

bool Encoder::openCodec() {
    // Если кодек уже выбран ранее — переоткрываем его же (например, при смене
    // пресета). Не перебираем заново: выбор стабилен на всё время работы.
    if (selected_encoder_name_) {
        if (tryOpenEncoder(selected_encoder_name_, stream_codec_)) return true;
        LOG_WARN("Failed to reopen previously selected encoder, re-running discovery");
        selected_encoder_name_ = nullptr;
    }

    // Перебор кандидатов в порядке приоритета.
    // libx264 — только при явной GPL-сборке (для локальных тестов).
    // h264_v4l2m2m — LGPL, аппаратный H.264 (если есть на плате).
    // libvpx-vp9 — LGPL, программный VP9, всегда доступен как fallback.
    static const struct { const char* name; StreamCodec codec; } candidates[] = {
#ifdef ENABLE_LIBX264
        { "libx264",       StreamCodec::H264 },
#endif
        { "h264_v4l2m2m",  StreamCodec::H264 },
        { "libvpx-vp9",    StreamCodec::VP9  },
    };

    for (auto& c : candidates) {
        if (tryOpenEncoder(c.name, c.codec)) {
            selected_encoder_name_ = c.name;
            return true;
        }
    }

    LOG_ERROR("No supported encoder available (tried libx264?, h264_v4l2m2m, libvpx-vp9)");
    return false;
}

bool Encoder::start() {
    if (running_) return true;
    if (!openCodec()) return false;

    // не создаём sws_ctx здесь – будем создавать при первом кадре

    running_ = true;
    thread_ = std::thread(&Encoder::run, this);
    LOG_INFO("Encoder started");
    return true;
}

void Encoder::stop() {
    running_ = false;
}

void Encoder::join() {
    if (thread_.joinable()) thread_.join();
}

void Encoder::set_bitrate_kbps(int kbps) {
    // Ограничиваем значение диапазоном текущего пресета
    const Preset& p = kPresets[current_preset_idx_.load()];
    if (kbps < p.bitrate_kbps_min) kbps = p.bitrate_kbps_min;
    if (kbps > p.bitrate_kbps_max) kbps = p.bitrate_kbps_max;
    // Просто публикуем целевое значение; применит поток энкодера в run()
    target_bitrate_kbps_ = kbps;
}

void Encoder::set_preset(int idx) {
    // Клампим снизу минимальным индексом (наивысшим качеством) — объединённое
    // ограничение камеры (защита от апскейла) и конфига (пользовательский потолок).
    if (idx < min_preset_index()) idx = min_preset_index();
    if (idx >= (int)kPresets.size()) idx = (int)kPresets.size() - 1;
    if (idx == current_preset_idx_.load()) return;  // нечего менять
    target_preset_idx_ = idx;
    // Не трогаем target_bitrate_kbps_ — поток энкодера применит кламп
    // по диапазону нового пресета в run() (см. там).
}

void Encoder::run() {
    AVPacket* pkt = av_packet_alloc();
    AVFrame* input_frame = nullptr;

    // Форсировать I-кадр на следующем закодированном кадре.
    // Устанавливается в true после пересоздания кодека при смене пресета.
    bool need_keyframe = false;

    // Диагностика: накопленное время кодирования и счётчик кадров для среднего.
    // Локальные переменные — run() вызывается из одного потока, статики не нужны.
    auto encode_time_acc = std::chrono::steady_clock::duration::zero();
    int encode_time_count = 0;

    while (running_) {
        if (!in_queue_.pop(input_frame, 10)) {
            continue;
        }

        // Применяем отложенную смену пресета (см. set_preset).
        // Делаем это здесь, из потока энкодера: codec_ctx_ пересоздаётся,
        // sws_ctx_ и converted_frame_ сбрасываются (их размер зависит от разрешения).
        int tgt_preset = target_preset_idx_.load();
        if (tgt_preset >= 0 && tgt_preset != current_preset_idx_.load()) {
            const Preset& np = kPresets[tgt_preset];
            LOG_INFO("Encoder switching preset " + std::to_string(current_preset_idx_.load()) +
                     " -> " + std::to_string(tgt_preset) +
                     " (" + std::to_string(np.width) + "x" + std::to_string(np.height) + ")");
            // Обновляем размеры
            width_ = np.width;
            height_ = np.height;
            // Сбрасываем конвертер — размер изменился
            if (sws_ctx_) { sws_freeContext(sws_ctx_); sws_ctx_ = nullptr; }
            if (converted_frame_) { av_frame_free(&converted_frame_); converted_frame_ = nullptr; }
            last_src_format_ = -1;
            // Закрываем старый кодек
            if (codec_ctx_) avcodec_free_context(&codec_ctx_);
            // Синхронизируем битрейт с новым пресетом, чтобы кодек открылся корректно
            {
                int tb = target_bitrate_kbps_.load();
                if (tb < np.bitrate_kbps_min) tb = np.bitrate_kbps_min;
                if (tb > np.bitrate_kbps_max) tb = np.bitrate_kbps_max;
                target_bitrate_kbps_ = tb;
                current_bitrate_kbps_ = tb;
            }
            // Пересоздаём кодек
            if (!openCodec()) {
                LOG_ERROR("Failed to recreate codec on preset switch");
                // Остаёмся с открытым nullptr — следующий avcodec_send_frame упадёт,
                // но хотя бы не зависнем. Попробуем продолжить; при первом же кадре
                // кодек надо будет пересоздать заново.
                // Чтобы избежать креша, пробуем ещё раз тем же пресетом:
                if (!openCodec()) {
                    av_frame_free(&input_frame);
                    break;
                }
            }
            current_preset_idx_ = tgt_preset;
            target_preset_idx_ = -1;
            need_keyframe = true;
        }

        // Применяем отложенное изменение битрейта (см. set_bitrate_kbps).
        // Делаем это здесь, из потока энкодера, чтобы не трогать codec_ctx_ из чужого потока.
        int target = target_bitrate_kbps_.load();
        // Клампим по диапазону текущего пресета — после смены пресета target мог выйти за пределы
        {
            const Preset& cur = kPresets[current_preset_idx_.load()];
            if (target < cur.bitrate_kbps_min) target = cur.bitrate_kbps_min;
            if (target > cur.bitrate_kbps_max) target = cur.bitrate_kbps_max;
        }
        if (target != current_bitrate_kbps_.load()) {
            int64_t br = static_cast<int64_t>(target) * 1000;
            applyRateControl(br);
            av_opt_set_int(codec_ctx_, "b", br, 0); // set bitrate
            current_bitrate_kbps_ = target;
            target_bitrate_kbps_ = target;
        }

        AVFrame* frame_to_encode = input_frame;
        encode_frame_counter_++;
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " prepare");
        }

        // Конвертируем, если нужно: либо формат не YUV420P, либо размеры входа
        // и выхода не совпадают (после смены пресета камера всё ещё отдаёт
        // исходное разрешение, а кодер настроен на новое).
        bool need_convert = (input_frame->format != AV_PIX_FMT_YUV420P) ||
                            (input_frame->width != width_) ||
                            (input_frame->height != height_);
        if (need_convert) {
            // Проверяем, нужно ли пересоздать sws_ctx (изменился формат или размеры)
            if (!sws_ctx_ || last_src_format_ != input_frame->format) {
                // Освобождаем старый, если был
                if (sws_ctx_) {
                    sws_freeContext(sws_ctx_);
                    sws_ctx_ = nullptr;
                }
                if (converted_frame_) {
                    av_frame_free(&converted_frame_);
                    converted_frame_ = nullptr;
                }

                // Создаём новый sws_ctx: источник — размеры камеры (input_*),
                // назначение — текущий пресет (width_/height_).
                sws_ctx_ = sws_getContext(input_width_, input_height_, (AVPixelFormat)input_frame->format,
                                          width_, height_, AV_PIX_FMT_YUV420P,
                                          SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws_ctx_) {
                    LOG_ERROR("Failed to create sws context for format " + std::to_string(input_frame->format));
                    av_frame_free(&input_frame);
                    continue;
                }
                last_src_format_ = input_frame->format;

                // Подготавливаем converted_frame_
                converted_frame_ = av_frame_alloc();
                converted_frame_->format = AV_PIX_FMT_YUV420P;
                converted_frame_->width = width_;
                converted_frame_->height = height_;
                if (av_frame_get_buffer(converted_frame_, 32) < 0) {
                    LOG_ERROR("Failed to allocate converted frame");
                    av_frame_free(&input_frame);
                    continue;
                }
            }

            // Выполняем конвертацию (source_rows = input_height_, т.к. читаем из входного кадра)
            sws_scale(sws_ctx_, input_frame->data, input_frame->linesize, 0, input_height_,
                      converted_frame_->data, converted_frame_->linesize);
            converted_frame_->pts = input_frame->pts;
            frame_to_encode = converted_frame_;
            if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
                LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " converted to YUV420P");
            }
        }
        else {
            if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
                LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " already in YUV420P");
            }
        }

        if (need_keyframe) {
            // Форсируем I-кадр после смены пресета, чтобы клиентский декодер
            // мог заново синхронизироваться с новым разрешением.
            frame_to_encode->pict_type = AV_PICTURE_TYPE_I;
            need_keyframe = false;
        } else {
            // Сброс обязателен на каждом кадре: converted_frame_ переиспользуется
            // между кадрами, и без сброса флаг I-кадра, выставленный один раз при
            // смене пресета, остался бы на нём навсегда. Libvpx тогда кодирует
            // каждый кадр как keyframe, размер кадра взлетает в разы, канал
            // забивается, клиент ничего не получает.
            frame_to_encode->pict_type = AV_PICTURE_TYPE_NONE;
        }

        // Диагностика: засекаем время на send_frame + receive_packet.
        auto t_start = std::chrono::steady_clock::now();

        // Отправляем на кодирование
        int ret = avcodec_send_frame(codec_ctx_, frame_to_encode);
        if (ret < 0) {
            LOG_ERROR("avcodec_send_frame error: " + std::to_string(ret));
            av_frame_free(&input_frame);
            continue;
        }
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " sent for encoding");
        }
        while (ret >= 0) {
            ret = avcodec_receive_packet(codec_ctx_, pkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            else if (ret < 0) {
                LOG_ERROR("avcodec_receive_packet error");
                break;
            }
            // Клонируем пакет и отправляем в очередь
            AVPacket* out_pkt = av_packet_alloc();
            av_packet_ref(out_pkt, pkt);
            out_queue_.push(out_pkt);
            av_packet_unref(pkt);
        }
        av_frame_free(&input_frame);
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " encoded");
        }

        // Диагностика: усредняем время кодирования и логируем каждые 30 кадров.
        auto t_end = std::chrono::steady_clock::now();
        encode_time_acc += (t_end - t_start);
        encode_time_count++;
        if (encode_time_count >= 30) {
            if (ENABLE_DEBUG_LOG_PERIODIC_STATS) {
                auto avg_ms = std::chrono::duration_cast<std::chrono::milliseconds>(encode_time_acc).count()
                              / encode_time_count;
                LOG_DEBUG("Encoder avg time per frame: " + std::to_string(avg_ms) + " ms " +
                         "(bitrate=" + std::to_string(current_bitrate_kbps_.load()) + " kbps)");
            }
            encode_time_acc = std::chrono::steady_clock::duration::zero();
            encode_time_count = 0;
        }
    }

    // Отправляем пустой кадр для сброса кодера
    avcodec_send_frame(codec_ctx_, nullptr);
    while (avcodec_receive_packet(codec_ctx_, pkt) == 0) {
        AVPacket* out_pkt = av_packet_alloc();
        av_packet_ref(out_pkt, pkt);
        out_queue_.push(out_pkt);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    LOG_INFO("Encoder thread stopped");
}
