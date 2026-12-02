# Stage 11 concurrency design

## Standalone exercises

The exercises in `exercises/concurrency` demonstrate lifetime, shared
mutable state, predicate waits, and queue closure without trading objects.
The unsafe counter deliberately races. Its sanitizer diagnostic, rather than
the final count, establishes the race. The mutex-protected example checks
ten independent runs. The personal explanation and understanding check is
deferred to the study phase.

## Three-worker trading pipeline

```text
                      owned market observations
Market data worker  ------------------------------>  Strategy and risk worker
  feed, sequences,                                    strategy, risk,
  order book, recovery                                feedback position
                                                            |       ^
                                              order request |       | completion
                                                            v       |
                                                     Execution worker
                                                       OMS, gateway,
                                                       position and P&L
```

The controller supplies an immutable input span and joins all three workers
before reading the final result. Market observations copy just the health
and best bid and ask levels. An ordered input variant also carries trusted
snapshots, kill-switch changes, and explicit risk probes. The market worker
applies recovery before publishing its observation. Snapshot replay stays
inside the feed and does not produce retrospective orders.

The strategy worker sends one request per observation, with an optional
approved order and a correlation index. The execution worker replies with
the result, authoritative position and accounting mark, and any unresolved
order. Each completion arrives before the strategy worker evaluates the next
observation. Only the execution worker owns the OMS and gateway. The strategy
worker's position is a private copy received through the completion channel.
Stop-and-wait feedback favors deterministic correctness over overlap.

The shared decision, execution, and marking routines live in
`low-latency-tick-to-trade/src/pipeline_stages.hpp`. Stage 10 calls them
synchronously, and Stage 11 assigns each operation to its owning worker.
The gateway accepts an additional overload that takes copied best levels.
Its order-book overload still supports existing callers.

Three bounded channels carry observations, requests, and feedback. The
mutex backend waits on predicates for capacity, pending work, or closure.
Closure rejects new pushes and wakes all waiters. A reader drains accepted
items before seeing end-of-input. On normal completion each sender closes its
own channel after its final send.

Any failed startup or worker exception records the first exception and closes
all channels to wake workers. Failure publication and fresh order submission
are serialized. Any remaining work after a fatal failure is abandoned and
the exception is rethrown after all started workers join. Fault-injection
callbacks run on the controller or market worker as specified by the API.
The controller owns objects for the entire lifetime of borrowed worker
references.

## SPSC channel and ring

Each channel has one producer for payload publication and one consumer for
payload retirement. Queue closure is a separate control operation and can
be requested by any worker after a fatal exception. Both backends use the
same worker function, request and response types, and completion protocol.

The SPSC ring stores `capacity + 1` optional slots. The public capacity is
the usable count and can be any positive value that fits preallocated
storage. One reserved slot distinguishes full from empty. Each index wraps
at the slot count, so it never relies on overflow or a power of two.
The element type must be nothrow move constructible and destructible.
The producer constructs a payload only after confirming space. The consumer
moves the payload out and destroys the slot's object before releasing the
slot. Elements that allocate internally retain their own allocation
behavior. The ring itself allocates storage during construction.

- The producer owns the head and loads it relaxed. Its acquire load of the
  tail observes the consumer's release before reusing a slot.
- The consumer owns the tail and loads it relaxed. Its acquire load of the
  head observes the producer's release before reading the payload.
- The producer publishes the new head with release after construction.
  The consumer publishes the new tail with release after retiring the payload.

The index holders are independently aligned to a documented 64-byte
fallback. Compile-time checks cover alignment of each holder and the ring.
The type exposes whether its index atomics are always lock-free on the
target implementation. Other cache-line sizes and hardware are possible.

The blocking channel uses condition variables outside the ring. A mutex
orders queue closure against publication and protects the predicate-wait
handshake. The reader retires a payload outside that mutex, then takes the
mutex while notifying a writer. This lets the writer either see space
before waiting or receive the notification after entering the wait. Empty
or full states park a worker, and closure wakes both sides. Accepted items
drain on normal closure. The end-to-end pipeline has blocking coordination
and a stop-and-wait feedback path.

Threaded mode currently retains both the input and per-event structured
results in memory. No threaded speedup is asserted. The Stage 10 measurement
mode stays single-threaded. Stage 12 and Milestone B remain pending.


### Final audit of the host atomics

On x86-64 WSL2 with GCC 13.3.0, a runtime probe of a 64-byte-aligned
`std::atomic<std::size_t>` reported `is_lock_free() == true`. The ring's
compile-time `indices_always_lock_free` property was also true. The index
type was 8 bytes on this host. The surrounding SPSC channel uses a mutex
and condition variables for publication, backpressure, and closure.
The complete pipeline is not lock-free.
