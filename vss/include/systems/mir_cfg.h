#ifndef VSS_SYSTEMS_MIR_CFG_H
#define VSS_SYSTEMS_MIR_CFG_H

#include "systems/mir.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VSS_MirBlockId *items;
    size_t count;
    size_t capacity;
} VSS_MirBlockList;

typedef struct {
    size_t block_count;
    VSS_MirBlockList *preds;
    VSS_MirBlockList *succs;
    bool *reachable;
    VSS_MirBlockId *rpo_order;
    size_t rpo_count;
} VSS_MirCfg;

void vss_mir_cfg_build(VSS_MirCfg *cfg, const VSS_MirFunction *fn);
void vss_mir_cfg_free(VSS_MirCfg *cfg);

/* Verifies every reachable block has a valid terminator and all targets are in range. */
bool vss_mir_cfg_validate(const VSS_MirFunction *fn, const VSS_MirCfg *cfg);

/* Prints a human-readable CFG/MIR dump to stdout (for --dump-mir and debugging). */
void vss_mir_dump_function(const VSS_MirFunction *fn);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_MIR_CFG_H */
