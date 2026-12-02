# Stage 10 single-threaded simulator baseline

Both measurement sets were collected December 2, 2026, on an Intel Core i7-5600U at 2.60 GHz, x86-64,
with four logical CPUs visible. The environment was Ubuntu 24.04.5 LTS under
WSL2, kernel `6.18.58.1-microsoft-standard-WSL2`. The compiler was GCC
13.3.0. The executable and pipeline libraries used
`-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -Wconversion`.

## Workload

Each run used the same 100,000 pre-encoded synthetic messages from seed 7.
The generator used a 10,000-tick center, a 100-tick half-band, and a
100-unit quantity cap. The strategy used a five-tick maximum spread and a
0.30 imbalance threshold. The proposal size was 10 units, priced at the
opposite best quote. Risk retained its defaults of 100 units per order,
1,000 units of absolute position, and 10,000,000 tick-value units of notional
exposure. The kill switch started inactive. All runs used immediate execution
and cancellation of any remainder.

## Measurement method

`std::chrono::steady_clock` samples elapsed time at raw-message entry to
`TradingPipeline::process` and immediately after successful OMS submission.
The interval includes decode, sequence validation, book update, strategy,
risk, and OMS insertion. Gateway reports and position feedback occur after
that latency endpoint. The overall processing loop includes those operations,
per-message clock reads, and writing samples to preallocated storage.

The workload was generated before measurement. The program performed one
separate warm-up on a fresh pipeline, then used a fresh pipeline for each
of three measured runs. Loading, generation, trace formatting, file I/O,
console output, and sample sorting took place outside timed loops.

## Historical measurements before the final audit fixes

| Run | Events | Submissions | Fills | Latency samples | Processing time (ms) | Events/s | Min (ns) | Mean (ns) | Median (ns) | Max (ns) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 100,000 | 391 | 391 | 391 | 32.237 | 3,101,997.140 | 190 | 418.770 | 380 | 7,607 |
| 2 | 100,000 | 391 | 391 | 391 | 27.601 | 3,623,102.029 | 190 | 435.097 | 380 | 17,020 |
| 3 | 100,000 | 391 | 391 | 391 | 28.828 | 3,468,821.813 | 190 | 457.913 | 380 | 15,310 |

Each run yielded 214 partial fills with remainder cancellation, 177 full
fills, and 2,620 executed units. There were zero internal failures or
unresolved orders. A back-to-back clock-read calibration over 100,000 pairs
reported a 24.732 ns mean observed interval, with 0 ns minimum and median
and 33,470 ns maximum. A zero interval means consecutive reads returned
the same timestamp. Samples are reported as observed without overhead
subtraction. WSL2 scheduling, clock granularity, CPU frequency, and the
small fraction of events that generated orders affect these results. This
measurement covers in-process simulator submission on the stated host.

## Final audit measurements

After the zero-sample and saturating-counter fixes, all three optimized runs
used the same workload and method. Each produced 214 partial fills with
cancellation, 177 full fills, and 2,620 executed units. There were no internal
failures or unresolved orders.

| Run | Events | Submissions | Fills | Latency samples | Processing time (ms) | Events/s | Min (ns) | Mean (ns) | Median (ns) | Max (ns) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 100,000 | 391 | 391 | 391 | 59.469 | 1,681,552.696 | 285 | 902.542 | 666 | 38,279 |
| 2 | 100,000 | 391 | 391 | 391 | 31.935 | 3,131,362.831 | 190 | 482.391 | 381 | 14,474 |
| 3 | 100,000 | 391 | 391 | 391 | 30.063 | 3,326,376.217 | 190 | 486.322 | 381 | 16,568 |

The audit's 100,000 clock-read pairs produced a 28.750 ns mean observed
interval, 0 ns minimum and median, and 37,803 ns maximum. The run-to-run
variation is reported as measured. These observations do not isolate the
cost of the counter policy from host scheduling or CPU frequency changes.
A measured run with zero successful submissions is invalid, reports latency
as unavailable, and causes the command to exit with status 1.

## Reproduce

```bash
cmake -S . -B /tmp/hft-stage10-baseline-release -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/hft-stage10-baseline-release --parallel
ctest --test-dir /tmp/hft-stage10-baseline-release --output-on-failure
/tmp/hft-stage10-baseline-release/low-latency-tick-to-trade/trading_sim --seed 7 --events 100000 --order-quantity 10 --measure
```

## Deterministic correctness reference

`test_end_to_end` generates each workload once and compares every event
record and the final summary between two fresh pipelines. The second run
collects optional timing to verify that timing does not enter the trace.
Independent CLI runs without measurement also produced identical trace
files for each seed.

| Seed | Events per run | Submissions | Partial fills | Full fills | Executed units | Final position | CLI trace SHA-256 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 7 | 100,000 | 391 | 214 | 177 | 2,620 | +6 | `256d572494c326169f4e20bdbab1ea1dbae30d9476246650b0e9a7e4221ff116` |
| 42 | 100,000 | 312 | 138 | 174 | 2,304 | −48 | `6a1c771114ddab5ba78c3f35ada2c9313c9ebfc4832f6d5ebb30fd1ced965640` |

```bash
sim=/tmp/hft-stage10-baseline-release/low-latency-tick-to-trade/trading_sim
for seed in 7 42; do
  "$sim" --seed "$seed" --events 100000 --order-quantity 10 --trace "/tmp/hft-stage10-$seed-a.trace"
  "$sim" --seed "$seed" --events 100000 --order-quantity 10 --trace "/tmp/hft-stage10-$seed-b.trace"
  cmp "/tmp/hft-stage10-$seed-a.trace" "/tmp/hft-stage10-$seed-b.trace"
  sha256sum "/tmp/hft-stage10-$seed-a.trace" "/tmp/hft-stage10-$seed-b.trace"
done
```

The seed 7 run finished without a valid midpoint, so its unrealized and
total P&L were unavailable. Seed 42 finished at a 9,999-tick mark with
realized P&L of 20,411.002790, unrealized P&L of −2.000064, and total P&L of
20,409.002726 tick-value units.

The final audit repeated both CLI comparisons. Each seed matched between
repeats and matched its historical trace byte-for-byte.
