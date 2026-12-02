#include "hft/pipeline/threaded_pipeline.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "hft/common/stat_counter.hpp"
#include "hft/market_data/event_writer.hpp"
#include "hft/market_data/replay_reader.hpp"
#include "hft/market_data/synthetic_generator.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;
using Clock = std::chrono::steady_clock;
using Nanoseconds = std::chrono::nanoseconds;

struct Options {
    std::uint64_t seed{1};
    std::size_t events{100'000};
    PipelineConfig config{};
    std::optional<std::filesystem::path> replay;
    std::optional<std::filesystem::path> trace;
    bool measure{};
    std::optional<QueueBackend> backend;
    std::optional<std::size_t> queue_capacity;
};

void usage(std::ostream& output) {
    output << "Usage: trading_sim [--seed N] [--events N] [--order-quantity N]\n"
              "                   [--replay PATH] [--trace PATH | --measure]\n"
              "                   [--backend single|mutex|spsc] [--queue-capacity N]\n";
}

template <typename Integer>
Integer number(std::string_view value) {
    Integer result{};
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        throw std::invalid_argument("Invalid integer: " + std::string(value));
    }
    return result;
}

Options options(int argc, char** argv) {
    Options result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--measure") {
            result.measure = true;
            continue;
        }
        if (i + 1 == argc) {
            throw std::invalid_argument("Missing option value: " + std::string(flag));
        }
        const std::string_view value = argv[++i];
        if (flag == "--seed") {
            result.seed = number<std::uint64_t>(value);
        } else if (flag == "--events") {
            result.events = number<std::size_t>(value);
        } else if (flag == "--order-quantity") {
            result.config.order_quantity = number<Quantity>(value);
        } else if (flag == "--replay") {
            result.replay = value;
        } else if (flag == "--backend") {
            if (value == "single") {
                result.backend.reset();
            } else if (value == "mutex") {
                result.backend = QueueBackend::Mutex;
            } else if (value == "spsc") {
                result.backend = QueueBackend::Spsc;
            } else {
                throw std::invalid_argument("Unknown pipeline backend: " + std::string(value));
            }
        } else if (flag == "--queue-capacity") {
            result.queue_capacity = number<std::size_t>(value);
        } else if (flag == "--trace") {
            result.trace = value;
        } else {
            throw std::invalid_argument("Unknown option: " + std::string(flag));
        }
    }
    if (result.measure && result.trace) {
        throw std::invalid_argument("Trace output and measurement are separate modes");
    }
    if (result.measure && result.backend) {
        throw std::invalid_argument("Baseline measurement requires the single-threaded backend");
    }
    if (result.queue_capacity && (!result.backend || *result.queue_capacity == 0)) {
        throw std::invalid_argument("Queue capacity requires a threaded backend and must be positive");
    }
    return result;
}

std::vector<std::string> load(const Options& args) {
    std::vector<std::string> messages;
    if (args.replay) {
        ReplayReader reader(*args.replay);
        while (const auto message = reader.next_message()) {
            messages.emplace_back(*message);
        }
    } else {
        SyntheticGenerator generator({.seed = args.seed});
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        messages.reserve(args.events);
        for (std::size_t i = 0; i < args.events; ++i) {
            stream.str("");
            write_market_message(stream, generator.next());
            messages.push_back(stream.str());
        }
    }
    return messages;
}

struct LatencySummary {
    Nanoseconds::rep minimum, maximum;
    long double mean, median;
};

LatencySummary summarize(std::vector<Nanoseconds::rep>& samples) {
    std::sort(samples.begin(), samples.end());
    const auto middle = samples.size() / 2;
    const auto lower = samples[(samples.size() - 1) / 2];
    return {samples.front(), samples.back(),
            std::accumulate(samples.begin(), samples.end(), 0.0L) /
                static_cast<long double>(samples.size()),
            std::midpoint(static_cast<long double>(lower), static_cast<long double>(samples[middle]))};
}

void print_latency(const LatencySummary& summary) {
    std::cout << " min_ns=" << summary.minimum << " mean_ns=" << summary.mean
              << " median_ns=" << summary.median << " max_ns=" << summary.maximum;
}

