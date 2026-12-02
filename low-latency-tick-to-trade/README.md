# Low latency tick to trade

## Stage 7 strategy engine

Call `hft::pipeline::StrategyEngine::evaluate(book)` after a successful book update. It reads the existing aggregate at each best price and returns `Signal::Buy`, `Signal::Sell`, or `Signal::NoAction`. A second overload accepts two read-only `BookLevel` values.

`StrategyConfig` defaults to a maximum spread of 5 ticks and an imbalance threshold of 0.30. The constructor throws `std::invalid_argument` for a non-positive spread limit or a threshold that is non-finite or outside `(0, 1]`. Prices and spreads use integer ticks. Quantity arithmetic and threshold comparisons use `double`, with inclusive boundaries and no comparison tolerance.

An empty side, zero best-level quantity, invalid price sentinel, locked or crossed price, or spread above the limit yields no action. A spread exactly at the limit is allowed. For other inputs, imbalance is `(bid quantity - ask quantity) / (bid quantity + ask quantity)`. The engine signals Buy at or above the positive threshold and Sell at or below the negative threshold. All other inputs yield no action.

This deterministic toy strategy exercises the simulator pipeline. It reads only the best price level on each side.

## Stage 8 risk manager

Pass a `ProposedOrder` (side, quantity, and positive price in integer ticks) and a
`RiskContext` (caller-supplied signed position and current `FeedHealth`) to
`hft::pipeline::RiskManager::evaluate`. The result reports approval through
`approved()` and carries one `RiskRejectReason`. Evaluation leaves the caller's
position and book untouched. The kill switch starts inactive and can be activated,
deactivated, or queried. Activation gates new proposals only.

`RiskConfig` defaults to 100 units per order, an absolute position of 1,000 units,
and 10,000,000 tick-value units of exposure. These demonstration limits are
configurable and inclusive. Construction throws `std::invalid_argument` for
zero limits and negative signed limits.

A BUY adds quantity to the current position and a SELL subtracts it. The
projected position must be within the configured signed interval, including for
exposure-reducing orders. Exposure is the magnitude of that projected position
valued at the proposed order price. The result is in tick-value units, independent
of any currency conversion. This is a simplified single-instrument model.
Outstanding orders, reserved exposure, execution-driven position updates, and
order cancellation are outside this component.

The first applicable reason wins in this order.

1. `KillSwitchActive`
2. `StaleMarketData` when the feed does not report Valid
3. `InvalidSide`, then `InvalidQuantity` for zero, then `InvalidPrice` for a non-positive price (including the sentinel)
4. `MaxOrderQuantityExceeded`
5. `ArithmeticOverflow` if the signed projected position cannot be represented
6. `PositionLimitExceeded`
7. `NotionalExposureExceeded`

`None` indicates approval. The signed position interval is checked before
taking a magnitude, so the minimum signed position is handled safely. With a
positive tick price, comparing the magnitude to the exposure limit divided by the
price avoids forming the product. Any mathematical exposure beyond the integer
range exceeds the configured limit and reports `NotionalExposureExceeded`.

## Stage 9 order management and simulated execution

Use `OrderManager::submit` for a proposal already approved by risk. The OMS
assigns IDs starting at 1 and retains terminal orders. IDs are unique within
one OMS instance and independent of market-data IDs. The constructor accepts
an optional ID ceiling for exhaustion tests. `find` returns a read-only
snapshot by value, and `accounting` exposes the current position and P&L.

| Order state | Accepted report and resulting state |
| --- | --- |
| New | Acknowledge → Acknowledged, Reject → Rejected |
| Acknowledged | Fill → PartiallyFilled or Filled, Cancel → Cancelled |
| PartiallyFilled | Fill → PartiallyFilled or Filled, Cancel → Cancelled |
| Filled, Rejected, Cancelled | No further transition |

`OrderManager::apply` accepts an `OrderReport` containing the order ID,
execution ID, report type, last quantity and price for fills, and a reason for
rejections. The OMS derives partial or full fill from the remaining quantity.
Each order accepts strictly increasing positive execution IDs. A report at
or below the last accepted ID is rejected as duplicate or out of order.
Failed reports preserve the last accepted ID, order, and accounting state.
The earlier common execution report remains available to its existing callers.

`ExecutionGateway` delivers its reports synchronously through the associated
OMS and returns the report and result. Call `respond` with an explicit
acknowledge or simulated reject decision, `try_execute` for an execution
attempt, and `cancel` for an acknowledged or partially filled order. Use one
gateway per OMS and market-data stream. A BUY executes at the positive best
ask at or below its limit, and a SELL at the positive best bid at or above its
limit. Missing opposite liquidity leaves the order open. A visible invalid
level or a locked or crossed book prevents execution.

The first eligible attempt for an observation captures bid and ask prices and
displayed quantities. Successful fills debit only the gateway budget on the
opposite side, up to the smaller of displayed budget and remaining order
quantity. An equal observation ID reuses the captured book levels and remaining
budget, even if the caller supplies a different book. A higher ID replaces both
budgets and a lower ID is rejected. OMS rejection preserves available liquidity.
The caller supplies the observation ID. The simulator leaves the market book
untouched and models only deterministic top-of-book liquidity.

### Accounting and numeric limits

Order and execution prices and marks are integer ticks. Order average
execution price and open-position average entry use signed 64-bit fixed
point at one million units per tick. P&L uses the same scale in tick-value
units. Order average is calculated from the cumulative integer tick value
and rounded down to six decimal places. Open-position average is rounded
down at each same-direction increase. A partial close preserves that
average. A full close resets it, and a reversal prices the residual at the
reversal fill. Rounding error can accumulate across increases and is
multiplied by closed or marked quantity. For example, 1 unit at 100 and
2 at 101 give a stored average of 100.666666 and P&L of 4.000002 at 102
versus the exact mathematical value of 4.

