#include "hft/pipeline/risk_manager.hpp"

#include <limits>
#include <stdexcept>

namespace hft::pipeline {

RiskManager::RiskManager(RiskConfig config) : config_(config) {
    if (config_.max_order_quantity == 0 || config_.max_absolute_position <= 0 ||
        config_.max_notional_exposure <= 0) {
        throw std::invalid_argument("Risk limits must be positive");
    }
}

RiskResult RiskManager::evaluate(ProposedOrder order, RiskContext context) const noexcept {
    using enum RiskRejectReason;

    if (kill_switch_active_) {
        return {KillSwitchActive};
    }
    if (context.health != market_data::FeedHealth::Valid) {
        return {StaleMarketData};
    }
    if (order.side != Side::Buy && order.side != Side::Sell) {
        return {InvalidSide};
    }
    if (order.quantity == 0) {
        return {InvalidQuantity};
    }
    if (order.price <= 0) {
        return {InvalidPrice};
    }
    if (order.quantity > config_.max_order_quantity) {
        return {MaxOrderQuantityExceeded};
    }

    // Every Quantity fits in Position, including the largest unsigned value.
    static_assert(std::numeric_limits<Quantity>::digits <= std::numeric_limits<Position>::digits);
    const auto quantity = static_cast<Position>(order.quantity);
    const auto current = context.current_position;
    const bool is_buy = order.side == Side::Buy;
    if ((is_buy && current > std::numeric_limits<Position>::max() - quantity) ||
        (!is_buy && current < std::numeric_limits<Position>::min() + quantity)) {
        return {ArithmeticOverflow};
    }
    const Position projected = is_buy ? current + quantity : current - quantity;

    // Check the signed interval first so its magnitude is representable.
    if (projected < -config_.max_absolute_position || projected > config_.max_absolute_position) {
        return {PositionLimitExceeded};
    }
    const Position magnitude = projected < 0 ? -projected : projected;
    if (magnitude > config_.max_notional_exposure / order.price) {
        return {NotionalExposureExceeded};
    }
    return {None};
}

} // namespace hft::pipeline
