#pragma once
#include <thread>
#include <atomic>
#include "common/thread_safe_queue.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

// Здесь будем передавать кадры в формате AVFrame* (YUV420P) для рендерера
class Decoder {
public:
    Decoder(ThreadSafeQueue<AVPacket*>& input_queue,
            ThreadSafeQueue<AVFrame*>& output_queue);
    ~Decoder();

    bool start();
    void stop();
    void join();

private:
    void run();

    ThreadSafeQueue<AVPacket*>& in_queue_;
    ThreadSafeQueue<AVFrame*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVCodecContext* codec_ctx_ = nullptr;
    SwsContext* sws_ctx_ = nullptr;
};
