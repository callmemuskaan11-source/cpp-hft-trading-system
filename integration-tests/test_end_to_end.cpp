#include "hft/pipeline/event_loop.hpp"

#include <locale>
#include <sstream>
#include <vector>

#include "hft/common/stat_counter.hpp"
#include "hft/market_data/event_writer.hpp"
#include "hft/market_data/synthetic_generator.hpp"
#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;

constexpr std::string_view bid = "1,1,101,99,80,Add,Buy\n";
constexpr std::string_view ask = "2,2,102,100,4,Add,Sell\n";
constexpr std::string_view smaller_bid = "3,3,101,99,1,Modify,Buy\n";

void test_counter_boundaries() {
    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t count = 0;
    add_to_counter(count, 0);
    CHECK_EQ(count, 0U);
    add_to_counter(count);
    CHECK_EQ(count, 1U);
    count = maximum - 1;
    add_to_counter(count);
    CHECK_EQ(count, maximum);
    add_to_counter(count);
    CHECK_EQ(count, maximum);
    add_to_counter(count, 0);
    CHECK_EQ(count, maximum);

    constexpr auto quantity = std::numeric_limits<Quantity>::max();
    auto executed = maximum - quantity;
    add_to_counter(executed, quantity);
    CHECK_EQ(executed, maximum);
    executed = maximum - quantity + 1;
    add_to_counter(executed, quantity);
    CHECK_EQ(executed, maximum);
    CHECK_EQ(saturating_counter_sum(maximum - 2, 3), maximum);
}

void test_trade_and_accounting() {
    TradingPipeline pipeline;
    const auto first = pipeline.process(bid);
    CHECK_EQ(first.signal, Signal::NoAction);
    CHECK(!first.submission);
    CHECK(!pipeline.pnl().total);

    const auto buy = pipeline.process(ask);
    CHECK_EQ(buy.signal, Signal::Buy);
    CHECK(buy.risk.value().approved());
    CHECK_EQ(buy.proposal.value().price, 100);
    CHECK_EQ(buy.submission.value().id, 1U);
    CHECK_EQ(buy.reports[0].value().state, OrderState::Acknowledged);
    CHECK_EQ(buy.reports[1].value().state, OrderState::PartiallyFilled);
    CHECK_EQ(buy.reports[1].value().report.last_quantity, 4U);
    CHECK_EQ(buy.reports[1].value().report.last_price, 100);
    CHECK_EQ(buy.reports[2].value().state, OrderState::Cancelled);
    CHECK_EQ(buy.reports[2].value().remaining, 6U);
    CHECK_EQ(pipeline.pnl().position, 4);
    CHECK_EQ(pipeline.pnl().average_entry, 100 * kAccountingScale);
    CHECK_EQ(pipeline.pnl().mark, 99);
    CHECK_EQ(pipeline.pnl().unrealized, -4 * kAccountingScale);
    CHECK(!pipeline.unresolved_order());

    const auto sell = pipeline.process(smaller_bid);
    CHECK_EQ(sell.signal, Signal::Sell);
    CHECK_EQ(sell.proposal.value().price, 99);
    CHECK_EQ(sell.submission.value().id, 2U);
    CHECK_EQ(sell.reports[1].value().report.last_quantity, 1U);
    CHECK_EQ(sell.reports[1].value().report.last_price, 99);
    CHECK_EQ(pipeline.find_order(2).value().state, OrderState::Cancelled);
    CHECK_EQ(pipeline.pnl().position, 3);
    CHECK_EQ(pipeline.pnl().average_entry, 100 * kAccountingScale);
    CHECK_EQ(pipeline.pnl().realized, -kAccountingScale);
    CHECK_EQ(pipeline.pnl().unrealized, -3 * kAccountingScale);
    CHECK_EQ(pipeline.pnl().total, -4 * kAccountingScale);
    CHECK(!pipeline.unresolved_order());

    FeedHandler reference;
    for (const auto message : {bid, ask, smaller_bid}) {
        CHECK_EQ(reference.process(message).status, FeedStatus::Applied);
    }
    CHECK_EQ(pipeline.feed().snapshot(), reference.snapshot());
    const auto stats = pipeline.stats();
    CHECK_EQ(stats.received, 3U);
    CHECK_EQ(stats.applied, 3U);
    CHECK_EQ(stats.buys, 1U);
    CHECK_EQ(stats.sells, 1U);
    CHECK_EQ(stats.no_action, 1U);
    CHECK_EQ(stats.submitted, 2U);
    CHECK_EQ(stats.acknowledged, 2U);
    CHECK_EQ(stats.partial_fills, 2U);
    CHECK_EQ(stats.cancelled, 2U);
    CHECK_EQ(stats.executed_quantity, 5U);
}

