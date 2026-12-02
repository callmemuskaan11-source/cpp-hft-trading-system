#pragma once

#include <cstdint>

#include "hft/common/types.hpp"
#include "hft/market_data/feed_handler.hpp"

namespace hft::pipeline {

using Position = std::int64_t;

struct RiskConfig {
    Quantity max_order_quantity{100};
    Position max_absolute_position{1'000};
    std::int64_t max_notional_exposure{10'000'000};
};

struct ProposedOrder {
    Side side;
    Quantity quantity;
    Price price;
};

struct RiskContext {
    Position current_position;
    market_data::FeedHealth health;
};

enum class RiskRejectReason {
    None,
    KillSwitchActive,
    StaleMarketData,
    InvalidSide,
    InvalidQuantity,
    InvalidPrice,
    MaxOrderQuantityExceeded,
    ArithmeticOverflow,
    PositionLimitExceeded,
    NotionalExposureExceeded
};

struct RiskResult {
    RiskRejectReason reason;

    [[nodiscard]] bool approved() const noexcept { return reason == RiskRejectReason::None; }
};

class RiskManager {
public:
    // Throws std::invalid_argument unless all limits are positive.
    explicit RiskManager(RiskConfig config = {});

    [[nodiscard]] RiskResult evaluate(ProposedOrder order, RiskContext context) const noexcept;

    void activate_kill_switch() noexcept { kill_switch_active_ = true; }
    void deactivate_kill_switch() noexcept { kill_switch_active_ = false; }
    [[nodiscard]] bool kill_switch_active() const noexcept { return kill_switch_active_; }

private:
    RiskConfig config_;
    bool kill_switch_active_{false};
};

} // namespace hft::pipeline
