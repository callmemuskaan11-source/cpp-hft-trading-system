#include "hft/market_data/feed_handler.hpp"

#include "hft/common/stat_counter.hpp"

#include <algorithm>
#include <new>
#include <tuple>

#include "hft/market_data/replay_reader.hpp"

namespace hft::market_data {
namespace {

bool applied(BookResult result) noexcept {
    return result == BookResult::Added || result == BookResult::Modified ||
           result == BookResult::Cancelled || result == BookResult::Traded;
}

auto message_fields(const MarketEvent& event) noexcept {
    return std::tie(event.timestamp, event.order_id, event.price,
                    event.quantity, event.event_type, event.side);
}

} // namespace

FeedResult FeedHandler::process(std::string_view message) {
    const auto event = decode_market_message(message);
    if (!event) {
        add_to_counter(counters_.malformed_messages);
        return {FeedStatus::MalformedMessage};
    }
    if (health_ == FeedHealth::Stale) {
        return {buffer_event(*event)};
    }

    switch (sequence_.classify(event->sequence_number)) {
        case SequenceStatus::Invalid:
            add_to_counter(counters_.malformed_messages);
            return {FeedStatus::MalformedMessage};
        case SequenceStatus::Duplicate:
            add_to_counter(counters_.duplicates);
            return {FeedStatus::Duplicate};
        case SequenceStatus::OutOfOrder:
            add_to_counter(counters_.out_of_order);
            return {FeedStatus::OutOfOrder};
        case SequenceStatus::Gap: {
            add_to_counter(counters_.gaps);
            health_ = FeedHealth::Stale;
            required_snapshot_sequence_ = event->sequence_number - 1;
            const auto buffered = buffer_event(*event);
            return {buffered == FeedStatus::Stale ? FeedStatus::Gap : buffered};
        }
        case SequenceStatus::Expected:
            break;
    }

    BookResult result;
    try {
        result = book_.apply(*event);
    } catch (const std::bad_alloc&) {
        health_ = FeedHealth::Stale;
        required_snapshot_sequence_ = event->sequence_number;
        return {FeedStatus::AllocationFailure};
    }

    if (applied(result)) {
        sequence_.record_applied(event->sequence_number);
        return {FeedStatus::Applied, result};
    }

    add_to_counter(counters_.book_rejections);
    health_ = FeedHealth::Stale;
    required_snapshot_sequence_ = event->sequence_number;
    return {FeedStatus::BookRejected, result};
}

FeedStatus FeedHandler::buffer_event(const MarketEvent& event) {
    const auto sequence = event.sequence_number;
    if (sequence <= last_applied()) {
        return FeedStatus::Stale;
    }
    const auto existing = recovery_buffer_.find(sequence);
    if (existing != recovery_buffer_.end()) {
        if (message_fields(existing->second) == message_fields(event)) {
            return FeedStatus::BufferDuplicate;
        }
        required_snapshot_sequence_ = std::max(required_snapshot_sequence_, sequence);
        return FeedStatus::BufferConflict;
    }

    if (recovery_buffer_.size() == recovery_capacity_) {
        required_snapshot_sequence_ = std::max(required_snapshot_sequence_, sequence);
        return FeedStatus::BufferOverflow;
    }
    try {
        recovery_buffer_.emplace(sequence, event);
    } catch (const std::bad_alloc&) {
        required_snapshot_sequence_ = std::max(required_snapshot_sequence_, sequence);
        return FeedStatus::AllocationFailure;
    }
    return FeedStatus::Stale;
}

std::optional<OrderBookSnapshot> FeedHandler::snapshot() const {
    if (health_ == FeedHealth::Stale) {
        return std::nullopt;
    }
    return book_.snapshot(last_applied());
}

RecoveryStatus FeedHandler::recover(const OrderBookSnapshot& snapshot) {
    if (health_ == FeedHealth::Valid) {
        return RecoveryStatus::AlreadyValid;
    }
    if (snapshot.sequence < last_applied()) {
        return RecoveryStatus::SnapshotTooOld;
    }
    if (snapshot.sequence < required_snapshot_sequence_) {
        return RecoveryStatus::SnapshotDoesNotCoverLoss;
    }

    try {
        LimitOrderBook candidate;
        if (!candidate.load_snapshot(snapshot)) {
            return RecoveryStatus::InvalidSnapshot;
        }
        SequenceValidator replay{snapshot.sequence};
        for (auto position = recovery_buffer_.upper_bound(snapshot.sequence);
             position != recovery_buffer_.end(); ++position) {
            const auto& [sequence, event] = *position;
            if (sequence != replay.next_expected()) {
                return RecoveryStatus::MissingSequence;
            }
            if (!applied(candidate.apply(event))) {
                return RecoveryStatus::BookRejected;
            }
            replay.record_applied(sequence);
        }
        book_.swap_state(candidate);
        sequence_ = replay;
    } catch (const std::bad_alloc&) {
        return RecoveryStatus::AllocationFailure;
    }

    recovery_buffer_.clear();
    required_snapshot_sequence_ = 0;
    health_ = FeedHealth::Valid;
    return RecoveryStatus::Recovered;
}

} // namespace hft::market_data
