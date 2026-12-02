#include "hft/pipeline/risk_manager.hpp"

#include <limits>
#include <stdexcept>

#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;
using enum RiskRejectReason;

constexpr ProposedOrder buy{Side::Buy, 100, 100};
constexpr ProposedOrder sell{Side::Sell, 100, 100};
constexpr RiskContext valid{0, FeedHealth::Valid};
constexpr RiskContext stale{0, FeedHealth::Stale};
constexpr auto max_quantity = std::numeric_limits<Quantity>::max();
constexpr auto min_position = std::numeric_limits<Position>::min();
constexpr auto max_position = std::numeric_limits<Position>::max();
constexpr auto max_price = std::numeric_limits<Price>::max();

void expect(const RiskManager& risk, ProposedOrder order, RiskContext context,
            RiskRejectReason reason) {
    const auto result = risk.evaluate(order, context);
    CHECK_EQ(result.reason, reason);
    CHECK_EQ(result.approved(), reason == None);
}

void test_order_validation() {
    const RiskManager risk;
    expect(risk, buy, valid, None);
    expect(risk, {Side::Buy, 99, 100}, valid, None);
    expect(risk, {Side::Buy, 101, 100}, valid, MaxOrderQuantityExceeded);
    expect(risk, {Side::Buy, max_quantity, 100}, valid, MaxOrderQuantityExceeded);
    expect(risk, {Side::Buy, 0, 100}, valid, InvalidQuantity);
    expect(risk, {static_cast<Side>(255), 1, 100}, valid, InvalidSide);
    for (const auto price : {Price{0}, Price{-1}, kInvalidPrice}) {
        expect(risk, {Side::Buy, 1, price}, valid, InvalidPrice);
    }
}

void test_projected_position() {
    const RiskManager risk;
    struct Case {
        ProposedOrder order;
        Position current;
        RiskRejectReason reason;
    };
    const Case cases[]{
        {buy, 0, None}, {sell, 0, None},
        {buy, 200, None}, {sell, -200, None},
        {sell, 950, None}, {buy, -950, None},
        {sell, 50, None}, {buy, -50, None},
        {buy, 900, None}, {sell, -900, None},
        {buy, 950, PositionLimitExceeded}, {sell, -950, PositionLimitExceeded},
        {sell, 1'101, PositionLimitExceeded}, {buy, -1'101, PositionLimitExceeded},
        {sell, 1'100, None}, {buy, -1'100, None},
        {sell, max_position, PositionLimitExceeded}, {buy, min_position, PositionLimitExceeded}
    };
    for (const auto& entry : cases) {
        expect(risk, entry.order, {entry.current, FeedHealth::Valid}, entry.reason);
    }

    // Verify the projected magnitude after crossing through zero.
    const RiskManager tight({.max_absolute_position = 60});
    expect(tight, buy, {-50, FeedHealth::Valid}, None);
    expect(tight, sell, {50, FeedHealth::Valid}, None);
    expect(tight, buy, {-39, FeedHealth::Valid}, PositionLimitExceeded);
    expect(tight, sell, {39, FeedHealth::Valid}, PositionLimitExceeded);
}

