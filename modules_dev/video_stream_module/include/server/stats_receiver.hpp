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

private:
    void run();

    int port_;
    std::atomic<bool> running_;
    std::thread thread_;
    int sockfd_ = -1;
};
