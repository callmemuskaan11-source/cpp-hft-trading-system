#pragma once

#include "hft/pipeline/order_manager.hpp"

namespace hft::pipeline {

enum class GatewayStatus {
    ReportApplied, UnknownOrder, IllegalState, InvalidDecision, NoFill, InvalidBook, OlderObservation,
    ExecutionIdExhausted, ReportRejected
};

enum class SubmissionDecision { Acknowledge, Reject };

struct GatewayResult {
    GatewayStatus status;
    std::optional<OrderReport> report{};
    OrderStatus order_status{OrderStatus::Applied};
};

class ExecutionGateway {
public:
    explicit ExecutionGateway(OrderManager& orders) noexcept : orders_(orders) {}

    ExecutionGateway(const ExecutionGateway&) = delete;
    ExecutionGateway& operator=(const ExecutionGateway&) = delete;

    [[nodiscard]] GatewayResult respond(OrderId id, SubmissionDecision decision) noexcept;
    [[nodiscard]] GatewayResult cancel(OrderId id) noexcept;
    [[nodiscard]] GatewayResult try_execute(OrderId id, SequenceNumber observation,
                                            const market_data::LimitOrderBook& book) noexcept;
    [[nodiscard]] GatewayResult try_execute(OrderId id, SequenceNumber observation,
                                            std::optional<market_data::BookLevel> bid,
                                            std::optional<market_data::BookLevel> ask) noexcept;

private:
    [[nodiscard]] GatewayResult deliver(const ManagedOrder& order, ReportType type,
                                        Quantity quantity = 0, Price price = 0) noexcept;

    OrderManager& orders_;
    std::optional<SequenceNumber> observation_;
    std::optional<market_data::BookLevel> bid_;
    std::optional<market_data::BookLevel> ask_;
    bool valid_book_{};
};

} // namespace hft::pipeline
