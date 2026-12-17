#ifndef VSS_SYSTEMS_OWNERSHIP_H
#define VSS_SYSTEMS_OWNERSHIP_H

#include "systems/mir.h"
#include "systems/mir_cfg.h"
#include "systems/type_diag.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSS_OWN_UNINIT = 0,
    VSS_OWN_INIT,
    VSS_OWN_MOVED,
    VSS_OWN_MAYBE_MOVED,
    VSS_OWN_DROPPED
} VSS_OwnershipState;

/* Runs CFG-based ownership and move-semantics analysis across all functions in prog.
 * Emits E0301/E0302/E0303 diagnostics into diags.
 * Returns true iff zero ownership errors were found. */
bool vss_ownership_analyze_program(const VSS_MirProgram *prog, VSS_TypeDiagList *diags);

/* Analyzes a single MIR function; returns true iff zero ownership errors were found. */
bool vss_ownership_analyze_function(const VSS_MirFunction *fn, VSS_TypeDiagList *diags);

/* Helper exposed for unit testing lattice joins. */
VSS_OwnershipState vss_ownership_join(VSS_OwnershipState a, VSS_OwnershipState b);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_OWNERSHIP_H */
