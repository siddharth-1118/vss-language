#ifndef VSS_ARTIFACT_H
#define VSS_ARTIFACT_H

#include "run_store.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    size_t total_artifacts;
    size_t verified_count;
    size_t missing_count;
    size_t modified_conflict_count;
    size_t incomplete_count;
    size_t reused_count;
    size_t repaired_count;
} VssArtifactSummary;

/* Validates managed relative path (rejects .., absolute paths, drive letters). */
bool vss_artifact_validate_rel_path(const char *rel_path, char *err_buf, size_t err_cap);

/* Resolves default managed output directory for a job. */
bool vss_artifact_resolve_output_dir(const char *source_path, const char *job_name, char *out_dir, size_t cap, char *err_buf, size_t err_cap);

/* Computes size and SHA-256 hex of a file on disk using bounded 16 KB chunks. */
bool vss_artifact_hash_file(const char *abs_path, int64_t *out_size, char out_hex[65]);

/* Executes the 11-step managed file publication protocol. */
bool vss_artifact_publish(
    VssRunStore *store,
    const char *run_id,
    const char *step_id,
    int64_t item_id,
    const char *managed_output_dir,
    const char *rel_path,
    const uint8_t *content,
    size_t content_len,
    bool *out_reused,
    bool *out_repaired,
    char *err_buf,
    size_t err_cap
);

/* Read-only verification of all artifacts for a run (does not modify files). */
bool vss_artifact_verify_run(
    VssRunStore *store,
    const VssRunRecord *rec,
    VssArtifactSummary *out_sum,
    char *err_buf,
    size_t err_cap
);

/* Reconciles artifacts & leftover temp files for this run before resuming. */
bool vss_artifact_reconcile_for_resume(
    VssRunStore *store,
    const VssRunRecord *rec,
    VssArtifactSummary *out_sum,
    char *err_buf,
    size_t err_cap
);

#endif
