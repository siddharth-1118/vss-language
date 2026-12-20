#ifndef VSS_RUN_STORE_H
#define VSS_RUN_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSS_CHECKPOINT_FORMAT_VERSION 2
#define VSS_CHECKPOINT_MIN_COMPAT_VERSION 1
#define VSS_DURABLE_RUNTIME_COMPAT_VERSION "vss-durable-1"

typedef enum {
    VSS_RUN_CREATED = 0,
    VSS_RUN_RUNNING = 1,
    VSS_RUN_INTERRUPTED = 2,
    VSS_RUN_FAILED = 3,
    VSS_RUN_COMPLETED = 4,
    VSS_RUN_CANCELLED = 5
} VssRunStatus;

typedef struct {
    char run_id[64];
    char job_name[128];
    char source_path[512];
    char source_identity[65];
    char dependency_identity[65];
    char runtime_compat_version[64];
    int checkpoint_format_version;
    char input_identity[65];
    int64_t input_start;
    int64_t input_end;
    int64_t batch_size;
    int64_t next_item;
    int64_t total_items;
    int64_t committed_items;
    VssRunStatus status;
    int64_t created_at;
    int64_t updated_at;
    int64_t completed_at;
    char last_error[512];
    char managed_output_dir[512];
} VssRunRecord;

typedef enum {
    VSS_STEP_PENDING = 0,
    VSS_STEP_RUNNING = 1,
    VSS_STEP_COMPLETED = 2,
    VSS_STEP_FAILED = 3
} VssStepStatus;

typedef struct {
    char step_id[192];
    char run_id[64];
    char parent_task[128];
    char step_name[128];
    char iteration_key[64];
    char input_identity[65];
    char step_compat_identity[65];
    VssStepStatus status;
    int64_t attempt_count;
    char *serialized_output; /* heap-allocated, freed via vss_step_record_free */
    int64_t started_at;
    int64_t completed_at;
    char last_error[512];
} VssStepRecord;

typedef enum {
    VSS_ART_PLANNED = 0,
    VSS_ART_STAGING = 1,
    VSS_ART_PREPARED = 2,
    VSS_ART_PUBLISHED = 3,
    VSS_ART_VERIFIED = 4,
    VSS_ART_MISSING = 5,
    VSS_ART_CONFLICT = 6,
    VSS_ART_FAILED = 7
} VssArtifactState;

typedef struct {
    char artifact_id[256];
    char run_id[64];
    char step_id[192];
    int64_t item_id;
    char logical_output_name[256];
    char managed_relative_path[512];
    char temporary_path[512];
    int64_t expected_size;
    char expected_content_identity[65];
    VssArtifactState publication_state;
    int64_t created_at;
    int64_t published_at;
    int64_t verified_at;
    char last_error[512];
} VssArtifactRecord;

typedef struct VssRunStore VssRunStore;
typedef struct VssRunLock VssRunLock;

const char *vss_run_status_str(VssRunStatus status);
bool vss_run_status_parse(const char *s, VssRunStatus *out_status);
const char *vss_step_status_str(VssStepStatus status);
bool vss_step_status_parse(const char *s, VssStepStatus *out_status);
const char *vss_artifact_state_str(VssArtifactState st);
bool vss_artifact_state_parse(const char *s, VssArtifactState *out_st);
void vss_step_record_free(VssStepRecord *rec);

/* Resolves state directory: VSS_STATE_DIR env var or OS user app data dir. */
bool vss_run_store_resolve_state_dir(char *out_dir, size_t cap, char *err_buf, size_t err_cap);

/* Opens real SQLite durable store (no mock fallback). Fails if SQLite or state dir unavailable. */
VssRunStore *vss_run_store_open(const char *state_dir_override, char *err_buf, size_t err_cap);
void vss_run_store_close(VssRunStore *store);
const char *vss_run_store_db_path(const VssRunStore *store);
const char *vss_run_store_sqlite_version(const VssRunStore *store);
const char *vss_run_store_backend_type(void);

typedef struct {
    bool sqlite_available;
    char sqlite_version[64];
    char backend_type[64];
    bool durable_available;
    char state_dir[512];
    int checkpoint_format_version;
    char error_msg[256];
} VssDurableDiagnostics;

void vss_run_store_probe_diagnostics(VssDurableDiagnostics *out_diag);

/* Cross-process exclusive run ownership lock (OS-enforced; auto-released on process death). */
VssRunLock *vss_run_lock_acquire(const VssRunStore *store, const char *run_id, char *err_buf, size_t err_cap);
void vss_run_lock_release(VssRunLock *lock);

/* CRUD & query operations */
bool vss_run_store_create_run(VssRunStore *store, const VssRunRecord *rec, char *err_buf, size_t err_cap);
bool vss_run_store_get_run(VssRunStore *store, const char *run_id, VssRunRecord *out_rec, bool *out_found, char *err_buf, size_t err_cap);
bool vss_run_store_list_runs(VssRunStore *store, VssRunRecord **out_recs, size_t *out_count, char *err_buf, size_t err_cap);
bool vss_run_store_set_status(VssRunStore *store, const char *run_id, VssRunStatus status, const char *last_error, char *err_buf, size_t err_cap);

/* Low-level SQL helpers for atomic batch checkpointing */
bool vss_run_store_begin_immediate(VssRunStore *store, char *err_buf, size_t err_cap);
bool vss_run_store_commit(VssRunStore *store, char *err_buf, size_t err_cap);
void vss_run_store_rollback(VssRunStore *store);

bool vss_run_store_commit_batch_tx(
    VssRunStore *store,
    const char *run_id,
    int64_t expected_next_item,
    int64_t new_next_item,
    int64_t new_committed_items,
    bool completed,
    const int64_t *item_ids,
    const char *const *result_types,
    const char *const *serialized_results,
    size_t count,
    char *err_buf,
    size_t err_cap
);

/* Step persistence */
bool vss_run_store_upsert_step(VssRunStore *store, const VssStepRecord *step, char *err_buf, size_t err_cap);
bool vss_run_store_get_step(VssRunStore *store, const char *run_id, const char *step_id, VssStepRecord *out_step, bool *out_found, char *err_buf, size_t err_cap);
bool vss_run_store_list_steps(VssRunStore *store, const char *run_id, VssStepRecord **out_steps, size_t *out_count, char *err_buf, size_t err_cap);

/* Artifact persistence */
bool vss_run_store_upsert_artifact(VssRunStore *store, const VssArtifactRecord *art, char *err_buf, size_t err_cap);
bool vss_run_store_get_artifact(VssRunStore *store, const char *run_id, const char *artifact_id, VssArtifactRecord *out_art, bool *out_found, char *err_buf, size_t err_cap);
bool vss_run_store_list_artifacts(VssRunStore *store, const char *run_id, VssArtifactRecord **out_arts, size_t *out_count, char *err_buf, size_t err_cap);

#endif
