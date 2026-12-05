#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "env.h"

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

static uint32_t env_hash_str(const char *s) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}

static void env_rehash(VSS_Env *env, size_t new_cap) {
    size_t *new_buckets = calloc(new_cap, sizeof(size_t));
    if (!new_buckets) return;
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < env->count; i++) {
        uint32_t h = env_hash_str(env->items[i].name);
        size_t idx = h & mask;
        while (new_buckets[idx] != 0) {
            idx = (idx + 1) & mask;
        }
        new_buckets[idx] = i + 1;
    }
    free(env->buckets);
    env->buckets = new_buckets;
    env->bucket_capacity = new_cap;
}

static ptrdiff_t env_find_local(const VSS_Env *env, const char *name) {
    if (!env || env->count == 0 || env->bucket_capacity == 0) return -1;
    size_t mask = env->bucket_capacity - 1;
    size_t idx = env_hash_str(name) & mask;
    while (env->buckets[idx] != 0) {
        size_t item_idx = env->buckets[idx] - 1;
        if (strcmp(env->items[item_idx].name, name) == 0) {
            return (ptrdiff_t)item_idx;
        }
        idx = (idx + 1) & mask;
    }
    return -1;
}

static bool env_insert_local(VSS_Env *env, const char *name, VSS_Value value, bool is_constant) {
    if (env_find_local(env, name) >= 0) {
        return false; // Error: duplicate definition in same scope
    }

    if (env->count >= env->capacity) {
        size_t new_cap = env->capacity == 0 ? 16 : env->capacity * 2;
        VSS_Binding *new_items = realloc(env->items, sizeof(VSS_Binding) * new_cap);
        if (!new_items) return false;
        env->items = new_items;
        env->capacity = new_cap;
    }

    if (env->bucket_capacity == 0 || (env->count + 1) * 2 > env->bucket_capacity) {
        size_t new_bcap = env->bucket_capacity == 0 ? 32 : env->bucket_capacity * 2;
        env_rehash(env, new_bcap);
    }

    size_t item_idx = env->count++;
    VSS_Binding *b = &env->items[item_idx];
    b->name = safe_strdup(name);
    b->value = value;
    b->is_constant = is_constant;
    vss_value_retain(value);

    if (env->bucket_capacity > 0) {
        size_t mask = env->bucket_capacity - 1;
        size_t idx = env_hash_str(name) & mask;
        while (env->buckets[idx] != 0) {
            idx = (idx + 1) & mask;
        }
        env->buckets[idx] = item_idx + 1;
    }
    return true;
}

VSS_Env *vss_env_new(VSS_Env *parent) {
    VSS_Env *env = malloc(sizeof(VSS_Env));
    if (env) {
        env->ref_count = 1;
        env->items = NULL;
        env->count = 0;
        env->capacity = 0;
        env->buckets = NULL;
        env->bucket_capacity = 0;
        env->parent = parent;
        if (parent) {
            vss_env_retain(parent);
        }
    }
    return env;
}

void vss_env_retain(VSS_Env *env) {
    if (env) {
        env->ref_count++;
    }
}

void vss_env_release(VSS_Env *env) {
    if (!env) return;
    env->ref_count--;
    if (env->ref_count == 0) {
        for (size_t i = 0; i < env->count; i++) {
            free(env->items[i].name);
            vss_value_release(env->items[i].value);
        }
        free(env->items);
        free(env->buckets);
        VSS_Env *parent = env->parent;
        free(env);
        if (parent) {
            vss_env_release(parent);
        }
    }
}

bool vss_env_define(VSS_Env *env, const char *name, VSS_Value value) {
    return env_insert_local(env, name, value, false);
}

bool vss_env_define_const(VSS_Env *env, const char *name, VSS_Value value) {
    return env_insert_local(env, name, value, true);
}

bool vss_env_assign(VSS_Env *env, const char *name, VSS_Value value) {
    VSS_Env *current = env;
    while (current) {
        ptrdiff_t idx = env_find_local(current, name);
        if (idx >= 0) {
            if (current->items[idx].is_constant) {
                return false; // Error: assigning to constant
            }
            vss_value_release(current->items[idx].value);
            current->items[idx].value = value;
            vss_value_retain(value);
            return true;
        }
        current = current->parent;
    }
    return false; // Error: not defined
}

bool vss_env_get(VSS_Env *env, const char *name, VSS_Value *out_value) {
    VSS_Env *current = env;
    while (current) {
        ptrdiff_t idx = env_find_local(current, name);
        if (idx >= 0) {
            *out_value = current->items[idx].value;
            vss_value_retain(*out_value);
            return true;
        }
        current = current->parent;
    }
    return false;
}

bool vss_env_exists_local(VSS_Env *env, const char *name) {
    return env_find_local(env, name) >= 0;
}
