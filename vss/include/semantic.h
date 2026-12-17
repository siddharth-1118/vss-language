#ifndef VSS_SEMANTIC_H
#define VSS_SEMANTIC_H

#include "ast.h"

bool vss_semantic_analyze(VSS_Block program);
bool vss_semantic_analyze_with_diagnostics(VSS_Block program, VSS_DiagList *diags);

#endif
