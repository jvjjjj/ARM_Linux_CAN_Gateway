#ifndef THREAD_SAFE_QUEUE_HPP
#define THREAD_SAFE_QUEUE_HPP

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

/**
 * Bounded thread-safe queue for decoupling IO epoll thread and worker thread.
 * Drops the oldest item when full to prevent unbounded memory growth.
 */
template <typename T>
class ThreadSafeQueue {
public:
    explicit ThreadSafeQueue(std::size_t max_size = 1024)
        : max_size_(max_size == 0 ? 1 : max_size) {}

    bool push_drop_oldest(T item) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (stopped_) {
            return false;
        }
        if (queue_.size() >= max_size_) {
            queue_.pop_front();
            ++dropped_count_;
        }
        queue_.push_back(std::move(item));
        cv_.notify_one();
        return true;
    }

    bool pop_wait(T& out) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this]() { return !queue_.empty() || stopped_; });
        if (queue_.empty()) {
            return false;
        }
        out = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            stopped_ = true;
        }
        cv_.notify_all();
    }

    std::uint64_t dropped_count() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return dropped_count_;
    }

private:
    const std::size_t max_size_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<T> queue_;
    bool stopped_ = false;
    std::uint64_t dropped_count_ = 0;
};

#endif  // THREAD_SAFE_QUEUE_HPP
