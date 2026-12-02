#include "hft/pipeline/spsc_ring_buffer.hpp"

#include <cstdint>
#include <iostream>
#include <latch>
#include <string_view>
#include <thread>

#include "test_helpers.hpp"

namespace {

using hft::pipeline::SpscRingBuffer;

struct Item {
    std::uint64_t sequence;
    std::uint64_t payload;
};

constexpr std::uint64_t payload(std::uint64_t sequence) {
    return (sequence * 0x9e3779b97f4a7c15ULL) ^ 0xfedcba9876543210ULL;
}

void stress(std::size_t capacity, std::uint64_t count, bool fill_first) {
    SpscRingBuffer<Item> ring(capacity);
    std::latch initial_condition(1);
    std::uint64_t full = 0;
    std::uint64_t empty = 0;
    std::uint64_t received = 0;
    bool ordered = true;
    bool intact = true;
    std::jthread producer([&] {
        if (!fill_first) {
            initial_condition.wait();
        }
        for (std::uint64_t i = 0; i < count; ++i) {
            if (fill_first && i == capacity) {
                // The consumer is still gated, so the first overflow attempt
                // must fail before it can drain any accepted payload.
                bool unexpectedly_accepted = false;
                for (int attempt = 0; attempt < 2; ++attempt) {
                    if (ring.try_push(Item{i, payload(i)})) {
                        unexpectedly_accepted = true;
                        break;
                    }
                    ++full;
                }
                initial_condition.count_down();
                if (unexpectedly_accepted) {
                    break;
                }
            }
            while (!ring.try_push(Item{i, payload(i)})) {
                ++full;
                std::this_thread::yield();
            }
        }
    });
    std::jthread consumer([&] {
        if (fill_first) {
            initial_condition.wait();
        } else {
            for (int attempt = 0; attempt < 2; ++attempt) {
                if (!ring.try_pop()) {
                    ++empty;
                }
            }
            initial_condition.count_down();
        }
        while (received < count) {
            const auto item = ring.try_pop();
            if (!item) {
                ++empty;
                std::this_thread::yield();
                continue;
            }
            ordered = (item->sequence == received) && ordered;
            intact = (item->payload == payload(received)) && intact;
            ++received;
        }
    });
    producer.join();
    consumer.join();
    CHECK(ordered);
    CHECK(intact);
    CHECK_EQ(received, count);
    CHECK(fill_first ? full > 1 : empty > 1);
    CHECK(!ring.try_pop());
    std::cout << "capacity=" << capacity << " transferred=" << received
              << " full_retries=" << full << " empty_retries=" << empty << '\n';
}

} // namespace

int main(int argc, char** argv) {
    const bool sanitizer_run = argc == 2 && std::string_view(argv[1]) == "--sanitizer";
    stress(1, 1'000'000, true);
    stress(2, 1'000'000, false);
    if (!sanitizer_run) {
        stress(64, 10'000'000, true);
    }
    return test::failures == 0 ? 0 : 1;
}
