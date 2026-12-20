#ifndef VSS_SYSTEMS_LAYOUT_H
#define VSS_SYSTEMS_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "systems/backend.h"
#include "systems/type.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t size;
    size_t align;
    size_t stride; /* for arrays */
    bool is_aggregate;
    bool needs_drop;
    size_t field_count;
    size_t *field_offsets;
} VSS_TypeLayout;

size_t vss_layout_align_up(size_t val, size_t align);

bool vss_layout_compute(const VSS_TargetConfig *target,
                        const VSS_SysType *ty,
                        VSS_TypeLayout *out);

void vss_layout_free(VSS_TypeLayout *layout);

bool vss_layout_type_needs_drop(const VSS_SysType *ty);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_LAYOUT_H */
