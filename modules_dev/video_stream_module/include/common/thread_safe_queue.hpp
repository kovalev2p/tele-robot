#pragma once
#include <queue>
#include <mutex>
#include <condition_variable>
#include <optional>

template<typename T>
class ThreadSafeQueue {
public:
    explicit ThreadSafeQueue(size_t max_size = 0) : max_size_(max_size) {}

    void push(const T& item) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (max_size_ > 0) {
            while (queue_.size() >= max_size_) {
                // Если очередь переполнена, для простоты удаляем самый старый элемент.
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
};