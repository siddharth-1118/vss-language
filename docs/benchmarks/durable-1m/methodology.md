# Verification Methodology

## 1. Deterministic Fault-Injection Harness (`tests/durable/stress_1m.ps1`)
1. Generates a deterministic `1,000,000`-item durable VSS program (`stress_squares` computing `id * id` with `checkpoint every 5000 items`).
2. Computes `100` strictly increasing crash points across `[1 .. 999,999]` using PRNG seed `20261220`.
3. Launches `vss_durable_test.exe` (compiled with `-DVSS_DURABLE_TEST_HOOKS`) with `VSS_DURABLE_PAUSE_AT_ITEM=<pt>`.
4. As soon as the worker emits `DURABLE_TEST_BREAKPOINT_AT_<pt>`, the PowerShell harness calls `Process.Kill()` (`TerminateProcess` on Windows), abruptly terminating the OS process mid-batch without graceful shutdown.
5. Restarts the job via `vss_durable_test.exe resume <run_id>` for the next crash point until all `100` terminations complete, then executes a final `vss.exe resume <run_id> --json` using the production binary (no test hooks).

## 2. Transactional Checkpoint & Locking Guarantees
- SQLite runs with `PRAGMA journal_mode = WAL`, `PRAGMA synchronous = FULL`, and `PRAGMA foreign_keys = ON`.
- Each batch of `5,000` results and the cursor advancement (`runs.next_item`, `runs.committed_items`) are committed atomically in a single `BEGIN IMMEDIATE ... COMMIT` transaction.
- Cross-process exclusive run ownership is enforced via OS kernel locks (`LockFileEx` on Windows, `flock` on POSIX), which are automatically released by the kernel on `TerminateProcess`.
- Uncommitted in-flight items since the last checkpoint (`~253,606` items across 100 kills) are deterministically recomputed on resume without duplicating committed rows.

## 3. Independent SQLite Verification
After the final `vss.exe resume` completes, `stress_1m.ps1` invokes the standalone `sqlite3.exe` CLI directly against `durable.sqlite` to verify every single row:
```sql
SELECT
    COUNT(*),
    COUNT(DISTINCT item_id),
    MIN(item_id),
    MAX(item_id),
    SUM(CASE WHEN CAST(serialized_result AS INTEGER) != item_id * item_id THEN 1 ELSE 0 END)
FROM results
WHERE run_id = '<run_id>';
```
Both runs verified `COUNT(*) = 1000000`, `COUNT(DISTINCT item_id) = 1000000`, `MIN = 1`, `MAX = 1000000`, and `0` incorrect values.

## 4. Explicit Limitations
- This test validates recovery from **abrupt OS process termination** (`TerminateProcess`) on a **deterministic local workload**.
- It does **not** simulate physical power loss, kernel panics, or storage controller write-cache corruption.
- External side effects (network calls, arbitrary file writes) are blocked inside `durable task` bodies by compile-time rule `R1001` and are not claimed to have exactly-once semantics.
