#include "client/decoder.hpp"
#include "common/logger.hpp"
#include <cstdint>

Decoder::Decoder(ThreadSafeQueue<AVPacket*>& input_queue,
                 ThreadSafeQueue<AVFrame*>& output_queue)
    : in_queue_(input_queue), out_queue_(output_queue), running_(false) {}

Decoder::~Decoder() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
}

bool Decoder::openDecoder(StreamCodec type) {
    AVCodecID av_id;
    const char* name;
    switch (type) {
        case StreamCodec::VP9:  av_id = AV_CODEC_ID_VP9;  name = "VP9";  break;
        case StreamCodec::H264: av_id = AV_CODEC_ID_H264; name = "H264"; break;
        default:
            LOG_ERROR("openDecoder: unsupported codec type " + std::to_string((int)type));
            return false;
    }

    if (codec_ctx_) {
        avcodec_free_context(&codec_ctx_);
    }

    const AVCodec* codec = avcodec_find_decoder(av_id);
    if (!codec) {
        LOG_ERROR(std::string(name) + " decoder not found");
        return false;
    }
    codec_ctx_ = avcodec_alloc_context3(codec);
    if (!codec_ctx_) {
        LOG_ERROR("Failed to allocate decoder context");
        return false;
    }
    if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
        LOG_ERROR(std::string("Failed to open ") + name + " decoder");
        avcodec_free_context(&codec_ctx_);
        return false;
    }
    current_codec_ = type;
    LOG_INFO(std::string("Decoder opened: ") + name);
    return true;
}

bool Decoder::start() {
    if (running_) return true;
    // Стартуем с VP9 (историческое поведение проекта). Если сервер пришлёт
    // другой кодек, run() пересоздаст декодер по первому же кадру.
    if (!openDecoder(StreamCodec::VP9)) return false;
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

        // Определяем кодек кадра из opaque (Receiver упаковал туда StreamCodec).
        // Если кодек отличается от текущего — пересоздаём декодер и сбрасываем
        // состояние (первый кадр нового кодека должен быть keyframe'ом, сервер
        // его форсирует при смене пресета или первом кадре).
        StreamCodec pkt_codec = static_cast<StreamCodec>(
            reinterpret_cast<uintptr_t>(pkt->opaque));
        if (pkt_codec != StreamCodec::UNKNOWN && pkt_codec != current_codec_) {
            LOG_INFO("Decoder switching codec " + std::to_string((int)current_codec_) +
                     " -> " + std::to_string((int)pkt_codec));
            if (!openDecoder(pkt_codec)) {
                LOG_ERROR("Failed to switch decoder codec, dropping packet");
                av_packet_free(&pkt);
                continue;
            }
            avcodec_flush_buffers(codec_ctx_);
        }

        int ret = avcodec_send_packet(codec_ctx_, pkt);
        if (ret < 0) {
            // При потере кадров декодер закономерно возвращает AVERROR_INVALIDDATA.
            // Логируем каждый тип ошибки не чаще раза в 2 секунды, чтобы не спамить.
            static auto last_log_invalid_data = std::chrono::steady_clock::now();
            static auto last_log_other   = std::chrono::steady_clock::now();
            static int suppressed_invalid_data = 0;
            static int suppressed_other   = 0;
            auto now = std::chrono::steady_clock::now();

            if (ret == AVERROR_INVALIDDATA) {
                if (std::chrono::duration_cast<std::chrono::seconds>(now - last_log_invalid_data).count() >= 2) {
                    LOG_WARN("avcodec_send_packet: AVERROR_INVALIDDATA (suppressed " +
                            std::to_string(suppressed_invalid_data) + " since last log)");
                    last_log_invalid_data = now;
                    suppressed_invalid_data = 0;
                } else {
                    suppressed_invalid_data++;
                }
            } else {
                if (std::chrono::duration_cast<std::chrono::seconds>(now - last_log_other).count() >= 2) {
                    LOG_ERROR("avcodec_send_packet error: " + std::to_string(ret) +
                            " (suppressed " + std::to_string(suppressed_other) + " since last log)");
                    last_log_other = now;
                    suppressed_other = 0;
                } else {
                    suppressed_other++;
                }
            }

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

            // Диагностика: успешно декодированный кадр. Показывает, прорывается
            // ли декодер к рабочему состоянию после потерь.
            if (ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION) {
                LOG_DEBUG("Decoded frame pts=" + std::to_string(frame->pts) +
                          " size=" + std::to_string(frame->width) + "x" + std::to_string(frame->height));
            }
        }
        av_packet_free(&pkt);
    }
    av_frame_free(&frame);
    LOG_INFO("Decoder thread stopped");
}