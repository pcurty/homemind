#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <vector>

namespace homemind::gateway {

/// Multi-producer / single-consumer queue between the MQTT callback thread and the database writer.
/// Bounded so that a database outage cannot exhaust memory: the oldest messages are dropped instead.
template <typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(std::size_t capacity) : capacity_(capacity) {}

    /// Returns false when an old element had to be dropped to make room.
    bool push(T item) {
        bool dropped = false;

        {
            std::lock_guard lock(mutex_);
            if (items_.size() >= capacity_) {
                items_.pop_front();
                dropped = true;
            }

            items_.push_back(std::move(item));
        }

        cv_.notify_one();

        return !dropped;
    }

    /// Waits until `max` items are available or `timeout` expires, then moves up to `max` items into `out`.
    std::size_t drain(std::vector<T>& out, std::size_t max, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);

        cv_.wait_for(lock, timeout, [&] { return items_.size() >= max; });

        const std::size_t n = std::min(max, items_.size());

        for (std::size_t i = 0; i < n; ++i) {
            out.push_back(std::move(items_.front()));
            items_.pop_front();
        }

        return n;
    }

    /// Puts items back at the front, e.g. after a failed database write.
    void requeue_front(std::vector<T>& items) {
        std::lock_guard lock(mutex_);

        for (auto it = items.rbegin(); it != items.rend() && items_.size() < capacity_; ++it) {
            items_.push_front(std::move(*it));
        }
    }

    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(mutex_);

        return items_.size();
    }

private:
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<T> items_;
};

}
