# Stage 11 verification

The baseline is Stage 10 commit `ed5a16d`. Local and GitHub `main` pointed
to that commit and the working tree was clean before implementation.
Milestone A was approved. All 14 existing Release CTest targets passed.
The Stage 10 trace references for seeds 7 and 42 were preserved and
compared by byte equality during Stage 11 development.

## Stage 11A

The three safe standalone Release exercises passed. GCC 13.3.0 also
built all four exercises under ThreadSanitizer with zero compiler warnings.
The unsafe executable is intentionally excluded from CTest. The actual
sanitizer run exited 66 with this diagnostic:

```text
WARNING: ThreadSanitizer: data race
  Read of size 4 ... by thread T2
  Previous write of size 4 ... by thread T1
SUMMARY: ThreadSanitizer: data race .../exercises/concurrency/data_race_unsafe.cpp:12 in operator()
```

The fixed counter executable checked ten runs, each with 20,000 increments.
It exited 0 without a sanitizer diagnostic. The automatic join and
producer-consumer exercises also exited 0 without diagnostics. The
producer-consumer exercise verified 10,000 FIFO items and closure while
a producer and a consumer were waiting.

On this host GCC ThreadSanitizer occasionally fails at startup with
`FATAL: ThreadSanitizer: unexpected memory mapping`. Both PIE and non-PIE
probes reproduced the error, and both also produced real diagnostics when
they ran successfully. Verification used separate non-PIE binaries and
retained each attempt's output under `/tmp/hft-stage11-lPVabf`.
Only successful instrumented executions count as passes. The unsafe run
had to contain the actual race report as well as the expected nonzero
exit. The personal understanding check remains deferred.

```bash
cmake -S . -B /tmp/hft-stage11-lPVabf/tsan-a -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=thread -g -O1 -fno-omit-frame-pointer -fno-pie" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread -no-pie"
cmake --build /tmp/hft-stage11-lPVabf/tsan-a --target \
  jthread_example data_race_fixed data_race_unsafe producer_consumer --parallel 4
TSAN_OPTIONS=halt_on_error=1 /tmp/hft-stage11-lPVabf/tsan-a/exercises/concurrency/data_race_unsafe
```

Canonical output logs include `data_race_unsafe.tsan.log`,
`data_race_fixed.tsan.log`, and `producer_consumer.tsan.log`. The safe
executables produced empty output on passing runs.

## Stage 11B checkpoint

Before adding SPSC, Debug, Release, and ASan/UBSan each passed all 20
registered tests. The isolated mutex queue, full mutex pipeline comparison,
and threaded failure scenarios also passed under ThreadSanitizer. The
mutex pipeline repeated each 100,000-event seed at capacities 1, 2, and 32.
Every full trace and final order book matched the single-threaded
reference. The single-threaded CLI output also matched the historical
Stage 10 trace hashes after the shared-stage refactor.

Initial comparison failures were in the tests. The reference formatter
could evaluate P&L before processing the event due to argument evaluation
order, and the position-limit test expected one rejection in a sequence
with two over-limit proposals. The fixed tests process the event before
capturing P&L and check both rejections. The corrected Stage 11B gate
passed before the SPSC backend was added.

The bounded queue transferred 10,000 ordered items at each of capacities
1, 2, and 64. Tests covered close with a full or empty channel, and the
integration tests injected an exception at each of the three startup
positions plus a market-worker processing exception.

## Stage 11C replay reference

The final integration suite runs both threaded backends against the Stage 10
reference for each seed at queue capacities 1, 2, and 32. It compares the
complete trace and the final snapshot, including book priority. The Release
CLI was also run on all three backends at capacity 2 for the threaded modes.
The trace files and printed summaries matched byte-for-byte. A small
CSV replay with an invalid record produced matching summaries as well.

| Seed | Events | Submissions | Fills | Final position | Trace SHA-256 |
| ---: | ---: | ---: | ---: | ---: | --- |
| 7 | 100,000 | 391 | 391 | +6 | `256d572494c326169f4e20bdbab1ea1dbae30d9476246650b0e9a7e4221ff116` |
| 42 | 100,000 | 312 | 312 | −48 | `6a1c771114ddab5ba78c3f35ada2c9313c9ebfc4832f6d5ebb30fd1ced965640` |

Both threaded backends also compare the full failure-case traces and final
snapshots against Stage 10. These tests cover a gap, diagnostic Stale risk
rejection, rejected and successful snapshot recovery, resumption on live
input, position feedback, bounded queues, orderly shutdown, and injected
worker and startup failures.

The simulator uses the same single-instrument and six-decimal accounting
model. Outstanding-order risk reservations and Milestone B performance
measurements remain deferred. Leak verification remains pending under the
previously documented LeakSanitizer `ptrace` limitation.

## SPSC concurrency stress

