# C++ HFT Trading System — Progress

Last updated December 2, 2026.

- Current stage — Stage 11 — Multithreading and SPSC Ring Buffers
- Last technically verified stage — Stage 11 — Multithreading and SPSC Ring Buffers
- Verification date — 2026-12-02
- Project 1 — Market Data Feed Handler & Limit Order Book — Functionally complete
- Next task — Stage 12 - Optimization and benchmarking (Milestone B), following the authoritative root README. Scope includes CPU pinning, preallocated memory pools, cache-friendly structures such as flat tick-indexed price levels, removing hot-path allocations, per-stage and end-to-end p50/p99/p99.9 latency, and single- versus three-threaded comparison. Profile first, change one thing at a time, report machine, compiler flags, and method, and document results that can be reproduced from a script.
- Milestone A — Complete.
- Stage 12 and Milestone B are pending.

## Stage 1 — Market message model

Implemented shared integer tick, quantity, identifier, sequence and timestamp types, order and event enums, execution reports, a monotonic clock, and message layout checks. Stage 1 polish added Release-safe checks and documented CANCEL and TRADE quantities.

The previous progress log records Debug and Release builds with 1/1 CTest passing in each and zero compiler warnings. It also records an intentional Release test failure that produced diagnostics and a nonzero exit before the check was restored. Stage 1 has documented verification.

## Stage 2 — Synthetic market data generator

Commit `f7c2c69` implemented a seeded, single-instrument generator with active order tracking and a headerless CSV writer and replay reader. Tests exercise 100,000 generated events, byte-identical seeded output, round-trip event equality, and invalid records. These tests were among the four reported passing in both configurations during the Stage 4 review. A separate Stage 2 build or review record was not identified.

## Stage 3 — Basic limit order book

Commit `f7c2c69` implemented bid and ask price levels, FIFO queues, an order ID index, and best-price, spread, and depth queries. The order book tests compare generated ADDs against a reference model. These tests were among the four reported passing in both configurations during the Stage 4 review. A separate Stage 3 build or review record was not identified.

## Stage 4 — Complete limit order book

Commit `54dfc7e` added MODIFY, CANCEL, and TRADE, including FIFO priority updates, partial fills, full removals, empty-level cleanup, rejection statuses, and an invariant checker. The prior review passed and reported fresh Debug and Release builds with 4/4 CTest tests passing in each. It also reported a passing 100,000-event mixed replay checked against a reference model. Cleanup of the reviewed artifacts was committed as `83e23a2`. Other legacy generated outputs remain tracked in the old build directories.

## Stage 5 — Feed handler and sequence validation

Approved rules for a new feed:

- Start at sequence 1. Decode one LF-terminated CSV message and validate its sequence before book dispatch.
- A repeat of the last successfully applied sequence is a duplicate. Lower sequences are out of order. Reject and count each while Valid. This does not detect historical duplicates.
- Reject and count the message that exposes a gap. Mark the feed Stale and freeze book and sequence updates. While Stale, reject well-formed messages before sequence classification. Recovery is deferred to Stage 6.
- Count and report malformed input in both health states. A malformed message changes neither health nor the book or sequence.
- Report the book's rejection result for an expected event that the book rejects, then mark the feed Stale without advancing.
- Accept the maximum sequence when expected and remain Valid. With no representable successor, the maximum repeats as a duplicate and smaller nonzero sequences are out of order.

The feed handler exposes book health, anomaly counters, the last applied sequence, and a read-only book view. If the book cannot allocate storage for an expected event, the handler returns an allocation failure and marks the feed Stale without advancing.

### Verification reproduced November 21, 2026

Fresh Debug and Release builds using the repository presets and GNU C++ 13.3.0 each passed 5/5 registered CTest tests with zero compiler warnings. The four existing tests independently reproduced the Stage 1 model checks, Stage 2 generator and CSV checks, Stage 3 ADD-only reference comparison, and Stage 4 mixed 100,000-event replay and invariant checks during this task.

