# Stage 11A concurrency exercises

The examples use C++20 `std::jthread`. Workers borrow objects whose lifetimes
extend past the join. The first exercise writes distinct result slots and
reads them after automatic joining. The unsafe shared-counter example
intentionally has undefined behavior. The final count can look correct
even when a data race occurs. Run it separately under ThreadSanitizer.
The corrected exercise uses a mutex and checks the final count in ten runs.

The producer-consumer exercise protects queue contents and closure with the
same mutex. A `unique_lock` lets a condition-variable wait release the lock
while blocked and reacquire it before rechecking the predicate. Predicate
waits also handle spurious wakeups. Closing the queue rejects new pushes,
wakes both kinds of waiter, and permits consumers to drain accepted items.
Latches establish full and empty conditions in the tests.
