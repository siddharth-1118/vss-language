#ifndef _WIN32
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include "recovery.h"
#include "artifact.h"
#include "durable.h"
#include "run_store.h"
#include "lexer.h"
#include "parser.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#endif

static void to_abs_path(const char *in_path, char *out_path, size_t cap) {
    if (!in_path || !out_path || cap == 0) return;
#ifdef _WIN32
    if (!_fullpath(out_path, in_path, cap)) {
        snprintf(out_path, cap, "%s", in_path);
    }
#else
    char *rp = realpath(in_path, NULL);
    if (rp) {
        snprintf(out_path, cap, "%s", rp);
        free(rp);
    } else {
        snprintf(out_path, cap, "%s", in_path);
    }
#endif
}

static char *read_source_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rb = fread(buf, 1, (size_t)sz, f);
    buf[rb] = '\0';
    fclose(f);
    return buf;
}

static void generate_run_id(char out_id[64]) {
    static uint32_t seq = 0;
    seq++;
    uint64_t t = (uint64_t)time(NULL);
    uint64_t ms = (uint64_t)vss_time_ms();
#ifdef _WIN32
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    snprintf(out_id, 64, "run-%llu-%lu-%u",
             (unsigned long long)(t ^ (ms << 12)), pid, (unsigned)seq);
}

static void print_json_escaped(const char *s) {
    putchar('"');
    if (s) {
        for (; *s; s++) {
            unsigned char c = (unsigned char)*s;
            if (c == '"') printf("\\\"");
            else if (c == '\\') printf("\\\\");
            else if (c == '\n') printf("\\n");
            else if (c == '\r') printf("\\r");
            else if (c == '\t') printf("\\t");
            else if (c < 0x20) printf("\\u%04x", c);
            else putchar(c);
        }
    }
    putchar('"');
}