The Stage 5 sequence-anomaly and allocation-rollback tests passed. The Stage 5 test covers consecutive dispatch of all four event types, gap, duplicate and reorder counters, observable Stale health and frozen book state, malformed messages in both health states, book rejection, and allocation-failure rollback for ADD and price-changing MODIFY. The README Stage 5 completion criteria are satisfied. The focused review of the test-only allocation replacements found no correction needed for the exercised paths.

A deliberately incorrect duplicate-count check failed in Release with CTest exit 8. After byte-for-byte source restoration and rebuild, the affected test passed with exit 0. A separate AddressSanitizer and UndefinedBehaviorSanitizer build passed all 5 registered tests without diagnostics with leak detection disabled.

### Remaining limitations

- `UINT64_MAX` acceptance and no-wrap behavior are tested directly in the validator. The raw feed test decodes the maximum and detects a gap on a fresh stream. Successful application of the maximum through the full feed has no end-to-end test.
- LeakSanitizer could not run in the verification environment. It reported a fatal error with a `ptrace` limitation when leak detection was enabled. Leak detection remains unverified.
- The 26 generated outputs already tracked under `build-debug/` and `build-release/` remain in Git. The Stage 5 verification builds added no tracked outputs.

Stage 5 received final review approval and was recorded as verified on 2026-11-21.

## Stage 6 — Snapshot and recovery

Snapshots are in-memory, and the caller supplies their provenance. The snapshot owns every resting order in priority order and carries the last applied sequence and the book's priority counter. Restoration rebuilds the price levels, aggregates, and order lookup index. The feed exports snapshots only while Valid. A gap freezes the live book and starts buffering. Recovery applies the trusted snapshot and contiguous buffered events to a temporary book before publishing the new book and advancing the sequence. Buffer, retry, overflow, conflict, and sequence exhaustion policies are documented in the market data module README.

### Automated checks on November 30, 2026

Fresh Debug and Release builds with GNU C++ 13.3.0 each passed 6/6 CTest targets with zero compiler warnings. The recovery target covers full snapshot restoration, validation and rollback, retained and reordered events, duplicate and conflicting messages, incomplete coverage, replay rejection, retries, overflow, allocation failures, and the maximum sequence boundary.

| Seed | Events | Dropped sequences | Snapshot sequence | Buffered events replayed | Compared at | Result |
| --- | ---: | --- | ---: | ---: | --- | --- |
| 7 | 100,000 | 20,001–20,003 | 20,005 | 38 | 20,043 and 100,000 | Full books equal |
| 42 | 100,000 | 73,000–73,006 | 73,008 | 38 | 73,046 and 100,000 | Full books equal |

Each comparison checked all orders and lookup entries, all levels and aggregates, FIFO order, the best prices, spread, last applied sequence, and book invariants. Both 100,000-event comparisons passed in Debug, Release, and the ASan/UBSan build.

The allocation-failure recovery tests passed, including failures during insertion of the gap-triggering event and application of an expected live event. Both cases rejected an insufficient snapshot, recovered from a snapshot covering the lost event, and matched the independent reference after buffered replay and subsequent live processing.

Changing the expected recovered sequence from 5 to 4 made the Release recovery test fail with CTest exit 8. The source was restored byte-for-byte and the rebuilt test passed with exit 0. During the final audit, inverting the nested allocation-failure scope check also failed with exit 8. After byte-for-byte restoration, the rebuilt Release suite passed 6/6. AddressSanitizer and UndefinedBehaviorSanitizer passed all 6 tests without diagnostics with leak detection disabled. LeakSanitizer reported its `ptrace` limitation when enabled, so leak verification remains pending.

Stage 6 received final review approval and was recorded as verified on 2026-11-30. All mandatory README Stage 6 completion criteria are satisfied. Project 1 is functionally complete. The 26 historical generated outputs under `build-debug/` and `build-release/` remain tracked. The Stage 6 verification builds added no tracked outputs.

