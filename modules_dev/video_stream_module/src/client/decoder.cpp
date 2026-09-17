#include "client/decoder.hpp"
#include "common/logger.hpp"

Decoder::Decoder(ThreadSafeQueue<AVPacket*>& input_queue,
                 ThreadSafeQueue<AVFrame*>& output_queue)
    : in_queue_(input_queue), out_queue_(output_queue), running_(false) {}

Decoder::~Decoder() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
}

bool Decoder::start() {
    if (running_) return true;
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_VP9);
    if (!codec) {
        LOG_ERROR("VP9 decoder not found");
        return false;
    }
    codec_ctx_ = avcodec_alloc_context3(codec);
    if (!codec_ctx_) {
        LOG_ERROR("Failed to allocate decoder context");
        return false;
    }
    // Открываем декодер
    if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
        LOG_ERROR("Failed to open decoder");
        return false;
    }
    running_ = true;
    thread_ = std::thread(&Decoder::run, this);
    LOG_INFO("Decoder started");
    return true;
}

void Decoder::stop() {
    running_ = false;
}

void Decoder::join() {
    if (thread_.joinable()) thread_.join();
}

void Decoder::run() {
    AVFrame* frame = av_frame_alloc();
    AVPacket* pkt = nullptr;
    while (running_) {
        if (!in_queue_.pop(pkt, 10)) continue;

        // TODO: для избавления от артефактов при потере кадра можно опускать кадры,
        // ссылающиеся на потерянный. Для этого нужно отслеживать разрыв в frame_id
        // (сейчас frame_id не используется при сборке, но доступен как pkt->pts)
        // и ждать следующего keyframe, сбрасывая декодер через avcodec_flush_buffers().

        int ret = avcodec_send_packet(codec_ctx_, pkt);
        if (ret < 0) {
            LOG_ERROR("avcodec_send_packet error");
            av_packet_free(&pkt);
            continue;
        }
        while (ret >= 0) {
            ret = avcodec_receive_frame(codec_ctx_, frame);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            else if (ret < 0) {
                LOG_ERROR("avcodec_receive_frame error");
                break;
            }
            // Клонируем кадр и отправляем в очередь
            AVFrame* out_frame = av_frame_alloc();
            av_frame_ref(out_frame, frame);
            out_queue_.push(out_frame);
        }
        av_packet_free(&pkt);
    }
    av_frame_free(&frame);
    LOG_INFO("Decoder thread stopped");
}
