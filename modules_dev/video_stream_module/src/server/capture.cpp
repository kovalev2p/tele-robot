#include "server/capture.hpp"
#include "common/logger.hpp"
#include <stdexcept>
#include <vector>
#include <utility>

Capture::Capture(const std::string& device, int width, int height, int fps,
                 ThreadSafeQueue<AVFrame*>& output_queue)
    : device_(device), width_(width), height_(height), fps_(fps),
      out_queue_(output_queue), running_(false) {
    avdevice_register_all();
}

Capture::~Capture() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (fmt_ctx_) avformat_close_input(&fmt_ctx_);
}

bool Capture::start() {
    if (running_) return true;
    // Открываем устройство
    AVInputFormat* input_format = (AVInputFormat*) av_find_input_format("v4l2");
    if (!input_format) {
        LOG_ERROR("v4l2 input format not found");
        return false;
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

    bool opened = false;
    for (auto& c : candidates) {
        int w = c.first, h = c.second;
        AVDictionary* opts = nullptr;
        av_dict_set(&opts, "framerate", std::to_string(fps_).c_str(), 0);
        av_dict_set(&opts, "video_size", (std::to_string(w) + "x" + std::to_string(h)).c_str(), 0);

        AVFormatContext* ctx = avformat_alloc_context();
        if (avformat_open_input(&ctx, device_.c_str(), input_format, &opts) >= 0) {
            fmt_ctx_ = ctx;
            width_ = w;
            height_ = h;
            opened = true;
            av_dict_free(&opts);
            LOG_INFO("Capture opened at " + std::to_string(w) + "x" + std::to_string(h));
            break;
        }
        av_dict_free(&opts);
        if (ctx) avformat_close_input(&ctx);
    }

    if (!opened) {
        LOG_ERROR("Failed to open device " + device_ + " at any tried resolution");
        return false;
    }

    if (avformat_find_stream_info(fmt_ctx_, nullptr) < 0) {
        LOG_ERROR("Failed to find stream info");
        return false;
    }
    // Находим видеопоток
    for (unsigned int i = 0; i < fmt_ctx_->nb_streams; ++i) {
        if (fmt_ctx_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            video_stream_index_ = i;
            break;
        }
    }
    if (video_stream_index_ == -1) {
        LOG_ERROR("No video stream found");
        return false;
    }

    // Получаем кодек
    AVCodecParameters* codecpar = fmt_ctx_->streams[video_stream_index_]->codecpar;

    // Уточняем фактическое разрешение из потока — на случай, если камера подстроилась.
    width_ = codecpar->width;
    height_ = codecpar->height;
    LOG_INFO("Capture actual resolution: " + std::to_string(width_) + "x" + std::to_string(height_));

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
                capture_frame_counter_++;
                // LOG_DEBUG("Raw frame " + std::to_string(capture_frame_counter_) + " captured");
                
                // диагностика fps
                fps_window_frames++;
                auto now_fps = std::chrono::steady_clock::now();
                auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      now_fps - fps_window_start).count();
                if (elapsed_ms >= 2000) {
                    double fps = 1000.0 * fps_window_frames / elapsed_ms;
                    LOG_DEBUG("Capture fps: " + std::to_string(fps) +
                             " (" + std::to_string(fps_window_frames) +
                             " frames in " + std::to_string(elapsed_ms) + " ms)");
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