`PositionTracker::mark` requires an explicit positive mark. A flat position
yields zero unrealized P&L with a valid mark. The mark does not change
realized P&L. Prices or intermediate arithmetic that exceed the chosen
representation return overflow. The OMS publishes a fill, its accounting
effects, and its accepted execution ID together after validation. Brokerage,
fees, taxes, and financing are excluded. The model covers one instrument
and uses a single thread.

## Stage 10 single-threaded pipeline

`TradingPipeline` lives in `hft/pipeline/event_loop.hpp`. It owns the feed,
strategy, risk manager, OMS, and gateway. Call `process` with one raw CSV
message. The feed decodes, checks sequence, and updates the book before the
strategy evaluates a successfully applied live event. Each BUY or SELL
generates at most one limit proposal, for 10 units by default. BUY uses the
best ask and SELL uses the best bid. Strategy and risk defaults carry over
from Stages 7 and 8.

The risk gate uses the OMS position after prior fills. The gateway delivers
reports to the OMS synchronously and the pipeline records the applied reports.
Each accepted order gets one immediate execution attempt, followed by
cancellation if any quantity remains. An internal error is recorded in the
event and statistics. If response or cancellation fails and leaves an
unresolved order, subsequent events still update the feed but suppress
strategy evaluation and new submissions. The simulator models one instrument
without outstanding-order risk reservations.

Use `recover(snapshot)` with a trusted snapshot from the same feed stream.
Recovery delegates to the feed and never runs the strategy on buffered events.
After recovery, trading resumes on the next successfully applied live event.
Order IDs, positions, and realized P&L survive recovery. The pipeline suppresses
strategy evaluation on a Stale feed. The explicit `check_risk` diagnostic can
exercise the real Stale risk check and counts the result without submitting an
order. The kill switch applies to both live and diagnostic risk checks.

`stats()` reports feed, strategy, risk, order, and recovery counters.
`pnl()` reports the OMS position, average entry, realized P&L, and optional
mark, unrealized, and total P&L. The mark is the integer midpoint, rounded
down, of a positive, uncrossed best bid and ask on a Valid feed. Missing,
locked, crossed, non-positive, or Stale quotes leave the mark unavailable.
When marking overflows the accounting representation, unrealized and total
P&L are unavailable. The six-decimal accounting precision still applies.

```bash
cmake -S . -B /tmp/hft-stage10-release -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/hft-stage10-release --parallel
/tmp/hft-stage10-release/low-latency-tick-to-trade/trading_sim --seed 7 --events 100000 --order-quantity 10
/tmp/hft-stage10-release/low-latency-tick-to-trade/trading_sim --replay /path/to/events.csv
/tmp/hft-stage10-release/low-latency-tick-to-trade/trading_sim --seed 42 --events 100000 --trace /tmp/hft-stage10-seed42.trace
/tmp/hft-stage10-release/low-latency-tick-to-trade/trading_sim --seed 7 --events 100000 --order-quantity 10 --measure
```

Replay consumes the whole input file and delivers its raw records, including
malformed records, to the feed. Seed and event count configure synthetic input.
Recovery needs a trusted snapshot supplied through the component interface.
The CLI prints a final summary and writes per-event output only with `--trace`.
The trace omits time, includes order and report details using enum values
from the public headers, and records fixed-point accounting as scaled integers.
Each report tuple contains order ID, execution ID, report type, last price,
last quantity, rejection reason, resulting state, cumulative filled quantity,
remaining quantity, and average execution price, in that order. See
[Stage 10 baseline](../docs/stage10-baseline.md) for measurement details.

Pipeline statistics, including the underlying feed counters and aggregate
executed quantity, saturate at `UINT64_MAX`. A counter at that value represents
at least that many occurrences or units. Saturation affects reporting only.
Order IDs, execution IDs, quantities, sequence handling, and position
accounting retain their own validation and overflow behavior.

Measurement mode treats any run with zero successful submissions as invalid.
It reports zero samples, unavailable latency, and a reason, and exits with
status 1 if any measured run is invalid.

## Stage 11 threaded backends

The simulator defaults to the Stage 10 single-threaded path. Select the
three-worker pipeline with `--backend mutex` or `--backend spsc`.
Both use the same trading logic. The threaded queue capacity defaults
to 32, and `--queue-capacity` accepts positive values. Replay and trace
options work on all three backends. Measurement requires the single-threaded
backend and retains the Stage 10 boundary.

```bash
cmake -S . -B /tmp/hft-stage11-release -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/hft-stage11-release --parallel
sim=/tmp/hft-stage11-release/low-latency-tick-to-trade/trading_sim
"$sim" --backend single --seed 7 --events 100000 --trace /tmp/seed7-single.trace
"$sim" --backend mutex --queue-capacity 1 --seed 7 --events 100000 --trace /tmp/seed7-mutex.trace
"$sim" --backend spsc --queue-capacity 2 --seed 7 --events 100000 --trace /tmp/seed7-spsc.trace
cmp /tmp/seed7-single.trace /tmp/seed7-mutex.trace
cmp /tmp/seed7-single.trace /tmp/seed7-spsc.trace
"$sim" --backend spsc --queue-capacity 32 --replay /path/to/events.csv
```

See [concurrency design](../docs/stage11-concurrency.md) and
[verification](../docs/stage11-verification.md).