The three normal runs transferred 1,000,000 items at capacity 1,
1,000,000 at capacity 2, and 10,000,000 at capacity 64. All 12,000,000
items arrived in order and passed payload integrity checks. The test
forces a full producer-first start at capacities 1 and 64 and an
empty consumer-first start at capacity 2. The loops repeatedly wrap
and report full and empty retries. In the first Release suite the
capacity-64 run recorded 329,742 full retries and 297,940 empty
retries.

The ThreadSanitizer stress invocation used capacities 1 and 2 with
1,000,000 items each. Both completed without diagnostics. The final
ThreadSanitizer verification executed all 24 safe CTest commands,
using `--sanitizer` for the SPSC stress executable. Both pipeline
backends ran the full replay workloads. The unsafe exercise was
invoked separately and again reported a race with exit 66.

Attempts that printed an address-space mapping error or terminated with
a silent SIGSEGV were retained and excluded from the completed-run results.
The original silent attempts had no instrumentation to establish their
execution phase. The final audit below records a reproduced stack trace
and separately tracks whether each rerun entered its workload.
There were no sanitizer diagnostics in the successful safe runs.
The retained verification archive includes the command runners and
logs for the final attempts.

## Reproduce final verification

The builds below used GCC 13.3.0 with C++20. The final build directories
were `debug`, `release`, `sanitized`, and `tsan` under
`/tmp/hft-stage11-lPVabf`.

```bash
root=/tmp/hft-stage11-lPVabf
cmake -S . -B "$root/debug" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$root/debug" --clean-first --parallel 2
ctest --test-dir "$root/debug" --output-on-failure --timeout 180
cmake -S . -B "$root/release" -DCMAKE_BUILD_TYPE=Release
cmake --build "$root/release" --clean-first --parallel 2
ctest --test-dir "$root/release" --output-on-failure --timeout 180

cmake -S . -B "$root/sanitized" -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build "$root/sanitized" --clean-first --parallel 2
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir "$root/sanitized" --output-on-failure --timeout 300

cmake -S . -B "$root/tsan" -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=thread -g -O1 -fno-omit-frame-pointer -fno-pie" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread -no-pie"
cmake --build "$root/tsan" --clean-first --parallel 2
ctest --test-dir "$root/tsan" --show-only=json-v1 > "$root/tsan-ctest-commands.json"
TSAN_OPTIONS=halt_on_error=1 timeout 300 "$root/tsan/integration-tests/test_threaded_pipeline"
TSAN_OPTIONS=halt_on_error=1 timeout 300 "$root/tsan/integration-tests/test_threaded_pipeline" spsc
TSAN_OPTIONS=halt_on_error=1 timeout 300 "$root/tsan/low-latency-tick-to-trade/test_spsc_stress" --sanitizer
TSAN_OPTIONS=halt_on_error=1 timeout 300 "$root/tsan/exercises/concurrency/data_race_unsafe"
```

The verification runner invokes the CTest commands individually under
ThreadSanitizer so that known runtime startup failures can be distinguished
from tests that complete. It retains unsuccessful attempts and rejects
unexpected exit codes or actual sanitizer reports in a safe executable.

## Release sabotage and restoration

The deliberate changes were isolated to test expectations. Each test
executable exited 1 and each focused CTest run exited 8 at the intended
check. Every source was restored with `cmp` exit 0 and matching SHA-256.

| Check | Restored SHA-256 |
| --- | --- |
| Producer-consumer FIFO expected item | `ee8400d160e9c250747a651e28dc010a6e1d0f07cc900d8e3d00c70c21e3c399` |
| Threaded final position after recovery | `27a007f3de6df1494d05eea75feb529da0f119ce682f0cfd38a1b07772d647c6` |
| SPSC stress expected sequence | `a6adc8ef41d49c42213e42d816b1fb26cfbabf5894b8b06835d82bbcc7d668b4` |

A separate Stage 11B-only position sabotage was also performed before
integrating SPSC. It failed at the expected check and its source was
restored before subsequent edits added backend selection.

## Final results

| Configuration | Result | Compiler warnings |
| --- | --- | ---: |
| Debug | 24/24 CTest targets, exit 0 | 0 |
| Release | 24/24 CTest targets, exit 0 | 0 |
| ASan/UBSan | 24/24 CTest targets, exit 0 | 0 |
| ThreadSanitizer | 24/24 safe test commands, exit 0 for each valid run | 0 |
| Release after sabotage restoration | 24/24 CTest targets, exit 0 | 0 |

The SPSC unit tests reuse the tracked `test_spsc.cpp` placeholder. After
moving the unchanged test body to that path, the affected executable
was rebuilt and passed directly in all four configurations. The test
and executable names stayed the same.

### Root README criteria

- Stage 11A has executable standalone exercises, an actual ThreadSanitizer
  race report, and a mutex-corrected version that passes. The personal
  explanation and understanding check is deferred to study.
