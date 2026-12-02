#include "hft/pipeline/execution_gateway.hpp"

#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::market_data;
using namespace hft::pipeline;
using enum GatewayStatus;
using enum SubmissionDecision;

void add(LimitOrderBook& book, OrderId id, Side side, Price price, Quantity quantity) {
    CHECK_EQ(book.apply({.order_id = id, .price = price, .quantity = quantity, .side = side}),
             BookResult::Added);
}

OrderId open(OrderManager& oms, ExecutionGateway& gateway, ProposedOrder order) {
    const auto submitted = oms.submit(order);
    CHECK_EQ(submitted.status, OrderStatus::Applied);
    CHECK_EQ(gateway.respond(submitted.id, Acknowledge).status, ReportApplied);
    return submitted.id;
}

void test_submission_and_cancellation() {
    OrderManager oms;
    ExecutionGateway gateway(oms);
    LimitOrderBook book;
    CHECK_EQ(gateway.respond(99, Acknowledge).status, UnknownOrder);
    CHECK_EQ(gateway.cancel(99).status, UnknownOrder);
    CHECK_EQ(gateway.try_execute(99, 1, book).status, UnknownOrder);
    const auto id = oms.submit({Side::Buy, 2, 100}).id;
    CHECK_EQ(gateway.try_execute(id, 1, book).status, IllegalState);
    CHECK_EQ(gateway.cancel(id).status, IllegalState);
    CHECK_EQ(gateway.respond(id, static_cast<SubmissionDecision>(255)).status, InvalidDecision);
    const auto rejected = gateway.respond(id, Reject);
    CHECK_EQ(rejected.status, ReportApplied);
    CHECK_EQ(rejected.report.value().rejection, ExecutionRejectReason::SimulatedRejection);
    CHECK_EQ(oms.find(id).value().state, OrderState::Rejected);
    CHECK_EQ(gateway.respond(id, Acknowledge).status, IllegalState);

    const auto resting = open(oms, gateway, {Side::Buy, 2, 100});
    CHECK_EQ(gateway.try_execute(resting, 1, book).status, NoFill);
    CHECK_EQ(gateway.cancel(resting).status, ReportApplied);
    CHECK_EQ(gateway.cancel(resting).status, IllegalState);
    CHECK_EQ(gateway.cancel(id).status, IllegalState);
    CHECK_EQ(oms.accounting(), PositionTracker{});

    const auto exhausted = oms.submit({Side::Buy, 2, 100}).id;
    CHECK_EQ(oms.apply({exhausted, std::numeric_limits<ExecutionId>::max(), ReportType::Acknowledge}),
             OrderStatus::Applied);
    CHECK_EQ(gateway.cancel(exhausted).status, ExecutionIdExhausted);
    CHECK_EQ(oms.find(exhausted).value().state, OrderState::Acknowledged);
}

void test_marketability_and_books() {
    OrderManager oms;
    ExecutionGateway gateway(oms);
    LimitOrderBook book;
    add(book, 1, Side::Buy, 100, 3);
    add(book, 2, Side::Sell, 102, 4);
    const auto nonmarketable_buy = open(oms, gateway, {Side::Buy, 2, 101});
    const auto nonmarketable_sell = open(oms, gateway, {Side::Sell, 2, 101});
    CHECK_EQ(gateway.try_execute(nonmarketable_buy, 1, book).status, NoFill);
    CHECK_EQ(gateway.try_execute(nonmarketable_sell, 1, book).status, NoFill);
    CHECK_EQ(oms.find(nonmarketable_buy).value().state, OrderState::Acknowledged);
    CHECK_EQ(oms.find(nonmarketable_sell).value().state, OrderState::Acknowledged);

    const auto buy = open(oms, gateway, {Side::Buy, 4, 102});
    const auto sell = open(oms, gateway, {Side::Sell, 3, 99});
    const auto bought = gateway.try_execute(buy, 1, book);
    const auto sold = gateway.try_execute(sell, 1, book);
    CHECK_EQ(bought.status, ReportApplied);
    CHECK_EQ(bought.report.value().last_price, 102);
    CHECK_EQ(bought.report.value().last_quantity, 4U);
    CHECK_EQ(sold.status, ReportApplied);
    CHECK_EQ(sold.report.value().last_price, 100);
    CHECK_EQ(sold.report.value().last_quantity, 3U);
    CHECK_EQ(oms.find(buy).value().state, OrderState::Filled);
    CHECK_EQ(oms.find(sell).value().state, OrderState::Filled);
    CHECK_EQ(gateway.cancel(sell).status, IllegalState);

    SequenceNumber observation = 1;
    for (const auto price : {Price{0}, Price{-1}, Price{102}, Price{103}}) {
        LimitOrderBook invalid;
        add(invalid, 1, Side::Buy, price, 5);
        add(invalid, 2, Side::Sell, 102, 5);
        CHECK_EQ(gateway.try_execute(nonmarketable_sell, ++observation, invalid).status, InvalidBook);
    }
    LimitOrderBook one_sided;
    add(one_sided, 1, Side::Buy, 100, 1);
    CHECK_EQ(gateway.try_execute(nonmarketable_buy, 107, one_sided).status, NoFill);
}

