#include "server/recorder.hpp"
#include "common/logger.hpp"
#include <filesystem>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <unistd.h>
#include <cstring>
#include <libavutil/mathematics.h>

Recorder::Recorder(const std::string& dir_path, AVCodecContext* encoder_ctx,
                   ThreadSafeQueue<AVPacket*>& input_queue)
    : dir_path_(dir_path), encoder_ctx_(encoder_ctx),
      in_queue_(input_queue) {}

Recorder::~Recorder() {
    stop();
    join();
}

std::string Recorder::resolveAndCreateDir() {
    std::filesystem::path base;

    if (!dir_path_.empty() && dir_path_[0] == '/') {
        // Абсолютный путь
        base = dir_path_;
    } else {
        // Относительный путь — от директории бинаря
        char exe_path[1024];
        ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
        if (len > 0) {
            exe_path[len] = '\0';
            base = std::filesystem::path(exe_path).parent_path();
        } else {
            // Fallback на cwd
            LOG_WARN("Failed to read /proc/self/exe, using cwd for record path");
            base = std::filesystem::current_path();
        }
        if (!dir_path_.empty()) {
            base /= dir_path_;
        }
    }

    // Создаём директорию (включая родительские)
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    if (ec) {
        LOG_ERROR("Failed to create record directory: " + base.string() + " (" + ec.message() + ")");
        return "";
    }

    // Генерируем имя файла: recording_YYYYMMDD_HHMMSS.mkv
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);

    std::ostringstream oss;
    oss << "recording_"
        << std::put_time(&tm, "%Y%m%d_%H%M%S")
        << ".mkv";

    std::filesystem::path full_path = base / oss.str();
    return full_path.string();
}

bool Recorder::start() {
    if (running_) return true;

    file_path_ = resolveAndCreateDir();
    if (file_path_.empty()) {
        LOG_ERROR("Recorder: failed to resolve output path");
        return false;
    }

    // Создаём MKV muxer
    int ret = avformat_alloc_output_context2(&fmt_ctx_, nullptr, "matroska", file_path_.c_str());
    if (ret < 0 || !fmt_ctx_) {
        LOG_ERROR("Recorder: avformat_alloc_output_context2 failed for MKV");
        return false;
    }

    // Открываем файл для записи
    ret = avio_open(&fmt_ctx_->pb, file_path_.c_str(), AVIO_FLAG_WRITE);
    if (ret < 0) {
        LOG_ERROR("Recorder: avio_open failed for " + file_path_);
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
        return false;
    }

    // Создаём видеопоток
    video_stream_ = avformat_new_stream(fmt_ctx_, nullptr);
    if (!video_stream_) {
        LOG_ERROR("Recorder: avformat_new_stream failed");
        avio_closep(&fmt_ctx_->pb);
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
        return false;
    }

    // Копируем параметры кодека из AVCodecContext — это включает все необходимые
    // поля (width, height, pix_fmt, codec_id, extradata, time_base и др.),
    // которые нужны для корректной записи заголовка MKV.
    ret = avcodec_parameters_from_context(video_stream_->codecpar, encoder_ctx_);
    if (ret < 0) {
        char errbuf[256];
        av_strerror(ret, errbuf, sizeof(errbuf));
        LOG_ERROR("Recorder: avcodec_parameters_from_context failed: " + std::string(errbuf));
        avio_closep(&fmt_ctx_->pb);
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
        return false;
    }

    // Устанавливаем time_base потока из контекста энкодера
    video_stream_->time_base = encoder_ctx_->time_base;
    video_stream_->avg_frame_rate = encoder_ctx_->framerate;

    if (ENABLE_DEBUG_LOG_RECORDER) {
        // Диагностика: выводим параметры перед записью заголовка, чтобы понять,
        // что именно не нравится muxer'у, если avformat_write_header упадёт.
        LOG_DEBUG("Recorder: codec_id=" + std::to_string(video_stream_->codecpar->codec_id) +
                ", width=" + std::to_string(video_stream_->codecpar->width) +
                ", height=" + std::to_string(video_stream_->codecpar->height) +
                ", pix_fmt=" + std::to_string(video_stream_->codecpar->format) +
                ", extradata_size=" + std::to_string(video_stream_->codecpar->extradata_size) +
                ", codec_tag=" + std::to_string(video_stream_->codecpar->codec_tag));
        av_dump_format(fmt_ctx_, 0, file_path_.c_str(), 1);
    }

    // Пишем заголовок
    ret = avformat_write_header(fmt_ctx_, nullptr);
    if (ret < 0) {
        char errbuf[256];
        av_strerror(ret, errbuf, sizeof(errbuf));
        LOG_ERROR("Recorder: avformat_write_header failed: " + std::string(errbuf));
        avio_closep(&fmt_ctx_->pb);
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
        return false;
    }

    write_frame_counter_ = 0;
    running_ = true;
    thread_ = std::thread(&Recorder::run, this);
    LOG_INFO("Recorder started: " + file_path_);
    return true;
}

void Recorder::stop() {
    running_ = false;
}

void Recorder::join() {
    if (thread_.joinable()) thread_.join();
}

void Recorder::run() {
    AVPacket* pkt = nullptr;

    while (running_) {
        if (!in_queue_.pop(pkt, 100)) {
            continue;
        }

        // Используем оригинальные временные метки от энкодера, масштабируя их
        // из time_base энкодера в time_base видеопотока MKV.
        // Это предотвращает эффект "ускоренного" видео при пропуске кадров или нерегулярном поступлении.
        pkt->stream_index = video_stream_->index;
        
        // НЕ используем pkt->pts/pkt->dts от энкодера: они приходят в микросекундах
        // от V4L2 (time_base входного потока = 1/1000000), а time_base энкодера = 1/fps.
        // Энкодер не рескейлит PTS, поэтому значения оказываются в неправильных единицах
        // и MKV получает астрономические таймштампы (33333 мкс → 1111 секунд при time_base 1/30).
        // Вместо этого используем монотонный счётчик: 300 кадров → PTS 0..299 → 10 секунд файла.
        pkt->pts = write_frame_counter_;
        pkt->dts = write_frame_counter_;
        pkt->duration = 1;

        // if (pkt->pts != AV_NOPTS_VALUE) {
        //     pkt->pts = av_rescale_q(pkt->pts, encoder_ctx_->time_base, video_stream_->time_base);
        // }
        // if (pkt->dts != AV_NOPTS_VALUE) {
        //     pkt->dts = av_rescale_q(pkt->dts, encoder_ctx_->time_base, video_stream_->time_base);
        // }
        // if (pkt->duration > 0) {
        //     pkt->duration = av_rescale_q(pkt->duration, encoder_ctx_->time_base, video_stream_->time_base);
        // }

        int ret = av_interleaved_write_frame(fmt_ctx_, pkt);
        if (ret < 0) {
            LOG_ERROR("Recorder: av_interleaved_write_frame failed");
        } else {
            write_frame_counter_++;
        }
        av_packet_free(&pkt);
    }

    // Пишем trailer для корректного закрытия MKV
    if (fmt_ctx_) {
        av_write_trailer(fmt_ctx_);
        avio_closep(&fmt_ctx_->pb);
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
        LOG_INFO("Recorder stopped, wrote " + std::to_string(write_frame_counter_) +
                 " frames to " + file_path_);
    }
}