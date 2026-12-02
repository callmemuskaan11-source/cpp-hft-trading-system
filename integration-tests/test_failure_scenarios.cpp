#include "hft/pipeline/event_loop.hpp"

#include <sstream>

#include "allocation_failure.hpp"
#include "hft/market_data/event_writer.hpp"
#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;

constexpr std::string_view bid = "1,1,101,99,80,Add,Buy\n";
constexpr std::string_view ask = "2,2,102,100,4,Add,Sell\n";
constexpr std::string_view small_bid = "3,3,101,99,1,Modify,Buy\n";
constexpr std::string_view large_bid = "4,4,101,99,80,Modify,Buy\n";
constexpr std::string_view gap = "5,5,102,100,5,Modify,Sell\n";
constexpr std::string_view next_live = "6,6,102,100,20,Modify,Sell\n";

void test_gap_and_recovery() {
    TradingPipeline pipeline;
    FeedHandler reference;
    for (const auto message : {bid, ask, small_bid}) {
        CHECK_EQ(pipeline.process(message).feed.status, FeedStatus::Applied);
        CHECK_EQ(reference.process(message).status, FeedStatus::Applied);
    }
    CHECK_EQ(pipeline.pnl().position, 3);
    CHECK_EQ(pipeline.pnl().realized, -kAccountingScale);
    const auto before = pipeline.feed().snapshot().value();
    CHECK_EQ(pipeline.process(small_bid).feed.status, FeedStatus::Duplicate);
    CHECK_EQ(pipeline.process(ask).feed.status, FeedStatus::OutOfOrder);
    CHECK_EQ(pipeline.process("not a record\n").feed.status, FeedStatus::MalformedMessage);
    const auto missed = pipeline.process(gap);
    CHECK_EQ(missed.feed.status, FeedStatus::Gap);
    CHECK(!missed.signal && !missed.risk && !missed.submission);
    CHECK_EQ(pipeline.feed().health(), FeedHealth::Stale);
    CHECK(!pipeline.pnl().mark && !pipeline.pnl().unrealized && !pipeline.pnl().total);
    const ProposedOrder proposal{Side::Buy, 10, 100};
    const auto stale_risk = pipeline.check_risk(proposal);
    CHECK_EQ(stale_risk.reason, RiskRejectReason::StaleMarketData);
    CHECK(!stale_risk.approved());
    CHECK_EQ(pipeline.stats().rejections(RiskRejectReason::StaleMarketData), 1U);
    CHECK_EQ(pipeline.stats().suppressed, 4U);
    CHECK_EQ(pipeline.stats().submitted, 2U);

    CHECK_EQ(pipeline.recover(before), RecoveryStatus::SnapshotDoesNotCoverLoss);
    CHECK_EQ(pipeline.feed().health(), FeedHealth::Stale);
    CHECK_EQ(pipeline.feed().last_applied(), 3U);
    CHECK_EQ(pipeline.feed().book().snapshot(3), before);
    CHECK_EQ(pipeline.pnl().position, 3);
    CHECK_EQ(pipeline.pnl().realized, -kAccountingScale);
    CHECK_EQ(pipeline.find_order(2).value().state, OrderState::Cancelled);

    CHECK_EQ(reference.process(large_bid).status, FeedStatus::Applied);
    CHECK_EQ(pipeline.recover(reference.snapshot().value()), RecoveryStatus::Recovered);
    CHECK_EQ(reference.process(gap).status, FeedStatus::Applied);
    CHECK_EQ(pipeline.feed().snapshot(), reference.snapshot());
    CHECK_EQ(pipeline.stats().submitted, 2U);
    CHECK_EQ(pipeline.stats().applied, 3U);
    CHECK_EQ(pipeline.pnl().position, 3);
    CHECK_EQ(pipeline.pnl().realized, -kAccountingScale);
    CHECK(!pipeline.find_order(3));

    const auto resumed = pipeline.process(next_live);
    CHECK_EQ(resumed.signal, Signal::Buy);
    CHECK_EQ(resumed.submission.value().id, 3U);
    CHECK_EQ(resumed.reports[1].value().state, OrderState::Filled);
    CHECK_EQ(pipeline.pnl().position, 13);
    CHECK_EQ(pipeline.pnl().realized, -kAccountingScale);
    const auto stats = pipeline.stats();
    CHECK_EQ(stats.feed.gaps, 1U);
    CHECK_EQ(stats.feed.duplicates, 1U);
    CHECK_EQ(stats.feed.out_of_order, 1U);
    CHECK_EQ(stats.feed.malformed_messages, 1U);
    CHECK_EQ(stats.recovery_attempts, 2U);
    CHECK_EQ(stats.recoveries, 1U);
    CHECK_EQ(stats.recovery_failures, 1U);
    CHECK(!pipeline.unresolved_order());
}

