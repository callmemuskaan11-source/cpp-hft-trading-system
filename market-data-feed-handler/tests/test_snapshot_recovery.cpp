#include "hft/market_data/feed_handler.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <string>

#include "allocation_failure.hpp"
#include "hft/market_data/event_writer.hpp"
#include "hft/market_data/synthetic_generator.hpp"
#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;

constexpr auto all_levels = std::numeric_limits<std::size_t>::max();
constexpr std::string_view first = "1,1,10,100,5,Add,Buy\n";
constexpr std::string_view second = "2,2,11,102,3,Add,Sell\n";
constexpr std::string_view third = "3,3,12,100,2,Add,Buy\n";
constexpr std::string_view fourth = "4,4,10,100,1,Trade,Buy\n";
constexpr std::string_view fifth = "5,5,11,102,0,Cancel,Sell\n";

void compare_books(const LimitOrderBook& actual, const LimitOrderBook& expected,
                   SequenceNumber sequence) {
    CHECK(actual.is_consistent());
    CHECK(expected.is_consistent());
    CHECK_EQ(actual.snapshot(sequence), expected.snapshot(sequence));
    CHECK_EQ(actual.best_bid(), expected.best_bid());
    CHECK_EQ(actual.best_ask(), expected.best_ask());
    CHECK_EQ(actual.spread(), expected.spread());

    for (const auto side : {Side::Buy, Side::Sell}) {
        const auto levels = side == Side::Buy ? expected.top_bids(all_levels) :
                                                expected.top_asks(all_levels);
        CHECK_EQ(side == Side::Buy ? actual.top_bids(all_levels) : actual.top_asks(all_levels),
                 levels);
        for (const auto& level : levels) {
            const auto* queue = actual.orders_at(side, level.price);
            const auto* expected_queue = expected.orders_at(side, level.price);
            CHECK(queue != nullptr);
            CHECK(expected_queue != nullptr);
            if (queue == nullptr || expected_queue == nullptr) {
                continue;
            }
            const auto same_order = [](const Order& lhs, const Order& rhs) {
                return lhs.order_id == rhs.order_id && lhs.side == rhs.side &&
                       lhs.price == rhs.price && lhs.quantity == rhs.quantity;
            };
            CHECK(std::ranges::equal(*queue, *expected_queue, same_order));
            for (const auto& order : *queue) {
                CHECK_EQ(actual.find_order(order.order_id), &order);
            }
        }
    }
}

void expect_frozen(const FeedHandler& feed) {
    CHECK_EQ(feed.health(), FeedHealth::Stale);
    CHECK_EQ(feed.last_applied(), 1U);
    CHECK(!feed.snapshot());
    CHECK_EQ(feed.book().snapshot(1), (OrderBookSnapshot{1, 1, {{10, 100, 5, Side::Buy, 1}}}));
    CHECK(feed.book().is_consistent());
}

void test_snapshot_round_trip() {
    FeedHandler source;
    LimitOrderBook restored;
    const auto empty = source.snapshot();
    CHECK(empty);
    if (!empty) {
        return;
    }
    CHECK(restored.restore(*empty));
    compare_books(restored, source.book(), 0);

    for (const auto message : {first, second, third,
                               std::string_view{"4,4,13,99,2,Add,Buy\n"},
                               std::string_view{"5,5,14,103,2,Add,Sell\n"},
                               std::string_view{"6,6,10,100,1,Trade,Buy\n"}}) {
        CHECK_EQ(source.process(message).status, FeedStatus::Applied);
    }
    const auto snapshot = source.snapshot();
    CHECK(snapshot);
    if (!snapshot) {
        return;
    }
    CHECK(restored.restore(*snapshot));
    compare_books(restored, source.book(), 6);
    CHECK_EQ(snapshot->orders.at(0), (SnapshotOrder{10, 100, 4, Side::Buy, 1}));
    const auto* queue = restored.orders_at(Side::Buy, 100);
    CHECK(queue != nullptr && queue->size() == 2 && queue->front().order_id == 10 &&
          queue->back().order_id == 12);

    CHECK_EQ(source.process("7,7,10,101,5,Modify,Buy\n").status, FeedStatus::Applied);
    CHECK_EQ(restored.snapshot(6), *snapshot);
    CHECK_EQ(restored.apply(MarketEvent{.order_id = 10, .price = 101, .quantity = 5,
                                       .event_type = EventType::Modify}), BookResult::Modified);
    CHECK_EQ(source.process("8,8,11,102,0,Cancel,Sell\n").status, FeedStatus::Applied);
    CHECK_EQ(restored.apply(MarketEvent{.order_id = 11, .event_type = EventType::Cancel,
                                       .side = Side::Sell}), BookResult::Cancelled);
    CHECK_EQ(source.process("9,9,10,101,5,Trade,Buy\n").status, FeedStatus::Applied);
    CHECK_EQ(restored.apply(MarketEvent{.order_id = 10, .price = 101, .quantity = 5,
                                       .event_type = EventType::Trade}), BookResult::Traded);
    compare_books(restored, source.book(), 9);
    CHECK(restored.restore(*empty));
    CHECK_EQ(restored.snapshot(0), *empty);
}

