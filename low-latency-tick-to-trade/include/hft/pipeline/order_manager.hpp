#pragma once

#include <limits>
#include <optional>
#include <unordered_map>

#include "hft/pipeline/position_tracker.hpp"

namespace hft::pipeline {

using ExecutionId = std::uint64_t;

enum class OrderState { New, Acknowledged, PartiallyFilled, Filled, Rejected, Cancelled };
enum class ReportType { Acknowledge, Reject, Fill, Cancel };
enum class ExecutionRejectReason { None, SimulatedRejection };

struct OrderReport {
    OrderId order_id;
    ExecutionId execution_id;
    ReportType type;
    Quantity last_quantity{};
    Price last_price{};
    ExecutionRejectReason rejection{};
    bool operator==(const OrderReport&) const = default;
};

struct ManagedOrder {
    OrderId id;
    ProposedOrder proposal;
    Quantity filled{};
    Quantity remaining;
    AccountingValue average_execution{};
    OrderState state{OrderState::New};
    ExecutionId last_execution_id{};
};

enum class OrderStatus {
    Applied, InvalidOrder, IdExhausted, AllocationFailure, UnknownOrder, InvalidReport,
    DuplicateOrOutOfOrderReport, IllegalTransition, InvalidFill, Overfill,
    LimitPriceViolation, ArithmeticOverflow
};

struct SubmitResult {
    OrderStatus status;
    OrderId id{kInvalidOrderId};
};

class OrderManager {
public:
    // A configurable ceiling permits exhaustion tests while preserving IDs starting at 1.
    explicit OrderManager(OrderId max_order_id = std::numeric_limits<OrderId>::max()) noexcept;
    OrderManager(const OrderManager&) = delete;
    OrderManager& operator=(const OrderManager&) = delete;

    [[nodiscard]] SubmitResult submit(ProposedOrder order);
    [[nodiscard]] std::optional<ManagedOrder> find(OrderId id) const noexcept;
    [[nodiscard]] OrderStatus apply(OrderReport report) noexcept;
    [[nodiscard]] const PositionTracker& accounting() const noexcept { return accounting_; }

private:
    struct Record {
        ManagedOrder order;
        AccountingValue execution_value{};
    };

    std::unordered_map<OrderId, Record> orders_;
    PositionTracker accounting_;
    OrderId next_id_{1};
    OrderId max_order_id_;
};

} // namespace hft::pipeline
