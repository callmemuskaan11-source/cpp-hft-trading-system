#include "hft/pipeline/position_tracker.hpp"

#include <limits>

#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::pipeline;
using enum AccountingStatus;

void fill(PositionTracker& tracker, Side side, Quantity qty, Price price,
          Position position, AccountingValue average, AccountingValue realized) {
    CHECK_EQ(tracker.apply_fill(side, qty, price), Applied);
    CHECK_EQ(tracker.position(), position);
    CHECK_EQ(tracker.average_entry(), average);
    CHECK_EQ(tracker.realized(), realized);
}

void mark(const PositionTracker& tracker, Price price, AccountingValue unrealized,
          AccountingValue total) {
    const auto realized = tracker.realized();
    const auto result = tracker.mark(price);
    CHECK_EQ(result.status, Applied);
    CHECK_EQ(result.unrealized, unrealized);
    CHECK_EQ(result.total, total);
    CHECK_EQ(tracker.realized(), realized);
}

void test_long() {
    constexpr auto scale = kAccountingScale;
    PositionTracker tracker;
    CHECK_EQ(tracker.position(), 0);
    CHECK_EQ(tracker.average_entry(), 0);
    CHECK_EQ(tracker.realized(), 0);
    mark(tracker, 100, 0, 0);
    fill(tracker, Side::Buy, 10, 100, 10, 100 * scale, 0);
    fill(tracker, Side::Buy, 10, 120, 20, 110 * scale, 0);
    fill(tracker, Side::Sell, 5, 130, 15, 110 * scale, 100 * scale);
    mark(tracker, 125, 225 * scale, 325 * scale);
    mark(tracker, 110, 0, 100 * scale);
    fill(tracker, Side::Sell, 15, 90, 0, 0, -200 * scale);
    mark(tracker, 125, 0, -200 * scale);
    fill(tracker, Side::Buy, 2, 100, 2, 100 * scale, -200 * scale);
    fill(tracker, Side::Sell, 2, 100, 0, 0, -200 * scale);
}

void test_short() {
    constexpr auto scale = kAccountingScale;
    PositionTracker tracker;
    fill(tracker, Side::Sell, 10, 100, -10, 100 * scale, 0);
    fill(tracker, Side::Buy, 4, 90, -6, 100 * scale, 40 * scale);
    mark(tracker, 110, -60 * scale, -20 * scale);
    fill(tracker, Side::Buy, 6, 120, 0, 0, -80 * scale);
    mark(tracker, 110, 0, -80 * scale);
    fill(tracker, Side::Sell, 2, 100, -2, 100 * scale, -80 * scale);
    fill(tracker, Side::Sell, 2, 120, -4, 110 * scale, -80 * scale);
    fill(tracker, Side::Buy, 4, 110, 0, 0, -80 * scale);
}

void test_reversals() {
    constexpr auto scale = kAccountingScale;
    PositionTracker long_first;
    fill(long_first, Side::Buy, 10, 100, 10, 100 * scale, 0);
    CHECK_EQ(long_first.apply_fill(Side::Sell, 15, 120), Applied);
    CHECK_EQ(long_first.position(), -5);
    CHECK_EQ(long_first.average_entry(), 120 * scale);
    CHECK_EQ(long_first.realized(), 200 * scale);
    mark(long_first, 110, 50 * scale, 250 * scale);

    PositionTracker short_first;
    fill(short_first, Side::Sell, 10, 100, -10, 100 * scale, 0);
    fill(short_first, Side::Buy, 15, 80, 5, 80 * scale, 200 * scale);
    mark(short_first, 90, 50 * scale, 250 * scale);
}

void test_fractional() {
    PositionTracker tracker;
    fill(tracker, Side::Buy, 1, 100, 1, 100 * kAccountingScale, 0);
    fill(tracker, Side::Buy, 2, 101, 3, 100'666'666, 0);
    // Exact tick-value profit is 4. The fixed-point average contributes two
    // millionths of a tick-value of rounding error over three units.
    mark(tracker, 102, 4'000'002, 4'000'002);
    auto close_all = tracker;
    fill(close_all, Side::Sell, 3, 102, 0, 0, 4'000'002);
    fill(tracker, Side::Sell, 1, 102, 2, 100'666'666, 1'333'334);
    fill(tracker, Side::Sell, 1, 102, 1, 100'666'666, 2'666'668);
    fill(tracker, Side::Sell, 1, 102, 0, 0, 4'000'002);
    CHECK_EQ(tracker, close_all);
}

void test_invalid_and_overflow() {
    constexpr auto scale = kAccountingScale;
    constexpr auto max_price = std::numeric_limits<AccountingValue>::max() / scale;
    constexpr auto max_qty = std::numeric_limits<Quantity>::max();
    PositionTracker tracker;
    for (const auto price : {Price{0}, Price{-1}, kInvalidPrice}) {
        CHECK_EQ(tracker.mark(price).status, InvalidPrice);
        CHECK_EQ(tracker.apply_fill(Side::Buy, 1, price), InvalidPrice);
    }
    CHECK_EQ(tracker.apply_fill(static_cast<Side>(255), 1, 1), InvalidSide);
    CHECK_EQ(tracker.apply_fill(Side::Sell, 0, 1), InvalidQuantity);
    CHECK_EQ(tracker, PositionTracker{});
    CHECK_EQ(tracker.apply_fill(Side::Buy, 1, max_price + 1), Overflow);
    CHECK_EQ(tracker, PositionTracker{});

    fill(tracker, Side::Buy, max_qty, 1, max_qty, scale, 0);
    const auto before = tracker;
    CHECK_EQ(tracker.apply_fill(Side::Buy, 1, max_price), Overflow);
    CHECK_EQ(tracker.apply_fill(Side::Buy, max_qty, max_price), Overflow);
    CHECK_EQ(tracker.apply_fill(Side::Sell, max_qty, max_price), Overflow);
    CHECK_EQ(tracker.mark(max_price).status, Overflow);
    CHECK_EQ(tracker, before);
    fill(tracker, Side::Sell, max_qty, 1, 0, 0, 0);

    fill(tracker, Side::Buy, 1, 1, 1, scale, 0);
    const auto large_gain = (max_price - 1) * scale;
    fill(tracker, Side::Sell, 1, max_price, 0, 0, large_gain);
    fill(tracker, Side::Buy, 1, 1, 1, scale, large_gain);
    const auto high_realized = tracker;
    CHECK_EQ(tracker.apply_fill(Side::Sell, 1, max_price), Overflow);
    CHECK_EQ(tracker.mark(max_price).status, Overflow);
    CHECK_EQ(tracker.mark(max_price + 1).status, Overflow);
    CHECK_EQ(tracker, high_realized);

    PositionTracker short_position;
    fill(short_position, Side::Sell, max_qty, 1, -static_cast<Position>(max_qty), scale, 0);
    CHECK_EQ(short_position.mark(max_price).status, Overflow);
    CHECK_EQ(short_position.apply_fill(Side::Buy, max_qty, max_price), Overflow);
    CHECK_EQ(short_position.position(), -static_cast<Position>(max_qty));
}

} // namespace

int main() {
    test_long();
    test_short();
    test_reversals();
    test_fractional();
    test_invalid_and_overflow();
    return test::failures == 0 ? 0 : 1;
}