## Stage 7 — Strategy engine

The strategy evaluates an explicit book update and returns BUY, SELL, or NO_ACTION. It reads the aggregate at each best price through two allocation-free book queries. The default maximum spread is 5 ticks, and the default imbalance threshold is 0.30. The constructor rejects non-positive spread limits and non-finite thresholds or thresholds outside (0, 1]. Spread limits and imbalance thresholds are inclusive. Spread is checked in integer ticks before subtraction can overflow, and quantities are widened before imbalance arithmetic.

### Automated checks on November 30, 2026

Fresh Debug and Release builds with GNU C++ 13.3.0 passed all 7 CTest targets with zero compiler warnings. The ASan/UBSan build also passed 7/7 with zero compiler warnings and no sanitizer diagnostics using leak detection disabled. The documented LeakSanitizer environment limitation still applies.

The strategy tests use hand-built books for buy, sell, and no-action cases. They cover empty and one-sided books, locked and crossed prices, spread and imbalance boundaries, extreme tick and quantity values, custom and invalid configurations, aggregation, repeatability, read-only evaluation, and an ADD, MODIFY, TRADE, and CANCEL sequence. Boundary inputs also cover zero quantities. The six existing Stage 1–6 targets passed in all three builds.

Changing the expected BUY signal for bid quantity 80, ask quantity 20, and a two-tick spread to SELL made the Release strategy test fail as intended with CTest exit 8. A byte comparison and matching SHA-256 confirmed byte-for-byte restoration. The rebuilt Release suite passed 7/7 with exit 0.

The imbalance calculation uses `double` and is subject to floating-point rounding near the configured thresholds.

Stage 7 received final manual review approval on 2026-11-30 and is verified and complete. The final source review found no blocking defects.

## Stage 8 — Risk Manager

The single-threaded, single-instrument pre-trade gate evaluates side, quantity, and integer tick price against the caller's signed position and current feed health. Its defaults are 100 units per order, 1,000 units of absolute projected position, and 10,000,000 tick-value units of projected exposure. The kill switch starts inactive. Evaluation returns one rejection reason and leaves the caller's position and book untouched.

The gate checks the kill switch first, then feed health, side, quantity, price, the quantity cap, projected-position arithmetic, the position limit, and the notional limit. It range-checks signed addition or subtraction before performing it. It checks the projected signed interval before taking the magnitude and uses division to enforce the exposure limit without multiplying. Outstanding orders, exposure reservations, and execution-driven position updates are deferred to later stages.

### Automated checks on December 2, 2026

Fresh Debug, Release, and ASan/UBSan builds in separate directories under `/tmp/hft-stage8-JC73A2` with GNU C++ 13.3.0 each passed 8/8 CTest targets with exit 0 and zero compiler warnings. The sanitizer run reported no diagnostics with leak detection disabled and UBSan configured to halt on errors. The prior LeakSanitizer `ptrace` limitation still applies, and leak verification remains pending.

All five mandatory checks are implemented and tested for approval and rejection. The risk target also covered invalid configuration and input, inclusive boundaries, precedence, repeatability, and extreme integer values. All seven Stage 1–7 regression targets passed in all three builds. The feed component test passed a real Valid feed's health to the gate and observed approval, injected a sequence gap and observed Stale rejection, then recovered from a trusted snapshot with buffered replay and observed approval again. The recovered book matched an independent full-feed reference.

Inverting the Stale-book approval check made the Release risk test fail at that check. The test executable exited 1 and CTest exited 8. Byte-for-byte restoration was verified with `cmp` (exit 0) and matching SHA-256 `e354ed314a4b07789ffb242a2a6f7fadc41dbbc5f8d5ff9f4fd10be3d323db92`. The rebuilt Release suite passed 8/8 with exit 0 and zero compiler warnings.

