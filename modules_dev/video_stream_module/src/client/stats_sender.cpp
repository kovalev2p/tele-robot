#include "client/stats_sender.hpp"
#include "common/logger.hpp"
#include <unistd.h>
#include <cstring>
#include <arpa/inet.h>

StatsSender::StatsSender(const std::string& dest_ip, int dest_port, Receiver& receiver)
    : dest_ip_(dest_ip), dest_port_(dest_port), receiver_(receiver), running_(false) {}

StatsSender::~StatsSender() {
    stop();
    join();
    if (sockfd_ >= 0) close(sockfd_);
}

bool StatsSender::start() {
    if (running_) return true;
    sockfd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd_ < 0) {
        LOG_ERROR("StatsSender: failed to create socket");
        return false;
    }
    dest_addr_.sin_family = AF_INET;
    dest_addr_.sin_port = htons(dest_port_);
    if (inet_pton(AF_INET, dest_ip_.c_str(), &dest_addr_.sin_addr) <= 0) {
        LOG_ERROR("StatsSender: invalid IP address");
        close(sockfd_);
        sockfd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread(&StatsSender::run, this);
    LOG_INFO("StatsSender started, target " + dest_ip_ + ":" + std::to_string(dest_port_));
    return true;
}

void StatsSender::stop() {
    running_ = false;
}

void StatsSender::join() {
    if (thread_.joinable()) thread_.join();
}

void StatsSender::run() {
    while (running_) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (!running_) break;

        uint32_t lost = 0, recv = 0;
        receiver_.takeStats(lost, recv);

        std::string msg = "RECV=" + std::to_string(recv) + " LOST=" + std::to_string(lost) + "\n";
        int sent = sendto(sockfd_, msg.c_str(), msg.size(), 0,
                          (struct sockaddr*)&dest_addr_, sizeof(dest_addr_));
        if (sent < 0) {
            LOG_WARN("StatsSender: sendto failed");
        }
    }
    LOG_INFO("StatsSender thread stopped");
}
