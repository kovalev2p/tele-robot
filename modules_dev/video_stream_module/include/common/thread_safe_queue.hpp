#pragma once
#include <queue>
#include <mutex>
#include <condition_variable>
#include <optional>
#include <functional>
#include "common/logger.hpp"

template<typename T>
class ThreadSafeQueue {
public:
    explicit ThreadSafeQueue(size_t max_size = 0) : max_size_(max_size) {}

    // Опциональный deleter: вызывается при выбросе элемента из-за переполнения.
    // Для очередей AVFrame*/AVPacket* нужно передавать av_frame_free/av_packet_free,
    // иначе при переполнении утекает память, на которую указывает элемент.
    void set_deleter(std::function<void(T)> deleter) {
        deleter_ = std::move(deleter);
    }

    void push(const T& item) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (max_size_ > 0) {
            while (queue_.size() >= max_size_) {
                // Если очередь переполнена, для простоты удаляем самый старый элемент.
                if (deleter_) {
                    deleter_(queue_.front());
                } else if (!warned_no_deleter_) {
                    // Один раз предупреждаем, что при переполнении без deleter
                    // элементы будут утекать, и нужно настроить set_deleter() для очереди с ресурсами.
                    warned_no_deleter_ = true;
                    LOG_WARN("ThreadSafeQueue overflow without deleter — items leak. "
                             "Call set_deleter() to fix.");
                }
                queue_.pop();
            }
        }
        queue_.push(item);
        cv_.notify_one();
    }

    bool pop(T& item, int timeout_ms = -1) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (timeout_ms < 0) {
            cv_.wait(lock, [this] { return !queue_.empty(); });
        } else {
            auto status = cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                       [this] { return !queue_.empty(); });
            if (!status) return false;
        }
        item = queue_.front();
        queue_.pop();
        return true;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.size();
    }

    bool empty() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return queue_.empty();
    }

    size_t max_size() const {
        return max_size_;
    }

private:
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::queue<T> queue_;
    size_t max_size_;
    std::function<void(T)> deleter_;
    bool warned_no_deleter_ = false;
};