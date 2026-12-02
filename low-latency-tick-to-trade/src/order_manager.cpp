#include "hft/pipeline/order_manager.hpp"

#include <new>

namespace hft::pipeline {
namespace {

bool open(OrderState state) noexcept {
    return state == OrderState::Acknowledged || state == OrderState::PartiallyFilled;
}

OrderStatus next_state(OrderReport report, ManagedOrder& order) noexcept {
    using enum OrderStatus;
    switch (report.type) {
        case ReportType::Acknowledge:
            if (order.state != OrderState::New) {
                return IllegalTransition;
            }
            order.state = OrderState::Acknowledged;
            return Applied;
        case ReportType::Reject:
            if (order.state != OrderState::New) {
                return IllegalTransition;
            }
            order.state = OrderState::Rejected;
            return Applied;
        case ReportType::Cancel:
            if (!open(order.state)) {
                return IllegalTransition;
            }
            order.state = OrderState::Cancelled;
            return Applied;
        case ReportType::Fill:
            if (!open(order.state)) {
                return IllegalTransition;
            }
            if (report.last_quantity == 0 || report.last_price <= 0) {
                return InvalidFill;
            }
            if (report.last_quantity > order.remaining) {
                return Overfill;
            }
            if ((order.proposal.side == Side::Buy && report.last_price > order.proposal.price) ||
                (order.proposal.side == Side::Sell && report.last_price < order.proposal.price)) {
                return LimitPriceViolation;
            }
            order.filled += report.last_quantity;
            order.remaining -= report.last_quantity;
            order.state = order.remaining == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
            return Applied;
    }
    return InvalidReport;
}

} // namespace

OrderManager::OrderManager(OrderId max_order_id) noexcept : max_order_id_(max_order_id) {}

SubmitResult OrderManager::submit(ProposedOrder order) {
    using enum OrderStatus;
    if ((order.side != Side::Buy && order.side != Side::Sell) ||
        order.quantity == 0 || order.price <= 0) {
        return {InvalidOrder};
    }
    if (next_id_ == kInvalidOrderId || next_id_ > max_order_id_) {
        return {IdExhausted};
    }
    const auto id = next_id_;
    try {
        orders_.emplace(id, Record{{id, order, 0, order.quantity}});
    } catch (const std::bad_alloc&) {
        return {AllocationFailure};
    }
    next_id_ = id == max_order_id_ ? kInvalidOrderId : id + 1;
    return {Applied, id};
}

std::optional<ManagedOrder> OrderManager::find(OrderId id) const noexcept {
    const auto entry = orders_.find(id);
    if (entry == orders_.end()) {
        return std::nullopt;
    }
    return entry->second.order;
}

OrderStatus OrderManager::apply(OrderReport report) noexcept {
    using enum OrderStatus;
    const auto entry = orders_.find(report.order_id);
    if (entry == orders_.end()) {
        return UnknownOrder;
    }
    auto proposed = entry->second;
    if (report.execution_id == 0 ||
        (report.type == ReportType::Reject ? report.rejection != ExecutionRejectReason::SimulatedRejection :
                                             report.rejection != ExecutionRejectReason::None) ||
        (report.type != ReportType::Fill && (report.last_quantity != 0 || report.last_price != 0))) {
        return InvalidReport;
    }
    if (report.execution_id <= proposed.order.last_execution_id) {
        return DuplicateOrOutOfOrderReport;
    }
    const auto status = next_state(report, proposed.order);
    if (status != Applied) {
        return status;
    }

    auto accounting = accounting_;
    if (report.type == ReportType::Fill) {
        constexpr auto maximum = std::numeric_limits<AccountingValue>::max();
        const auto quantity = static_cast<AccountingValue>(report.last_quantity);
        if (report.last_price > (maximum - proposed.execution_value) / quantity) {
            return ArithmeticOverflow;
        }
        proposed.execution_value += report.last_price * quantity;
        const auto filled = static_cast<AccountingValue>(proposed.order.filled);
        const auto whole = proposed.execution_value / filled;
        const auto remainder = proposed.execution_value % filled;
        static_assert(std::numeric_limits<Quantity>::max() <= maximum / kAccountingScale);
        if (whole > (maximum - remainder * kAccountingScale / filled) / kAccountingScale ||
            accounting.apply_fill(proposed.order.proposal.side, report.last_quantity,
                                  report.last_price) != AccountingStatus::Applied) {
            return ArithmeticOverflow;
        }
        proposed.order.average_execution = whole * kAccountingScale +
                                           remainder * kAccountingScale / filled;
    }
    proposed.order.last_execution_id = report.execution_id;
    entry->second = proposed;
    accounting_ = accounting;
    return Applied;
}

} // namespace hft::pipeline