void test_risk_and_kill_switch() {
    for (const auto reason : {RiskRejectReason::MaxOrderQuantityExceeded,
                              RiskRejectReason::NotionalExposureExceeded}) {
        PipelineConfig config;
        if (reason == RiskRejectReason::MaxOrderQuantityExceeded) {
            config.risk.max_order_quantity = 9;
        } else {
            config.risk.max_notional_exposure = 999;
        }
        TradingPipeline pipeline(config);
        CHECK_EQ(pipeline.process(bid).signal, Signal::NoAction);
        pipeline.activate_kill_switch();
        const auto killed = pipeline.process(ask);
        CHECK_EQ(killed.signal, Signal::Buy);
        CHECK_EQ(killed.risk.value().reason, RiskRejectReason::KillSwitchActive);
        CHECK(!killed.submission);
        pipeline.deactivate_kill_switch();
        const auto limited = pipeline.process("3,3,101,99,70,Modify,Buy\n");
        CHECK_EQ(limited.signal, Signal::Buy);
        CHECK_EQ(limited.risk.value().reason, reason);
        CHECK(!limited.submission);
        CHECK_EQ(pipeline.stats().rejections(reason), 1U);
        CHECK_EQ(pipeline.stats().submitted, 0U);
    }

    TradingPipeline pipeline;
    pipeline.activate_kill_switch();
    CHECK_EQ(pipeline.process(bid).signal, Signal::NoAction);
    CHECK_EQ(pipeline.process(ask).risk.value().reason, RiskRejectReason::KillSwitchActive);
    pipeline.deactivate_kill_switch();
    CHECK(pipeline.process("3,3,101,99,70,Modify,Buy\n").submission);
    CHECK_EQ(pipeline.stats().submitted, 1U);
    CHECK_EQ(pipeline.process(gap).feed.status, FeedStatus::Gap);
    pipeline.activate_kill_switch();
    CHECK_EQ(pipeline.check_risk({Side::Sell, 1, 99}).reason, RiskRejectReason::KillSwitchActive);
    pipeline.deactivate_kill_switch();
    CHECK_EQ(pipeline.check_risk({Side::Sell, 1, 99}).reason, RiskRejectReason::StaleMarketData);
    CHECK_EQ(pipeline.stats().submitted, 1U);
}

void test_submission_failures() {
    TradingPipeline exhausted({.max_order_id = 1});
    CHECK_EQ(exhausted.process(bid).signal, Signal::NoAction);
    CHECK_EQ(exhausted.process(ask).submission.value().id, 1U);
    const auto failure = exhausted.process("3,3,101,99,70,Modify,Buy\n");
    CHECK_EQ(failure.failure, PipelineFailure::Submit);
    CHECK_EQ(failure.submission.value().status, OrderStatus::IdExhausted);
    CHECK_EQ(exhausted.stats().internal_failures, 1U);
    CHECK_EQ(exhausted.stats().submitted, 1U);
    CHECK_EQ(exhausted.pnl().position, 4);
    CHECK(!exhausted.unresolved_order());

    TradingPipeline failed;
    failed.activate_kill_switch();
    CHECK_EQ(failed.process(bid).signal, Signal::NoAction);
    CHECK_EQ(failed.process(ask).risk.value().reason, RiskRejectReason::KillSwitchActive);
    failed.deactivate_kill_switch();
    const auto allocation = [&] {
        const FailAllocation fail(0);
        return failed.process("3,3,101,99,70,Modify,Buy\n");
    }();
    CHECK_EQ(allocation.failure, PipelineFailure::Submit);
    CHECK_EQ(allocation.submission.value().status, OrderStatus::AllocationFailure);
    CHECK(!failed.find_order(1));
    CHECK_EQ(failed.pnl().position, 0);
    CHECK(!failed.unresolved_order());
    CHECK_EQ(failed.process("4,4,101,99,60,Modify,Buy\n").submission.value().id, 1U);

    TradingPipeline feed_failure;
    const auto book_allocation = [&] {
        const FailAllocation fail(0);
        return feed_failure.process(bid);
    }();
    CHECK_EQ(book_allocation.failure, PipelineFailure::FeedAllocation);
    CHECK_EQ(feed_failure.feed().health(), FeedHealth::Stale);
    CHECK(!book_allocation.proposal);
    CHECK_EQ(feed_failure.stats().submitted, 0U);
}

