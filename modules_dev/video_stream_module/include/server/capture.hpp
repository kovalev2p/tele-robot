#pragma once
#include <thread>
#include <atomic>
#include <string>
#include <memory>
#include <queue>
#include "common/thread_safe_queue.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavdevice/avdevice.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

class Capture {
public:
    Capture(const std::string& device, int width, int height, int fps,
            ThreadSafeQueue<AVFrame*>& output_queue);
    ~Capture();

    bool start();
    void stop();
    void join();

    // Фактическое разрешение, с которым удалось открыть камеру.
    // Может отличаться от запрошенного в конструкторе (см. start()).
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void run();

    std::string device_;
    int width_, height_, fps_;
    ThreadSafeQueue<AVFrame*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVFormatContext* fmt_ctx_ = nullptr;
    AVCodecContext* codec_ctx_ = nullptr;
    int video_stream_index_ = -1;
    uint32_t capture_frame_counter_ = 0;
};