#pragma once
#include <thread>
#include <atomic>
#include <netinet/in.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <string>
#include "common/thread_safe_queue.hpp"
#include "common/protocol.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
}

class Sender {
public:
    Sender(const std::string& dest_ip, int dest_port,
           ThreadSafeQueue<AVPacket*>& input_queue);
    ~Sender();

    bool start();
    void stop();
    void join();

private:
    void run();

    std::string dest_ip_;
    int dest_port_;
    ThreadSafeQueue<AVPacket*>& in_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    int sockfd_;
    struct sockaddr_in dest_addr_;
    uint32_t frame_counter_ = 0;
};
