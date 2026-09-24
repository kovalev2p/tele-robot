#include "server/encoder.hpp"
#include "common/logger.hpp"
#include <stdexcept>

Encoder::Encoder(int width, int height, int bitrate_kbps, int fps,
                 ThreadSafeQueue<AVFrame*>& input_queue,
                 ThreadSafeQueue<AVPacket*>& output_queue)
    : width_(width), height_(height), bitrate_kbps_(bitrate_kbps), fps_(fps),
      in_queue_(input_queue), out_queue_(output_queue), running_(false) 
{
    current_bitrate_kbps_ = bitrate_kbps;
    target_bitrate_kbps_ = bitrate_kbps;
}

Encoder::~Encoder() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
    if (converted_frame_) av_frame_free(&converted_frame_);
}

bool Encoder::start() {
    if (running_) return true;
    // Находим кодек VP9
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_VP9);
    if (!codec) {
        LOG_ERROR("VP9 encoder not found");
        return false;
    }
    codec_ctx_ = avcodec_alloc_context3(codec);
    if (!codec_ctx_) {
        LOG_ERROR("Failed to allocate encoder context");
        return false;
    }
    codec_ctx_->width = width_;
    codec_ctx_->height = height_;
    codec_ctx_->time_base = av_make_q(1, fps_);
    codec_ctx_->framerate = av_make_q(fps_, 1);
    codec_ctx_->pix_fmt = AV_PIX_FMT_YUV420P;
    codec_ctx_->bit_rate = bitrate_kbps_ * 1000;
    // Настройки для реального времени
    codec_ctx_->flags |= AV_CODEC_FLAG_QSCALE;
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "deadline", "realtime", 0);
    av_dict_set(&opts, "lag-in-frames", "0", 0); // Задержка (в кадрах). Чем больше задержка, тем лучше сжатие.
    av_dict_set(&opts, "auto-alt-ref", "0", 0); // Отключает скрытый кадр. Рекомендуется только при lag-in=0.
    av_dict_set(&opts, "cpu-used", "5", 0);
    av_dict_set(&opts, "row-mt", "1", 0);
    codec_ctx_->thread_count = 0; // авто

    if (avcodec_open2(codec_ctx_, codec, &opts) < 0) {
        LOG_ERROR("Failed to open encoder");
        av_dict_free(&opts);
        return false;
    }
    av_dict_free(&opts);

    // Диагностика: сколько потоков реально выделил кодер.
    // При thread_count=0 это значение выставляет сам libavcodec/libvpx.
    LOG_INFO("Encoder thread_count=" + std::to_string(codec_ctx_->thread_count) +
             " (requested 0=auto)");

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
    const Preset& p = kPresets[current_preset_idx_];
    if (kbps < p.bitrate_kbps_min) kbps = p.bitrate_kbps_min;
    if (kbps > p.bitrate_kbps_max) kbps = p.bitrate_kbps_max;
    // Просто публикуем целевое значение; применит поток энкодера в run()
    target_bitrate_kbps_ = kbps;
}

void Encoder::run() {
    AVPacket* pkt = av_packet_alloc();
    AVFrame* input_frame = nullptr;

    // Диагностика: накопленное время кодирования и счётчик кадров для среднего.
    // Локальные переменные — run() вызывается из одного потока, статики не нужны.
    auto encode_time_acc = std::chrono::steady_clock::duration::zero();
    int encode_time_count = 0;

    while (running_) {
        if (!in_queue_.pop(input_frame, 10)) {
            continue;
        }

        // Применяем отложенное изменение битрейта (см. set_bitrate_kbps).
        // Делаем это здесь, из потока энкодера, чтобы не трогать codec_ctx_ из чужого потока.
        int target = target_bitrate_kbps_.load();
        if (target != current_bitrate_kbps_.load()) {
            int64_t br = static_cast<int64_t>(target) * 1000;
            codec_ctx_->bit_rate = br;
            av_opt_set_int(codec_ctx_, "b", br, 0); // set bitrate
            current_bitrate_kbps_ = target;
        }

        AVFrame* frame_to_encode = input_frame;
        encode_frame_counter_++;
        // LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " prepare");

        // Если формат не YUV420P, конвертируем
        if (input_frame->format != AV_PIX_FMT_YUV420P) {
            // Проверяем, нужно ли пересоздать sws_ctx (изменился формат)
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

                // Создаём новый sws_ctx
                sws_ctx_ = sws_getContext(width_, height_, (AVPixelFormat)input_frame->format,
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

            // Выполняем конвертацию
            sws_scale(sws_ctx_, input_frame->data, input_frame->linesize, 0, height_,
                      converted_frame_->data, converted_frame_->linesize);
            converted_frame_->pts = input_frame->pts;
            frame_to_encode = converted_frame_;
            // LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " converted to YUV420P");
        }
        else {
            // LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " already in YUV420P");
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
        // LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " sent for encoding");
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
        // LOG_DEBUG("Enc frame " + std::to_string(encode_frame_counter_) + " encoded");

        // Диагностика: усредняем время кодирования и логируем каждые 30 кадров.
        auto t_end = std::chrono::steady_clock::now();
        encode_time_acc += (t_end - t_start);
        encode_time_count++;
        if (encode_time_count >= 30) {
            auto avg_ms = std::chrono::duration_cast<std::chrono::milliseconds>(encode_time_acc).count()
                          / encode_time_count;
            LOG_DEBUG("Encoder avg time per frame: " + std::to_string(avg_ms) + " ms " +
                     "(bitrate=" + std::to_string(current_bitrate_kbps_.load()) + " kbps)");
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
