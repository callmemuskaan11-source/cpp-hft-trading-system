#pragma once

#include "hft/pipeline/risk_manager.hpp"

namespace hft::pipeline {

using AccountingValue = std::int64_t;
inline constexpr AccountingValue kAccountingScale = 1'000'000;

enum class AccountingStatus { Applied, InvalidSide, InvalidQuantity, InvalidPrice, Overflow };

struct PnlResult {
    AccountingStatus status;
    AccountingValue unrealized{};
    AccountingValue total{};
};

class PositionTracker {
public:
    [[nodiscard]] AccountingStatus apply_fill(Side side, Quantity quantity, Price price) noexcept;
    [[nodiscard]] PnlResult mark(Price price) const noexcept;

    [[nodiscard]] Position position() const noexcept { return position_; }
    [[nodiscard]] AccountingValue average_entry() const noexcept { return average_entry_; }
    [[nodiscard]] AccountingValue realized() const noexcept { return realized_; }
    bool operator==(const PositionTracker&) const = default;

private:
    Position position_{};
    AccountingValue average_entry_{};
    AccountingValue realized_{};
};

} // namespace hft::pipeline