void test_invalid_snapshots() {
    const OrderBookSnapshot original{2, 2, {{10, 100, 5, Side::Buy, 1},
                                             {11, 100, 7, Side::Buy, 2}}};
    LimitOrderBook book;
    CHECK(book.restore(original));
    auto reject = [&](const OrderBookSnapshot& snapshot) {
        CHECK(!book.restore(snapshot));
        CHECK_EQ(book.snapshot(2), original);
        CHECK(book.is_consistent());
    };
    auto invalid = original;
    invalid.orders.back().order_id = 10;
    reject(invalid);
    invalid.orders.back().order_id = kInvalidOrderId;
    reject(invalid);
    invalid = original;
    invalid.orders.back().quantity = 0;
    reject(invalid);
    invalid.orders.back().quantity = std::numeric_limits<Quantity>::max();
    reject(invalid);
    invalid = original;
    invalid.orders.back().price = kInvalidPrice;
    reject(invalid);
    invalid = original;
    invalid.orders.back().side = static_cast<Side>(255);
    reject(invalid);
    invalid = original;
    invalid.orders.back().priority = 1;
    reject(invalid);
    invalid = original;
    invalid.last_priority = 3;
    reject(invalid);
    invalid.last_priority = 1;
    reject(invalid);
}

void test_gap_retry_and_resume() {
    FeedHandler feed;
    CHECK_EQ(feed.process(first).status, FeedStatus::Applied);
    const auto before_gap = feed.snapshot().value();
    CHECK_EQ(feed.recover(before_gap), RecoveryStatus::AlreadyValid);
    CHECK_EQ(feed.process(third).status, FeedStatus::Gap);
    CHECK_EQ(feed.process(fifth).status, FeedStatus::Stale);
    CHECK_EQ(feed.process(third).status, FeedStatus::BufferDuplicate);
    CHECK_EQ(feed.recover({}), RecoveryStatus::SnapshotTooOld);
    CHECK_EQ(feed.recover(before_gap), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(feed);

    FeedHandler reference;
    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(second).status, FeedStatus::Applied);
    const auto snapshot = reference.snapshot().value();
    auto invalid = snapshot;
    invalid.orders.back().quantity = 0;
    CHECK_EQ(feed.recover(invalid), RecoveryStatus::InvalidSnapshot);
    expect_frozen(feed);
    for (int attempt = 0; attempt < 2; ++attempt) {
        CHECK_EQ(feed.recover(snapshot), RecoveryStatus::MissingSequence);
        expect_frozen(feed);
    }

    CHECK_EQ(feed.process(fourth).status, FeedStatus::Stale);
    CHECK_EQ(feed.recover(snapshot), RecoveryStatus::Recovered);
    CHECK_EQ(feed.health(), FeedHealth::Valid);
    CHECK_EQ(feed.last_applied(), 5U);
    for (const auto message : {third, fourth, fifth}) {
        CHECK_EQ(reference.process(message).status, FeedStatus::Applied);
    }
    compare_books(feed.book(), reference.book(), 5);
    CHECK_EQ(feed.counters().gaps, 1U);
    CHECK_EQ(feed.counters().duplicates, 0U);
    CHECK_EQ(feed.counters().out_of_order, 0U);
    constexpr std::string_view next = "6,6,12,100,0,Cancel,Buy\n";
    CHECK_EQ(feed.process(next).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(next).status, FeedStatus::Applied);
    CHECK_EQ(feed.last_applied(), 6U);
    compare_books(feed.book(), reference.book(), 6);

    CHECK_EQ(feed.process("8,8,14,101,2,Add,Buy\n").status, FeedStatus::Gap);
    CHECK_EQ(reference.process("7,7,13,103,2,Add,Sell\n").status, FeedStatus::Applied);
    CHECK_EQ(feed.recover(reference.snapshot().value()), RecoveryStatus::Recovered);
    CHECK_EQ(reference.process("8,8,14,101,2,Add,Buy\n").status, FeedStatus::Applied);
    CHECK_EQ(feed.last_applied(), 8U);
    CHECK_EQ(feed.counters().gaps, 2U);
    compare_books(feed.book(), reference.book(), 8);
}

