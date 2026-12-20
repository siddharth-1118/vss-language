#ifndef VSS_DURABLE_H
#define VSS_DURABLE_H

#include "ast.h"
#include "run_store.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    VSS_EFF_PURE = 0,
    VSS_EFF_TRANSACTIONAL = 1,
    VSS_EFF_MANAGED_ARTIFACT = 2,
    VSS_EFF_EXTERNAL = 3,
    VSS_EFF_UNKNOWN = 4
} VssEffectClass;

typedef struct {
    bool has_durable_task;
    char job_name[128];
    int64_t input_start;
    int64_t input_end;
    int64_t total_items;
    int64_t batch_size;
    char source_identity[65];
    char dependency_identity[65];
    char input_identity[65];
    const VSS_Stmt *durable_task;
    const VSS_Stmt *loop_stmt;
    bool has_steps;
    bool has_managed_artifacts;
} VssDurableJobSpec;

typedef struct {
    size_t reused_steps;
    size_t executed_steps;
    size_t reused_artifacts;
    size_t repaired_artifacts;
    size_t published_artifacts;
} VssDurableExecStats;

const char *vss_effect_class_str(VssEffectClass eff);

void vss_durable_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);

/* Returns true if AST contains at least one 'durable task'. */
bool vss_durable_has_job(VSS_Block program);

/* Parses job spec (task, input range, batch size, fingerprints). */
bool vss_durable_extract_spec(
    VSS_Block program,
    const char *source_text,
    const char *source_path,
    VssDurableJobSpec *out_spec,
    char *err_buf,
    size_t err_cap
);

/* Conservative transitive effect-safety check (R1001-R1008 diagnostics). */
bool vss_durable_check_effects(
    VSS_Block program,
    const VSS_Stmt *durable_task,
    VssEffectClass *out_effect,
    char *err_buf,
    size_t err_cap
);

/* Executes a durable job from rec->next_item through rec->input_end using atomic checkpoints. */
bool vss_durable_execute_run(
    VSS_Block program,
    const VssDurableJobSpec *spec,
    VssRunStore *store,
    VssRunRecord *rec,
    bool quiet,
    VssDurableExecStats *out_stats,
    char *err_buf,
    size_t err_cap
);

#endif
