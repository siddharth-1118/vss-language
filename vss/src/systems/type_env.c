#include "systems/type_env.h"

#include <stdlib.h>
#include <string.h>

static char *env_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *d = (char *)malloc(len + 1);
    if (d) memcpy(d, s, len + 1);
    return d;
}

static VSS_TypeScope *scope_new(VSS_TypeScope *parent) {
    VSS_TypeScope *s = (VSS_TypeScope *)calloc(1, sizeof(VSS_TypeScope));
    if (s) s->parent = parent;
    return s;
}

static void scope_free(VSS_TypeScope *s) {
    if (!s) return;
    for (size_t i = 0; i < s->count; i++) {
        free(s->symbols[i].name);
    }
    free(s->symbols);
    free(s);
}

void vss_type_env_init(VSS_TypeEnv *env) {
    env->root = scope_new(NULL);
    env->current = env->root;
}

void vss_type_env_free(VSS_TypeEnv *env) {
    VSS_TypeScope *s = env->current;
    while (s) {
        VSS_TypeScope *p = s->parent;
        scope_free(s);
        s = p;
    }
    env->current = NULL;
    env->root = NULL;
}

void vss_type_env_push_scope(VSS_TypeEnv *env) {
    VSS_TypeScope *child = scope_new(env->current);
    if (child) env->current = child;
}

void vss_type_env_pop_scope(VSS_TypeEnv *env) {
    if (!env->current || env->current == env->root) return;
    VSS_TypeScope *old = env->current;
    env->current = old->parent;
    scope_free(old);
}

const VSS_SysSymbol *vss_type_env_lookup_local(const VSS_TypeEnv *env, const char *name) {
    if (!env || !env->current || !name) return NULL;
    VSS_TypeScope *s = env->current;
    for (size_t i = 0; i < s->count; i++) {
        if (strcmp(s->symbols[i].name, name) == 0) {
            return &s->symbols[i];
        }
    }
    return NULL;
}

const VSS_SysSymbol *vss_type_env_lookup(const VSS_TypeEnv *env, const char *name) {
    if (!env || !name) return NULL;
    for (VSS_TypeScope *s = env->current; s != NULL; s = s->parent) {
        for (size_t i = 0; i < s->count; i++) {
            if (strcmp(s->symbols[i].name, name) == 0) {
                return &s->symbols[i];
            }
        }
    }
    return NULL;
}

bool vss_type_env_define(VSS_TypeEnv *env,
                         const char *name,
                         VSS_SysSymbolKind kind,
                         VSS_SysType *type,
                         bool is_mutable,
                         int line,
                         int col) {
    if (!env || !env->current || !name) return false;
    if (vss_type_env_lookup_local(env, name) != NULL) {
        return false;
    }
    VSS_TypeScope *s = env->current;
    if (s->count >= s->capacity) {
        size_t new_cap = s->capacity == 0 ? 16 : s->capacity * 2;
        VSS_SysSymbol *arr = (VSS_SysSymbol *)realloc(s->symbols, new_cap * sizeof(VSS_SysSymbol));
        if (!arr) return false;
        s->symbols = arr;
        s->capacity = new_cap;
    }
    VSS_SysSymbol *sym = &s->symbols[s->count++];
    sym->name = env_strdup(name);
    sym->kind = kind;
    sym->type = type;
    sym->is_mutable = is_mutable;
    sym->decl_line = line;
    sym->decl_col = col;
    return true;
}

bool vss_type_env_update_var_type(VSS_TypeEnv *env, const char *name, VSS_SysType *new_type) {
    if (!env || !name || !new_type) return false;
    for (VSS_TypeScope *s = env->current; s != NULL; s = s->parent) {
        for (size_t i = 0; i < s->count; i++) {
            if (strcmp(s->symbols[i].name, name) == 0 && s->symbols[i].kind == VSS_SYM_VAR) {
                s->symbols[i].type = new_type;
                return true;
            }
        }
    }
    return false;
}
