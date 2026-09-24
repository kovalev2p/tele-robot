#pragma once
#include <thread>
#include <atomic>

class StatsReceiver {
public:
    StatsReceiver(int port);
    ~StatsReceiver();

    bool start();
    void stop();
    void join();

    // Атомарно читает и сбрасывает накопленные счётчики.
    // Предназначено для вызова из потока адаптации.
    void takeStats(uint32_t& lost, uint32_t& recv);

private:
    void run();

    int port_;
    std::atomic<bool> running_;
    std::thread thread_;
    int sockfd_ = -1;

    // Накопленные счётчики (атомарные, чтобы читать из другого потока)
    std::atomic<uint32_t> lost_frames_{0};
    std::atomic<uint32_t> received_frames_{0};
};
