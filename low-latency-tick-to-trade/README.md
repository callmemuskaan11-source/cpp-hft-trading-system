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
