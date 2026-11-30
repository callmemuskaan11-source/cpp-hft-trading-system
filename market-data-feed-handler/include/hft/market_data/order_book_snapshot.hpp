#pragma once

#include <vector>

#include "hft/common/types.hpp"

namespace hft::market_data {

struct SnapshotOrder {
    OrderId order_id;
    Price price;
    Quantity quantity;
    Side side;
    std::uint64_t priority;

    bool operator==(const SnapshotOrder&) const = default;
};

struct OrderBookSnapshot {
    SequenceNumber sequence{};
    std::uint64_t last_priority{};
    // Ascending priority across both sides preserves the FIFO at each level.
    std::vector<SnapshotOrder> orders;

    bool operator==(const OrderBookSnapshot&) const = default;
};

} // namespace hft::market_data
