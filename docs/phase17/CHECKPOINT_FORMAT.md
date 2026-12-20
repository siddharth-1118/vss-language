# VSS Checkpoint Format (`checkpoint_format_version = 1`)

Stored in `<state_dir>/durable.sqlite` (`journal_mode = WAL`, `synchronous = FULL`, `foreign_keys = ON`):

- **`schema_metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL)`**
- **`runs`**:
  - Identity: `run_id`, `job_name`, `source_path`, `source_identity`, `dependency_identity`, `runtime_compatibility_version`, `checkpoint_format_version`, `input_identity`
  - Bounds & Progress: `input_start`, `input_end`, `batch_size`, `next_item`, `total_items`, `committed_items`
  - Lifecycle: `status` (`CREATED`, `RUNNING`, `INTERRUPTED`, `FAILED`, `COMPLETED`, `CANCELLED`), `created_at`, `updated_at`, `completed_at`, `last_error`
- **`results`**:
  - `(run_id TEXT NOT NULL, item_id INTEGER NOT NULL, result_type TEXT NOT NULL, serialized_result TEXT NOT NULL)`
  - `PRIMARY KEY (run_id, item_id)` with `FOREIGN KEY (run_id) REFERENCES runs(run_id)`
