#pragma once
#include <thread>
#include <atomic>
#include <string>
#include <netinet/in.h>
#include "client/receiver.hpp"

class StatsSender {
public:
    StatsSender(const std::string& dest_ip, int dest_port, Receiver& receiver);
    ~StatsSender();

    bool start();
    void stop();
    void join();

private:
    void run();

    std::string dest_ip_;
    int dest_port_;
    Receiver& receiver_;
    std::atomic<bool> running_;
    std::thread thread_;
    int sockfd_ = -1;
    struct sockaddr_in dest_addr_;
};