void test_conflict_overflow_and_replay_rejection() {
    FeedHandler reference;
    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(second).status, FeedStatus::Applied);
    const auto at_two = reference.snapshot().value();
    CHECK_EQ(reference.process(third).status, FeedStatus::Applied);
    const auto at_three = reference.snapshot().value();
    CHECK_EQ(reference.process(fourth).status, FeedStatus::Applied);
    const auto at_four = reference.snapshot().value();
    CHECK_EQ(reference.process(fifth).status, FeedStatus::Applied);

    FeedHandler conflicting;
    CHECK_EQ(conflicting.process(first).status, FeedStatus::Applied);
    CHECK_EQ(conflicting.process(third).status, FeedStatus::Gap);
    CHECK_EQ(conflicting.process("3,3,12,100,4,Add,Buy\n").status, FeedStatus::BufferConflict);
    CHECK_EQ(conflicting.process(fourth).status, FeedStatus::Stale);
    CHECK_EQ(conflicting.process(fifth).status, FeedStatus::Stale);
    CHECK_EQ(conflicting.recover(at_two), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(conflicting);
    CHECK_EQ(conflicting.recover(at_three), RecoveryStatus::Recovered);
    CHECK_EQ(conflicting.last_applied(), 5U);
    compare_books(conflicting.book(), reference.book(), 5);

    FeedHandler limited{1};
    CHECK_EQ(limited.process(first).status, FeedStatus::Applied);
    CHECK_EQ(limited.process(third).status, FeedStatus::Gap);
    CHECK_EQ(limited.process(fifth).status, FeedStatus::BufferOverflow);
    CHECK_EQ(limited.process(fourth).status, FeedStatus::BufferOverflow);
    CHECK_EQ(limited.process(third).status, FeedStatus::BufferDuplicate);
    CHECK_EQ(limited.recover(at_four), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(limited);
    CHECK_EQ(limited.recover(reference.snapshot().value()), RecoveryStatus::Recovered);
    CHECK_EQ(limited.last_applied(), 5U);
    compare_books(limited.book(), reference.book(), 5);

    FeedHandler rejected;
    CHECK_EQ(rejected.process(first).status, FeedStatus::Applied);
    CHECK_EQ(rejected.process(third).status, FeedStatus::Gap);
    CHECK_EQ(rejected.process("4,4,99,100,1,Trade,Buy\n").status, FeedStatus::Stale);
    CHECK_EQ(rejected.process(fifth).status, FeedStatus::Stale);
    CHECK_EQ(rejected.recover(at_two), RecoveryStatus::BookRejected);
    expect_frozen(rejected);
    CHECK_EQ(rejected.recover(at_four), RecoveryStatus::Recovered);
    CHECK_EQ(rejected.last_applied(), 5U);
    compare_books(rejected.book(), reference.book(), 5);
}

void test_recovery_after_live_rejection() {
    FeedHandler reference;
    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);
    const auto at_one = reference.snapshot().value();
    CHECK_EQ(reference.process(second).status, FeedStatus::Applied);

    FeedHandler feed;
    CHECK_EQ(feed.process(first).status, FeedStatus::Applied);
    CHECK_EQ(feed.process("2,2,99,100,1,Trade,Buy\n").status, FeedStatus::BookRejected);
    CHECK_EQ(feed.process(third).status, FeedStatus::Stale);
    CHECK_EQ(feed.recover(at_one), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(feed);
    CHECK_EQ(feed.recover(reference.snapshot().value()), RecoveryStatus::Recovered);
    CHECK_EQ(reference.process(third).status, FeedStatus::Applied);
    CHECK_EQ(feed.last_applied(), 3U);
    CHECK_EQ(feed.counters().book_rejections, 1U);
    compare_books(feed.book(), reference.book(), 3);

    FeedHandler snapshots_only{0};
    CHECK_EQ(snapshots_only.process(first).status, FeedStatus::Applied);
    CHECK_EQ(snapshots_only.process(third).status, FeedStatus::BufferOverflow);
    CHECK_EQ(snapshots_only.counters().gaps, 1U);
    expect_frozen(snapshots_only);
    CHECK_EQ(snapshots_only.recover(reference.snapshot().value()), RecoveryStatus::Recovered);
    compare_books(snapshots_only.book(), reference.book(), 3);
}

bool scalar_allocation_succeeds() {
    try {
        ::operator delete(::operator new(1));
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void test_allocation_scope_restoration() {
    bool outer_first;
    bool inner_first;
    bool inner_second;
    bool outer_second;
    bool outer_third;
    {
        FailAllocation outer{1};
        outer_first = scalar_allocation_succeeds();
        {
            FailAllocation inner{0};
            inner_first = scalar_allocation_succeeds();
            inner_second = scalar_allocation_succeeds();
        }
        outer_second = scalar_allocation_succeeds();
        outer_third = scalar_allocation_succeeds();
    }
    CHECK(outer_first);
    CHECK(!inner_first);
    CHECK(inner_second);
    CHECK(!outer_second);
    CHECK(outer_third);
    CHECK(scalar_allocation_succeeds());

    {
        FailAllocation unused{0};
    }
    CHECK(scalar_allocation_succeeds());
}

void test_allocation_failures() {
    FeedHandler reference;
    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(second).status, FeedStatus::Applied);
    const auto snapshot = reference.snapshot().value();

    FeedHandler missing_buffer_entry;
    CHECK_EQ(missing_buffer_entry.process(first).status, FeedStatus::Applied);
    CHECK_EQ(missing_buffer_entry.process(third).status, FeedStatus::Gap);
    FeedStatus status;
    {
        FailAllocation fail{0};
        status = missing_buffer_entry.process(fourth).status;
    }
    CHECK_EQ(status, FeedStatus::AllocationFailure);
    CHECK_EQ(missing_buffer_entry.recover(snapshot), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(missing_buffer_entry);

    FeedHandler recovering;
    CHECK_EQ(recovering.process(first).status, FeedStatus::Applied);
    CHECK_EQ(recovering.process(third).status, FeedStatus::Gap);
    CHECK_EQ(recovering.process(fourth).status, FeedStatus::Stale);

    // Count failing allocation sites in snapshot construction independently.
    // Recovery uses the same loader and then allocates while replaying ADD.
    std::size_t restore_failures = 0;
    for (; restore_failures < 64; ++restore_failures) {
        LimitOrderBook book;
        bool restored = false;
        try {
            FailAllocation fail{restore_failures};
            restored = book.restore(snapshot);
        } catch (const std::bad_alloc&) {
            CHECK_EQ(book.snapshot(0), OrderBookSnapshot{});
        }
        if (restored) {
            break;
        }
    }
    CHECK(restore_failures > 0);

    std::size_t failures = 0;
    for (; failures < 64; ++failures) {
        RecoveryStatus outcome;
        {
            FailAllocation fail{failures};
            outcome = recovering.recover(snapshot);
        }
        if (outcome == RecoveryStatus::Recovered) {
            break;
        }
        CHECK_EQ(outcome, RecoveryStatus::AllocationFailure);
        expect_frozen(recovering);
    }
    CHECK(failures > restore_failures && failures < 64);
    CHECK_EQ(recovering.health(), FeedHealth::Valid);
    CHECK_EQ(recovering.last_applied(), 4U);
    CHECK_EQ(reference.process(third).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(fourth).status, FeedStatus::Applied);
    compare_books(recovering.book(), reference.book(), 4);
}

void test_allocation_failure_then_recovery(bool fail_gap_insertion) {
    FeedHandler feed;
    FeedHandler reference;
    CHECK_EQ(feed.process(first).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);

    if (fail_gap_insertion) {
        CHECK_EQ(reference.process(second).status, FeedStatus::Applied);
    }
    const auto insufficient = reference.snapshot().value();
    const auto lost = fail_gap_insertion ? third : second;
    const auto buffered = fail_gap_insertion ? fourth : third;
    const auto resumed = fail_gap_insertion ? fifth : fourth;

    FeedStatus status;
    {
        FailAllocation fail{0};
        status = feed.process(lost).status;
    }
    CHECK_EQ(status, FeedStatus::AllocationFailure);
    CHECK_EQ(feed.counters().gaps, fail_gap_insertion ? 1U : 0U);
    expect_frozen(feed);

    CHECK_EQ(feed.process(buffered).status, FeedStatus::Stale);
    CHECK_EQ(feed.recover(insufficient), RecoveryStatus::SnapshotDoesNotCoverLoss);
    expect_frozen(feed);

    CHECK_EQ(reference.process(lost).status, FeedStatus::Applied);
    const auto sufficient = reference.snapshot().value();
    CHECK_EQ(sufficient.sequence, insufficient.sequence + 1);
    CHECK_EQ(feed.recover(sufficient), RecoveryStatus::Recovered);
    CHECK_EQ(feed.health(), FeedHealth::Valid);
    CHECK_EQ(reference.process(buffered).status, FeedStatus::Applied);
    CHECK_EQ(feed.last_applied(), sufficient.sequence + 1);
    CHECK_EQ(feed.last_applied(), reference.last_applied());
    compare_books(feed.book(), reference.book(), feed.last_applied());

    CHECK_EQ(feed.process(resumed).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(resumed).status, FeedStatus::Applied);
    CHECK_EQ(feed.last_applied(), sufficient.sequence + 2);
    CHECK_EQ(feed.last_applied(), reference.last_applied());
    compare_books(feed.book(), reference.book(), feed.last_applied());
}

void test_sequence_exhaustion() {
    constexpr auto max = std::numeric_limits<SequenceNumber>::max();
    constexpr std::string_view last = "18446744073709551615,1,10,100,5,Add,Buy\n";
    FeedHandler feed;
    CHECK_EQ(feed.process(last).status, FeedStatus::Gap);
    CHECK_EQ(feed.recover({max - 2, 0, {}}), RecoveryStatus::SnapshotDoesNotCoverLoss);
    CHECK_EQ(feed.health(), FeedHealth::Stale);
    CHECK_EQ(feed.recover({max - 1, 0, {}}), RecoveryStatus::Recovered);
    CHECK_EQ(feed.last_applied(), max);
    CHECK_EQ(feed.process(last).status, FeedStatus::Duplicate);
    CHECK_EQ(feed.process(first).status, FeedStatus::OutOfOrder);
    CHECK_EQ(feed.health(), FeedHealth::Valid);
    CHECK_EQ(feed.last_applied(), max);
    CHECK(feed.book().is_consistent());

    FeedHandler covered;
    CHECK_EQ(covered.process(last).status, FeedStatus::Gap);
    CHECK_EQ(covered.recover(feed.snapshot().value()), RecoveryStatus::Recovered);
    CHECK_EQ(covered.last_applied(), max);
    compare_books(covered.book(), feed.book(), max);

    LimitOrderBook priority_exhausted;
    CHECK(priority_exhausted.restore({max, max - 1, {}}));
    CHECK_EQ(priority_exhausted.apply(MarketEvent{.order_id = 1, .price = 100, .quantity = 1}),
             BookResult::Added);
    CHECK_EQ(priority_exhausted.apply(MarketEvent{.order_id = 2, .price = 101, .quantity = 1}),
             BookResult::PriorityOverflow);
    CHECK(priority_exhausted.is_consistent());
}

void test_reference(std::uint64_t seed, SequenceNumber drop_first, SequenceNumber drop_last) {
    constexpr SequenceNumber event_count = 100'000;
    const auto snapshot_sequence = drop_last + 2;
    const auto recovery_sequence = drop_last + 40;
    const auto failures_before = test::failures;

    SyntheticGenerator generator{GeneratorConfig{.seed = seed}};
    std::vector<MarketEvent> events;
    events.reserve(event_count);
    for (SequenceNumber i = 0; i < event_count; ++i) {
        events.push_back(generator.next());
    }
    const std::filesystem::path path{"stage6-reference-" + std::to_string(seed) + ".csv"};
    struct RemoveReplayFile {
        const std::filesystem::path& path;
        ~RemoveReplayFile() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{path};
    write_events(path, events);
    std::ifstream input(path, std::ios::binary);
    CHECK(input.is_open());

    FeedHandler reference;
    FeedHandler recovering;
    OrderBookSnapshot snapshot;
    std::string line;
    SequenceNumber count = 0;
    while (std::getline(input, line)) {
        ++count;
        line += '\n';
        CHECK_EQ(reference.process(line).status, FeedStatus::Applied);
        if (count == snapshot_sequence) {
            snapshot = reference.snapshot().value();
        }
        if (count >= drop_first && count <= drop_last) {
            continue;
        }
        const auto expected = count == drop_last + 1 ? FeedStatus::Gap :
            count > drop_last && count <= recovery_sequence ? FeedStatus::Stale :
                                                              FeedStatus::Applied;
        CHECK_EQ(recovering.process(line).status, expected);
        if (count == recovery_sequence) {
            CHECK_EQ(recovering.last_applied(), drop_first - 1);
            CHECK_EQ(recovering.health(), FeedHealth::Stale);
            CHECK_EQ(recovering.recover(snapshot), RecoveryStatus::Recovered);
            CHECK_EQ(recovering.last_applied(), reference.last_applied());
            CHECK_EQ(recovering.last_applied(), recovery_sequence);
            compare_books(recovering.book(), reference.book(), count);
        }
    }
    CHECK_EQ(count, event_count);
    CHECK_EQ(reference.last_applied(), event_count);
    CHECK_EQ(recovering.last_applied(), event_count);
    CHECK_EQ(recovering.health(), FeedHealth::Valid);
    CHECK_EQ(recovering.counters().gaps, 1U);
    compare_books(recovering.book(), reference.book(), event_count);
    std::cout << "Seed " << seed << ", " << count << " events, dropped "
              << drop_first << "–" << drop_last << ", snapshot " << snapshot_sequence
              << ", replayed " << recovery_sequence - snapshot_sequence
              << ", compared at " << recovery_sequence << " and " << event_count << ": "
              << (test::failures == failures_before ? "pass" : "fail") << '\n';
}

} // namespace

int main() {
    test_snapshot_round_trip();
    test_invalid_snapshots();
    test_gap_retry_and_resume();
    test_conflict_overflow_and_replay_rejection();
    test_recovery_after_live_rejection();
    test_allocation_scope_restoration();
    test_allocation_failures();
    test_allocation_failure_then_recovery(/*fail_gap_insertion=*/true);
    test_allocation_failure_then_recovery(/*fail_gap_insertion=*/false);
    test_sequence_exhaustion();
    test_reference(7, 20'001, 20'003);
    test_reference(42, 73'000, 73'006);
    return test::failures == 0 ? 0 : 1;
}