The final Codex source audit reported zero critical, major, or minor findings. The final manual source review found no blocking defects and approved Stage 8 on 2026-12-02. Stage 8 is verified and complete.

## Stage 9 — OMS and Execution Simulator

The OMS owns limit orders, assigns increasing instance-scoped IDs, and
validates execution reports against order state, quantity, price, and the
last accepted execution ID for that order. An accepted fill publishes order
quantities, execution average, position, and realized P&L together. The
deterministic gateway uses one budget per side and market-data observation.
Successful fills debit the simulated budget while the market book stays
untouched. Execution uses a simplified deterministic top-of-book model. The
single-threaded, single-instrument simulator excludes real exchange connectivity
and market impact simulation. Outstanding-order risk reservations remain deferred.

Order and position averages use six-decimal fixed-point accounting in tick
units. P&L uses the same precision in tick-value units. Rounding differences
can accumulate. Example F produces 4.000002 under
the documented rounding policy, against the exact mathematical result of 4.
Other hand-calculated examples match exactly. The pipeline README documents
the precision, overflow failure policy, and caller-supplied observation IDs.

### Automated checks on December 2, 2026

Fresh Debug, Release, and ASan/UBSan builds under `/tmp/hft-stage9-LplzR5`
passed 11/11 CTest targets each with exit 0 and zero compiler warnings.
All eight Stage 1–8 regression targets passed in all three configurations.
ASan/UBSan reported no diagnostics with leak detection disabled and UBSan
configured to halt on errors. Leak verification remains pending under the
documented LeakSanitizer `ptrace` limitation.

All eight legal lifecycle cases passed and all 22 illegal cases were rejected
correctly across the six states. Duplicate execution reports cannot double-count
fills. Tests also covered limits, ID exhaustion, allocation rollback, and atomic
accounting failure. The tests verified position tracking, weighted-average
execution prices, and realized and unrealized P&L against the documented long,
short, reversal, and fractional examples and the individual order average.
The gateway test verified deterministic top-of-book execution and observation-specific
liquidity budgets. It exercised risk approval, acknowledgement, partial fill, and
completion with recorded position and P&L. A Stale-book risk rejection left the
OMS without a new order. All mandatory Stage 9 completion criteria in the root
README are satisfied.

Both deliberate Release failures hit their intended checks. Changing the
illegal-transition expectation and changing the reversal P&L from +200 to
+201 each produced executable exit 1 and CTest exit 8. Both restored sources
matched byte-for-byte with `cmp` exit 0 and matching SHA-256 values.

- OMS test — `262cd77e05b429ae31e17e97413f11a29b45febcf9ce5c6cee23bd7b8d86f644`
- Position test — `c087e60d58f42b920e111d4b0a0b246fb4419032ab29ee11a0b40feb65772d4a`

The restored full Release suite passed 11/11 with exit 0. The 26 historical
build artifacts under `build-debug/` and `build-release/` remain tracked.

The final production source review found no blocking defects. Stage 9 received
final manual approval on 2026-12-02 and is verified and complete.

## Stage 10 — Single-threaded Pipeline Integration

Baseline commit `784978e` was verified on local and remote `main` before
implementation. `TradingPipeline` processes raw synthetic or replay input
through the feed, strategy, risk, OMS, and gateway. Execution reports feed
back once into the OMS, and the next proposal uses the resulting actual
position. A proposal defaults to 10 units at the opposite best quote,
with one immediate execution attempt and cancellation of the remainder.
The integer midpoint of available Valid quotes supplies the mark.
Unrealized and total P&L are unavailable without a usable mark. The
six-decimal accounting limitations carry forward.

Recovery reuses the feed's snapshot and buffered replay. Stale input and
recovery replay suppress strategy evaluation. A separate risk diagnostic
checks a proposal against the real Stale state with no submission. Tests
verified failed recovery preserves the book, IDs, position, and realized P&L,
and valid recovery resumes trading on the next live event.

