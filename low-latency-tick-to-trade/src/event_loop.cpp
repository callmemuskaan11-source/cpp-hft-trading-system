#include "hft/pipeline/event_loop.hpp"

#include "hft/common/stat_counter.hpp"

#include <numeric>
#include <ostream>
#include <stdexcept>

namespace hft::pipeline {
namespace {

using Clock = std::chrono::steady_clock;

void write_optional(std::ostream& output, const auto& value) {
    if (value) {
        output << *value;
    } else {
        output << "unavailable";
    }
}

void write_pnl(std::ostream& output, const PipelinePnl& pnl) {
    output << " position=" << pnl.position << " average_entry=" << pnl.average_entry
           << " realized=" << pnl.realized << " mark=";
    write_optional(output, pnl.mark);
    output << " unrealized=";
    write_optional(output, pnl.unrealized);
    output << " total=";
    write_optional(output, pnl.total);
}

} // namespace

std::uint64_t PipelineStats::rejections(RiskRejectReason reason) const noexcept {
    const auto index = static_cast<std::size_t>(reason);
    return index < risk_rejected.size() ? risk_rejected[index] : 0;
}

TradingPipeline::TradingPipeline(PipelineConfig config)
    : config_(config), strategy_(config.strategy), risk_(config.risk), orders_(config.max_order_id) {
    if (config.order_quantity == 0 ||
        (config.submission_decision != SubmissionDecision::Acknowledge &&
         config.submission_decision != SubmissionDecision::Reject)) {
        throw std::invalid_argument("Invalid pipeline order quantity or submission decision");
    }
}

RiskResult TradingPipeline::check_risk(ProposedOrder order) noexcept {
    const auto result = risk_.evaluate(order, {orders_.accounting().position(), feed_.health()});
    if (result.approved()) {
        add_to_counter(stats_.risk_approved);
    } else {
        add_to_counter(stats_.risk_rejected[static_cast<std::size_t>(result.reason)]);
    }
    return result;
}

PipelineStats TradingPipeline::stats() const noexcept {
    auto copy = stats_;
    copy.feed = feed_.counters();
    return copy;
}

market_data::RecoveryStatus TradingPipeline::recover(const market_data::OrderBookSnapshot& snapshot) {
    add_to_counter(stats_.recovery_attempts);
    const auto status = feed_.recover(snapshot);
    if (status == market_data::RecoveryStatus::Recovered) {
        add_to_counter(stats_.recoveries);
    } else {
        add_to_counter(stats_.recovery_failures);
    }
    return status;
}

PipelinePnl TradingPipeline::pnl() const noexcept {
    const auto& accounting = orders_.accounting();
    PipelinePnl result{accounting.position(), accounting.average_entry(), accounting.realized()};
    if (feed_.health() == market_data::FeedHealth::Valid) {
        const auto bid = feed_.book().best_bid();
        const auto ask = feed_.book().best_ask();
        if (bid && ask && *bid > 0 && *bid < *ask) {
            result.mark = std::midpoint(*bid, *ask);
            const auto marked = accounting.mark(*result.mark);
            if (marked.status == AccountingStatus::Applied) {
                result.unrealized = marked.unrealized;
                result.total = marked.total;
            }
        }
    }
    return result;
}

void TradingPipeline::fail(PipelineEvent& event, PipelineFailure failure,
                           const GatewayResult* result) noexcept {
    if (event.failure == PipelineFailure::None) {
        add_to_counter(stats_.internal_failures);
    }
    event.failure = failure;
    if (result) {
        event.gateway_failure = result->status;
        event.report_failure = result->order_status;
    }
}

void TradingPipeline::record(PipelineEvent& event, const GatewayResult& result,
                             std::size_t index) noexcept {
    const auto& report = *result.report;
    const auto order = *orders_.find(report.order_id);
    event.reports[index] = AppliedReport{report, order.state, order.filled, order.remaining,
                                         order.average_execution};
    switch (report.type) {
        case ReportType::Acknowledge: add_to_counter(stats_.acknowledged); break;
        case ReportType::Reject: add_to_counter(stats_.rejected); break;
        case ReportType::Cancel: add_to_counter(stats_.cancelled); break;
        case ReportType::Fill:
            if (order.state == OrderState::Filled) {
                add_to_counter(stats_.full_fills);
            } else {
                add_to_counter(stats_.partial_fills);
            }
            add_to_counter(stats_.executed_quantity, report.last_quantity);
            break;
    }
}

PipelineEvent TradingPipeline::process(std::string_view message, bool measure_submission) {
    const auto arrival = measure_submission ? Clock::now() : Clock::time_point{};
    add_to_counter(stats_.received);
    PipelineEvent event{feed_.process(message), feed_.last_applied()};
    if (event.feed.status != market_data::FeedStatus::Applied) {
        add_to_counter(stats_.suppressed);
        if (event.feed.status == market_data::FeedStatus::AllocationFailure) {
            fail(event, PipelineFailure::FeedAllocation);
        }
        return event;
    }

    add_to_counter(stats_.applied);
    if (feed_.health() != market_data::FeedHealth::Valid || unresolved_) {
        add_to_counter(stats_.suppressed);
        return event;
    }
    const auto& book = feed_.book();
    event.signal = strategy_.evaluate(book);
    if (*event.signal == Signal::NoAction) {
        add_to_counter(stats_.no_action);
        return event;
    }
    const bool buy = *event.signal == Signal::Buy;
    if (buy) {
        add_to_counter(stats_.buys);
    } else {
        add_to_counter(stats_.sells);
    }
    const auto price = buy ? book.best_ask() : book.best_bid();
    event.proposal = ProposedOrder{buy ? Side::Buy : Side::Sell, config_.order_quantity,
                                   price.value_or(kInvalidPrice)};
    event.risk = check_risk(*event.proposal);
    if (!event.risk->approved()) {
        return event;
    }

    const auto submission = orders_.submit(*event.proposal);
    if (measure_submission && submission.status == OrderStatus::Applied) {
        event.submission_latency = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - arrival);
    }
    event.submission = submission;
    if (submission.status != OrderStatus::Applied) {
        fail(event, PipelineFailure::Submit);
        return event;
    }
    add_to_counter(stats_.submitted);
    unresolved_ = submission.id;

