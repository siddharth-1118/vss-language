#ifndef VSS_CHECKPOINT_H
#define VSS_CHECKPOINT_H

#include "run_store.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    VssRunStore *store;
    char run_id[64];
    int64_t batch_size;
    int64_t expected_next_item;
    int64_t committed_items;
    int64_t total_items;

    int64_t *item_ids;
    char **result_types;
    char **serialized_results;
    size_t staged_count;
    size_t staged_cap;
} VssCheckpointBatcher;

bool vss_checkpoint_init(
    VssCheckpointBatcher *b,
    VssRunStore *store,
    const VssRunRecord *rec,
    int64_t batch_size,
    char *err_buf,
    size_t err_cap
);

void vss_checkpoint_free(VssCheckpointBatcher *b);

bool vss_checkpoint_stage(
    VssCheckpointBatcher *b,
    int64_t item_id,
    const char *result_type,
    const char *serialized_result,
    char *err_buf,
    size_t err_cap
);

bool vss_checkpoint_commit(
    VssCheckpointBatcher *b,
    int64_t new_next_item,
    bool completed,
    char *err_buf,
    size_t err_cap
);

#endif
