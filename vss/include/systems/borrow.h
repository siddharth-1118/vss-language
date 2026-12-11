#ifndef VSS_SYSTEMS_BORROW_H
#define VSS_SYSTEMS_BORROW_H

#include "systems/mir.h"
#include "systems/type_diag.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t id;
    bool is_mut;
    VSS_MirPlace borrowed_place;
    VSS_MirLocalId origin_local;
    uint32_t owner_scope_depth;
    int line;
    int col;
} VSS_Loan;

/* Returns true if two MIR places may alias/overlap (conservative for dynamic indices). */
bool vss_borrow_places_conflict(const VSS_MirPlace *a, const VSS_MirPlace *b);

/* Runs CFG-based borrow checking, NLL liveness, explicit 'a outlives, and drop-check across all functions.
 * Emits E0310-E0323 diagnostics into diags.
 * Returns true iff zero borrow/lifetime errors were found. */
bool vss_borrow_check_program(const VSS_MirProgram *prog, VSS_TypeDiagList *diags);
bool vss_borrow_check_function(const VSS_MirFunction *fn, VSS_TypeDiagList *diags);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_BORROW_H */
