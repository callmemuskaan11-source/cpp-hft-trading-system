#include "hft/pipeline/strategy_engine.hpp"

#include <limits>
#include <stdexcept>

#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;

void add(LimitOrderBook& book, OrderId id, Side side, Price price, Quantity quantity) {
    CHECK_EQ(book.apply({.order_id = id, .price = price, .quantity = quantity, .side = side}),
             BookResult::Added);
}

void test_default_signals() {
    struct Case {
        Quantity bid;
        Quantity ask;
        Price spread;
        Signal expected;
    };
    constexpr Case cases[]{
        {80, 20, 2, Signal::Buy},
        {20, 80, 2, Signal::Sell},
        {50, 50, 2, Signal::NoAction},
        {55, 45, 2, Signal::NoAction},
        {80, 20, 6, Signal::NoAction},
        {20, 80, 6, Signal::NoAction},
        {80, 20, 5, Signal::Buy},
        {65, 35, 2, Signal::Buy},
        {35, 65, 2, Signal::Sell},
        {64'999'999, 35'000'001, 2, Signal::NoAction},
        {65'000'001, 34'999'999, 2, Signal::Buy},
        {35'000'001, 64'999'999, 2, Signal::NoAction},
        {34'999'999, 65'000'001, 2, Signal::Sell},
    };

    const StrategyEngine strategy;
    for (const auto& example : cases) {
        LimitOrderBook book;
        add(book, 1, Side::Buy, 100, example.bid);
        add(book, 2, Side::Sell, 100 + example.spread, example.ask);
        CHECK_EQ(strategy.evaluate(book), example.expected);
    }
}

void test_unusable_book() {
    const StrategyEngine strategy;
    LimitOrderBook book;
    CHECK_EQ(strategy.evaluate(book), Signal::NoAction);
    add(book, 1, Side::Buy, 100, 80);
    CHECK_EQ(strategy.evaluate(book), Signal::NoAction);

    LimitOrderBook ask_only;
    add(ask_only, 2, Side::Sell, 102, 20);
    CHECK_EQ(strategy.evaluate(ask_only), Signal::NoAction);

    add(book, 2, Side::Sell, 100, 20);
    CHECK_EQ(strategy.evaluate(book), Signal::NoAction);
    CHECK_EQ(book.apply({.order_id = 2, .price = 99, .quantity = 20,
                         .event_type = EventType::Modify, .side = Side::Sell}),
             BookResult::Modified);
    CHECK_EQ(strategy.evaluate(book), Signal::NoAction);

    CHECK_EQ(strategy.evaluate({100, 0}, {102, 20}), Signal::NoAction);
    CHECK_EQ(strategy.evaluate({100, 80}, {102, 0}), Signal::NoAction);
    CHECK_EQ(strategy.evaluate({100, 0}, {102, 0}), Signal::NoAction);
    CHECK_EQ(strategy.evaluate({kInvalidPrice, 80}, {kInvalidPrice + 2, 20}),
             Signal::NoAction);
}

void test_arithmetic_limits() {
    constexpr auto max_quantity = std::numeric_limits<Quantity>::max();
    constexpr auto max_price = std::numeric_limits<Price>::max();
    const StrategyEngine strategy;
    LimitOrderBook book;
    add(book, 1, Side::Buy, -1, max_quantity);
    add(book, 2, Side::Sell, 1, max_quantity);
    CHECK_EQ(strategy.evaluate(book), Signal::NoAction);
    CHECK_EQ(strategy.evaluate({100, max_quantity}, {102, 1}), Signal::Buy);
    CHECK_EQ(strategy.evaluate({100, 1}, {102, max_quantity}), Signal::Sell);

    CHECK_EQ(strategy.evaluate({max_price - 2, 80}, {max_price, 20}), Signal::Buy);
    CHECK_EQ(strategy.evaluate({kInvalidPrice + 1, 80}, {kInvalidPrice + 3, 20}), Signal::Buy);

    const StrategyEngine wide({.max_spread = max_price});
    CHECK_EQ(wide.evaluate({-1, 80}, {max_price - 1, 20}), Signal::Buy);
    CHECK_EQ(wide.evaluate({-1, 80}, {max_price, 20}), Signal::NoAction);
    LimitOrderBook extreme;
    add(extreme, 1, Side::Buy, kInvalidPrice + 1, 80);
    add(extreme, 2, Side::Sell, max_price, 20);
    CHECK_EQ(wide.evaluate(extreme), Signal::NoAction);
}

