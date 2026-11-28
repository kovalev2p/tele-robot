#include "server/capture.hpp"
#include "common/logger.hpp"
#include <stdexcept>
#include <vector>
#include <utility>
#include <chrono>

Capture::Capture(const std::string& device, int width, int height, int fps,
                 ThreadSafeQueue<AVFrame*>& output_queue,
                 ThreadSafeQueue<AVFrame*>* record_queue)
    : device_(device), width_(width), height_(height), fps_(fps),
      out_queue_(output_queue), record_queue_(record_queue), running_(false) {
    avdevice_register_all();
}

Capture::~Capture() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (fmt_ctx_) avformat_close_input(&fmt_ctx_);
}

AVFormatContext* Capture::openDeviceWithFallback(const std::string& input_fmt,
                                                  int& out_w, int& out_h, int& out_video_idx) {
    AVInputFormat* v4l2 = (AVInputFormat*) av_find_input_format("v4l2");
    if (!v4l2) {
        LOG_ERROR("v4l2 input format not found");
        return nullptr;
    }

    // Кандидаты: сначала запрошенное разрешение, затем типичные fallback.
    // Камеры часто не поддерживают произвольные разрешения, поэтому
    // перебираем варианты, пока один не откроется.
    std::vector<std::pair<int,int>> candidates;
    candidates.emplace_back(width_, height_);
    const std::pair<int,int> fallbacks[] = {
        {1280, 720}, {640, 480}, {640, 360}, {320, 240}, {320, 180}
    };
    for (auto& f : fallbacks) {
        if (f.first == width_ && f.second == height_) continue;
        candidates.push_back(f);
    }

    for (auto& c : candidates) {
        int w = c.first, h = c.second;
        AVDictionary* opts = nullptr;
        av_dict_set(&opts, "framerate", std::to_string(fps_).c_str(), 0);
        av_dict_set(&opts, "video_size", (std::to_string(w) + "x" + std::to_string(h)).c_str(), 0);
        if (!input_fmt.empty()) {
            av_dict_set(&opts, "input_format", input_fmt.c_str(), 0);
        }

        AVFormatContext* ctx = avformat_alloc_context();
        if (avformat_open_input(&ctx, device_.c_str(), v4l2, &opts) >= 0) {
            av_dict_free(&opts);

            if (avformat_find_stream_info(ctx, nullptr) < 0) {
                avformat_close_input(&ctx);
                continue;
            }

            int idx = -1;
            for (unsigned int i = 0; i < ctx->nb_streams; ++i) {
                if (ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                    idx = i;
                    break;
                }
            }
            if (idx == -1) {
                avformat_close_input(&ctx);
                continue;
            }

            out_w = ctx->streams[idx]->codecpar->width;
            out_h = ctx->streams[idx]->codecpar->height;
            out_video_idx = idx;
            LOG_INFO("Capture opened [" + (input_fmt.empty() ? "default" : input_fmt) +
                     "] at " + std::to_string(out_w) + "x" + std::to_string(out_h));
            return ctx;
        }
        av_dict_free(&opts);
        if (ctx) avformat_close_input(&ctx);
    }
    return nullptr;
}

double Capture::measureFps(AVFormatContext* ctx, int video_idx, float seconds) {
    if (!ctx || video_idx < 0) return 0.0;
    auto start = std::chrono::steady_clock::now();
    int frames = 0;
    AVPacket* pkt = av_packet_alloc();
    while (true) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        if (elapsed_ms >= static_cast<long long>(seconds) * 1000) break;

        int ret = av_read_frame(ctx, pkt);
        if (ret < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (pkt->stream_index == video_idx) frames++;
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);

    auto end = std::chrono::steady_clock::now();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    if (elapsed_ms <= 0) return 0.0;
    return 1000.0 * frames / elapsed_ms;
}

