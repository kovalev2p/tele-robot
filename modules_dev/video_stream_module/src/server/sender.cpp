#include "server/sender.hpp"
#include "common/logger.hpp"
#include <unistd.h>
#include <cstring>
#include <chrono>

Sender::Sender(const std::string& dest_ip, int dest_port,
               ThreadSafeQueue<AVPacket*>& input_queue)
    : dest_ip_(dest_ip), dest_port_(dest_port), in_queue_(input_queue),
      running_(false), sockfd_(-1) {}

Sender::~Sender() {
    stop();
    join();
    if (sockfd_ >= 0) close(sockfd_);
}

bool Sender::start() {
    if (running_) return true;
    sockfd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd_ < 0) {
        LOG_ERROR("Failed to create socket");
        return false;
    }
    dest_addr_.sin_family = AF_INET;
    dest_addr_.sin_port = htons(dest_port_);
    if (inet_pton(AF_INET, dest_ip_.c_str(), &dest_addr_.sin_addr) <= 0) {
        LOG_ERROR("Invalid IP address");
        close(sockfd_);
        sockfd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread(&Sender::run, this);
    LOG_INFO("Sender started, target " + dest_ip_ + ":" + std::to_string(dest_port_));
    return true;
}

void Sender::stop() {
    running_ = false;
}

void Sender::join() {
    if (thread_.joinable()) thread_.join();
}

void Sender::run() {
    AVPacket* pkt = nullptr;
    uint8_t buffer[65536]; // для сборки пакета с заголовком
    auto last_queue_warn = std::chrono::steady_clock::now();
    const size_t queue_warn_threshold = in_queue_.max_size() * 3 / 4;
    while (running_) {
        // Периодически проверяем заполнение очереди отправки (не чаще раза в 3 сек)
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_queue_warn).count() > 3000) {
            size_t qsize = in_queue_.size();
            if (qsize > queue_warn_threshold) {
                LOG_WARN("Send queue is filling up (size=" + std::to_string(qsize) +
                         "/" + std::to_string(in_queue_.max_size()) + ")");
            }
            last_queue_warn = now;
        }

        if (!in_queue_.pop(pkt, 10)) continue;
        // Фрагментируем
        uint32_t frame_id = frame_counter_++;
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Frame " + std::to_string(frame_id) + " prepate to send");
        }
        const uint8_t* data = pkt->data;
        size_t data_size = pkt->size;
        size_t offset = 0;
        uint16_t frag_num = 0;
        uint16_t total_frags = (data_size + MAX_PAYLOAD_SIZE - 1) / MAX_PAYLOAD_SIZE;
        uint8_t frag_flags = (pkt->flags & AV_PKT_FLAG_KEY) ? FRAG_FLAG_KEYFRAME : 0;
        // Диагностика: размер пакета и признак keyframe. Нужно для понимания,
        // пролезают ли keyframe'ы через узкий канал (tbf burst) или нет.
        if (ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION) {
            LOG_DEBUG("Frame " + std::to_string(frame_id) +
                      " size=" + std::to_string(data_size) +
                      " frags=" + std::to_string(total_frags) +
                      " keyframe=" + (frag_flags ? "yes" : "no"));
        }
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Frame " + std::to_string(frame_id) + " starting to send");
        }
        while (offset < data_size) {
            size_t chunk_size = std::min(MAX_PAYLOAD_SIZE, data_size - offset);
            FragmentHeader hdr{frame_id, frag_num, total_frags, frag_flags, stream_codec_};
            uint8_t* buf_ptr = buffer;
            serializeHeader(hdr, buf_ptr);
            buf_ptr += HEADER_SIZE;
            memcpy(buf_ptr, data + offset, chunk_size);
            size_t total_len = HEADER_SIZE + chunk_size;
            int sent = sendto(sockfd_, buffer, total_len, 0,
                              (struct sockaddr*)&dest_addr_, sizeof(dest_addr_));
            if (sent < 0) {
                LOG_ERROR("sendto failed (frame " + std::to_string(frame_id) + ")");
            }
            offset += chunk_size;
            frag_num++;
        }
        if (ENABLE_DEBUG_LOG_PIPELINE_FRAMES) {
            LOG_DEBUG("Frame " + std::to_string(frame_id) + " sent");
        }
        av_packet_free(&pkt);
    }
    LOG_INFO("Sender thread stopped");
}