int measure(const std::vector<std::string>& messages, const Options& args) {
    if (messages.size() < 100'000) {
        throw std::invalid_argument("Measurement requires at least 100,000 messages");
    }
    std::vector<Nanoseconds::rep> samples;
    samples.reserve(messages.size());
    {
        TradingPipeline warmup(args.config);
        for (const auto& message : messages) {
            static_cast<void>(warmup.process(message, true));
        }
    }
    std::cout << std::fixed << std::setprecision(3);
    for (std::size_t i = 0; i < 100'000; ++i) {
        const auto start = Clock::now();
        const auto stop = Clock::now();
        samples.push_back(std::chrono::duration_cast<Nanoseconds>(stop - start).count());
    }
    std::cout << "timer_read_pair samples=" << samples.size();
    print_latency(summarize(samples));
    std::cout << '\n';

    bool failed = false;
    for (int run = 1; run <= 3; ++run) {
        TradingPipeline pipeline(args.config);
        samples.clear();
        const auto start = Clock::now();
        for (const auto& message : messages) {
            const auto event = pipeline.process(message, true);
            if (event.submission_latency) {
                samples.push_back(event.submission_latency->count());
            }
        }
        const auto elapsed = Clock::now() - start;
        const auto stats = pipeline.stats();
        const auto seconds = std::chrono::duration<double>(elapsed).count();
        std::cout << "measurement run=" << run << " events=" << messages.size()
                  << " submissions=" << stats.submitted
                  << " fills=" << saturating_counter_sum(stats.partial_fills, stats.full_fills)
                  << " samples=" << samples.size()
                  << " elapsed_ms=" << std::chrono::duration<double, std::milli>(elapsed).count()
                  << " events_per_second=" << static_cast<double>(messages.size()) / seconds;
        if (!samples.empty()) {
            print_latency(summarize(samples));
        } else {
            std::cout << " valid=0 latency=unavailable reason=no_successful_submissions";
            failed = true;
        }
        std::cout << '\n';
        write_pipeline_summary(std::cout, pipeline);
        failed = failed || stats.internal_failures != 0;
    }
    return failed ? 1 : 0;
}

int run(const Options& args) {
    auto messages = load(args);
    if (args.measure) {
        return measure(messages, args);
    }
    std::ofstream trace;
    if (args.trace) {
        trace.open(*args.trace, std::ios::binary | std::ios::trunc);
        if (!trace) {
            throw std::runtime_error("Cannot open trace file: " + args.trace->string());
        }
        trace.imbue(std::locale::classic());
    }
    if (args.backend) {
        std::vector<PipelineInput> input;
        input.reserve(messages.size());
        for (auto& message : messages) {
            input.emplace_back(std::move(message));
        }
        const auto result = run_threaded(input, {.pipeline = args.config,
                                                .queue_capacity = args.queue_capacity.value_or(32),
                                                .backend = *args.backend});
        if (trace.is_open()) {
            write_threaded_trace(trace, result);
            trace.close();
            if (!trace) {
                throw std::runtime_error("Cannot finish writing trace: " + args.trace->string());
            }
        }
        write_pipeline_summary(std::cout, result.stats, result.health, result.unresolved, result.pnl);
        return result.stats.internal_failures == 0 ? 0 : 1;
    }
    TradingPipeline pipeline(args.config);
    for (const auto& message : messages) {
        const auto event = pipeline.process(message);
        if (trace.is_open()) {
            write_event_trace(trace, event, pipeline.pnl());
        }
    }
    if (trace.is_open()) {
        write_pipeline_summary(trace, pipeline);
        trace.close();
        if (!trace) {
            throw std::runtime_error("Cannot finish writing trace: " + args.trace->string());
        }
    }
    write_pipeline_summary(std::cout, pipeline);
    return pipeline.stats().internal_failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        usage(std::cout);
        return 0;
    }
    try {
        return run(options(argc, argv));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        usage(std::cerr);
        return 1;
    }
}
