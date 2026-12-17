#ifndef VSS_SYSTEMS_TYPE_CHECK_H
#define VSS_SYSTEMS_TYPE_CHECK_H

#include "ast.h"
#include "systems/type.h"
#include "systems/type_diag.h"
#include "systems/type_env.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *name;
    uint32_t region_id;
} VSS_SysLifetimeBinding;

typedef struct {
    VSS_TypeArena arena;
    VSS_TypeEnv env;
    VSS_TypeDiagList diags;
    VSS_SysType *current_return_type;
    VSS_SysType *current_self_type;
    VSS_SysLifetimeBinding *lifetimes;
    size_t lifetime_count;
    size_t lifetime_capacity;
    uint32_t next_region_id;
    bool in_loop;
} VSS_SysTypeChecker;

void vss_sys_checker_init(VSS_SysTypeChecker *tc, const char *source_text);
void vss_sys_checker_free(VSS_SysTypeChecker *tc);

void vss_sys_checker_push_lifetimes(VSS_SysTypeChecker *tc,
                                    const char **names,
                                    const uint32_t *ids,
                                    size_t count,
                                    size_t *out_mark);
void vss_sys_checker_pop_lifetimes(VSS_SysTypeChecker *tc, size_t mark);
uint32_t vss_sys_checker_lookup_lifetime(const VSS_SysTypeChecker *tc, const char *name);

/* Detects whether source begins with `profile systems` (ignoring leading blank lines / `note` comments). */
bool vss_sys_source_has_systems_profile(const char *source_text);

/* Resolves a type string (e.g. "i32", "Option[i64]", "Result[Text, i32]", "[u8; 16]", "(i32, Bool)") */
VSS_SysType *vss_sys_resolve_type_name(VSS_SysTypeChecker *tc, const char *type_str, int line, int col);

/* Type-checks a parsed VSS AST under VSS Systems rules. Returns true iff zero errors. */
bool vss_sys_check_program(VSS_SysTypeChecker *tc, VSS_Block program);
bool vss_sys_check_stmt(VSS_SysTypeChecker *tc, VSS_Stmt *stmt);
VSS_SysType *vss_sys_check_expr(VSS_SysTypeChecker *tc, VSS_Expr *expr);

/* Direct M3 Systems type-checking primitives (for constructs pending M4 parser extension) */
VSS_SysType *vss_sys_check_cast(VSS_SysTypeChecker *tc, VSS_SysType *from, VSS_SysType *to, int line, int col);
VSS_SysType *vss_sys_check_tuple(VSS_SysTypeChecker *tc, VSS_SysType **elems, size_t count, int line, int col);
VSS_SysType *vss_sys_check_call_types(VSS_SysTypeChecker *tc,
                                      const char *fn_name,
                                      VSS_SysType *fn_type,
                                      VSS_SysType **arg_types,
                                      size_t arg_count,
                                      int line,
                                      int col);
VSS_SysType *vss_sys_check_generic_app(VSS_SysTypeChecker *tc,
                                       const char *base_name,
                                       VSS_SysType **args,
                                       size_t arg_count,
                                       int line,
                                       int col);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_TYPE_CHECK_H */
