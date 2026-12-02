#include "hft/pipeline/event_loop.hpp"

#include "pipeline_stages.hpp"
#include <ostream>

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
    detail::validate_config(config);
}

RiskResult TradingPipeline::check_risk(ProposedOrder order) noexcept {
    return detail::check(risk_, stats_, order, {orders_.accounting().position(), feed_.health()});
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
    return detail::mark(orders_.accounting(), detail::observe(feed_));
}

PipelineEvent TradingPipeline::process(std::string_view message, bool measure_submission) {
    const auto arrival = measure_submission ? std::optional{Clock::now()} : std::nullopt;
    PipelineEvent event{feed_.process(message), feed_.last_applied()};
    const auto market = detail::observe(feed_);
    if (detail::decide(event, market, strategy_, risk_, stats_, orders_.accounting().position(),
                       config_.order_quantity, unresolved_.has_value())) {
        detail::execute(event, market, orders_, gateway_, unresolved_, config_.submission_decision,
                        arrival);
    }
    detail::record_execution(event, stats_);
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
    write_pipeline_summary(out, pipeline.stats(), pipeline.feed().health(),
                           pipeline.unresolved_order(), pipeline.pnl());
}

void write_pipeline_summary(std::ostream& out, const PipelineStats& s,
                            market_data::FeedHealth health, std::optional<OrderId> unresolved,
                            const PipelinePnl& pnl) {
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
        << " health=" << static_cast<int>(health) << " unresolved=";
    write_optional(out, unresolved);
    write_pnl(out, pnl);
    out << '\n';
}

} // namespace hft::pipeline
