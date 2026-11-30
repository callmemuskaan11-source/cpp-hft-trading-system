# Low latency tick to trade

## Stage 7 strategy engine

Call `hft::pipeline::StrategyEngine::evaluate(book)` after a successful book update. It reads the existing aggregate at each best price and returns `Signal::Buy`, `Signal::Sell`, or `Signal::NoAction`. A second overload accepts two read-only `BookLevel` values.

`StrategyConfig` defaults to a maximum spread of 5 ticks and an imbalance threshold of 0.30. The constructor throws `std::invalid_argument` for a non-positive spread limit or a threshold that is non-finite or outside `(0, 1]`. Prices and spreads use integer ticks. Quantity arithmetic and threshold comparisons use `double`, with inclusive boundaries and no comparison tolerance.

An empty side, zero best-level quantity, invalid price sentinel, locked or crossed price, or spread above the limit yields no action. A spread exactly at the limit is allowed. For other inputs, imbalance is `(bid quantity - ask quantity) / (bid quantity + ask quantity)`. The engine signals Buy at or above the positive threshold and Sell at or below the negative threshold. All other inputs yield no action.

This deterministic toy strategy exercises the simulator pipeline. It reads only the best price level on each side.
