#include "hft/pipeline/order_manager.hpp"

#include <array>

#include "allocation_failure.hpp"
#include "test_helpers.hpp"

namespace {

using namespace hft;
using namespace hft::pipeline;
using enum OrderState;

constexpr ProposedOrder buy{Side::Buy, 10, 110};

OrderReport report(OrderId id, ExecutionId execution, ReportType type,
                   Quantity quantity = 0, Price price = 0) {
    return {id, execution, type, quantity, price,
            type == ReportType::Reject ? ExecutionRejectReason::SimulatedRejection :
                                         ExecutionRejectReason::None};
}

void check_unchanged(const ManagedOrder& old, const ManagedOrder& current) {
    CHECK_EQ(old.id, current.id);
    CHECK_EQ(old.proposal.side, current.proposal.side);
    CHECK_EQ(old.proposal.quantity, current.proposal.quantity);
    CHECK_EQ(old.proposal.price, current.proposal.price);
    CHECK_EQ(old.state, current.state);
    CHECK_EQ(old.filled, current.filled);
    CHECK_EQ(old.remaining, current.remaining);
    CHECK_EQ(old.average_execution, current.average_execution);
    CHECK_EQ(old.last_execution_id, current.last_execution_id);
}

void check_invariants(const ManagedOrder& order) {
    CHECK(order.proposal.quantity > 0);
    CHECK(order.filled <= order.proposal.quantity);
    CHECK_EQ(order.remaining, order.proposal.quantity - order.filled);
    if (order.state == Filled) {
        CHECK_EQ(order.remaining, 0U);
    }
    if (order.state == PartiallyFilled) {
        CHECK(order.filled > 0 && order.remaining > 0);
    }
}

void test_submit() {
    OrderManager oms(2);
    CHECK(!oms.find(1));
    CHECK_EQ(oms.apply(report(9, 1, ReportType::Cancel)), OrderStatus::UnknownOrder);
    for (const auto order : {ProposedOrder{Side::Buy, 0, 110}, {Side::Buy, 1, 0},
                             {Side::Sell, 1, kInvalidPrice}, {static_cast<Side>(255), 1, 1}}) {
        CHECK_EQ(oms.submit(order).status, OrderStatus::InvalidOrder);
    }
    const auto first = oms.submit(buy);
    CHECK_EQ(first.status, OrderStatus::Applied);
    CHECK_EQ(first.id, 1U);
    CHECK_EQ(oms.apply(report(first.id, 1, ReportType::Reject)), OrderStatus::Applied);
    const auto second = oms.submit(buy);
    CHECK_EQ(second.status, OrderStatus::Applied);
    CHECK_EQ(second.id, 2U);
    CHECK_EQ(oms.submit(buy).status, OrderStatus::IdExhausted);
    CHECK_EQ(oms.find(first.id).value().state, Rejected);
    CHECK_EQ(oms.find(second.id).value().state, New);
}

void reach(OrderManager& oms, OrderId id, OrderState state) {
    if (state == New) {
        return;
    }
    if (state == Rejected) {
        CHECK_EQ(oms.apply(report(id, 1, ReportType::Reject)), OrderStatus::Applied);
        return;
    }
    CHECK_EQ(oms.apply(report(id, 1, ReportType::Acknowledge)), OrderStatus::Applied);
    if (state == PartiallyFilled || state == Filled) {
        const Quantity quantity = state == Filled ? 10U : 4U;
        CHECK_EQ(oms.apply(report(id, 2, ReportType::Fill, quantity, 100)), OrderStatus::Applied);
    } else if (state == Cancelled) {
        CHECK_EQ(oms.apply(report(id, 2, ReportType::Cancel)), OrderStatus::Applied);
    }
}

void test_transition_matrix() {
    using enum ReportType;
    constexpr std::array inputs{Acknowledge, Reject, Fill, Fill, Cancel};
    using Transition = std::optional<OrderState>;
    constexpr Transition illegal{};
    struct Row {
        OrderState initial;
        std::array<Transition, 5> expected;
    };
    const Row matrix[]{
        {New, {Acknowledged, Rejected, illegal, illegal, illegal}},
        {Acknowledged, {illegal, illegal, PartiallyFilled, Filled, Cancelled}},
        {PartiallyFilled, {illegal, illegal, PartiallyFilled, Filled, Cancelled}},
        {Filled, {illegal, illegal, illegal, illegal, illegal}},
        {Rejected, {illegal, illegal, illegal, illegal, illegal}},
        {Cancelled, {illegal, illegal, illegal, illegal, illegal}},
    };
    for (const auto& row : matrix) {
        for (std::size_t column = 0; column < inputs.size(); ++column) {
            OrderManager oms;
            const auto id = oms.submit(buy).id;
            reach(oms, id, row.initial);
            const auto before = oms.find(id).value();
            const auto accounting = oms.accounting();
            const auto type = inputs[column];
            const Quantity qty = column == 2 ? 1U : column == 3 ? before.remaining : 0U;
            const auto result = oms.apply(report(id, 3, type, qty, type == Fill ? 110 : 0));
            const auto after = oms.find(id).value();
            CHECK_EQ(before.state, row.initial);
            check_invariants(before);
            check_invariants(after);
            if (row.expected[column]) {
                CHECK_EQ(result, OrderStatus::Applied);
                CHECK_EQ(after.state, *row.expected[column]);
                CHECK_EQ(after.filled, before.filled + qty);
                CHECK_EQ(oms.accounting().position(), static_cast<Position>(after.filled));
                CHECK_EQ(oms.accounting().realized(), 0);
                CHECK_EQ(oms.accounting().average_entry(), after.average_execution);
                CHECK_EQ(after.last_execution_id, 3U);
                if (type != Fill) {
                    CHECK_EQ(oms.accounting(), accounting);
                }
            } else {
                CHECK_EQ(result, OrderStatus::IllegalTransition);
                check_unchanged(before, after);
                CHECK_EQ(oms.accounting(), accounting);
            }
        }
    }
}

void test_reports_and_average() {
    OrderManager self;
    const auto id = self.submit(buy).id;
    const auto ack = report(id, 1, ReportType::Acknowledge);
    CHECK_EQ(self.apply(ack), OrderStatus::Applied);
    CHECK_EQ(self.apply(ack), OrderStatus::DuplicateOrOutOfOrderReport);
    const auto first = report(id, 2, ReportType::Fill, 4, 100);
    CHECK_EQ(self.apply(first), OrderStatus::Applied);
    const auto before = self.find(id).value();
    const auto accounting = self.accounting();
    const auto reject = [&](OrderReport invalid, OrderStatus status) {
        CHECK_EQ(self.apply(invalid), status);
        check_unchanged(before, self.find(id).value());
        CHECK_EQ(self.accounting(), accounting);
    };
    reject(first, OrderStatus::DuplicateOrOutOfOrderReport);
    reject(report(id, 1, ReportType::Fill, 1, 100), OrderStatus::DuplicateOrOutOfOrderReport);
    reject(report(id, 3, ReportType::Fill, 0, 100), OrderStatus::InvalidFill);
    reject(report(id, 3, ReportType::Fill, 7, 100), OrderStatus::Overfill);
    reject(report(id, 3, ReportType::Fill, 1, 0), OrderStatus::InvalidFill);
    reject(report(id, 3, ReportType::Fill, 1, kInvalidPrice), OrderStatus::InvalidFill);
    reject(report(id, 3, ReportType::Fill, 1, 111), OrderStatus::LimitPriceViolation);
    reject(report(id, 3, static_cast<ReportType>(255)), OrderStatus::InvalidReport);
    reject(report(id, 0, ReportType::Fill, 1, 100), OrderStatus::InvalidReport);
    reject(report(id, 3, ReportType::Cancel, 1, 100), OrderStatus::InvalidReport);
    reject({id, 3, ReportType::Reject}, OrderStatus::InvalidReport);
    CHECK_EQ(self.apply(report(id, 3, ReportType::Fill, 6, 110)), OrderStatus::Applied);
    const auto filled = self.find(id).value();
    CHECK_EQ(filled.state, Filled);
    CHECK_EQ(filled.remaining, 0U);
    CHECK_EQ(filled.filled, 10U);
    CHECK_EQ(filled.average_execution, 106 * kAccountingScale);

    const auto sell = self.submit({Side::Sell, 1, 100}).id;
    CHECK_EQ(self.apply(report(sell, 1, ReportType::Acknowledge)), OrderStatus::Applied);
    CHECK_EQ(self.apply(report(sell, 2, ReportType::Fill, 1, 99)), OrderStatus::LimitPriceViolation);
    const auto cancel = report(sell, 2, ReportType::Cancel);
    CHECK_EQ(self.apply(cancel), OrderStatus::Applied);
    CHECK_EQ(self.apply(cancel), OrderStatus::DuplicateOrOutOfOrderReport);
}

void test_atomic_failures() {
    for (const auto successful_allocations : {0U, 1U}) {
        OrderManager oms;
        SubmitResult response{};
        {
            const FailAllocation fail(successful_allocations);
            response = oms.submit(buy);
        }
        CHECK_EQ(response.status, OrderStatus::AllocationFailure);
        CHECK(!oms.find(1));
        CHECK_EQ(oms.submit(buy).id, 1U);
    }

    OrderManager oms;
    constexpr auto upper = std::numeric_limits<Price>::max();
    const auto id = oms.submit({Side::Buy, 3, upper}).id;
    CHECK_EQ(oms.apply(report(id, 1, ReportType::Acknowledge)), OrderStatus::Applied);
    const auto before = oms.find(id).value();
    const auto accounting = oms.accounting();
    CHECK_EQ(oms.apply(report(id, 2, ReportType::Fill, 2, upper)), OrderStatus::ArithmeticOverflow);
    CHECK_EQ(oms.apply(report(id, 2, ReportType::Fill, 1, upper)), OrderStatus::ArithmeticOverflow);
    check_unchanged(before, oms.find(id).value());
    CHECK_EQ(oms.accounting(), accounting);
    CHECK_EQ(oms.apply(report(id, 2, ReportType::Fill, 1, 100)), OrderStatus::Applied);
    CHECK_EQ(oms.apply(report(id, 3, ReportType::Fill, 2, upper / kAccountingScale)),
             OrderStatus::ArithmeticOverflow);
    CHECK_EQ(oms.find(id).value().last_execution_id, 2U);
    CHECK_EQ(oms.find(id).value().filled, 1U);
    CHECK_EQ(oms.accounting().position(), 1);
    CHECK_EQ(oms.apply(report(id, 3, ReportType::Fill, 2, 101)), OrderStatus::Applied);
    CHECK_EQ(oms.find(id).value().average_execution, 100'666'666);
}

} // namespace

int main() {
    test_submit();
    test_transition_matrix();
    test_reports_and_average();
    test_atomic_failures();
    return test::failures == 0 ? 0 : 1;
}
