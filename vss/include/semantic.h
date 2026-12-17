#ifndef VSS_SEMANTIC_H
#define VSS_SEMANTIC_H

#include "ast.h"

bool vss_semantic_analyze(VSS_Block program);
void vss_semantic_set_persistent(bool persistent);
void vss_semantic_reset(void);

#endif
