#include "client/receiver.hpp"
#include "common/logger.hpp"
#include <unistd.h>
#include <cstring>
#include <sys/time.h>
#include <cstdint>

Receiver::Receiver(int port, ThreadSafeQueue<AVPacket*>& output_queue)
    : port_(port), out_queue_(output_queue), running_(false), sockfd_(-1) {}

Receiver::~Receiver() {
    stop();
    join();
    if (sockfd_ >= 0) close(sockfd_);
}

bool Receiver::start() {
    if (running_) return true;
    sockfd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd_ < 0) {
        LOG_ERROR("Failed to create socket");
        return false;
    }
    // Таймаут приёма: recvfrom раз в 100 мс возвращает EAGAIN,
    // чтобы поток мог проверить running_ и завершиться при остановке.
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 100000;
    setsockopt(sockfd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    addr_.sin_family = AF_INET;
    addr_.sin_port = htons(port_);
    addr_.sin_addr.s_addr = INADDR_ANY;
    if (bind(sockfd_, (struct sockaddr*)&addr_, sizeof(addr_)) < 0) {
        LOG_ERROR("Failed to bind socket");
        close(sockfd_);
        sockfd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread(&Receiver::run, this);
    LOG_INFO("Receiver started on port " + std::to_string(port_));
    return true;
}

void Receiver::stop() {
    running_ = false;
}

void Receiver::join() {
    if (thread_.joinable()) thread_.join();
}

void Receiver::takeStats(uint32_t& lost, uint32_t& recv) {
    lost = lost_frames_.exchange(0);
    recv = received_frames_.exchange(0);
}

void Receiver::run() {
    uint8_t buffer[1500];
    struct sockaddr_in src_addr;
    socklen_t addr_len = sizeof(src_addr);
    while (running_) {
        int len = recvfrom(sockfd_, buffer, sizeof(buffer), 0,
                           (struct sockaddr*)&src_addr, &addr_len);
        if (len < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            LOG_ERROR("recvfrom error: " + std::string(strerror(errno)));
            continue;
        }
        if (len < HEADER_SIZE) {
            LOG_WARN("Packet too small, ignoring");
            continue;
        }
        FragmentHeader hdr;
        deserializeHeader(buffer, hdr);
        uint32_t frame_id = hdr.frame_id;
        uint16_t frag_num = hdr.frag_num;
        uint16_t total_frags = hdr.total_frags;
        size_t payload_len = len - HEADER_SIZE;

        // Проверяем, не завершён ли уже кадр
        std::lock_guard<std::mutex> lock(buffers_mtx_);
        auto it = buffers_.find(frame_id);
        if (it == buffers_.end()) {
            FragmentBuffer fb;
            fb.total_frags = total_frags;
            fb.fragments.resize(total_frags);
            fb.complete = false;
            fb.last_update = std::chrono::steady_clock::now();
            fb.codec = hdr.codec;
            it = buffers_.emplace(frame_id, std::move(fb)).first;
        }
        FragmentBuffer& fb = it->second;
        if (fb.complete) continue; // уже собрали, игнорируем повторы
        if (frag_num >= total_frags) {
            LOG_WARN("Invalid frag_num");
            continue;
        }
        // Сохраняем данные
        if (fb.fragments[frag_num].empty()) {
            fb.fragments[frag_num].resize(payload_len);
            memcpy(fb.fragments[frag_num].data(), buffer + HEADER_SIZE, payload_len);
        } else {
            // дубликат, игнорируем
        }
        fb.last_update = std::chrono::steady_clock::now();

        // Проверяем, все ли фрагменты получены
        bool all_received = true;
        for (size_t i = 0; i < total_frags; ++i) {
            if (fb.fragments[i].empty()) {
                all_received = false;
                break;
            }
        }
        if (all_received) {
            // Собираем AVPacket
            size_t total_size = 0;
            for (auto& frag : fb.fragments) total_size += frag.size();
            AVPacket* pkt = av_packet_alloc();
            if (av_new_packet(pkt, total_size) < 0) {
                LOG_ERROR("Failed to allocate packet");
                continue;
            }
            size_t offset = 0;
            for (auto& frag : fb.fragments) {
                memcpy(pkt->data + offset, frag.data(), frag.size());
                offset += frag.size();
            }
            // Устанавливаем временные метки (можно будет из заголовка)
            pkt->pts = frame_id; // условно
            // Восстанавливаем флаг keyframe из заголовка
            if (hdr.flags & FRAG_FLAG_KEYFRAME) {
                pkt->flags |= AV_PKT_FLAG_KEY;
            }
            // Тип кодека передаём декодеру через opaque (av_packet_free его не трогает).
            // Decoder прочитает его и, если кодек отличается от текущего, пересоздаст
            // контекст. Упаковка в void* безопасна для uint8_t.
            pkt->opaque = reinterpret_cast<void*>(static_cast<uintptr_t>(hdr.codec));

            out_queue_.push(pkt);
            fb.complete = true;

            // Обновляем статистику: считаем разрывы frame_id
            if (have_last_frame_) {
                if (frame_id > last_frame_id_ + 1) {
                    uint32_t gap = frame_id - last_frame_id_ - 1;
                    lost_frames_ += gap;
                    if (ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION) {
                        LOG_DEBUG("Frame loss detected: " + std::to_string(gap) +
                                  " frames (between " + std::to_string(last_frame_id_) +
                                  " and " + std::to_string(frame_id) + ")");
                    }
                }
                // frame_id <= last_frame_id_ означает перезапуск сервера — не считаем потерей
            }
            last_frame_id_ = frame_id;
            have_last_frame_ = true;
            received_frames_++;

            // Диагностика: собранный кадр + его тип. Показывает, доходят ли
            // keyframe'ы до клиента, или теряются по дороге.
            if (ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION) {
                LOG_DEBUG("Frame " + std::to_string(frame_id) + " reassembled (keyframe=" +
                          ((hdr.flags & FRAG_FLAG_KEYFRAME) ? "yes" : "no") + ")");
            }
        }
        // Удаляем завершённые или устаревшие буферы
        auto now = std::chrono::steady_clock::now();
        for (auto it2 = buffers_.begin(); it2 != buffers_.end(); ) {
            if (it2->second.complete) {
                it2 = buffers_.erase(it2);
            } else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - it2->second.last_update).count() > TIMEOUT_MS) {
                if (ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION) {
                    LOG_DEBUG("Frame " + std::to_string(it2->first) + " timed out, dropping");
                }
                it2 = buffers_.erase(it2);
            } else {
                ++it2;
            }
        }
    }
    LOG_INFO("Receiver thread stopped");
}