### Automated checks on December 2, 2026

Fresh Debug, Release, and ASan/UBSan builds under `/tmp/hft-stage10-MoQztR`
passed 13/13 each with exit 0 and zero compiler warnings. All 11 Stage 1–9
targets passed in each configuration. ASan/UBSan reported no diagnostics
with leak detection disabled. Leak verification remains pending under
the documented LeakSanitizer `ptrace` limitation.

The new integration targets checked BUY, SELL, NO_ACTION, all five risk
checks, position feedback, partial fills with remainder cancellation,
message anomalies, kill switch, Stale risk rejection, snapshot recovery,
book isolation, arithmetic failure, ID exhaustion, and allocation rollback.
The hand-calculated trade sequence ended at position +3 with −1 realized,
−3 unrealized, and −4 total tick-value units. Both 100,000-event workloads
(seeds 7 and 42) produced byte-identical correctness traces across two runs
per seed, with 391 and 312 submissions respectively. The CLI also replayed
a raw file with an unterminated record and counted the malformed input.

The Release position and Stale-risk sabotage tests failed at the intended
checks with executable exit 1 and CTest exit 8 each. Both restored sources
passed `cmp` with exit 0 and matching SHA-256 values.

- End-to-end test — `f14452dc88f1785a88fbfc156e8d4540d010257ca25706717160f52280ef9744`
- Failure-scenarios test — `48c67e0192e534bf7e2272d2145f13507d61a76a92ff119fcbe6f6bdd36c41ff`

The rebuilt full Release suite passed 13/13 with exit 0. No new build
artifacts were tracked.

### Milestone A measurement

Three optimized Release runs with seed 7 used 100,000 messages and yielded
391 latency samples and 391 fills each. Median tick-to-OMS-submission
latency was 380 ns in each run. Overall throughput ranged from 3.10 to 3.62
million events per second, including execution feedback. Machine details,
the per-run measurements, limitations, and reproduction commands are in
[the Stage 10 baseline](docs/stage10-baseline.md).

### Final Stage 10 audit on December 2, 2026

Measurement mode now reports zero-sample runs as invalid and returns exit 1.
The CLI regression test reproduced the old success exit before passing
against the fix. Pipeline and feed statistics saturate at `UINT64_MAX`,
including executed quantity and the combined fill count. Tests cover exact
bounds, repeated increments at the maximum, and quantity additions that
would overflow.

Fresh Debug, Release, and ASan/UBSan builds under
`/tmp/hft-stage10-audit-40vzX9` passed 14/14 targets each with zero compiler
warnings. All 11 Stage 1–9 regression targets passed in each build.
ASan/UBSan reported no diagnostics with leak detection disabled.
Both deliberate Release sabotage tests again failed at the intended checks
with executable exit 1 and CTest exit 8. The restored sources passed `cmp`
with exit 0 and matching SHA-256 values. The full restored Release suite
passed 14/14 with exit 0.

- End-to-end test — `c08db1127f730e4dcf52a6290b4e10d8ececf0e5fa19b7e36ff268fd8a20604c`
- Failure-scenarios test — `48c67e0192e534bf7e2272d2145f13507d61a76a92ff119fcbe6f6bdd36c41ff`

The two 100,000-event replay traces for each of seeds 7 and 42 matched
each other and the historical reference byte-for-byte. The audit confirmed that failed execution leaves an order either
cancelled or tracked as unresolved with further submission blocked, and
that feed recovery cannot generate orders from buffered messages.

### Final Milestone A baseline

Each run processed 100,000 events with 391 successful order submissions,
391 fills, and 391 latency samples.

| Run | Events/s | Median tick-to-OMS-submission latency |
| ---: | ---: | ---: |
| 1 | 1,681,553 | 666 ns |
| 2 | 3,131,363 | 381 ns |
| 3 | 3,326,376 | 381 ns |

