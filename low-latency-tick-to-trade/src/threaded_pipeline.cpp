#include "hft/pipeline/threaded_pipeline.hpp"

#include <exception>
#include <ostream>
#include <thread>

#include "hft/pipeline/bounded_queue.hpp"
#include "pipeline_stages.hpp"
#include "spsc_channel.hpp"

namespace hft::pipeline {
namespace {

using ObservationEvent = std::variant<PipelineEvent, market_data::RecoveryStatus, SetKillSwitch, RiskProbe>;

struct Observation {
    std::size_t index;
    ObservationEvent event;
    detail::MarketObservation market;
};

struct ExecutionRequest {
    std::size_t index;
    detail::MarketObservation market;
    std::optional<PipelineEvent> order;
};

struct ExecutionFeedback {
    std::size_t index;
    PipelinePnl pnl;
    std::optional<OrderId> unresolved;
    std::optional<PipelineEvent> order;
};

template<template<class> class Queue>
ThreadedResult run_pipeline(std::span<const PipelineInput> input, const ThreadedConfig& config) {
    detail::validate_config(config.pipeline);
    const StrategyEngine strategy(config.pipeline.strategy);
    RiskManager risk(config.pipeline.risk);
    market_data::FeedHandler feed;
    OrderManager orders(config.pipeline.max_order_id);
    ExecutionGateway gateway(orders);

    Queue<Observation> observations(config.queue_capacity);
    Queue<ExecutionRequest> requests(config.queue_capacity);
    Queue<ExecutionFeedback> feedback(config.queue_capacity);
    ThreadedResult result{{}, {}, {}, feed.health(), {}, {}};
    result.steps.reserve(input.size());
    std::optional<OrderId> unresolved;
    std::mutex failure_mutex;
    std::exception_ptr failure;
    // Series-level failure can originate on any worker or while launching.
    const auto close_all = [&] {
        observations.close();
        requests.close();
        feedback.close();
    };
    const auto on_failure = [&] {
        {
            const std::lock_guard lock(failure_mutex);
            if (!failure) {
                failure = std::current_exception();
            }
        }
        close_all();
    };

    const auto market_worker = [&] {
        for (std::size_t index = 0; index < input.size(); ++index) {
            if (config.before_market_input) {
                config.before_market_input(index);
            }
            const auto& command = input[index];
            ObservationEvent event;
            if (const auto* raw = std::get_if<std::string>(&command)) {
                event = PipelineEvent{feed.process(*raw), feed.last_applied()};
            } else if (const auto* snapshot = std::get_if<market_data::OrderBookSnapshot>(&command)) {
                event = feed.recover(*snapshot);
            } else if (const auto* kill = std::get_if<SetKillSwitch>(&command)) {
                event = *kill;
            } else {
                event = std::get<RiskProbe>(command);
            }
            if (!observations.push({index, std::move(event), detail::observe(feed)})) {
                return;
            }
        }
        observations.close();
    };

    const auto strategy_worker = [&] {
        Position position = 0;
        bool blocked = false;
        while (auto observation = observations.pop()) {
            auto& market = observation->market;
            PipelineOutput output;
            ExecutionRequest request{observation->index, market, std::nullopt};
            if (auto* event = std::get_if<PipelineEvent>(&observation->event)) {
                if (detail::decide(*event, market, strategy, risk, result.stats, position,
                                   config.pipeline.order_quantity, blocked)) {
                    request.order = *event;
                }
                output = *event;
            } else if (auto* recovery = std::get_if<market_data::RecoveryStatus>(&observation->event)) {
                add_to_counter(result.stats.recovery_attempts);
                add_to_counter(*recovery == market_data::RecoveryStatus::Recovered ?
                                   result.stats.recoveries : result.stats.recovery_failures);
                output = *recovery;
            } else if (auto* kill = std::get_if<SetKillSwitch>(&observation->event)) {
                if (kill->active) {
                    risk.activate_kill_switch();
                } else {
                    risk.deactivate_kill_switch();
                }
                output = *kill;
            } else {
                const auto& probe = std::get<RiskProbe>(observation->event);
                output = detail::check(risk, result.stats, probe.order, {position, market.health});
            }

            if (!requests.push(std::move(request))) {
                return;
            }
            const auto completion = feedback.pop();
            if (!completion) {
                return;
            }
            if (completion->index != observation->index) {
                throw std::logic_error("Execution feedback correlation mismatch");
            }
            position = completion->pnl.position;
            blocked = completion->unresolved.has_value();
            if (completion->order) {
                output = *completion->order;
            }
            if (const auto* event = std::get_if<PipelineEvent>(&output)) {
                detail::record_execution(*event, result.stats);
            }
            result.steps.push_back({std::move(output), completion->pnl});
        }
        requests.close();
    };

    const auto execution_worker = [&] {
        while (auto request = requests.pop()) {
            if (request->order) {
                // Serialize new submission against publication of a fatal worker failure.
                const std::lock_guard lock(failure_mutex);
                if (failure) {
                    return;
                }
                detail::execute(*request->order, request->market, orders, gateway, unresolved,
                                config.pipeline.submission_decision);
            }
            if (!feedback.push({request->index, detail::mark(orders.accounting(), request->market),
                               unresolved, std::move(request->order)})) {
                return;
            }
        }
        feedback.close();
    };

    std::array<std::jthread, 3> workers;
    const auto start = [&](unsigned index, const auto& work) {
        if (config.before_worker_start) {
            config.before_worker_start(index);
        }
        workers[index] = std::jthread([&, job = &work] {
            try {
                (*job)();
            } catch (...) {
                on_failure();
            }
        });
    };
    try {
        start(0, market_worker);
        start(1, strategy_worker);
        start(2, execution_worker);
    } catch (...) {
        on_failure();
    }
    for (auto& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    if (result.steps.size() != input.size()) {
        throw std::runtime_error("Threaded pipeline abandoned accepted input");
    }
    result.stats.feed = feed.counters();
    result.health = feed.health();
    result.book = feed.book().snapshot(feed.last_applied());
    result.pnl = detail::mark(orders.accounting(), detail::observe(feed));
    result.unresolved = unresolved;
    return result;
}

} // namespace

ThreadedResult run_threaded(std::span<const PipelineInput> input, const ThreadedConfig& config) {
    switch (config.backend) {
        case QueueBackend::Mutex: return run_pipeline<BoundedQueue>(input, config);
        case QueueBackend::Spsc: return run_pipeline<detail::SpscChannel>(input, config);
    }
    throw std::invalid_argument("Unknown threaded pipeline backend");
}

void write_threaded_trace(std::ostream& output, const ThreadedResult& result) {
    for (const auto& step : result.steps) {
        if (const auto* event = std::get_if<PipelineEvent>(&step.result)) {
            write_event_trace(output, *event, step.pnl);
        } else if (const auto* recovered = std::get_if<market_data::RecoveryStatus>(&step.result)) {
            output << "recovery status=" << static_cast<int>(*recovered) << '\n';
        } else if (const auto* kill = std::get_if<SetKillSwitch>(&step.result)) {
            output << "kill_switch active=" << kill->active << '\n';
        } else {
            output << "risk_probe reason=" << static_cast<int>(std::get<RiskResult>(step.result).reason) << '\n';
        }
    }
    write_pipeline_summary(output, result.stats, result.health, result.unresolved, result.pnl);
}

} // namespace hft::pipeline