- Stage 11B has three workers, bounded queue-based execution feedback, exact
  order, position, and P&L equivalence on both workloads, and successful
  ThreadSanitizer runs for the safe mutex pipeline.
- Stage 11C has fixed-capacity preallocated storage, acquire/release
  synchronization, aligned indices, wraparound and backpressure coverage,
  12 million checked transfers in the normal stress test, and exact
  equivalence with Stage 10 and the mutex backend. Both SPSC pipeline
  and stress tests completed under ThreadSanitizer.

Stage 10 remains the last manually verified stage. Stage 11 awaits manual
approval. Stage 12 and Milestone B remain pending.

## Final concurrency audit on December 2, 2026

The audit checked the working tree against baseline `ed5a16d` and reused
the same verified production and test binaries. No code fixes were
required.

| Area | Finding |
| --- | --- |
| Acquire/release and lifetime | The producer constructs the payload before releasing the head. The consumer acquires the head before moving and retiring the item, then releases the tail. The producer acquires the tail before reusing the slot. Only the cursor owner uses relaxed reads of its cursor. |
| Lost wakeups and closure | Predicate waits use the channel mutex. Publication and close are ordered under that mutex. The consumer retires the slot before taking the mutex to notify the producer, so the producer either sees space or receives the notification after entering its wait. Close wakes both waiters and readers drain published items. |
| Failure and partial startup | The first exception is stored under a mutex also used to serialize order submission. The failure handler releases that mutex before closing the queues. Closing wakes blocked workers. Every started worker is joined before the exception is rethrown. |
| Ownership and feedback | Threads exchange owned observations and check completion correlation before accepting updates. Only the execution worker mutates the OMS. Strategy consumes each authoritative position update before the next evaluation. The controller only reads mutable worker results after joining. |
| Deterministic equivalence | Both threaded backends compare full per-event traces and final order-book snapshots with the Stage 10 reference for seeds 7 and 42 at capacities 1, 2, and 32. Control and failure scenario comparisons also cover stale risk, recovery, and shutdown. |

The debugger was blocked by the sandbox's `ptrace` restriction. An
authorized GDB run outside the sandbox kept address randomization enabled
and set a breakpoint at `main` on the existing non-PIE instrumented
`test_bounded_queue` binary. On attempt 7 the inferior received SIGSEGV
before that breakpoint. The stack ran through
`__sanitizer::internal_mmap`, `ReservedAddressRange::Init`,
`__tsan::InitializeAllocator`, `__tsan::Initialize`, and the dynamic
loader's `_dl_init`. This reproduced silent crash occurred during
sanitizer initialization, before the test workload. The previous
untraced silent failures cannot individually be assigned that backtrace.

The follow-up runner retained every attempted process exit, stdout and
stderr. An audit-only glibc interposer printed a marker at entry to
`main` and a second marker with the return status. It did not modify the
repository or the workload. The CMake zero-sample regression verified
its nested child exit and output. A separate instrumented invocation
checked the child's own entry and return markers and all three expected
invalid measurement records. A crash after a workload entry marker,
an unexplained exit, or an unexpected sanitizer diagnostic did not
qualify for retry or success.

The host probe reported `sizeof(size_t)=8`, 64-byte alignment,
`is_lock_free=true`, and `is_always_lock_free=true`. The complete
pipeline is not lock-free because the SPSC channel coordinates waits and
closure with mutexes and condition variables.

| TSan suite attempt outcome | Count |
| --- | ---: |
| Safe workload completed | 24 |
| Explicit address-space mapping failure before workload entry | 32 |
| SIGSEGV without a workload entry marker | 2 |
| Unexpected failure after workload entry | 0 |

The table counts only attempts to run the 24-command suite. Both
100,000-event threaded equivalence tests entered and returned from
`main` with exit 0. The stress command checked 1,000,000 ordered payloads
at each of capacities 1 and 2 under TSan. No safe completion reported
a sanitizer diagnostic. The separate zero-sample child returned 1 as
required. The separate unsafe run entered `main`, reported the expected
data race, and exited 66. Its first attempt failed the mapping check
before entering the workload.

The root README's technical criteria for Stages 11A, 11B, and 11C are
supported by the race and corrected exercises, the exact three-way trace
and final-book comparisons, and the SPSC alignment, wraparound,
backpressure, and multi-million-item stress checks. The personal Stage
11A explanation and understanding check remains pending for the study
phase. Stage 10 remains the last manually verified stage.

Final regression reruns passed 24/24 in Debug, Release, and ASan/UBSan
with exit 0. The verified build logs have zero compiler warnings.
ASan/UBSan reported no diagnostics with leak detection disabled and
UBSan configured to halt on errors. The documented LeakSanitizer
`ptrace` limitation still applies. These reruns preserve the earlier
sabotage restoration evidence. The original verification logs and
the audit's debugger and workload-attempt records are available on the
private Stage 11 diff Page.
