#include "server/stats_receiver.hpp"
#include "common/logger.hpp"
#include <unistd.h>
#include <cstring>
#include <cstdio>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>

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
    // Таймаут приёма: recvfrom раз в 100 мс возвращает EAGAIN,
    // чтобы поток мог проверить running_ и завершиться при остановке.
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 100000;
    setsockopt(sockfd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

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

void StatsReceiver::takeStats(uint32_t& lost, uint32_t& recv) {
    lost = lost_frames_.exchange(0);
    recv = received_frames_.exchange(0);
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
            // Накапливаем для адаптационного цикла
            received_frames_ += recv_n;
            lost_frames_ += lost_n;
        } else {
            LOG_WARN("StatsReceiver: malformed message: " + std::string(buffer));
        }
    }
    LOG_INFO("StatsReceiver thread stopped");
}
