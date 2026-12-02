#include "hft/pipeline/position_tracker.hpp"

#include <algorithm>
#include <limits>

namespace hft::pipeline {
namespace {

constexpr auto maximum = std::numeric_limits<AccountingValue>::max();
constexpr auto minimum = std::numeric_limits<AccountingValue>::min();

constexpr bool add(AccountingValue lhs, AccountingValue rhs, AccountingValue& result) noexcept {
    if ((rhs > 0 && lhs > maximum - rhs) || (rhs < 0 && lhs < minimum - rhs)) {
        return false;
    }
    result = lhs + rhs;
    return true;
}

// Exercise the same signed addition guard used for position and P&L.
static_assert([] {
    AccountingValue value{};
    return !add(maximum, 1, value) && !add(minimum, -1, value) &&
           add(maximum - 1, 1, value) && value == maximum &&
           add(minimum + 1, -1, value) && value == minimum;
}());

// The multiplier is always strictly positive.
bool multiply(AccountingValue value, AccountingValue multiplier,
              AccountingValue& result) noexcept {
    if (value > maximum / multiplier || value < minimum / multiplier) {
        return false;
    }
    result = value * multiplier;
    return true;
}

} // namespace

AccountingStatus PositionTracker::apply_fill(Side side, Quantity quantity, Price price) noexcept {
    using enum AccountingStatus;
    if (side != Side::Buy && side != Side::Sell) {
        return InvalidSide;
    }
    if (quantity == 0) {
        return InvalidQuantity;
    }
    if (price <= 0) {
        return InvalidPrice;
    }

    static_assert(std::numeric_limits<Quantity>::digits <= std::numeric_limits<Position>::digits);
    const auto units = static_cast<Position>(quantity);
    const bool buy = side == Side::Buy;
    Position projected{};
    AccountingValue scaled_price{};
    if (!add(position_, buy ? units : -units, projected) || projected == minimum ||
        !multiply(price, kAccountingScale, scaled_price)) {
        return Overflow;
    }

    auto average = average_entry_;
    auto realized = realized_;
    const auto magnitude = position_ < 0 ? -position_ : position_;
    if (position_ == 0) {
        average = scaled_price;
    } else if ((position_ > 0) == buy) {
        AccountingValue old_cost{};
        AccountingValue fill_cost{};
        AccountingValue new_cost{};
        if (!multiply(average, magnitude, old_cost) || !multiply(scaled_price, units, fill_cost) ||
            !add(old_cost, fill_cost, new_cost)) {
            return Overflow;
        }
        const auto new_magnitude = projected < 0 ? -projected : projected;
        average = new_cost / new_magnitude;
    } else {
        const auto closed = std::min(magnitude, units);
        const auto difference = buy ? average - scaled_price : scaled_price - average;
        AccountingValue increment{};
        if (!multiply(difference, closed, increment) || !add(realized, increment, realized)) {
            return Overflow;
        }
        if (units >= magnitude) {
            average = units == magnitude ? 0 : scaled_price;
        }
    }

    position_ = projected;
    average_entry_ = average;
    realized_ = realized;
    return Applied;
}

PnlResult PositionTracker::mark(Price price) const noexcept {
    using enum AccountingStatus;
    if (price <= 0) {
        return {InvalidPrice};
    }
    if (position_ == 0) {
        return {Applied, 0, realized_};
    }

    AccountingValue scaled_price{};
    AccountingValue unrealized{};
    AccountingValue total{};
    if (!multiply(price, kAccountingScale, scaled_price)) {
        return {Overflow};
    }
    const bool long_position = position_ > 0;
    const auto magnitude = long_position ? position_ : -position_;
    const auto difference = long_position ? scaled_price - average_entry_ :
                                            average_entry_ - scaled_price;
    if (!multiply(difference, magnitude, unrealized) || !add(realized_, unrealized, total)) {
        return {Overflow};
    }
    return {Applied, unrealized, total};
}

} // namespace hft::pipeline