void test_position_feedback() {
    TradingPipeline pipeline({.risk = {.max_absolute_position = 20}});
    SequenceNumber sequence = 0;
    const auto event = [&](OrderId id, Side side, Quantity qty, EventType type) {
        ++sequence;
        std::ostringstream message;
        write_market_message(message, {sequence, sequence, id, side == Side::Buy ? 99 : 100,
                                       qty, type, side});
        return pipeline.process(message.str());
    };

    CHECK_EQ(event(101, Side::Buy, 80, EventType::Add).signal, Signal::NoAction);
    CHECK_EQ(event(102, Side::Sell, 10, EventType::Add).reports[1].value().state, OrderState::Filled);
    CHECK_EQ(event(101, Side::Buy, 81, EventType::Modify).reports[1].value().state, OrderState::Filled);
    CHECK_EQ(pipeline.pnl().position, 20);
    CHECK_EQ(event(101, Side::Buy, 82, EventType::Modify).risk.value().reason,
             RiskRejectReason::PositionLimitExceeded);

    CHECK_EQ(event(101, Side::Buy, 10, EventType::Modify).signal, Signal::NoAction);
    for (const auto qty : {80U, 81U, 82U, 83U}) {
        CHECK_EQ(event(102, Side::Sell, qty, EventType::Modify).reports[1].value().state,
                 OrderState::Filled);
    }
    CHECK_EQ(pipeline.pnl().position, -20);
    CHECK_EQ(event(102, Side::Sell, 84, EventType::Modify).risk.value().reason,
             RiskRejectReason::PositionLimitExceeded);
    CHECK_EQ(event(102, Side::Sell, 10, EventType::Modify).signal, Signal::NoAction);
    CHECK_EQ(event(101, Side::Buy, 80, EventType::Modify).reports[1].value().state, OrderState::Filled);
    CHECK_EQ(pipeline.pnl().position, -10);
    CHECK_EQ(pipeline.stats().full_fills, 7U);
    CHECK_EQ(pipeline.stats().rejections(RiskRejectReason::PositionLimitExceeded), 2U);
    CHECK(!pipeline.unresolved_order());
}

std::vector<std::string> workload(std::uint64_t seed) {
    SyntheticGenerator generator({.seed = seed});
    std::vector<std::string> messages;
    messages.reserve(100'000);
    std::ostringstream message;
    message.imbue(std::locale::classic());
    for (std::size_t i = 0; i < 100'000; ++i) {
        message.str("");
        write_market_message(message, generator.next());
        messages.push_back(message.str());
    }
    return messages;
}

std::string replay(const std::vector<std::string>& messages, std::uint64_t seed, bool measure) {
    TradingPipeline pipeline;
    std::ostringstream trace;
    trace.imbue(std::locale::classic());
    for (const auto& message : messages) {
        const auto event = pipeline.process(message, measure);
        write_event_trace(trace, event, pipeline.pnl());
    }
    const auto stats = pipeline.stats();
    CHECK_EQ(stats.applied, messages.size());
    CHECK_EQ(stats.internal_failures, 0U);
    CHECK(stats.submitted > 0);
    CHECK(stats.full_fills + stats.partial_fills > 0);
    CHECK_EQ(stats.acknowledged, stats.submitted);
    CHECK_EQ(stats.full_fills + stats.cancelled, stats.submitted);
    CHECK(!pipeline.unresolved_order());
    write_pipeline_summary(trace, pipeline);
    if (!measure) {
        std::cout << "seed=" << seed << ' ';
        write_pipeline_summary(std::cout, pipeline);
    }
    return std::move(trace).str();
}

void test_deterministic_replay() {
    for (const auto seed : {7U, 42U}) {
        const auto messages = workload(seed);
        const auto first = replay(messages, seed, false);
        const auto second = replay(messages, seed, true);
        CHECK(!first.empty());
        CHECK_EQ(first, second);
    }
}

} // namespace

int main() {
    test_counter_boundaries();
    test_trade_and_accounting();
    test_position_feedback();
    test_deterministic_replay();
    return test::failures == 0 ? 0 : 1;
}
