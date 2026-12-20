#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "checkpoint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef VSS_DURABLE_TEST_HOOKS
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif
#endif

static char *cp_strdup(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

bool vss_checkpoint_init(
    VssCheckpointBatcher *b,
    VssRunStore *store,
    const VssRunRecord *rec,
    int64_t batch_size,
    char *err_buf,
    size_t err_cap
) {
    if (!b || !store || !rec || batch_size <= 0) {
        snprintf(err_buf, err_cap, "Invalid checkpoint batcher arguments (batch_size must be > 0).");
        return false;
    }
    memset(b, 0, sizeof(*b));
    b->store = store;
    snprintf(b->run_id, sizeof(b->run_id), "%s", rec->run_id);
    b->batch_size = batch_size;
    b->expected_next_item = rec->next_item;
    b->committed_items = rec->committed_items;
    b->total_items = rec->total_items;

    size_t cap = (size_t)(batch_size > 4096 ? 4096 : batch_size);
    b->item_ids = (int64_t *)calloc(cap, sizeof(int64_t));
    b->result_types = (char **)calloc(cap, sizeof(char *));
    b->serialized_results = (char **)calloc(cap, sizeof(char *));
    if (!b->item_ids || !b->result_types || !b->serialized_results) {
        vss_checkpoint_free(b);
        snprintf(err_buf, err_cap, "Out of memory allocating checkpoint batcher.");
        return false;
    }
    b->staged_cap = cap;
    return true;
}

static void clear_staged(VssCheckpointBatcher *b) {
    for (size_t i = 0; i < b->staged_count; i++) {
        free(b->result_types[i]);
        free(b->serialized_results[i]);
        b->result_types[i] = NULL;
        b->serialized_results[i] = NULL;
    }
    b->staged_count = 0;
}

void vss_checkpoint_free(VssCheckpointBatcher *b) {
    if (!b) return;
    clear_staged(b);
    free(b->item_ids);
    free(b->result_types);
    free(b->serialized_results);
    b->item_ids = NULL;
    b->result_types = NULL;
    b->serialized_results = NULL;
    b->staged_cap = 0;
}

bool vss_checkpoint_stage(
    VssCheckpointBatcher *b,
    int64_t item_id,
    const char *result_type,
    const char *serialized_result,
    char *err_buf,
    size_t err_cap
) {
    if (!b) return false;
    if (b->staged_count >= b->staged_cap) {
        size_t ncap = b->staged_cap == 0 ? 128 : b->staged_cap * 2;
        int64_t *nids = (int64_t *)realloc(b->item_ids, ncap * sizeof(int64_t));
        char **ntypes = (char **)realloc(b->result_types, ncap * sizeof(char *));
        char **nres = (char **)realloc(b->serialized_results, ncap * sizeof(char *));
        if (!nids || !ntypes || !nres) {
            if (nids) b->item_ids = nids;
            if (ntypes) b->result_types = ntypes;
            if (nres) b->serialized_results = nres;
            snprintf(err_buf, err_cap, "Out of memory growing checkpoint batch.");
            return false;
        }
        b->item_ids = nids;
        b->result_types = ntypes;
        b->serialized_results = nres;
        b->staged_cap = ncap;
    }
    b->item_ids[b->staged_count] = item_id;
    b->result_types[b->staged_count] = cp_strdup(result_type ? result_type : "number");
    b->serialized_results[b->staged_count] = cp_strdup(serialized_result ? serialized_result : "");
    if (!b->result_types[b->staged_count] || !b->serialized_results[b->staged_count]) {
        free(b->result_types[b->staged_count]);
        free(b->serialized_results[b->staged_count]);
        snprintf(err_buf, err_cap, "Out of memory staging result.");
        return false;
    }
    b->staged_count++;

#ifdef VSS_DURABLE_TEST_HOOKS
    {
        const char *pause_env = getenv("VSS_DURABLE_PAUSE_AT_ITEM");
        if (pause_env && pause_env[0]) {
            int64_t target = strtoll(pause_env, NULL, 10);
            if (item_id == target) {
                fprintf(stdout, "DURABLE_TEST_BREAKPOINT_AT_%lld\n", (long long)item_id);
                fflush(stdout);
                for (;;) {
#ifdef _WIN32
                    Sleep(50);
#else
                    struct timespec ts = {0, 50000000L};
                    nanosleep(&ts, NULL);
#endif
                }
            }
        }
    }
#endif
    return true;
}

bool vss_checkpoint_commit(
    VssCheckpointBatcher *b,
    int64_t new_next_item,
    bool completed,
    char *err_buf,
    size_t err_cap
) {
    if (!b) return false;

#ifdef VSS_DURABLE_TEST_HOOKS
    {
        const char *fail_env = getenv("VSS_DURABLE_FAIL_COMMIT_AT");
        if (fail_env && fail_env[0]) {
            int64_t target = strtoll(fail_env, NULL, 10);
            if (target >= b->expected_next_item && target < new_next_item) {
                snprintf(err_buf, err_cap, "Injected commit failure at item %lld.", (long long)target);
                return false;
            }
        }
    }
#endif

    int64_t new_committed = b->committed_items + (int64_t)b->staged_count;
    if (!vss_run_store_commit_batch_tx(
            b->store,
            b->run_id,
            b->expected_next_item,
            new_next_item,
            new_committed,
            completed,
            b->item_ids,
            (const char *const *)b->result_types,
            (const char *const *)b->serialized_results,
            b->staged_count,
            err_buf,
            err_cap)) {
        return false;
    }

    b->expected_next_item = new_next_item;
    b->committed_items = new_committed;
    clear_staged(b);
    return true;
}
