#ifndef VSS_SYSTEMS_TYPE_ENV_H
#define VSS_SYSTEMS_TYPE_ENV_H

#include "systems/type.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSS_SYM_VAR,
    VSS_SYM_FN,
    VSS_SYM_TYPE,
    VSS_SYM_GENERIC_PARAM
} VSS_SysSymbolKind;

typedef struct {
    char *name;
    VSS_SysSymbolKind kind;
    VSS_SysType *type;
    bool is_mutable;
    int decl_line;
    int decl_col;
} VSS_SysSymbol;

typedef struct VSS_TypeScope {
    VSS_SysSymbol *symbols;
    size_t count;
    size_t capacity;
    struct VSS_TypeScope *parent;
} VSS_TypeScope;

typedef struct {
    VSS_TypeScope *current;
    VSS_TypeScope *root;
} VSS_TypeEnv;

void vss_type_env_init(VSS_TypeEnv *env);
void vss_type_env_free(VSS_TypeEnv *env);

void vss_type_env_push_scope(VSS_TypeEnv *env);
void vss_type_env_pop_scope(VSS_TypeEnv *env);

/* Defines a symbol in the current scope.
 * Returns false if a symbol with the same name already exists in the CURRENT scope (duplicate).
 * Shadowing in an inner scope IS allowed (returns true). */
bool vss_type_env_define(VSS_TypeEnv *env,
                         const char *name,
                         VSS_SysSymbolKind kind,
                         VSS_SysType *type,
                         bool is_mutable,
                         int line,
                         int col);

/* Looks up a symbol from current scope outward through parent scopes. */
const VSS_SysSymbol *vss_type_env_lookup(const VSS_TypeEnv *env, const char *name);

/* Looks up a symbol strictly in the current scope. */
const VSS_SysSymbol *vss_type_env_lookup_local(const VSS_TypeEnv *env, const char *name);

/* Updates an existing variable's inferred type (used when resolving {integer}/{float}). */
bool vss_type_env_update_var_type(VSS_TypeEnv *env, const char *name, VSS_SysType *new_type);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_TYPE_ENV_H */
