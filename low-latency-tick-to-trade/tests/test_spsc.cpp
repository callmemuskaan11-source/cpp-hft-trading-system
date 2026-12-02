#include "hft/pipeline/spsc_ring_buffer.hpp"

#include "test_helpers.hpp"

namespace {

using hft::pipeline::SpscRingBuffer;

void test_capacity(std::size_t capacity) {
    SpscRingBuffer<std::size_t> ring(capacity);
    CHECK_EQ(ring.capacity(), capacity);
    CHECK(!ring.try_pop());
    CHECK(!ring.has_data());
    CHECK(ring.has_space());
    for (std::size_t batch = 0; batch < 100; ++batch) {
        for (std::size_t index = 0; index < capacity; ++index) {
            CHECK(ring.try_push(batch * capacity + index));
        }
        CHECK(!ring.has_space());
        CHECK(!ring.try_push(99999U));
        for (std::size_t index = 0; index < capacity; ++index) {
            CHECK_EQ(ring.try_pop(), batch * capacity + index);
        }
        CHECK(!ring.try_pop());
    }
}

struct OwnedValue {
    int* released;
    explicit OwnedValue(int& counter) noexcept : released(&counter) {}
    OwnedValue(OwnedValue&& other) noexcept : released(std::exchange(other.released, nullptr)) {}
    ~OwnedValue() {
        if (released) {
            ++*released;
        }
    }
};

void test_lifetime() {
    int first = 0;
    int second = 0;
    {
        SpscRingBuffer<OwnedValue> ring(1);
        OwnedValue unaccepted(second);
        CHECK(ring.try_push(OwnedValue(first)));
        CHECK(!ring.try_push(std::move(unaccepted)));
        CHECK_EQ(unaccepted.released, &second);
        {
            auto item = ring.try_pop();
            CHECK(item);
            CHECK_EQ(first, 0);
        }
        CHECK_EQ(first, 1);
        CHECK_EQ(second, 0);
        CHECK(ring.try_push(std::move(unaccepted)));
    }
    CHECK_EQ(first, 1);
    CHECK_EQ(second, 1);
}

} // namespace

int main() {
    static_assert(alignof(SpscRingBuffer<int>) >= SpscRingBuffer<int>::cursor_alignment);
    for (const auto capacity : {1U, 2U, 3U, 64U}) {
        test_capacity(capacity);
    }
    for (const auto invalid : {std::size_t{0}, std::numeric_limits<std::size_t>::max()}) {
        try {
            const SpscRingBuffer<int> ring(invalid);
            CHECK(false);
        } catch (const std::invalid_argument&) {
        }
    }
    test_lifetime();
    return test::failures == 0 ? 0 : 1;
}
