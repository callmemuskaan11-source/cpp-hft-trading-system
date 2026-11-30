#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>

#include "hft/market_data/limit_order_book.hpp"
#include "hft/market_data/sequence_validator.hpp"

namespace hft::market_data {

enum class FeedHealth { Valid, Stale };

enum class FeedStatus {
    Applied, Gap, Duplicate, OutOfOrder, MalformedMessage, BookRejected, AllocationFailure, Stale,
    BufferDuplicate, BufferConflict, BufferOverflow
};

enum class RecoveryStatus {
    Recovered, AlreadyValid, SnapshotTooOld, SnapshotDoesNotCoverLoss,
    InvalidSnapshot, MissingSequence, BookRejected, AllocationFailure
};

struct FeedResult {
    FeedStatus status;
    // Engaged when the order book returned a result.
    std::optional<BookResult> book_result{};
};

struct FeedCounters {
    std::uint64_t gaps{};
    // Duplicates only count repeats of the last applied sequence.
    std::uint64_t duplicates{};
    std::uint64_t out_of_order{};
    std::uint64_t malformed_messages{};
    std::uint64_t book_rejections{};
};

class FeedHandler {
public:
    static constexpr std::size_t kDefaultRecoveryCapacity = 4096;

    FeedHandler() = default;
    explicit FeedHandler(std::size_t recovery_capacity) : recovery_capacity_(recovery_capacity) {}

    // Decode one LF-terminated CSV message. Malformed messages are counted
    // even while Stale. Stale messages never reach the live book.
    [[nodiscard]] FeedResult process(std::string_view message);

    // Only a Valid feed can publish a snapshot. Recovery requires a trusted
    // snapshot from the same stream. Its provenance is the caller's responsibility.
    [[nodiscard]] std::optional<OrderBookSnapshot> snapshot() const;
    [[nodiscard]] RecoveryStatus recover(const OrderBookSnapshot& snapshot);

    [[nodiscard]] FeedHealth health() const noexcept { return health_; }
    [[nodiscard]] FeedCounters counters() const noexcept { return counters_; }
    [[nodiscard]] SequenceNumber last_applied() const noexcept { return sequence_.last_applied(); }
    [[nodiscard]] const LimitOrderBook& book() const noexcept { return book_; }

private:
    [[nodiscard]] FeedStatus buffer_event(const MarketEvent& event);

    std::map<SequenceNumber, MarketEvent> recovery_buffer_;
    std::size_t recovery_capacity_{kDefaultRecoveryCapacity};
    SequenceNumber required_snapshot_sequence_{};
    LimitOrderBook book_;
    SequenceValidator sequence_;
    FeedCounters counters_;
    FeedHealth health_{FeedHealth::Valid};
};

} // namespace hft::market_data
