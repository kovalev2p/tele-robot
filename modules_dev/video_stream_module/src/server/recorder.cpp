#include "server/recorder.hpp"
#include "common/logger.hpp"
#include <filesystem>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <unistd.h>
#include <cstring>

Recorder::Recorder(const std::string& dir_path, StreamCodec codec,
                   int width, int height, int fps, int bitrate_kbps,
                   ThreadSafeQueue<AVPacket*>& input_queue)
    : dir_path_(dir_path), codec_(codec),
      width_(width), height_(height), fps_(fps), bitrate_kbps_(bitrate_kbps),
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

    // Заполняем параметры кодека вручную (без AVCodecContext)
    AVCodecParameters* codecpar = video_stream_->codecpar;
    codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    codecpar->width = width_;
    codecpar->height = height_;
    codecpar->bit_rate = static_cast<int64_t>(bitrate_kbps_) * 1000;

    switch (codec_) {
        case StreamCodec::VP9:
            codecpar->codec_id = AV_CODEC_ID_VP9;
            break;
        case StreamCodec::H264:
            codecpar->codec_id = AV_CODEC_ID_H264;
            break;
        default:
            LOG_ERROR("Recorder: unsupported codec " + std::to_string((int)codec_));
            avio_closep(&fmt_ctx_->pb);
            avformat_free_context(fmt_ctx_);
            fmt_ctx_ = nullptr;
            return false;
    }

    video_stream_->time_base = av_make_q(1, fps_);
    video_stream_->avg_frame_rate = av_make_q(fps_, 1);

    // Пишем заголовок
    ret = avformat_write_header(fmt_ctx_, nullptr);
    if (ret < 0) {
        LOG_ERROR("Recorder: avformat_write_header failed");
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

        // Рескейлим PTS/DTS в time_base потока
        // Входящий pts = frame_id (условные единицы), конвертируем в таймбейс 1/fps
        pkt->stream_index = video_stream_->index;
        pkt->pts = write_frame_counter_;
        pkt->dts = write_frame_counter_;
        // duration = 1 таймтик (1/fps секунд)
        pkt->duration = 1;

        int ret = av_interleaved_write_frame(fmt_ctx_, pkt);
        if (ret < 0) {
            LOG_ERROR("Recorder: av_interleaved_write_frame failed (frame " +
                     std::to_string(write_frame_counter_) + ")");
        }
        write_frame_counter_++;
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