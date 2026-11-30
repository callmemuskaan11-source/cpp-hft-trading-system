# Market data feed handler

## Snapshot and recovery

`FeedHandler::snapshot()` returns an owning, in-memory snapshot when the feed is Valid. The snapshot contains the last applied sequence, the priority counter, and each resting order's ID, side, tick price, remaining quantity, and priority. Orders are stored in increasing priority, which preserves the FIFO queue at every level. Restoration rebuilds price levels, aggregate quantities, and the order lookup index through the existing ADD path. `LimitOrderBook::snapshot(sequence)` is a standalone value export. The caller supplies the sequence and must independently establish freshness.

At a sequence gap the feed becomes Stale and retains the triggering event. The live book and last applied sequence stay frozen. Supply `FeedHandler::recover(snapshot)` with a trusted snapshot from the same simulated exchange stream. Recovery loads a temporary book, skips buffered events covered by the snapshot, and applies the remaining events in contiguous sequence order. After successful replay, it replaces the live book, advances the sequence, clears the buffer, and marks the feed Valid. Successful replacement invalidates previously borrowed order or level views.

| Situation | Policy |
| --- | --- |
| Identical buffered event | Keep one copy and return `BufferDuplicate`. Compare decoded fields, including timestamp. |
| Different decoded events at the same sequence | Return `BufferConflict`. Require a snapshot covering that sequence before recovery. |
| Out-of-order buffered event | Store by sequence and replay in sequence order. Ignore entries at or below the last applied sequence. A retained event returns `Stale`. |
| Snapshot older than the last applied sequence | Return `SnapshotTooOld`. |
| Snapshot stops before the detected gap is covered | Require a snapshot through at least the sequence immediately before the gap-triggering event. This policy applies even if the originally missing messages arrive late. |
| Expected live event rejected by the book or lost to an allocation failure | Require a snapshot covering that event. |
| Missing or rejected event during replay | Leave the live book, last applied sequence, and buffer intact. Retry with additional messages to complete the buffered sequence or a snapshot covering the failed range. |
| Buffer reaches capacity | Retain existing entries, drop new distinct entries, and require a snapshot through the highest discarded sequence. The default capacity is 4,096 distinct events and is configurable at construction. A capacity of zero requires snapshots to cover every dropped event. |
| Buffer insertion allocation failure | Report `AllocationFailure` and require a snapshot through the lost event's sequence. |
| Snapshot validation or recovery allocation failure | Keep the feed Stale with its previous book, sequence, and buffer intact. |
| Repeated recovery | Failed attempts may be retried. Recovery on a Valid feed returns `AlreadyValid`. |
| Sequence reaches UINT64_MAX | Recovery and live processing can reach the maximum. The feed remains Valid without an expected successor. A repeat of the maximum is a duplicate and smaller nonzero sequences are out of order. |

While Stale, malformed input still increments the malformed counter. Buffer decisions and replay attempts leave the Stage 5 anomaly counters intact. Snapshot validation checks structure, order data, aggregate bounds, and priority metadata. The caller is responsible for snapshot provenance. The simulator uses a single stream and keeps snapshots and the buffer in memory.
