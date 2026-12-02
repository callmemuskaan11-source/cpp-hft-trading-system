#include "hft/pipeline/threaded_pipeline.hpp"

#include <sstream>

#include "hft/market_data/event_writer.hpp"
#include "hft/market_data/synthetic_generator.hpp"
#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;

void test_replay(QueueBackend backend) {
    for (const auto seed : {7U, 42U}) {
        std::vector<PipelineInput> input;
        input.reserve(100'000);
        SyntheticGenerator generator({.seed = seed});
        TradingPipeline reference;
        std::ostringstream expected, raw;
        for (int i = 0; i < 100'000; ++i) {
            raw.str("");
            write_market_message(raw, generator.next());
            auto message = raw.str();
            const auto event = reference.process(message);
            write_event_trace(expected, event, reference.pnl());
            input.emplace_back(std::move(message));
        }
        write_pipeline_summary(expected, reference);
        const auto trace = std::move(expected).str();
        const auto book = reference.feed().snapshot().value();
        for (const auto capacity : {1U, 2U, 32U}) {
            const auto result = run_threaded(input, {.queue_capacity = capacity, .backend = backend});
            std::ostringstream actual;
            write_threaded_trace(actual, result);
            CHECK_EQ(actual.str(), trace);
            CHECK_EQ(result.book, book);
            CHECK_EQ(result.stats.submitted, seed == 7 ? 391U : 312U);
            CHECK_EQ(result.stats.partial_fills + result.stats.full_fills, result.stats.submitted);
            CHECK_EQ(result.pnl.position, seed == 7 ? 6 : -48);
            CHECK(!result.unresolved);
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    const auto backend = argc == 2 && std::string_view(argv[1]) == "spsc" ?
        QueueBackend::Spsc : QueueBackend::Mutex;
    test_replay(backend);
    return test::failures == 0 ? 0 : 1;
}
