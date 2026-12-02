#include <condition_variable>
#include <deque>
#include <latch>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "test_helpers.hpp"

namespace {

class Queue {
public:
    explicit Queue(std::size_t capacity) : capacity_(capacity) {}

    bool push(int value, std::latch* waiting = nullptr) {
        std::unique_lock lock(mutex_);
        if (!closed_ && items_.size() == capacity_ && waiting) {
            waiting->count_down();
        }
        writable_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_) {
            return false;
        }
        items_.push_back(value);
        lock.unlock();
        readable_.notify_one();
        return true;
    }

    std::optional<int> pop(std::latch* waiting = nullptr) {
        std::unique_lock lock(mutex_);
        if (!closed_ && items_.empty() && waiting) {
            waiting->count_down();
        }
        readable_.wait(lock, [&] { return closed_ || !items_.empty(); });
        if (items_.empty()) {
            return std::nullopt;
        }
        const auto value = items_.front();
        items_.pop_front();
        lock.unlock();
        writable_.notify_one();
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
    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable readable_, writable_;
    std::deque<int> items_;
    bool closed_{};
};

void test_fifo() {
    Queue queue(2);
    bool accepted = true;
    std::vector<int> received;
    received.reserve(10'000);
    std::latch full(1);
    std::jthread producer([&] {
        accepted = queue.push(0) && queue.push(1) && queue.push(2, &full);
        for (int i = 3; i < 10'000; ++i) {
            accepted = queue.push(i) && accepted;
        }
        queue.close();
    });
    full.wait();
    std::jthread consumer([&] {
        while (const auto value = queue.pop()) {
            received.push_back(*value);
        }
    });
    producer.join();
    consumer.join();
    CHECK(accepted);
    CHECK_EQ(received.size(), 10'000U);
    for (std::size_t i = 0; i < received.size(); ++i) {
        CHECK_EQ(received[i], static_cast<int>(i));
    }
}

void test_close_wakes_waiters() {
    Queue full(1);
    CHECK(full.push(42));
    std::latch writer_waiting(1);
    bool accepted = true;
    std::jthread producer([&] { accepted = full.push(43, &writer_waiting); });
    writer_waiting.wait();
    full.close();
    producer.join();
    CHECK(!accepted);
    CHECK_EQ(full.pop(), 42);
    CHECK(!full.pop());

    Queue empty(1);
    std::latch reader_waiting(1);
    std::optional<int> received;
    std::jthread consumer([&] { received = empty.pop(&reader_waiting); });
    reader_waiting.wait();
    empty.close();
    consumer.join();
    CHECK(!received);
}

} // namespace

int main() {
    test_fifo();
    test_close_wakes_waiters();
    return test::failures == 0 ? 0 : 1;
}