void test_liquidity_and_integration() {
    const RiskManager risk;
    OrderManager oms;
    ExecutionGateway gateway(oms);
    LimitOrderBook book;
    add(book, 1, Side::Buy, 99, 5);
    add(book, 2, Side::Sell, 100, 4);
    const auto initial = book.snapshot(1);
    const ProposedOrder proposal{Side::Buy, 8, 105};
    const auto submit_if_approved = [&](ProposedOrder candidate, FeedHealth health) {
        if (!risk.evaluate(candidate, {oms.accounting().position(), health}).approved()) {
            return kInvalidOrderId;
        }
        return open(oms, gateway, candidate);
    };

    CHECK_EQ(submit_if_approved(proposal, FeedHealth::Stale), kInvalidOrderId);
    CHECK(!oms.find(1));
    const auto first = submit_if_approved(proposal, FeedHealth::Valid);
    CHECK_EQ(first, 1U);
    const auto second = submit_if_approved(proposal, FeedHealth::Valid);
    CHECK_EQ(second, 2U);
    const auto partial = gateway.try_execute(first, 1, book);
    CHECK_EQ(partial.status, ReportApplied);
    CHECK_EQ(partial.report.value().last_quantity, 4U);
    CHECK_EQ(partial.report.value().last_price, 100);
    CHECK_EQ(oms.find(first).value().state, OrderState::PartiallyFilled);
    CHECK_EQ(oms.find(first).value().remaining, 4U);
    CHECK_EQ(oms.accounting().position(), 4);
    CHECK_EQ(oms.accounting().mark(105).unrealized, 20 * kAccountingScale);
    CHECK_EQ(oms.apply(*partial.report), OrderStatus::DuplicateOrOutOfOrderReport);
    CHECK_EQ(oms.accounting().position(), 4);
    CHECK_EQ(gateway.try_execute(second, 1, book).status, NoFill);
    CHECK_EQ(gateway.try_execute(first, 1, book).status, NoFill);

    LimitOrderBook newer;
    add(newer, 1, Side::Buy, 99, 5);
    add(newer, 2, Side::Sell, 102, 5);
    const auto updated = newer.snapshot(2);
    CHECK_EQ(gateway.try_execute(first, 1, newer).status, NoFill);
    CHECK_EQ(gateway.try_execute(first, 2, newer).status, ReportApplied);
    CHECK_EQ(oms.find(first).value().state, OrderState::Filled);
    CHECK_EQ(oms.find(first).value().filled, 8U);
    CHECK_EQ(oms.find(first).value().remaining, 0U);
    CHECK_EQ(oms.find(first).value().average_execution, 101 * kAccountingScale);
    CHECK_EQ(oms.accounting().position(), 8);
    CHECK_EQ(oms.accounting().realized(), 0);
    CHECK_EQ(oms.accounting().mark(105).total, 32 * kAccountingScale);
    CHECK_EQ(gateway.try_execute(second, 1, book).status, OlderObservation);
    CHECK_EQ(gateway.try_execute(second, 2, newer).report.value().last_quantity, 1U);
    CHECK_EQ(gateway.try_execute(second, 2, newer).status, NoFill);
    CHECK_EQ(gateway.cancel(second).status, ReportApplied);
    CHECK_EQ(oms.find(second).value().state, OrderState::Cancelled);
    CHECK_EQ(oms.find(second).value().remaining, 7U);
    CHECK_EQ(oms.accounting().position(), 9);
    CHECK_EQ(book.snapshot(1), initial);
    CHECK_EQ(newer.snapshot(2), updated);
}

void test_determinism_and_failed_fill_budget() {
    const auto run = [] {
        OrderManager oms;
        ExecutionGateway gateway(oms);
        LimitOrderBook book;
        constexpr auto price = std::numeric_limits<Price>::max();
        add(book, 1, Side::Sell, price, 3);
        const auto id = open(oms, gateway, {Side::Buy, 3, price});
        const auto failed = gateway.try_execute(id, 1, book);
        CHECK_EQ(failed.status, ReportRejected);
        CHECK_EQ(failed.order_status, OrderStatus::ArithmeticOverflow);
        CHECK_EQ(oms.find(id).value().last_execution_id, 1U);
        CHECK_EQ(oms.accounting().position(), 0);
        CHECK_EQ(gateway.try_execute(id, 1, book).report, failed.report);

        LimitOrderBook next;
        add(next, 1, Side::Sell, 100, 3);
        return gateway.try_execute(id, 2, next).report;
    };
    const auto first = run();
    CHECK(first);
    CHECK_EQ(first, run());
}

} // namespace

int main() {
    test_submission_and_cancellation();
    test_marketability_and_books();
    test_liquidity_and_integration();
    test_determinism_and_failed_fill_budget();
    return test::failures == 0 ? 0 : 1;
}
