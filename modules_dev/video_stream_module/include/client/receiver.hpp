#pragma once
#include <thread>
#include <atomic>
#include <netinet/in.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unordered_map>
#include <vector>
#include "common/thread_safe_queue.hpp"
#include "common/protocol.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
}

class Receiver {
public:
    Receiver(int port, ThreadSafeQueue<AVPacket*>& output_queue);
    ~Receiver();

    bool start();
    void stop();
    void join();

private:
    void run();

    int port_;
    ThreadSafeQueue<AVPacket*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    int sockfd_;
    struct sockaddr_in addr_;

    // Буфер сборки кадров
    struct FragmentBuffer {
        uint16_t total_frags;
        std::vector<std::vector<uint8_t>> fragments; // индекс = frag_num
        bool complete = false;
        std::chrono::steady_clock::time_point last_update;
    };
    std::unordered_map<uint32_t, FragmentBuffer> buffers_;
    std::mutex buffers_mtx_;
    // Таймаут сборки (мс)
    static constexpr int TIMEOUT_MS = 1000;
};