void test_execution_failure_and_rejection() {
    constexpr auto price = std::numeric_limits<Price>::max() / kAccountingScale + 1;
    TradingPipeline pipeline({.order_quantity = 1,
                              .risk = {.max_notional_exposure = std::numeric_limits<Price>::max()}});
    const auto add = [&](SequenceNumber sequence, Side side, Price ticks, Quantity qty) {
        std::ostringstream message;
        write_market_message(message, {sequence, sequence, sequence, ticks, qty, EventType::Add, side});
        return pipeline.process(message.str());
    };
    CHECK_EQ(add(1, Side::Buy, price - 1, 80).signal, Signal::NoAction);
    const auto failure = add(2, Side::Sell, price, 4);
    CHECK_EQ(failure.failure, PipelineFailure::Execute);
    CHECK_EQ(failure.gateway_failure, GatewayStatus::ReportRejected);
    CHECK_EQ(failure.report_failure, OrderStatus::ArithmeticOverflow);
    CHECK_EQ(failure.reports[2].value().state, OrderState::Cancelled);
    CHECK_EQ(pipeline.pnl().position, 0);
    CHECK_EQ(pipeline.stats().executed_quantity, 0U);
    CHECK_EQ(pipeline.stats().internal_failures, 1U);
    CHECK(!pipeline.unresolved_order());

    TradingPipeline rejecting({.submission_decision = SubmissionDecision::Reject});
    CHECK_EQ(rejecting.process(bid).signal, Signal::NoAction);
    const auto rejected = rejecting.process(ask);
    CHECK_EQ(rejected.reports[0].value().state, OrderState::Rejected);
    CHECK_EQ(rejecting.stats().rejected, 1U);
    CHECK_EQ(rejecting.stats().acknowledged, 0U);
    CHECK_EQ(rejecting.pnl().position, 0);
    CHECK(!rejecting.unresolved_order());
}

void test_large_midpoint_and_locked_book() {
    TradingPipeline pipeline;
    constexpr auto limit = std::numeric_limits<Price>::max();
    for (SequenceNumber seq = 1; seq <= 3; ++seq) {
        std::ostringstream message;
        const auto buy = seq != 2;
        const Price price = seq == 1 ? limit - 3 : limit;
        write_market_message(message, {seq, seq, buy ? 1U : 2U, price, 2,
                                       seq == 3 ? EventType::Modify : EventType::Add,
                                       buy ? Side::Buy : Side::Sell});
        CHECK_EQ(pipeline.process(message.str()).feed.status, FeedStatus::Applied);
        if (seq == 2) {
            CHECK_EQ(pipeline.pnl().mark, limit - 2);
            CHECK_EQ(pipeline.pnl().unrealized, 0);
        }
    }
    CHECK(!pipeline.pnl().mark && !pipeline.pnl().unrealized && !pipeline.pnl().total);
}

} // namespace

int main() {
    test_gap_and_recovery();
    test_risk_and_kill_switch();
    test_submission_failures();
    test_execution_failure_and_rejection();
    test_large_midpoint_and_locked_book();
    return test::failures == 0 ? 0 : 1;
}