void test_notional_exposure() {
    const RiskManager risk;
    expect(risk, {Side::Buy, 100, 9'999}, {900, FeedHealth::Valid}, None);
    expect(risk, {Side::Buy, 100, 10'000}, {900, FeedHealth::Valid}, None);
    expect(risk, {Side::Sell, 100, 10'000}, {-900, FeedHealth::Valid}, None);
    expect(risk, {Side::Buy, 100, 10'001}, {900, FeedHealth::Valid}, NotionalExposureExceeded);
    expect(risk, {Side::Sell, 100, 10'001}, {-900, FeedHealth::Valid}, NotionalExposureExceeded);
    expect(risk, {Side::Sell, 100, max_price}, {100, FeedHealth::Valid}, None);

    const RiskManager fractional({.max_notional_exposure = 10});
    expect(fractional, {Side::Buy, 3, 3}, valid, None);
    expect(fractional, {Side::Buy, 4, 3}, valid, NotionalExposureExceeded);
}

void test_arithmetic_boundaries() {
    const RiskManager wide({max_quantity, max_position, max_position});
    const ProposedOrder large_buy{Side::Buy, max_quantity, 1};
    const ProposedOrder large_sell{Side::Sell, max_quantity, 1};
    const auto quantity = static_cast<Position>(max_quantity);

    expect(wide, large_buy, valid, None);
    expect(wide, large_sell, valid, None);
    expect(wide, large_buy, {max_position - quantity, FeedHealth::Valid}, None);
    expect(wide, large_buy, {max_position - quantity + 1, FeedHealth::Valid}, ArithmeticOverflow);
    expect(wide, large_buy, {max_position, FeedHealth::Valid}, ArithmeticOverflow);
    expect(wide, large_sell, {-max_position + quantity, FeedHealth::Valid}, None);
    expect(wide, large_sell, {min_position + quantity, FeedHealth::Valid}, PositionLimitExceeded);
    expect(wide, large_sell, {min_position + quantity - 1, FeedHealth::Valid}, ArithmeticOverflow);
    expect(wide, large_sell, {min_position, FeedHealth::Valid}, ArithmeticOverflow);
    expect(wide, large_buy, {min_position, FeedHealth::Valid}, None);
    expect(wide, {Side::Buy, 1, max_price}, valid, None);
    expect(wide, {Side::Buy, max_quantity, max_price}, valid, NotionalExposureExceeded);
    expect(wide, {Side::Sell, max_quantity, max_price}, valid, NotionalExposureExceeded);
}

void test_configuration() {
    for (const auto config : {RiskConfig{.max_order_quantity = 0},
                              RiskConfig{.max_absolute_position = 0},
                              RiskConfig{.max_absolute_position = -1},
                              RiskConfig{.max_notional_exposure = 0},
                              RiskConfig{.max_notional_exposure = -1}}) {
        bool rejected = false;
        try {
            const RiskManager risk(config);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);
    }

    const RiskManager risk({2, 3, 30});
    expect(risk, {Side::Buy, 2, 10}, {1, FeedHealth::Valid}, None);
    expect(risk, {Side::Buy, 3, 1}, valid, MaxOrderQuantityExceeded);
    expect(risk, {Side::Buy, 2, 1}, {2, FeedHealth::Valid}, PositionLimitExceeded);
    expect(risk, {Side::Buy, 2, 11}, {1, FeedHealth::Valid}, NotionalExposureExceeded);
}

void test_health_and_kill_switch() {
    RiskManager risk;
    CHECK(!risk.kill_switch_active());
    expect(risk, buy, valid, None);
    expect(risk, buy, stale, StaleMarketData);
    expect(risk, sell, stale, StaleMarketData);
    expect(risk, sell, {500, FeedHealth::Stale}, StaleMarketData);
    expect(risk, buy, {-500, FeedHealth::Stale}, StaleMarketData);
    expect(risk, buy, {0, static_cast<FeedHealth>(255)}, StaleMarketData);
    expect(risk, buy, valid, None);

    risk.activate_kill_switch();
    CHECK(risk.kill_switch_active());
    expect(risk, buy, valid, KillSwitchActive);
    risk.activate_kill_switch();
    CHECK(risk.kill_switch_active());
    expect(risk, sell, valid, KillSwitchActive);
    expect(risk, buy, stale, KillSwitchActive);

    risk.deactivate_kill_switch();
    CHECK(!risk.kill_switch_active());
    expect(risk, sell, valid, None);
    risk.deactivate_kill_switch();
    CHECK(!risk.kill_switch_active());
    expect(risk, sell, stale, StaleMarketData);
    expect(risk, {Side::Sell, 101, 100}, valid, MaxOrderQuantityExceeded);
}

void test_rejection_precedence() {
    RiskManager risk;
    constexpr ProposedOrder invalid{static_cast<Side>(255), 0, 0};
    risk.activate_kill_switch();
    expect(risk, invalid, stale, KillSwitchActive);
    risk.deactivate_kill_switch();
    expect(risk, invalid, stale, StaleMarketData);
    expect(risk, invalid, valid, InvalidSide);
    expect(risk, {Side::Buy, 0, 0}, valid, InvalidQuantity);
    expect(risk, {Side::Buy, 101, 0}, valid, InvalidPrice);
    expect(risk, {Side::Buy, 101, max_price}, {max_position, FeedHealth::Valid},
           MaxOrderQuantityExceeded);
    expect(risk, {Side::Buy, 100, max_price}, {max_position, FeedHealth::Valid},
           ArithmeticOverflow);
    expect(risk, {Side::Buy, 100, max_price}, {1'000, FeedHealth::Valid},
           PositionLimitExceeded);
}

void test_feed_gap_and_recovery() {
    constexpr auto first = "1,1,10,100,5,Add,Buy\n";
    constexpr auto second = "2,2,11,102,3,Add,Sell\n";
    constexpr auto third = "3,3,12,100,2,Add,Buy\n";
    FeedHandler feed;
    FeedHandler reference;
    const RiskManager risk;
    Position position = 25;
    CHECK_EQ(feed.process(first).status, FeedStatus::Applied);
    CHECK_EQ(feed.health(), FeedHealth::Valid);
    const auto initial_book = feed.book().snapshot(feed.last_applied());
    const auto first_result = risk.evaluate(buy, {position, feed.health()});
    CHECK(first_result.approved());
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto result = risk.evaluate(buy, {position, feed.health()});
        CHECK_EQ(result.reason, first_result.reason);
        CHECK_EQ(result.approved(), first_result.approved());
    }
    CHECK_EQ(position, 25);
    CHECK_EQ(feed.book().snapshot(feed.last_applied()), initial_book);

    CHECK_EQ(feed.process(third).status, FeedStatus::Gap);
    CHECK_EQ(feed.health(), FeedHealth::Stale);
    const auto stale_result = risk.evaluate(buy, {position, feed.health()});
    CHECK_EQ(stale_result.reason, StaleMarketData);
    CHECK(!stale_result.approved());
    CHECK_EQ(feed.book().snapshot(feed.last_applied()), initial_book);

    CHECK_EQ(reference.process(first).status, FeedStatus::Applied);
    CHECK_EQ(reference.process(second).status, FeedStatus::Applied);
    const auto snapshot = reference.snapshot();
    CHECK(snapshot);
    if (!snapshot) {
        return;
    }
    CHECK_EQ(feed.recover(*snapshot), RecoveryStatus::Recovered);
    CHECK_EQ(feed.health(), FeedHealth::Valid);
    CHECK_EQ(reference.process(third).status, FeedStatus::Applied);
    expect(risk, buy, {position, feed.health()}, None);
    CHECK_EQ(position, 25);
    CHECK_EQ(feed.last_applied(), 3U);
    CHECK_EQ(feed.snapshot(), reference.snapshot());
    CHECK(feed.book().is_consistent());
}

} // namespace

int main() {
    test_order_validation();
    test_projected_position();
    test_notional_exposure();
    test_arithmetic_boundaries();
    test_configuration();
    test_health_and_kill_switch();
    test_rejection_precedence();
    test_feed_gap_and_recovery();
    return test::failures == 0 ? 0 : 1;
}
