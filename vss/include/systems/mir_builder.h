#ifndef VSS_SYSTEMS_MIR_BUILDER_H
#define VSS_SYSTEMS_MIR_BUILDER_H

#include "ast.h"
#include "systems/mir.h"
#include "systems/type_check.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Lowers a type-checked VSS AST into a VSS_MirProgram.
 * Emits E0400 diagnostics on tc->diags for unsupported constructs.
 * Returns true iff lowering succeeded with zero errors. */
bool vss_mir_lower_program(VSS_SysTypeChecker *tc, VSS_Block program, VSS_MirProgram *out_prog);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_MIR_BUILDER_H */
