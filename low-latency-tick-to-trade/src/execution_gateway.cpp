#include "hft/pipeline/execution_gateway.hpp"

#include <algorithm>

namespace hft::pipeline {
namespace {

bool executable(OrderState state) noexcept {
    return state == OrderState::Acknowledged || state == OrderState::PartiallyFilled;
}

bool valid_level(const std::optional<market_data::BookLevel>& level) noexcept {
    return !level || (level->price > 0 && level->aggregate_quantity > 0);
}

} // namespace

GatewayResult ExecutionGateway::deliver(const ManagedOrder& order, ReportType type,
                                        Quantity quantity, Price price) noexcept {
    using enum GatewayStatus;
    if (order.last_execution_id == std::numeric_limits<ExecutionId>::max()) {
        return {ExecutionIdExhausted};
    }
    const OrderReport report{order.id, order.last_execution_id + 1, type, quantity, price,
                             type == ReportType::Reject ? ExecutionRejectReason::SimulatedRejection :
                                                          ExecutionRejectReason::None};
    const auto status = orders_.apply(report);
    if (status != OrderStatus::Applied) {
        return {ReportRejected, report, status};
    }
    return {ReportApplied, report};
}

GatewayResult ExecutionGateway::respond(OrderId id, SubmissionDecision decision) noexcept {
    const auto order = orders_.find(id);
    if (!order) {
        return {GatewayStatus::UnknownOrder};
    }
    if (order->state != OrderState::New) {
        return {GatewayStatus::IllegalState};
    }
    if (decision != SubmissionDecision::Acknowledge && decision != SubmissionDecision::Reject) {
        return {GatewayStatus::InvalidDecision};
    }
    return deliver(*order, decision == SubmissionDecision::Reject ? ReportType::Reject :
                                                                    ReportType::Acknowledge);
}

GatewayResult ExecutionGateway::cancel(OrderId id) noexcept {
    const auto order = orders_.find(id);
    if (!order) {
        return {GatewayStatus::UnknownOrder};
    }
    if (!executable(order->state)) {
        return {GatewayStatus::IllegalState};
    }
    return deliver(*order, ReportType::Cancel);
}

GatewayResult ExecutionGateway::try_execute(OrderId id, SequenceNumber observation,
                                            const market_data::LimitOrderBook& book) noexcept {
    return try_execute(id, observation, book.best_bid_level(), book.best_ask_level());
}

GatewayResult ExecutionGateway::try_execute(OrderId id, SequenceNumber observation,
                                            std::optional<market_data::BookLevel> bid,
                                            std::optional<market_data::BookLevel> ask) noexcept {
    using enum GatewayStatus;
    const auto order = orders_.find(id);
    if (!order) {
        return {UnknownOrder};
    }
    if (!executable(order->state)) {
        return {IllegalState};
    }
    if (observation_ && observation < *observation_) {
        return {OlderObservation};
    }
    if (!observation_ || observation > *observation_) {
        observation_ = observation;
        bid_ = bid;
        ask_ = ask;
        valid_book_ = valid_level(bid_) && valid_level(ask_) &&
                      (!bid_ || !ask_ || bid_->price < ask_->price);
    }
    if (!valid_book_) {
        return {InvalidBook};
    }

    const bool buy = order->proposal.side == Side::Buy;
    auto& opposite = buy ? ask_ : bid_;
    if (!opposite || opposite->aggregate_quantity == 0 ||
        (buy ? opposite->price > order->proposal.price : opposite->price < order->proposal.price)) {
        return {NoFill};
    }
    const auto quantity = std::min(order->remaining, opposite->aggregate_quantity);
    const auto result = deliver(*order, ReportType::Fill, quantity, opposite->price);
    if (result.status == ReportApplied) {
        opposite->aggregate_quantity -= quantity;
    }
    return result;
}

} // namespace hft::pipeline
