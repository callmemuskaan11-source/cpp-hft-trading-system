#include "hft/pipeline/threaded_pipeline.hpp"

#include <array>
#include <sstream>

#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;

const std::string bid = "1,1,101,99,80,Add,Buy\n";
const std::string ask = "2,2,102,100,4,Add,Sell\n";
const std::string sell = "3,3,101,99,1,Modify,Buy\n";
const std::string fourth = "4,4,101,99,80,Modify,Buy\n";
const std::string fifth = "5,5,102,100,5,Modify,Sell\n";
const std::string sixth = "6,6,102,100,20,Modify,Sell\n";

std::string reference_trace(std::span<const PipelineInput> input, TradingPipeline& reference) {
    std::ostringstream output;
    for (const auto& command : input) {
        if (const auto* raw = std::get_if<std::string>(&command)) {
            const auto event = reference.process(*raw);
            write_event_trace(output, event, reference.pnl());
        } else if (const auto* snapshot = std::get_if<OrderBookSnapshot>(&command)) {
            output << "recovery status=" << static_cast<int>(reference.recover(*snapshot)) << '\n';
        } else if (const auto* kill = std::get_if<SetKillSwitch>(&command)) {
            if (kill->active) {
                reference.activate_kill_switch();
            } else {
                reference.deactivate_kill_switch();
            }
            output << "kill_switch active=" << kill->active << '\n';
        } else {
            const auto risk = reference.check_risk(std::get<RiskProbe>(command).order);
            output << "risk_probe reason=" << static_cast<int>(risk.reason) << '\n';
        }
    }
    write_pipeline_summary(output, reference);
    return std::move(output).str();
}

void compare(QueueBackend backend, std::span<const PipelineInput> input, PipelineConfig config = {}) {
    TradingPipeline reference(config);
    const auto expected = reference_trace(input, reference);
    for (const auto capacity : {1U, 2U, 16U}) {
        const auto actual = run_threaded(input, {.pipeline = config, .queue_capacity = capacity, .backend = backend});
        std::ostringstream trace;
        write_threaded_trace(trace, actual);
        CHECK_EQ(trace.str(), expected);
        CHECK_EQ(actual.book, reference.feed().book().snapshot(reference.feed().last_applied()));
        CHECK_EQ(actual.unresolved, reference.unresolved_order());
    }
}

void test_controls(QueueBackend backend) {
    FeedHandler feed;
    for (const auto& message : {bid, ask, sell}) {
        CHECK_EQ(feed.process(message).status, FeedStatus::Applied);
    }
    const auto incomplete = feed.snapshot().value();
    CHECK_EQ(feed.process(fourth).status, FeedStatus::Applied);
    const auto trusted = feed.snapshot().value();
    const std::vector<PipelineInput> input{
        bid, ask, sell, sell, ask, std::string{"malformed\n"}, fifth,
        RiskProbe{{Side::Buy, 1, 100}}, incomplete, trusted, SetKillSwitch{true}, sixth,
        SetKillSwitch{false}, std::string{"7,7,101,99,81,Modify,Buy\n"}};
    compare(backend, input);
    const auto actual = run_threaded(input, {.queue_capacity = 1, .backend = backend});
    CHECK_EQ(std::get<RiskResult>(actual.steps[7].result).reason, RiskRejectReason::StaleMarketData);
    CHECK_EQ(std::get<RecoveryStatus>(actual.steps[8].result), RecoveryStatus::SnapshotDoesNotCoverLoss);
    CHECK_EQ(std::get<RecoveryStatus>(actual.steps[9].result), RecoveryStatus::Recovered);
    CHECK_EQ(actual.steps[9].pnl.position, 3);
    CHECK_EQ(actual.steps[9].pnl.realized, -kAccountingScale);
    CHECK_EQ(std::get<PipelineEvent>(actual.steps[11].result).risk.value().reason,
             RiskRejectReason::KillSwitchActive);
    CHECK_EQ(std::get<PipelineEvent>(actual.steps[13].result).submission.value().id, 3U);
    CHECK_EQ(actual.pnl.position, 13);
    CHECK_EQ(actual.stats.submitted, 3U);
    CHECK(!actual.unresolved);
}

void test_limits(QueueBackend backend) {
    const std::array<PipelineInput, 4> input{bid, ask, fourth, fifth};
    compare(backend, input, {.risk = {.max_order_quantity = 9}});
    compare(backend, input, {.risk = {.max_notional_exposure = 999}});
    const std::array<PipelineInput, 4> feedback{
        bid, std::string{"2,2,102,100,10,Add,Sell\n"},
        std::string{"3,3,101,99,81,Modify,Buy\n"}, fourth};
    const PipelineConfig config{.risk = {.max_absolute_position = 10}};
    compare(backend, feedback, config);
    const auto result = run_threaded(feedback, {.pipeline = config, .queue_capacity = 1, .backend = backend});
    CHECK_EQ(result.pnl.position, 10);
    CHECK_EQ(result.stats.rejections(RiskRejectReason::PositionLimitExceeded), 2U);
    compare(backend, feedback, {.max_order_id = 1});
}

void test_failures(QueueBackend backend) {
    const std::array<PipelineInput, 3> input{bid, ask, sell};
    for (unsigned start_index : {0U, 1U, 2U}) {
        ThreadedConfig config{.queue_capacity = 1, .backend = backend};
        config.before_worker_start = [=](unsigned index) {
            if (index == start_index) {
                throw std::runtime_error("startup failure");
            }
        };
        try {
            static_cast<void>(run_threaded(input, config));
            CHECK(false);
        } catch (const std::runtime_error& error) {
            CHECK_EQ(std::string_view(error.what()), "startup failure");
        }
    }
    ThreadedConfig config{.queue_capacity = 1, .backend = backend};
    config.before_market_input = [](std::size_t index) {
        if (index == 2) {
            throw std::runtime_error("worker failure");
        }
    };
    try {
        static_cast<void>(run_threaded(input, config));
        CHECK(false);
    } catch (const std::runtime_error& error) {
        CHECK_EQ(std::string_view(error.what()), "worker failure");
    }
}

} // namespace

int main(int argc, char** argv) {
    const auto backend = argc == 2 && std::string_view(argv[1]) == "spsc" ?
        QueueBackend::Spsc : QueueBackend::Mutex;
    compare(backend, {});
    const std::array<PipelineInput, 1> one{bid};
    compare(backend, one);
    test_controls(backend);
    test_limits(backend);
    test_failures(backend);
    return test::failures == 0 ? 0 : 1;
}