[The baseline record](docs/stage10-baseline.md) preserves the historical and
final measurements, machine details, reproduction commands, and measurement
limitations. Six-decimal accounting precision still applies. Outstanding-order
risk reservations remain deferred. Leak verification remains pending under the
documented LeakSanitizer `ptrace` limitation.

All mandatory root README Stage 10 completion criteria are satisfied. The
end-to-end tests passed, the gap and recovery tests verified Stale risk
rejection and resumed trading, and the Release baseline was measured.
Final manual approval was recorded on 2026-12-02. Stage 10 is verified and
complete, and Milestone A is complete.

## Stage 11 — Multithreading and SPSC Ring Buffers

Stage 10 commit `ed5a16d` was present on local and GitHub `main` with a
clean working tree. Milestone A was complete and all 14 Stage 10 baseline
Release tests passed before implementation.

Stage 11A added standalone C++20 exercises for thread lifetime,
mutex-protected shared state, condition-variable waits, and producer-consumer
communication. The intentional unsafe exercise produced a real ThreadSanitizer
data race diagnostic and exited 66. The safe exercises completed with no
diagnostics. Stage 11A implementation and technical verification are complete.
The personal explanation and understanding check is deferred to the study phase.

Stage 11B connected three workers with bounded mutex queues. The market
worker owns the feed and book, strategy and risk use copied book levels
and authoritative feedback, and execution owns the OMS and accounting.
Each feedback message completes before the next risk evaluation. The
mutex backend passed its Debug, Release, ASan/UBSan, and ThreadSanitizer
gates before implementation of Stage 11C. Stage 11B is verified and complete.

Stage 11C added a fixed-capacity, preallocated SPSC ring with acquire/release
publication and separate 64-byte-aligned cursors. The pipeline retains both
backends and uses blocking close-aware channel coordination. The Stage 10
mode remains the measurement default. Stage 11C is verified and complete.

[Concurrency design](docs/stage11-concurrency.md) documents ownership,
memory ordering, backpressure, shutdown, and remaining limitations.
[Stage 11 verification](docs/stage11-verification.md) records the commands,
baseline and full-trace comparisons, and sanitizer evidence.

Final Debug, Release, and ASan/UBSan suites passed 24/24 with exit 0 and
zero compiler warnings. All 14 Stage 1–10 regression targets passed. The
24 safe CTest commands completed without ThreadSanitizer diagnostics,
including full 100,000-event replay comparisons and 2,000,000 successful
SPSC stress transfers. The audit counted successful workloads separately
from intermittent initialization failures. GDB captured one silent SIGSEGV
before `main` in ThreadSanitizer allocator initialization. Earlier untraced
crashes remain individually unclassified.
ASan/UBSan ran with leak detection disabled under the documented
LeakSanitizer `ptrace` limitation.

Both threaded backends matched the Stage 10 full traces and final books
at capacities 1, 2, and 32 for seeds 7 and 42. The three-way CLI traces
also matched the archived Stage 10 hashes. Normal SPSC tests transferred
12,000,000 items with no loss, duplication, reordering, or corruption.
All three deliberate Release changes failed at the intended check with
executable exit 1 and CTest exit 8. Restorations matched byte-for-byte
and by SHA-256. The restored Release suite passed 24/24 with exit 0.

The final concurrency audit found no code defects requiring changes.
The host's 64-bit atomic indices reported `is_lock_free() == true`.
The SPSC channel uses mutexes and condition variables, so the complete
trading pipeline is not lock-free. Stop-and-wait execution feedback limits
concurrency. No threaded performance improvement has been established.
The existing six-decimal accounting and single-instrument simulated
top-of-book execution limitations still apply, including deferred
outstanding-order risk reservations.

Stages 11A, 11B, and 11C received final technical approval on 2026-12-02.
All mandatory Stage 11 technical completion criteria are satisfied.
Personal understanding checks remain deferred to the study phase.
Milestone A remains complete. Stage 12 and Milestone B remain pending.
