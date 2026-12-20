# VSS Durable Recovery Contract (M1)

## Supported Scope
- Single-machine, single-worker execution.
- Deterministic sequential processing over an integer `range(start, end)`.
- Explicit batch checkpoint interval (`checkpoint every <N> items`, `N > 0`).
- Local persistent results stored in real SQLite (`WAL` + `synchronous = FULL`).

## Guarantees
1. **Checkpoint Atomicity:** Committed results and the `next_item` cursor are updated in the same SQLite transaction. Uncommitted batches are rolled back on crash or commit failure.
2. **Idempotent Resume of Completed Runs:** Resuming a `COMPLETED` run reports its completed status and exits `0` without re-executing or duplicating results.
3. **Exclusive Run Ownership:** Only one worker process may hold the OS lock for a `run_id` at a time.
4. **Compatibility Enforcement:** Resuming refuses to run if `source_identity`, `dependency_identity`, `input_identity`, `checkpoint_format_version`, or `runtime_compatibility_version` differs.

## Non-Promises (Explicit Boundaries)
- Does **not** promise exactly-once delivery of external side effects (network, email, payments, arbitrary filesystem writes); such operations are rejected with `R1001`.
- Does **not** claim hardware power-loss resilience based solely on process-termination tests.
- Does **not** snapshot arbitrary VM memory, pointers, sockets, or closures.
