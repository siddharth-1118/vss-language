#ifndef VSS_SYSTEMS_BORROW_DIAG_H
#define VSS_SYSTEMS_BORROW_DIAG_H

#include "systems/mir.h"
#include "systems/type_diag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Formats a MIR place (e.g., "x", "p.x", "arr[_2]") into buf. */
const char *vss_borrow_format_place(const VSS_MirFunction *fn,
                                    const VSS_MirPlace *place,
                                    char *buf,
                                    size_t buf_size);

/* Emits a structured borrow-conflict diagnostic referencing both the original loan and conflicting operation. */
void vss_borrow_diag_conflict(VSS_TypeDiagList *diags,
                              const VSS_MirFunction *fn,
                              const char *code,
                              int conflict_line,
                              int conflict_col,
                              const VSS_MirPlace *place,
                              const char *op_desc,
                              bool loan_is_mut,
                              int loan_line,
                              int loan_col,
                              const char *hint);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_BORROW_DIAG_H */