void test_configuration() {
    constexpr double inf = std::numeric_limits<double>::infinity();
    constexpr StrategyConfig invalid[]{
        {.max_spread = 0}, {.max_spread = -1},
        {.imbalance_threshold = 0.0}, {.imbalance_threshold = -0.1},
        {.imbalance_threshold = 1.01}, {.imbalance_threshold = inf},
        {.imbalance_threshold = -inf},
        {.imbalance_threshold = std::numeric_limits<double>::quiet_NaN()},
    };
    for (const auto config : invalid) {
        try {
            const StrategyEngine strategy(config);
            CHECK(false);
        } catch (const std::invalid_argument&) {
        }
    }

    const StrategyEngine custom({.max_spread = 8, .imbalance_threshold = 0.50});
    CHECK_EQ(custom.evaluate({100, 75}, {108, 25}), Signal::Buy);
    CHECK_EQ(custom.evaluate({100, 25}, {108, 75}), Signal::Sell);
    CHECK_EQ(custom.evaluate({100, 75}, {109, 25}), Signal::NoAction);
    CHECK_EQ(custom.evaluate({100, 70}, {102, 30}), Signal::NoAction);
    const StrategyEngine strict({.imbalance_threshold = 1.0});
    CHECK_EQ(strict.evaluate({100, 99}, {102, 1}), Signal::NoAction);
}

void test_aggregates_and_read_only_evaluation() {
    const StrategyEngine strategy;
    LimitOrderBook book;
    add(book, 1, Side::Buy, 100, 40);
    add(book, 2, Side::Buy, 100, 40);
    add(book, 3, Side::Sell, 102, 10);
    add(book, 4, Side::Sell, 102, 10);
    add(book, 5, Side::Buy, 99, 500);
    add(book, 6, Side::Sell, 103, 5'000);
    CHECK_EQ(book.best_bid_level(), (BookLevel{100, 80}));
    CHECK_EQ(book.best_ask_level(), (BookLevel{102, 20}));

    const auto before = book.snapshot(6);
    for (int run = 0; run < 5; ++run) {
        CHECK_EQ(strategy.evaluate(book), Signal::Buy);
    }
    CHECK_EQ(book.snapshot(6), before);
    CHECK(book.is_consistent());
}

void test_evaluate_after_updates() {
    const StrategyEngine strategy;
    LimitOrderBook book;
    struct Update {
        MarketEvent event;
        BookResult result;
        Signal expected;
    };
    const Update updates[]{
        {{.order_id = 1, .price = 100, .quantity = 80}, BookResult::Added, Signal::NoAction},
        {{.order_id = 2, .price = 102, .quantity = 20, .side = Side::Sell},
         BookResult::Added, Signal::Buy},
        {{.order_id = 2, .price = 102, .quantity = 80,
          .event_type = EventType::Modify, .side = Side::Sell},
         BookResult::Modified, Signal::NoAction},
        {{.order_id = 1, .price = 100, .quantity = 60, .event_type = EventType::Trade},
         BookResult::Traded, Signal::Sell},
        {{.order_id = 2, .event_type = EventType::Cancel, .side = Side::Sell},
         BookResult::Cancelled, Signal::NoAction},
    };
    for (const auto& update : updates) {
        const auto result = book.apply(update.event);
        CHECK_EQ(result, update.result);
        if (result == update.result) {
            CHECK_EQ(strategy.evaluate(book), update.expected);
        }
    }
    CHECK(book.is_consistent());
}

} // namespace

int main() {
    test_default_signals();
    test_unusable_book();
    test_arithmetic_limits();
    test_configuration();
    test_aggregates_and_read_only_evaluation();
    test_evaluate_after_updates();
    return test::failures == 0 ? 0 : 1;
}
