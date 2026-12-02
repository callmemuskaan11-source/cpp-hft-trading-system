#pragma once

#include <numeric>

#include "hft/common/stat_counter.hpp"
#include "hft/pipeline/event_loop.hpp"

namespace hft::pipeline::detail {

struct MarketObservation {
    market_data::FeedHealth health;
    std::optional<market_data::BookLevel> bid;
    std::optional<market_data::BookLevel> ask;
};

inline MarketObservation observe(const market_data::FeedHandler& feed) noexcept {
    return {feed.health(), feed.book().best_bid_level(), feed.book().best_ask_level()};
}

inline PipelinePnl mark(const PositionTracker& accounting, const MarketObservation& market) noexcept {
    PipelinePnl result{accounting.position(), accounting.average_entry(), accounting.realized()};
    if (market.health == market_data::FeedHealth::Valid && market.bid && market.ask &&
        market.bid->price > 0 && market.bid->price < market.ask->price) {
        result.mark = std::midpoint(market.bid->price, market.ask->price);
        const auto marked = accounting.mark(*result.mark);
        if (marked.status == AccountingStatus::Applied) {
            result.unrealized = marked.unrealized;
            result.total = marked.total;
        }
    }
    return result;
}

inline RiskResult check(const RiskManager& risk, PipelineStats& stats, ProposedOrder order,
                        RiskContext context) noexcept {
    const auto result = risk.evaluate(order, context);
    if (result.approved()) {
        add_to_counter(stats.risk_approved);
    } else {
        add_to_counter(stats.risk_rejected[static_cast<std::size_t>(result.reason)]);
    }
    return result;
}

inline bool decide(PipelineEvent& event, const MarketObservation& market, const StrategyEngine& strategy,
                   const RiskManager& risk, PipelineStats& stats, Position position,
                   Quantity quantity, bool unresolved) noexcept {
    add_to_counter(stats.received);
    if (event.feed.status != market_data::FeedStatus::Applied) {
        add_to_counter(stats.suppressed);
        if (event.feed.status == market_data::FeedStatus::AllocationFailure) {
            event.failure = PipelineFailure::FeedAllocation;
        }
        return false;
    }
    add_to_counter(stats.applied);
    if (market.health != market_data::FeedHealth::Valid || unresolved) {
        add_to_counter(stats.suppressed);
        return false;
    }
    event.signal = market.bid && market.ask ? strategy.evaluate(*market.bid, *market.ask) : Signal::NoAction;
    if (*event.signal == Signal::NoAction) {
        add_to_counter(stats.no_action);
        return false;
    }
    const bool buy = *event.signal == Signal::Buy;
    add_to_counter(buy ? stats.buys : stats.sells);
    event.proposal = ProposedOrder{buy ? Side::Buy : Side::Sell, quantity,
                                   buy ? market.ask->price : market.bid->price};
    event.risk = check(risk, stats, *event.proposal, {position, market.health});
    return event.risk->approved();
}

inline void record_execution(const PipelineEvent& event, PipelineStats& stats) noexcept {
    if (event.failure != PipelineFailure::None) {
        add_to_counter(stats.internal_failures);
    }
    if (event.submission && event.submission->status == OrderStatus::Applied) {
        add_to_counter(stats.submitted);
    }
    for (const auto& entry : event.reports) {
        if (!entry) {
            continue;
        }
        switch (entry->report.type) {
            case ReportType::Acknowledge: add_to_counter(stats.acknowledged); break;
            case ReportType::Reject: add_to_counter(stats.rejected); break;
            case ReportType::Cancel: add_to_counter(stats.cancelled); break;
            case ReportType::Fill:
                add_to_counter(entry->state == OrderState::Filled ? stats.full_fills : stats.partial_fills);
                add_to_counter(stats.executed_quantity, entry->report.last_quantity);
                break;
        }
    }
}

inline void execute(PipelineEvent& event, const MarketObservation& market, OrderManager& orders,
                    ExecutionGateway& gateway, std::optional<OrderId>& unresolved,
                    SubmissionDecision decision,
                    std::optional<std::chrono::steady_clock::time_point> arrival = {}) {
    const auto submission = orders.submit(*event.proposal);
    if (arrival && submission.status == OrderStatus::Applied) {
        event.submission_latency = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - *arrival);
    }
    event.submission = submission;
    if (submission.status != OrderStatus::Applied) {
        event.failure = PipelineFailure::Submit;
        return;
    }
    unresolved = submission.id;

    const auto fail = [&](PipelineFailure failure, const GatewayResult& result) {
        event.failure = failure;
        event.gateway_failure = result.status;
        event.report_failure = result.order_status;
    };
    const auto record = [&](const GatewayResult& result, std::size_t index) {
        const auto order = *orders.find(submission.id);
        event.reports[index] = AppliedReport{*result.report, order.state, order.filled,
                                             order.remaining, order.average_execution};
    };
    const auto response = gateway.respond(submission.id, decision);
    if (response.status != GatewayStatus::ReportApplied) {
        fail(PipelineFailure::Acknowledge, response);
        return;
    }
    record(response, 0);
    if (response.report->type == ReportType::Reject) {
        unresolved.reset();
        return;
    }
    const auto executed = gateway.try_execute(submission.id, event.sequence, market.bid, market.ask);
    if (executed.status == GatewayStatus::ReportApplied) {
        record(executed, 1);
        if (event.reports[1]->state == OrderState::Filled) {
            unresolved.reset();
            return;
        }
    } else if (executed.status != GatewayStatus::NoFill) {
        fail(PipelineFailure::Execute, executed);
    }
    const auto cancelled = gateway.cancel(submission.id);
    if (cancelled.status != GatewayStatus::ReportApplied) {
        fail(PipelineFailure::Cancel, cancelled);
        return;
    }
    record(cancelled, 2);
    unresolved.reset();
}

inline void validate_config(PipelineConfig config) {
    if (config.order_quantity == 0 ||
        (config.submission_decision != SubmissionDecision::Acknowledge &&
         config.submission_decision != SubmissionDecision::Reject)) {
        throw std::invalid_argument("Invalid pipeline order quantity or submission decision");
    }
}

} // namespace hft::pipeline::detail