bool Capture::start() {
    if (running_) return true;

    // Формат по умолчанию и альтернативный — определяются константой CAPTURE_DEFAULT_MJPEG.
    const std::string primary_fmt   = CAPTURE_DEFAULT_MJPEG ? "mjpeg"   : "yuyv422";
    const std::string alternate_fmt = CAPTURE_DEFAULT_MJPEG ? "yuyv422" : "mjpeg";

    // NB: V4L2-устройство эксклюзивно — нельзя держать открытыми два
    // контекста на одном /dev/video* одновременно. Поэтому измеряем fps
    // и сразу закрываем контекст, а для реального стрима откроем формат
    // заново на шаге 4.

    // Шаг 1: пробуем формат по умолчанию (открыть → измерить → закрыть).
    int prim_w = 0, prim_h = 0, prim_idx = -1;
    double prim_fps = 0.0;
    {
        AVFormatContext* ctx = openDeviceWithFallback(primary_fmt, prim_w, prim_h, prim_idx);
        if (ctx) {
            prim_fps = measureFps(ctx, prim_idx, CAPTURE_FPS_MEASURE_SECONDS);
            LOG_INFO(primary_fmt + " measured fps: " + std::to_string(prim_fps));
            avformat_close_input(&ctx);
        } else {
            LOG_WARN("Failed to open device with " + primary_fmt);
        }
    }

    // Шаг 2: если fps формата по умолчанию низкий — пробуем альтернативный.
    int alt_w = 0, alt_h = 0, alt_idx = -1;
    double alt_fps = 0.0;
    if (prim_fps < CAPTURE_FPS_ACCEPTABLE_MIN) {
        AVFormatContext* ctx = openDeviceWithFallback(alternate_fmt, alt_w, alt_h, alt_idx);
        if (ctx) {
            alt_fps = measureFps(ctx, alt_idx, CAPTURE_FPS_MEASURE_SECONDS);
            LOG_INFO(alternate_fmt + " measured fps: " + std::to_string(alt_fps));
            avformat_close_input(&ctx);
        } else {
            LOG_WARN("Failed to open device with " + alternate_fmt);
        }
    }

    // Шаг 3: выбираем формат по измеренному fps.
    std::string chosen_fmt;
    if (prim_fps <= 0.0 && alt_fps <= 0.0) {
        LOG_ERROR("Failed to open device " + device_ + " at any tried resolution");
        return false;
    } else if (prim_fps <= 0.0) {
        chosen_fmt = alternate_fmt;
    } else if (alt_fps <= 0.0) {
        chosen_fmt = primary_fmt;
    } else {
        chosen_fmt = (alt_fps > prim_fps) ? alternate_fmt : primary_fmt;
    }

    LOG_INFO("Selected format: " + chosen_fmt);

    // Шаг 4: открываем выбранный формат для стрима.
    int final_w = 0, final_h = 0, final_idx = -1;
    fmt_ctx_ = openDeviceWithFallback(chosen_fmt, final_w, final_h, final_idx);
    if (!fmt_ctx_) {
        LOG_ERROR("Failed to reopen device with " + chosen_fmt);
        return false;
    }
    width_ = final_w;
    height_ = final_h;
    video_stream_index_ = final_idx;
    LOG_INFO("Capture using format " + chosen_fmt + " at " +
             std::to_string(width_) + "x" + std::to_string(height_));

    // Шаг 5: открываем декодер для выбранного потока.
    AVCodecParameters* codecpar = fmt_ctx_->streams[video_stream_index_]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(codecpar->codec_id);
    if (!codec) {
        LOG_ERROR("Decoder not found");
        return false;
    }
    codec_ctx_ = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(codec_ctx_, codecpar);
    codec_ctx_->framerate = av_make_q(fps_, 1);
    if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
        LOG_ERROR("Failed to open codec");
        return false;
    }

    running_ = true;
    thread_ = std::thread(&Capture::run, this);
    LOG_INFO("Capture started on " + device_);
    return true;
}

void Capture::stop() {
    running_ = false;
}

void Capture::join() {
    if (thread_.joinable()) thread_.join();
}

void Capture::run() {
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();

    // Диагностика: считаем фактический fps камеры.
    auto fps_window_start = std::chrono::steady_clock::now();
    uint32_t fps_window_frames = 0;

    while (running_) {
        int ret = av_read_frame(fmt_ctx_, pkt);
        if (ret < 0) {
            if (ret == AVERROR_EOF) break;
            LOG_ERROR("av_read_frame error: " + std::to_string(ret));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (pkt->stream_index == video_stream_index_) {
            ret = avcodec_send_packet(codec_ctx_, pkt);
            if (ret < 0) {
                LOG_ERROR("avcodec_send_packet error");
                av_packet_unref(pkt);
                continue;
            }
            while (ret >= 0) {
                ret = avcodec_receive_frame(codec_ctx_, frame);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
                else if (ret < 0) {
                    LOG_ERROR("avcodec_receive_frame error");
                    break;
                }
                // Копируем кадр (можно использовать av_frame_clone)
                AVFrame* out_frame = av_frame_alloc();
                av_frame_ref(out_frame, frame);
                out_queue_.push(out_frame);

                // Клонирование для записи: если record_queue_ задан,
                // создаём вторую ссылку на те же данные (shallow copy, refcount).
                // Оба потребителя (стрим и запись) читают одни и те же данные.
                if (record_queue_) {
                    AVFrame* record_frame = av_frame_alloc();
                    av_frame_ref(record_frame, frame);
                    record_queue_->push(record_frame);
                }

                capture_frame_counter_++;
                if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
                    LOG_DEBUG("Raw frame " + std::to_string(capture_frame_counter_) + " captured");
                }
                
                // диагностика fps
                fps_window_frames++;
                auto now_fps = std::chrono::steady_clock::now();
                auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      now_fps - fps_window_start).count();
                if (elapsed_ms >= 2000) {
                    if (ENABLE_DEBUG_LOG_PERIODIC_STATS) {
                        double fps = 1000.0 * fps_window_frames / elapsed_ms;
                        LOG_DEBUG("Capture fps: " + std::to_string(fps) +
                                 " (" + std::to_string(fps_window_frames) +
                                 " frames in " + std::to_string(elapsed_ms) + " ms)");
                    }
                    fps_window_start = now_fps;
                    fps_window_frames = 0;
                }
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    av_frame_free(&frame);
    LOG_INFO("Capture thread stopped");
}