    const auto response = gateway_.respond(submission.id, config_.submission_decision);
    if (response.status != GatewayStatus::ReportApplied) {
        fail(event, PipelineFailure::Acknowledge, &response);
        return event;
    }
    record(event, response, 0);
    if (response.report->type == ReportType::Reject) {
        unresolved_.reset();
        return event;
    }

    const auto executed = gateway_.try_execute(submission.id, event.sequence, book);
    if (executed.status == GatewayStatus::ReportApplied) {
        record(event, executed, 1);
        if (event.reports[1]->state == OrderState::Filled) {
            unresolved_.reset();
            return event;
        }
    } else if (executed.status != GatewayStatus::NoFill) {
        fail(event, PipelineFailure::Execute, &executed);
    }

    const auto cancelled = gateway_.cancel(submission.id);
    if (cancelled.status != GatewayStatus::ReportApplied) {
        fail(event, PipelineFailure::Cancel, &cancelled);
        return event;
    }
    record(event, cancelled, 2);
    unresolved_.reset();
    return event;
}

void write_event_trace(std::ostream& out, const PipelineEvent& event, const PipelinePnl& pnl) {
    out << "event sequence=" << event.sequence << " feed=" << static_cast<int>(event.feed.status)
        << " failure=" << static_cast<int>(event.failure);
    if (event.feed.book_result) {
        out << " book_result=" << static_cast<int>(*event.feed.book_result);
    }
    if (event.signal) {
        out << " signal=" << static_cast<int>(*event.signal);
    }
    if (event.proposal) {
        out << " side=" << to_string(event.proposal->side) << " quantity=" << event.proposal->quantity
            << " limit=" << event.proposal->price;
    }
    if (event.risk) {
        out << " risk=" << static_cast<int>(event.risk->reason);
    }
    if (event.submission) {
        out << " order=" << event.submission->id << " submission=" << static_cast<int>(event.submission->status);
    }
    if (event.gateway_failure) {
        out << " gateway=" << static_cast<int>(*event.gateway_failure);
    }
    if (event.report_failure) {
        out << " report_status=" << static_cast<int>(*event.report_failure);
    }
    for (const auto& entry : event.reports) {
        if (entry) {
            const auto& report = entry->report;
            out << " report=" << report.order_id << ',' << report.execution_id << ','
                << static_cast<int>(report.type) << ',' << report.last_price << ','
                << report.last_quantity << ',' << static_cast<int>(report.rejection) << ','
                << static_cast<int>(entry->state) << ',' << entry->filled << ',' << entry->remaining
                << ',' << entry->average_execution;
        }
    }
    write_pnl(out, pnl);
    out << '\n';
}

void write_pipeline_summary(std::ostream& out, const TradingPipeline& pipeline) {
    const auto s = pipeline.stats();
    out << "summary received=" << s.received << " applied=" << s.applied
        << " gaps=" << s.feed.gaps << " duplicates=" << s.feed.duplicates
        << " malformed=" << s.feed.malformed_messages << " out_of_order=" << s.feed.out_of_order
        << " book_rejections=" << s.feed.book_rejections << " buys=" << s.buys << " sells=" << s.sells
        << " no_action=" << s.no_action << " suppressed=" << s.suppressed
        << " risk_approved=" << s.risk_approved;
    for (std::size_t reason = 1; reason < s.risk_rejected.size(); ++reason) {
        out << " risk_rejected_" << reason << '=' << s.risk_rejected[reason];
    }
    out << " submitted=" << s.submitted << " acknowledged=" << s.acknowledged
        << " rejected=" << s.rejected << " partial_fills=" << s.partial_fills
        << " full_fills=" << s.full_fills << " cancelled=" << s.cancelled
        << " executed_quantity=" << s.executed_quantity << " recovery_attempts=" << s.recovery_attempts
        << " recoveries=" << s.recoveries << " recovery_failures=" << s.recovery_failures
        << " internal_failures=" << s.internal_failures
        << " health=" << static_cast<int>(pipeline.feed().health()) << " unresolved=";
    write_optional(out, pipeline.unresolved_order());
    write_pnl(out, pipeline.pnl());
    out << '\n';
}

} // namespace hft::pipeline
