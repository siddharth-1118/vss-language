#ifndef VSS_COMPILER_H
#define VSS_COMPILER_H

#include "ast.h"
#include "object.h"

VSS_ObjFunction *vss_compile_program(VSS_Block program);
VSS_ObjFunction *vss_compile_program_with_path(VSS_Block program, const char *source_path);

#endif
