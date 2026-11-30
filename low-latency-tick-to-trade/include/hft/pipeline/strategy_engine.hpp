#pragma once

#include "hft/market_data/limit_order_book.hpp"

namespace hft::pipeline {

enum class Signal { Buy, Sell, NoAction };

struct StrategyConfig {
    Price max_spread{5};
    double imbalance_threshold{0.30};
};

class StrategyEngine {
public:
    // Throws std::invalid_argument unless the spread limit is positive and
    // the imbalance threshold is finite and in (0, 1].
    explicit StrategyEngine(StrategyConfig config = {});

    // Evaluate after a successful book update.
    [[nodiscard]] Signal evaluate(const market_data::LimitOrderBook& book) const noexcept;
    [[nodiscard]] Signal evaluate(const market_data::BookLevel& bid,
                                  const market_data::BookLevel& ask) const noexcept;

private:
    StrategyConfig config_;
};

} // namespace hft::pipeline
