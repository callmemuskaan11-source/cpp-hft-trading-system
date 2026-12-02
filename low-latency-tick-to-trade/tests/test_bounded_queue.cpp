#include "hft/pipeline/bounded_queue.hpp"

#include <latch>
#include <thread>

#include "test_helpers.hpp"

namespace {

using hft::pipeline::BoundedQueue;

void test_capacity(std::size_t capacity) {
    BoundedQueue<unsigned> queue(capacity);
    bool sent = true;
    bool ordered = true;
    unsigned received = 0;
    std::jthread producer([&] {
        for (unsigned i = 0; i < 10'000; ++i) {
            sent = queue.push(i) && sent;
        }
        queue.close();
    });
    std::jthread consumer([&] {
        while (const auto item = queue.pop()) {
            ordered = (*item == received) && ordered;
            ++received;
        }
    });
    producer.join();
    consumer.join();
    CHECK(sent);
    CHECK(ordered);
    CHECK_EQ(received, 10'000U);
}

void test_shutdown() {
    BoundedQueue<int> full(1);
    CHECK(full.push(7));
    std::latch entering_push(1);
    bool sent = true;
    std::jthread producer([&] { entering_push.count_down(); sent = full.push(8); });
    entering_push.wait();
    full.close();
    producer.join();
    CHECK(!sent);
    CHECK_EQ(full.pop(), 7);
    CHECK(!full.pop());

    BoundedQueue<int> empty(1);
    std::latch entering_pop(1);
    std::optional<int> value = 42;
    std::jthread consumer([&] { entering_pop.count_down(); value = empty.pop(); });
    entering_pop.wait();
    empty.close();
    consumer.join();
    CHECK(!value);
}

} // namespace

int main() {
    for (const auto capacity : {1U, 2U, 64U}) {
        test_capacity(capacity);
    }
    test_shutdown();
    return test::failures == 0 ? 0 : 1;
}
