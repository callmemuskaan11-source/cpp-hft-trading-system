#pragma once

#include <functional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "hft/pipeline/event_loop.hpp"

namespace hft::pipeline {

struct SetKillSwitch { bool active; };
struct RiskProbe { ProposedOrder order; };

using PipelineInput = std::variant<std::string, market_data::OrderBookSnapshot, SetKillSwitch, RiskProbe>;
using PipelineOutput = std::variant<PipelineEvent, market_data::RecoveryStatus, SetKillSwitch, RiskResult>;

struct ThreadedStep {
    PipelineOutput result;
    PipelinePnl pnl;
};

struct ThreadedResult {
    std::vector<ThreadedStep> steps;
    PipelineStats stats;
    PipelinePnl pnl;
    market_data::FeedHealth health;
    market_data::OrderBookSnapshot book;
    std::optional<OrderId> unresolved;
};

enum class QueueBackend { Mutex, Spsc };

struct ThreadedConfig {
    PipelineConfig pipeline{};
    std::size_t queue_capacity{32};
    QueueBackend backend{QueueBackend::Mutex};
    // Optional fault-injection hooks. The first runs on the controller before
    // a worker starts. The second runs only on the market worker.
    std::function<void(unsigned)> before_worker_start{};
    std::function<void(std::size_t)> before_market_input{};
};

[[nodiscard]] ThreadedResult run_threaded(std::span<const PipelineInput> input,
                                          const ThreadedConfig& config = {});

void write_threaded_trace(std::ostream& output, const ThreadedResult& result);

} // namespace hft::pipeline
