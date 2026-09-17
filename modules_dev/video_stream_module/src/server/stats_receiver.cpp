#include "server/stats_receiver.hpp"
#include "common/logger.hpp"
#include <unistd.h>
#include <cstring>
#include <cstdio>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

StatsReceiver::StatsReceiver(int port) : port_(port), running_(false) {}

StatsReceiver::~StatsReceiver() {
    stop();
    join();
    if (sockfd_ >= 0) close(sockfd_);
}

bool StatsReceiver::start() {
    if (running_) return true;
    sockfd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd_ < 0) {
        LOG_ERROR("StatsReceiver: failed to create socket");
        return false;
    }
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(sockfd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        LOG_ERROR("StatsReceiver: failed to bind socket");
        close(sockfd_);
        sockfd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread(&StatsReceiver::run, this);
    LOG_INFO("StatsReceiver started on port " + std::to_string(port_));
    return true;
}

void StatsReceiver::stop() {
    running_ = false;
}

void StatsReceiver::join() {
    if (thread_.joinable()) thread_.join();
}

void StatsReceiver::run() {
    char buffer[256];
    struct sockaddr_in src_addr;
    socklen_t addr_len = sizeof(src_addr);
    while (running_) {
        int len = recvfrom(sockfd_, buffer, sizeof(buffer) - 1, 0,
                           (struct sockaddr*)&src_addr, &addr_len);
        if (len < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            LOG_ERROR("StatsReceiver: recvfrom error: " + std::string(strerror(errno)));
            continue;
        }
        buffer[len] = '\0';
        unsigned int recv_n = 0, lost_n = 0;
        if (sscanf(buffer, "RECV=%u LOST=%u", &recv_n, &lost_n) == 2) {
            LOG_INFO("Client stats: recv=" + std::to_string(recv_n) + " lost=" + std::to_string(lost_n));
        } else {
            LOG_WARN("StatsReceiver: malformed message: " + std::string(buffer));
        }
    }
    LOG_INFO("StatsReceiver thread stopped");
}
