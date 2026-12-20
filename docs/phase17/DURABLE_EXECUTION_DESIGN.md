# VSS Durable Execution Design

## Architecture Overview
The durable execution engine is implemented as four focused C99 modules (excluded from WASM Explorer builds):

1. **`vss/include/run_store.h` / `vss/src/run_store.c`**:
   - Dynamically loads real SQLite (`VSS_SQLITE_LIB` override, `exe_dir/sqlite3.dll`, `sqlite3.dll`, or `libsqlite3.so`/`libsqlite3.dylib`). Never falls back to mock JSON storage.
   - Resolves state directory via `VSS_STATE_DIR` or OS user app data (`%LOCALAPPDATA%\VSS\durable` on Windows; `$XDG_DATA_HOME/vss/durable` or `$HOME/.local/share/vss/durable` on POSIX).
   - Configures `PRAGMA journal_mode = WAL;`, `PRAGMA synchronous = FULL;`, `PRAGMA foreign_keys = ON;`, `PRAGMA busy_timeout = 5000;`.
   - Enforces cross-process exclusive run ownership via OS kernel locks (`LockFileEx` on Windows, `flock` on POSIX) under `<state_dir>/locks/<run_id>.lock`, which are automatically released on abrupt process termination.
2. **`vss/include/checkpoint.h` / `vss/src/checkpoint.c`**:
   - Stages `(item_id, result_type, serialized_result)` in memory bounded by `batch_size`.
   - Commits results and cursor advancement (`runs.next_item`, `runs.committed_items`, `runs.status`) in a single `BEGIN IMMEDIATE ... COMMIT` transaction with `WHERE run_id = ? AND next_item = ?` guard.
   - Gates test-only fault-injection hooks (`VSS_DURABLE_PAUSE_AT_ITEM`, `VSS_DURABLE_FAIL_COMMIT_AT`) behind `#ifdef VSS_DURABLE_TEST_HOOKS`.
3. **`vss/include/durable.h` / `vss/src/durable.c`**:
   - Computes FIPS 180-4 SHA-256 fingerprints for source text, resolved `grab` dependencies, and input range/batch configuration.
   - Runs conservative transitive effect-safety analysis (`R1001`) before execution.
   - Executes `durable task` bodies deterministically per item from `rec.next_item` through `rec.input_end`.
4. **`vss/include/recovery.h` / `vss/src/recovery.c`**:
   - Implements `vss run <job.vss>`, `vss history [--json]`, `vss inspect <run-id> [--json]`, and `vss resume <run-id> [--json]`.
   - Stores absolute `source_path` so `vss resume` works regardless of working directory.
