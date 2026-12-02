#pragma once

#include <array>
#include <chrono>
#include <iosfwd>

#include "hft/pipeline/execution_gateway.hpp"
#include "hft/pipeline/strategy_engine.hpp"

namespace hft::pipeline {

struct PipelineConfig {
    Quantity order_quantity{10};
    StrategyConfig strategy{};
    RiskConfig risk{};
    OrderId max_order_id{std::numeric_limits<OrderId>::max()};
    SubmissionDecision submission_decision{SubmissionDecision::Acknowledge};
};

inline constexpr auto kRiskReasonCount =
    static_cast<std::size_t>(RiskRejectReason::NotionalExposureExceeded) + 1;

struct PipelineStats {
    std::uint64_t received{}, applied{};
    market_data::FeedCounters feed{};
    std::uint64_t buys{}, sells{}, no_action{}, suppressed{};
    std::uint64_t risk_approved{};
    std::array<std::uint64_t, kRiskReasonCount> risk_rejected{};
    std::uint64_t submitted{}, acknowledged{}, rejected{}, partial_fills{}, full_fills{};
    std::uint64_t cancelled{}, executed_quantity{};
    std::uint64_t recovery_attempts{}, recoveries{}, recovery_failures{}, internal_failures{};

    [[nodiscard]] std::uint64_t rejections(RiskRejectReason reason) const noexcept;
};

struct PipelinePnl {
    Position position;
    AccountingValue average_entry;
    AccountingValue realized;
    std::optional<Price> mark{};
    std::optional<AccountingValue> unrealized{};
    std::optional<AccountingValue> total{};
};

enum class PipelineFailure { None, FeedAllocation, Submit, Acknowledge, Execute, Cancel };

struct AppliedReport {
    OrderReport report;
    OrderState state;
    Quantity filled;
    Quantity remaining;
    AccountingValue average_execution;
};

struct PipelineEvent {
    market_data::FeedResult feed;
    SequenceNumber sequence;
    std::optional<Signal> signal{};
    std::optional<ProposedOrder> proposal{};
    std::optional<RiskResult> risk{};
    std::optional<SubmitResult> submission{};
    // Acknowledgement, at most one fill, and cancellation of a remainder.
    std::array<std::optional<AppliedReport>, 3> reports{};
    PipelineFailure failure{PipelineFailure::None};
    std::optional<GatewayStatus> gateway_failure{};
    std::optional<OrderStatus> report_failure{};
    std::optional<std::chrono::nanoseconds> submission_latency{};
};

class TradingPipeline {
public:
    explicit TradingPipeline(PipelineConfig config = {});

    [[nodiscard]] PipelineEvent process(std::string_view message, bool measure_submission = false);
    [[nodiscard]] market_data::RecoveryStatus recover(const market_data::OrderBookSnapshot& snapshot);

    // Evaluate a diagnostic proposal against live state without submitting it.
    [[nodiscard]] RiskResult check_risk(ProposedOrder order) noexcept;
    void activate_kill_switch() noexcept { risk_.activate_kill_switch(); }
    void deactivate_kill_switch() noexcept { risk_.deactivate_kill_switch(); }

    [[nodiscard]] const market_data::FeedHandler& feed() const noexcept { return feed_; }
    [[nodiscard]] std::optional<ManagedOrder> find_order(OrderId order) const noexcept {
        return orders_.find(order);
    }
    [[nodiscard]] std::optional<OrderId> unresolved_order() const noexcept { return unresolved_; }
    [[nodiscard]] PipelineStats stats() const noexcept;
    [[nodiscard]] PipelinePnl pnl() const noexcept;

private:
    PipelineConfig config_;
    market_data::FeedHandler feed_;
    StrategyEngine strategy_;
    RiskManager risk_;
    OrderManager orders_;
    ExecutionGateway gateway_{orders_};
    PipelineStats stats_;
    std::optional<OrderId> unresolved_;
};

// Stable correctness output. Submission timing is deliberately excluded.
void write_event_trace(std::ostream& output, const PipelineEvent& event, const PipelinePnl& pnl);
void write_pipeline_summary(std::ostream& output, const TradingPipeline& pipeline);
void write_pipeline_summary(std::ostream& output, const PipelineStats& stats,
                            market_data::FeedHealth health, std::optional<OrderId> unresolved,
                            const PipelinePnl& pnl);

} // namespace hft::pipeline
