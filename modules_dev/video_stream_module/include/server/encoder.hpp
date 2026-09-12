#pragma once
#include <thread>
#include <atomic>
#include <queue>
#include "common/thread_safe_queue.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

class Encoder {
public:
    Encoder(int width, int height, int bitrate_kbps, int fps,
            ThreadSafeQueue<AVFrame*>& input_queue,
            ThreadSafeQueue<AVPacket*>& output_queue);
    ~Encoder();

    bool start();
    void stop();
    void join();

private:
    void run();

    int width_, height_, bitrate_kbps_, fps_;
    ThreadSafeQueue<AVFrame*>& in_queue_;
    ThreadSafeQueue<AVPacket*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVCodecContext* codec_ctx_ = nullptr;

    // Для динамической конвертации
    SwsContext* sws_ctx_ = nullptr;
    AVFrame* converted_frame_ = nullptr;
    int last_src_format_ = -1;   // запоминаем формат, для которого создан sws_ctx
    uint32_t encode_frame_counter_ = 0;
};
