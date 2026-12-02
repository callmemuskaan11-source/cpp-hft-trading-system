#pragma once

#include <condition_variable>
#include <mutex>

#include "hft/pipeline/spsc_ring_buffer.hpp"

namespace hft::pipeline::detail {

// The mutex orders closure against publication and coordinates wakeups.
// Only the designated producer publishes and only the consumer pops.
template<class T>
class SpscChannel {
public:
    explicit SpscChannel(std::size_t capacity) : ring_(capacity) {}

    bool push(T value) {
        std::unique_lock lock(mutex_);
        writable_.wait(lock, [&] { return closed_ || ring_.has_space(); });
        if (closed_) {
            return false;
        }
        const auto published = ring_.try_push(std::move(value));
        lock.unlock();
        readable_.notify_one();
        return published;
    }

    std::optional<T> pop() {
        if (!ring_.has_data()) {
            std::unique_lock lock(mutex_);
            readable_.wait(lock, [&] { return closed_ || ring_.has_data(); });
            if (!ring_.has_data()) {
                return std::nullopt;
            }
        }
        auto value = ring_.try_pop();
        {
            // A writer checking the space predicate must enter its wait before
            // this notification, or observe the freed slot while holding the lock.
            const std::lock_guard lock(mutex_);
            writable_.notify_one();
        }
        return value;
    }

    void close() {
        {
            const std::lock_guard lock(mutex_);
            closed_ = true;
        }
        readable_.notify_all();
        writable_.notify_all();
    }

private:
    SpscRingBuffer<T> ring_;
    std::mutex mutex_;
    std::condition_variable readable_, writable_;
    bool closed_{};
};

} // namespace hft::pipeline::detail
