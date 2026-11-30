#include "hft/pipeline/strategy_engine.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace hft::pipeline {

StrategyEngine::StrategyEngine(StrategyConfig config) : config_(config) {
    if (config_.max_spread <= 0) {
        throw std::invalid_argument("Maximum spread must be positive");
    }
    if (!std::isfinite(config_.imbalance_threshold) || config_.imbalance_threshold <= 0.0 ||
        config_.imbalance_threshold > 1.0) {
        throw std::invalid_argument("Imbalance threshold must be finite and in (0, 1]");
    }
}

Signal StrategyEngine::evaluate(const market_data::LimitOrderBook& book) const noexcept {
    const auto bid = book.best_bid_level();
    const auto ask = book.best_ask_level();
    return bid && ask ? evaluate(*bid, *ask) : Signal::NoAction;
}

Signal StrategyEngine::evaluate(const market_data::BookLevel& bid,
                                const market_data::BookLevel& ask) const noexcept {
    if (bid.aggregate_quantity == 0 || ask.aggregate_quantity == 0 ||
        bid.price == kInvalidPrice || ask.price == kInvalidPrice || ask.price <= bid.price) {
        return Signal::NoAction;
    }

    // The spread is positive. If it cannot fit in Price, it exceeds any
    // configured limit. Only subtracting a negative bid can overflow.
    if (bid.price < 0 && ask.price > std::numeric_limits<Price>::max() + bid.price) {
        return Signal::NoAction;
    }
    const Price spread = ask.price - bid.price;
    if (spread > config_.max_spread) {
        return Signal::NoAction;
    }

    const auto bid_quantity = static_cast<double>(bid.aggregate_quantity);
    const auto ask_quantity = static_cast<double>(ask.aggregate_quantity);
    const double imbalance = (bid_quantity - ask_quantity) / (bid_quantity + ask_quantity);
    if (imbalance >= config_.imbalance_threshold) {
        return Signal::Buy;
    }
    if (imbalance <= -config_.imbalance_threshold) {
        return Signal::Sell;
    }
    return Signal::NoAction;
}

} // namespace hft::pipeline
