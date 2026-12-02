#pragma once

#include <atomic>
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace hft::pipeline {

// One producer may call try_push/has_space and one consumer may call
// try_pop/has_data. Destroy only after both owners finish.
template<class T>
class SpscRingBuffer {
    static_assert(std::is_nothrow_move_constructible_v<T>);
    static_assert(std::is_nothrow_destructible_v<T>);

public:
    static constexpr std::size_t cursor_alignment = 64;
    static constexpr bool indices_always_lock_free = std::atomic<std::size_t>::is_always_lock_free;

    explicit SpscRingBuffer(std::size_t capacity) : slots_(storage_size(capacity)) {}

    [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size() - 1; }

    [[nodiscard]] bool has_space() const noexcept {
        return advance(head_.index.load(std::memory_order_relaxed)) !=
               tail_.index.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool has_data() const noexcept {
        return tail_.index.load(std::memory_order_relaxed) !=
               head_.index.load(std::memory_order_acquire);
    }

    template<class U>
        requires std::is_constructible_v<T, U&&>
    bool try_push(U&& value) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
        const auto head = head_.index.load(std::memory_order_relaxed);
        const auto next = advance(head);
        // The consumer releases a slot after moving out and destroying its payload.
        if (next == tail_.index.load(std::memory_order_acquire)) {
            return false;
        }
        slots_[head].emplace(std::forward<U>(value));
        head_.index.store(next, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::optional<T> try_pop() noexcept {
        const auto tail = tail_.index.load(std::memory_order_relaxed);
        // Acquire the producer's publication before touching the payload.
        if (tail == head_.index.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        auto value = std::move(slots_[tail]);
        slots_[tail].reset();
        tail_.index.store(advance(tail), std::memory_order_release);
        return value;
    }

private:
    struct alignas(cursor_alignment) Cursor {
        std::atomic<std::size_t> index{0};
    };
    static_assert(alignof(Cursor) == cursor_alignment);
    static_assert(sizeof(Cursor) >= cursor_alignment);

    static std::size_t storage_size(std::size_t capacity) {
        if (capacity == 0 || capacity == std::numeric_limits<std::size_t>::max()) {
            throw std::invalid_argument("Invalid SPSC capacity");
        }
        return capacity + 1;
    }

    [[nodiscard]] std::size_t advance(std::size_t index) const noexcept {
        return index == capacity() ? 0 : index + 1;
    }

    Cursor head_;
    Cursor tail_;
    std::vector<std::optional<T>> slots_;
};

} // namespace hft::pipeline
