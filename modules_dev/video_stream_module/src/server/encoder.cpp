#include "server/encoder.hpp"
#include "common/logger.hpp"
#include <stdexcept>

Encoder::Encoder(int width, int height, int bitrate_kbps, int fps,
                 ThreadSafeQueue<AVFrame*>& input_queue,
                 ThreadSafeQueue<AVPacket*>& output_queue)
    : width_(width), height_(height), bitrate_kbps_(bitrate_kbps), fps_(fps),
      in_queue_(input_queue), out_queue_(output_queue), running_(false) {}

Encoder::~Encoder() {
    stop();
    join();
    if (codec_ctx_) avcodec_free_context(&codec_ctx_);
    if (sws_frame_) av_frame_free(&sws_frame_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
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
    codec_ctx_->flags |= AV_CODEC_FLAG_QSCALE; // необязательно
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "deadline", "realtime", 0);
    av_dict_set(&opts, "cpu-used", "5", 0);
    av_dict_set(&opts, "row-mt", "1", 0);
    // threads выставим автоматически
    codec_ctx_->thread_count = 0; // авто

    if (avcodec_open2(codec_ctx_, codec, &opts) < 0) {
        LOG_ERROR("Failed to open encoder");
        av_dict_free(&opts);
        return false;
    }
    av_dict_free(&opts);

    // Подготавливаем кадр для конвертации (YUV420P)
    sws_frame_ = av_frame_alloc();
    sws_frame_->format = AV_PIX_FMT_YUV420P;
    sws_frame_->width = width_;
    sws_frame_->height = height_;
    av_frame_get_buffer(sws_frame_, 32);

    sws_ctx_ = sws_getContext(width_, height_, AV_PIX_FMT_YUV420P,  // входной формат (будем конвертировать)
                              width_, height_, AV_PIX_FMT_YUV420P,  // выходной
                              SWS_BILINEAR, nullptr, nullptr, nullptr);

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

void Encoder::run() {
    AVPacket* pkt = av_packet_alloc();
    AVFrame* input_frame = nullptr;
    while (running_) {
        if (!in_queue_.pop(input_frame, 10)) {
            continue;
        }
        // Конвертируем в YUV420P (если нужно), здесь считаем что вход уже YUV420P,
        // но на всякий случай делаем конвертацию (если формат не совпадает)
        // Можно упростить при предположении, что входной формат совпадает.
        // Для простоты скопируем данные в sws_frame_, но лучше использовать sws_scale для конвертации.
        sws_scale(sws_ctx_, input_frame->data, input_frame->linesize, 0, height_,
                  sws_frame_->data, sws_frame_->linesize);
        sws_frame_->pts = input_frame->pts;

        // Отправляем на кодирование
        int ret = avcodec_send_frame(codec_ctx_, sws_frame_);
        if (ret < 0) {
            LOG_ERROR("avcodec_send_frame error");
            av_frame_free(&input_frame);
            continue;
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