int vss_recovery_run_new(const char *source_path, const char *source_text, VSS_Block ast, bool json_mode) {
    char err_buf[512] = {0};
    VssDurableJobSpec spec;
    if (!vss_durable_extract_spec(ast, source_text, source_path, &spec, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        return 1;
    }

    VssEffectClass eff = VSS_EFF_PURE;
    if (!vss_durable_check_effects(ast, spec.durable_task, &eff, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "%s\n", err_buf);
        return 1;
    }

    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) {
        fprintf(stderr, "Error: %s\n", err_buf);
        return 1;
    }

    VssRunRecord rec;
    memset(&rec, 0, sizeof(rec));
    generate_run_id(rec.run_id);
    snprintf(rec.job_name, sizeof(rec.job_name), "%s", spec.job_name);
    to_abs_path(source_path, rec.source_path, sizeof(rec.source_path));
    snprintf(rec.source_identity, sizeof(rec.source_identity), "%s", spec.source_identity);
    snprintf(rec.dependency_identity, sizeof(rec.dependency_identity), "%s", spec.dependency_identity);
    snprintf(rec.runtime_compat_version, sizeof(rec.runtime_compat_version), "%s", VSS_DURABLE_RUNTIME_COMPAT_VERSION);
    rec.checkpoint_format_version = VSS_CHECKPOINT_FORMAT_VERSION;
    snprintf(rec.input_identity, sizeof(rec.input_identity), "%s", spec.input_identity);
    rec.input_start = spec.input_start;
    rec.input_end = spec.input_end;
    rec.batch_size = spec.batch_size;
    rec.next_item = spec.input_start;
    rec.total_items = spec.total_items;
    rec.committed_items = 0;
    rec.status = VSS_RUN_CREATED;
    rec.created_at = (int64_t)time(NULL);
    rec.updated_at = rec.created_at;
    vss_artifact_resolve_output_dir(rec.source_path, rec.job_name, rec.managed_output_dir, sizeof(rec.managed_output_dir), err_buf, sizeof(err_buf));

    if (!vss_run_store_create_run(store, &rec, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }

    VssRunLock *lock = vss_run_lock_acquire(store, rec.run_id, err_buf, sizeof(err_buf));
    if (!lock) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }

    if (!json_mode) {
        printf("VSS Durable Execution\n");
        printf("Run ID: %s\n", rec.run_id);
        printf("Task: %s\n", rec.job_name);
        printf("Total items: %lld\n", (long long)rec.total_items);
        printf("Checkpoint interval: %lld\n", (long long)rec.batch_size);
        if (spec.has_managed_artifacts) {
            printf("Managed output dir: %s\n", rec.managed_output_dir);
        }
        fflush(stdout);
    }

    if (!vss_run_store_set_status(store, rec.run_id, VSS_RUN_RUNNING, NULL, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }
    rec.status = VSS_RUN_RUNNING;

    VssDurableExecStats stats;
    bool ok = vss_durable_execute_run(ast, &spec, store, &rec, json_mode, &stats, err_buf, sizeof(err_buf));
    if (!ok) {
        char s_err[128];
        vss_run_store_set_status(store, rec.run_id, VSS_RUN_FAILED, err_buf, s_err, sizeof(s_err));
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    if (json_mode) {
        printf("{\"run_id\":"); print_json_escaped(rec.run_id);
        printf(",\"task\":"); print_json_escaped(rec.job_name);
        printf(",\"status\":\"COMPLETED\",\"committed_items\":%lld,\"total_items\":%lld",
               (long long)rec.committed_items, (long long)rec.total_items);
        printf(",\"published_artifacts\":%zu,\"reused_artifacts\":%zu,\"repaired_artifacts\":%zu}\n",
               stats.published_artifacts, stats.reused_artifacts, stats.repaired_artifacts);
    } else {
        printf("Completed: %lld / %lld\n", (long long)rec.committed_items, (long long)rec.total_items);
    }

    vss_run_lock_release(lock);
    vss_run_store_close(store);
    return 0;
}

int vss_recovery_history(bool json_mode) {
    char err_buf[512] = {0};
    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) {
        fprintf(stderr, "Error: %s\n", err_buf);
        return 1;
    }

    VssRunRecord *recs = NULL;
    size_t count = 0;
    if (!vss_run_store_list_runs(store, &recs, &count, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }

    if (json_mode) {
        printf("[");
        for (size_t i = 0; i < count; i++) {
            if (i > 0) printf(",");
            printf("{\"run_id\":"); print_json_escaped(recs[i].run_id);
            printf(",\"task\":"); print_json_escaped(recs[i].job_name);
            printf(",\"source_path\":"); print_json_escaped(recs[i].source_path);
            printf(",\"status\":"); print_json_escaped(vss_run_status_str(recs[i].status));
            printf(",\"committed_items\":%lld,\"total_items\":%lld,\"updated_at\":%lld}",
                   (long long)recs[i].committed_items, (long long)recs[i].total_items, (long long)recs[i].updated_at);
        }
        printf("]\n");
    } else {
        if (count == 0) {
            printf("No durable runs recorded.\n");
        } else {
            printf("%-28s %-18s %-12s %-18s %s\n", "RUN ID", "TASK", "STATUS", "PROGRESS", "SOURCE");
            for (size_t i = 0; i < count; i++) {
                printf("%-28s %-18s %-12s %lld/%-12lld %s\n",
                       recs[i].run_id,
                       recs[i].job_name,
                       vss_run_status_str(recs[i].status),
                       (long long)recs[i].committed_items,
                       (long long)recs[i].total_items,
                       recs[i].source_path);
            }
        }
    }

    free(recs);
    vss_run_store_close(store);
    return 0;
}

int vss_recovery_inspect(const char *run_id, bool json_mode) {
    if (!run_id || !run_id[0]) {
        fprintf(stderr, "Error: Missing <run-id>.\n");
        return 1;
    }
    char err_buf[512] = {0};
    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) {
        fprintf(stderr, "Error: %s\n", err_buf);
        return 1;
    }

    VssRunRecord rec;
    bool found = false;
    if (!vss_run_store_get_run(store, run_id, &rec, &found, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }
    if (!found) {
        fprintf(stderr, "Error: Run '%s' not found.\n", run_id);
        vss_run_store_close(store);
        return 1;
    }

    VssArtifactSummary asum;
    vss_artifact_verify_run(store, &rec, &asum, err_buf, sizeof(err_buf));

    int64_t remaining = (rec.total_items > rec.committed_items) ? (rec.total_items - rec.committed_items) : 0;
    bool eligible = (rec.status != VSS_RUN_COMPLETED && rec.status != VSS_RUN_CANCELLED &&
                     rec.checkpoint_format_version >= VSS_CHECKPOINT_MIN_COMPAT_VERSION &&
                     rec.checkpoint_format_version <= VSS_CHECKPOINT_FORMAT_VERSION &&
                     strcmp(rec.runtime_compat_version, VSS_DURABLE_RUNTIME_COMPAT_VERSION) == 0);

    if (json_mode) {
        printf("{\"run_id\":"); print_json_escaped(rec.run_id);
        printf(",\"task\":"); print_json_escaped(rec.job_name);
        printf(",\"source_path\":"); print_json_escaped(rec.source_path);
        printf(",\"managed_output_dir\":"); print_json_escaped(rec.managed_output_dir);
        printf(",\"status\":"); print_json_escaped(vss_run_status_str(rec.status));
        printf(",\"checkpoint_format_version\":%d", rec.checkpoint_format_version);
        printf(",\"batch_size\":%lld", (long long)rec.batch_size);
        printf(",\"total_items\":%lld", (long long)rec.total_items);
        printf(",\"committed_items\":%lld", (long long)rec.committed_items);
        printf(",\"remaining_items\":%lld", (long long)remaining);
        printf(",\"next_item\":%lld", (long long)rec.next_item);
        printf(",\"artifacts_total\":%zu,\"artifacts_verified\":%zu,\"artifacts_missing\":%zu,\"artifacts_conflict\":%zu",
               asum.total_artifacts, asum.verified_count, asum.missing_count, asum.modified_conflict_count);
        printf(",\"recovery_eligible\":%s", eligible ? "true" : "false");
        printf(",\"last_error\":"); print_json_escaped(rec.last_error);
        printf("}\n");
    } else {
        printf("Run ID:             %s\n", rec.run_id);
        printf("Task:               %s\n", rec.job_name);
        printf("Source:             %s\n", rec.source_path);
        printf("Status:             %s\n", vss_run_status_str(rec.status));
        printf("Checkpoint version: %d\n", rec.checkpoint_format_version);
        printf("Batch size:         %lld\n", (long long)rec.batch_size);
        printf("Total records:      %lld\n", (long long)rec.total_items);
        printf("Committed records:  %lld\n", (long long)rec.committed_items);
        printf("Remaining records:  %lld\n", (long long)remaining);
        printf("Next item:          %lld\n", (long long)rec.next_item);
        printf("Artifacts:          %zu total (%zu verified, %zu missing, %zu conflict)\n",
               asum.total_artifacts, asum.verified_count, asum.missing_count, asum.modified_conflict_count);
        printf("Recovery eligible:  %s\n", eligible ? "yes" : "no");
        printf("Last error:         %s\n", rec.last_error[0] ? rec.last_error : "(none)");
    }

    vss_run_store_close(store);
    return 0;
}

int vss_recovery_verify(const char *run_id, bool json_mode) {
    if (!run_id || !run_id[0]) {
        fprintf(stderr, "Error: Missing <run-id>.\n");
        return 1;
    }
    char err_buf[512] = {0};
    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) { fprintf(stderr, "Error: %s\n", err_buf); return 1; }

    VssRunRecord rec;
    bool found = false;
    if (!vss_run_store_get_run(store, run_id, &rec, &found, err_buf, sizeof(err_buf)) || !found) {
        fprintf(stderr, "Error: Run '%s' not found.\n", run_id);
        vss_run_store_close(store);
        return 1;
    }

    bool source_ok = false;
    char *source_text = read_source_file(rec.source_path);
    if (source_text) {
        VSS_Lexer lex; vss_lexer_init(&lex, source_text);
        VSS_Parser p; vss_parser_init(&p, &lex);
        VSS_Block ast = vss_parse_program(&p);
        VssDurableJobSpec spec;
        if (!p.had_error &&
            vss_durable_extract_spec(ast, source_text, rec.source_path, &spec, err_buf, sizeof(err_buf)) &&
            strcmp(spec.source_identity, rec.source_identity) == 0 &&
            strcmp(spec.dependency_identity, rec.dependency_identity) == 0 &&
            strcmp(spec.input_identity, rec.input_identity) == 0) {
            source_ok = true;
        }
        vss_block_free(ast);
        free(source_text);
    }

    VssArtifactSummary asum;
    if (!vss_artifact_verify_run(store, &rec, &asum, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }

    bool fully_verified = source_ok &&
                          rec.status == VSS_RUN_COMPLETED &&
                          asum.missing_count == 0 &&
                          asum.modified_conflict_count == 0 &&
                          asum.incomplete_count == 0;

    if (json_mode) {
        printf("{\"run_id\":"); print_json_escaped(rec.run_id);
        printf(",\"status\":"); print_json_escaped(vss_run_status_str(rec.status));
        printf(",\"source_compatible\":%s", source_ok ? "true" : "false");
        printf(",\"total_artifacts\":%zu,\"verified\":%zu,\"missing\":%zu,\"modified_or_conflict\":%zu,\"incomplete\":%zu",
               asum.total_artifacts, asum.verified_count, asum.missing_count, asum.modified_conflict_count, asum.incomplete_count);
        printf(",\"fully_verified\":%s}\n", fully_verified ? "true" : "false");
    } else {
        printf("Verification for run '%s':\n", rec.run_id);
        printf("  Execution status:     %s (%lld / %lld)\n", vss_run_status_str(rec.status), (long long)rec.committed_items, (long long)rec.total_items);
        printf("  Source/Input compat:  %s\n", source_ok ? "OK" : "INCOMPATIBLE");
        printf("  Artifacts verified:   %zu / %zu\n", asum.verified_count, asum.total_artifacts);
        printf("  Missing outputs:      %zu\n", asum.missing_count);
        printf("  Conflicts/Modified:   %zu\n", asum.modified_conflict_count);
        printf("  Incomplete outputs:   %zu\n", asum.incomplete_count);
        printf("  Overall verified:     %s\n", fully_verified ? "YES" : "NO");
    }

    vss_run_store_close(store);
    return fully_verified ? 0 : 1;
}

int vss_recovery_plan(const char *run_id, bool json_mode) {
    if (!run_id || !run_id[0]) {
        fprintf(stderr, "Error: Missing <run-id>.\n");
        return 1;
    }
    char err_buf[512] = {0};
    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) { fprintf(stderr, "Error: %s\n", err_buf); return 1; }

    VssRunRecord rec;
    bool found = false;
    if (!vss_run_store_get_run(store, run_id, &rec, &found, err_buf, sizeof(err_buf)) || !found) {
        fprintf(stderr, "Error: Run '%s' not found.\n", run_id);
        vss_run_store_close(store);
        return 1;
    }

    VssStepRecord *steps = NULL;
    size_t step_count = 0;
    vss_run_store_list_steps(store, rec.run_id, &steps, &step_count, err_buf, sizeof(err_buf));
    size_t reusable_steps = 0, recompute_steps = 0;
    for (size_t i = 0; i < step_count; i++) {
        if (steps[i].status == VSS_STEP_COMPLETED) reusable_steps++;
        else recompute_steps++;
        vss_step_record_free(&steps[i]);
    }
    free(steps);

    VssArtifactSummary asum;
    vss_artifact_verify_run(store, &rec, &asum, err_buf, sizeof(err_buf));
    int64_t remaining_items = (rec.total_items > rec.committed_items) ? (rec.total_items - rec.committed_items) : 0;
    size_t repairable = asum.missing_count + asum.incomplete_count;

    if (json_mode) {
        printf("{\"run_id\":"); print_json_escaped(rec.run_id);
        printf(",\"reusable_steps\":%zu,\"recompute_steps\":%zu", reusable_steps, recompute_steps);
        printf(",\"remaining_items\":%lld", (long long)remaining_items);
        printf(",\"reusable_artifacts\":%zu,\"repairable_artifacts\":%zu,\"conflicts\":%zu}\n",
               asum.verified_count, repairable, asum.modified_conflict_count);
    } else {
        printf("Recovery Plan for run '%s' (read-only):\n", rec.run_id);
        printf("  Reusable completed steps:   %zu\n", reusable_steps);
        printf("  Steps to recompute:         %zu\n", recompute_steps);
        printf("  Remaining uncommitted items:%lld\n", (long long)remaining_items);
        printf("  Reusable verified outputs:  %zu\n", asum.verified_count);
        printf("  Repairable missing outputs: %zu\n", repairable);
        printf("  Conflicts (manual action):  %zu\n", asum.modified_conflict_count);
    }

    vss_run_store_close(store);
    return 0;
}

int vss_recovery_resume(const char *run_id, bool json_mode) {
    if (!run_id || !run_id[0]) {
        fprintf(stderr, "Error: Missing <run-id>.\n");
        return 1;
    }
    char err_buf[512] = {0};
    VssRunStore *store = vss_run_store_open(NULL, err_buf, sizeof(err_buf));
    if (!store) {
        fprintf(stderr, "Error: %s\n", err_buf);
        return 1;
    }

    VssRunRecord rec;
    bool found = false;
    if (!vss_run_store_get_run(store, run_id, &rec, &found, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }
    if (!found) {
        fprintf(stderr, "Error: Run '%s' does not exist. Cannot resume unknown run.\n", run_id);
        vss_run_store_close(store);
        return 1;
    }

    if (rec.checkpoint_format_version < VSS_CHECKPOINT_MIN_COMPAT_VERSION ||
        rec.checkpoint_format_version > VSS_CHECKPOINT_FORMAT_VERSION ||
        strcmp(rec.runtime_compat_version, VSS_DURABLE_RUNTIME_COMPAT_VERSION) != 0) {
        fprintf(stderr, "Error: R1004: Incompatible checkpoint format (%d) or runtime version (%s) for run '%s'.\n",
                rec.checkpoint_format_version, rec.runtime_compat_version, rec.run_id);
        vss_run_store_close(store);
        return 1;
    }

    /* Acquire exclusive cross-process ownership before touching execution state or files */
    VssRunLock *lock = vss_run_lock_acquire(store, rec.run_id, err_buf, sizeof(err_buf));
    if (!lock) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_store_close(store);
        return 1;
    }

    /* Reconcile managed artifacts on disk */
    VssArtifactSummary asum;
    if (!vss_artifact_reconcile_for_resume(store, &rec, &asum, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }
    if (asum.modified_conflict_count > 0) {
        fprintf(stderr, "Error: R1005/R1007: %zu managed output conflict(s) detected for run '%s'. Refusing to overwrite modified/unowned files.\n",
                asum.modified_conflict_count, rec.run_id);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    if (rec.status == VSS_RUN_COMPLETED && asum.missing_count == 0 && asum.incomplete_count == 0) {
        if (json_mode) {
            printf("{\"run_id\":"); print_json_escaped(rec.run_id);
            printf(",\"status\":\"COMPLETED\",\"committed_items\":%lld,\"total_items\":%lld,\"already_completed\":true,\"reused_artifacts\":%zu}\n",
                   (long long)rec.committed_items, (long long)rec.total_items, asum.verified_count);
        } else {
            printf("Run '%s' is already completed (%lld / %lld). No work repeated.\n",
                   rec.run_id, (long long)rec.committed_items, (long long)rec.total_items);
        }
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 0;
    }

    /* Re-read and verify source, dependencies, and input identity */
    char *source_text = read_source_file(rec.source_path);
    if (!source_text) {
        fprintf(stderr, "Error: Cannot read original source file '%s' for run '%s'.\n", rec.source_path, rec.run_id);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    VSS_Lexer lex;
    vss_lexer_init(&lex, source_text);
    VSS_Parser parser;
    vss_parser_init(&parser, &lex);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        fprintf(stderr, "Error: Syntax error parsing '%s' during resume.\n", rec.source_path);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    VssDurableJobSpec spec;
    if (!vss_durable_extract_spec(ast, source_text, rec.source_path, &spec, err_buf, sizeof(err_buf)) ||
        !spec.has_durable_task) {
        fprintf(stderr, "Error: %s\n", err_buf[0] ? err_buf : "Durable task missing from source.");
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    if (strcmp(spec.source_identity, rec.source_identity) != 0) {
        fprintf(stderr, "Error: R1004: Source code for '%s' has changed since run '%s' was created. Refusing unsafe resume; start a fresh run with 'vss run'.\n",
                rec.source_path, rec.run_id);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }
    if (strcmp(spec.dependency_identity, rec.dependency_identity) != 0) {
        fprintf(stderr, "Error: R1004: Imported dependency changed since run '%s' was created. Refusing unsafe resume.\n", rec.run_id);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }
    if (strcmp(spec.input_identity, rec.input_identity) != 0) {
        fprintf(stderr, "Error: R1004: Input range or batch configuration changed since run '%s' was created. Refusing unsafe resume.\n", rec.run_id);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    VssEffectClass eff = VSS_EFF_PURE;
    if (!vss_durable_check_effects(ast, spec.durable_task, &eff, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "%s\n", err_buf);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    /* If run was COMPLETED but managed artifacts are missing/incomplete, repair missing outputs */
    bool repair_pass = (rec.status == VSS_RUN_COMPLETED && (asum.missing_count > 0 || asum.incomplete_count > 0));
    if (repair_pass) {
        rec.next_item = rec.input_start;
    }

    int64_t remaining = (rec.total_items > rec.committed_items) ? (rec.total_items - rec.committed_items) : 0;
    if (!json_mode) {
        printf("Recoverable execution found.\n");
        printf("Committed items: %lld\n", (long long)rec.committed_items);
        printf("Remaining items: %lld\n", (long long)remaining);
        printf("Resuming from item: %lld\n", (long long)rec.next_item);
        fflush(stdout);
    }

    if (!vss_run_store_set_status(store, rec.run_id, VSS_RUN_RUNNING, NULL, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    VssDurableExecStats stats;
    bool ok = vss_durable_execute_run(ast, &spec, store, &rec, json_mode, &stats, err_buf, sizeof(err_buf));
    if (!ok) {
        char s_err[128];
        vss_run_store_set_status(store, rec.run_id, VSS_RUN_FAILED, err_buf, s_err, sizeof(s_err));
        fprintf(stderr, "Error: %s\n", err_buf);
        vss_block_free(ast);
        free(source_text);
        vss_run_lock_release(lock);
        vss_run_store_close(store);
        return 1;
    }

    if (json_mode) {
        printf("{\"run_id\":"); print_json_escaped(rec.run_id);
        printf(",\"task\":"); print_json_escaped(rec.job_name);
        printf(",\"status\":\"COMPLETED\",\"committed_items\":%lld,\"total_items\":%lld,\"resumed\":true",
               (long long)rec.committed_items, (long long)rec.total_items);
        printf(",\"reused_steps\":%zu,\"executed_steps\":%zu,\"reused_artifacts\":%zu,\"repaired_artifacts\":%zu,\"published_artifacts\":%zu}\n",
               stats.reused_steps, stats.executed_steps, stats.reused_artifacts, stats.repaired_artifacts, stats.published_artifacts);
    } else {
        printf("Completed: %lld / %lld\n", (long long)rec.committed_items, (long long)rec.total_items);
    }

    vss_block_free(ast);
    free(source_text);
    vss_run_lock_release(lock);
    vss_run_store_close(store);
    return 0;
}
