#include "systems/type.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VSS_TYPE_ARENA_BLOCK_SIZE 4096

struct VSS_TypeArenaBlock {
    uint8_t *data;
    size_t used;
    size_t capacity;
    struct VSS_TypeArenaBlock *next;
};

static void *arena_alloc(VSS_TypeArena *arena, size_t size, size_t align) {
    if (size == 0) size = 1;
    if (align == 0) align = sizeof(void *);

    VSS_TypeArenaBlock *blk = arena->head;
    size_t aligned = blk ? ((blk->used + align - 1) & ~(align - 1)) : 0;

    if (!blk || aligned + size > blk->capacity) {
        size_t cap = size > VSS_TYPE_ARENA_BLOCK_SIZE ? size + align : VSS_TYPE_ARENA_BLOCK_SIZE;
        VSS_TypeArenaBlock *nb = (VSS_TypeArenaBlock *)malloc(sizeof(VSS_TypeArenaBlock));
        if (!nb) return NULL;
        nb->data = (uint8_t *)malloc(cap);
        if (!nb->data) {
            free(nb);
            return NULL;
        }
        nb->used = 0;
        nb->capacity = cap;
        nb->next = arena->head;
        arena->head = nb;
        blk = nb;
        aligned = 0;
    }

    void *ptr = blk->data + aligned;
    memset(ptr, 0, size);
    blk->used = aligned + size;
    return ptr;
}

static char *arena_strdup(VSS_TypeArena *arena, const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *dst = (char *)arena_alloc(arena, len + 1, 1);
    if (dst) memcpy(dst, s, len + 1);
    return dst;
}

static VSS_SysType *arena_new_type(VSS_TypeArena *arena, VSS_SysTypeKind kind) {
    VSS_SysType *t = (VSS_SysType *)arena_alloc(arena, sizeof(VSS_SysType), sizeof(void *));
    if (!t) return NULL;
    t->kind = kind;
    t->id = arena->next_id++;

    if (arena->type_count >= arena->type_capacity) {
        size_t new_cap = arena->type_capacity == 0 ? 64 : arena->type_capacity * 2;
        VSS_SysType **arr = (VSS_SysType **)realloc(arena->all_types, new_cap * sizeof(VSS_SysType *));
        if (arr) {
            arena->all_types = arr;
            arena->type_capacity = new_cap;
        }
    }
    if (arena->type_count < arena->type_capacity) {
        arena->all_types[arena->type_count++] = t;
    }
    return t;
}

void vss_type_arena_init(VSS_TypeArena *arena) {
    memset(arena, 0, sizeof(*arena));
    arena->next_id = 1;

    arena->t_error     = arena_new_type(arena, VSS_SYS_TYPE_ERROR);
    arena->t_unit      = arena_new_type(arena, VSS_SYS_TYPE_UNIT);
    arena->t_bool      = arena_new_type(arena, VSS_SYS_TYPE_BOOL);
    arena->t_i8        = arena_new_type(arena, VSS_SYS_TYPE_I8);
    arena->t_i16       = arena_new_type(arena, VSS_SYS_TYPE_I16);
    arena->t_i32       = arena_new_type(arena, VSS_SYS_TYPE_I32);
    arena->t_i64       = arena_new_type(arena, VSS_SYS_TYPE_I64);
    arena->t_u8        = arena_new_type(arena, VSS_SYS_TYPE_U8);
    arena->t_u16       = arena_new_type(arena, VSS_SYS_TYPE_U16);
    arena->t_u32       = arena_new_type(arena, VSS_SYS_TYPE_U32);
    arena->t_u64       = arena_new_type(arena, VSS_SYS_TYPE_U64);
    arena->t_f32       = arena_new_type(arena, VSS_SYS_TYPE_F32);
    arena->t_f64       = arena_new_type(arena, VSS_SYS_TYPE_F64);
    arena->t_char      = arena_new_type(arena, VSS_SYS_TYPE_CHAR);
    arena->t_text      = arena_new_type(arena, VSS_SYS_TYPE_TEXT);
    arena->t_int_lit   = arena_new_type(arena, VSS_SYS_TYPE_INT_LIT);
    arena->t_float_lit = arena_new_type(arena, VSS_SYS_TYPE_FLOAT_LIT);

    const char *opt_params[1] = {"T"};
    arena->t_option_base = vss_sys_type_choices(arena, "Option", opt_params, 1);

    const char *res_params[2] = {"T", "E"};
    arena->t_result_base = vss_sys_type_choices(arena, "Result", res_params, 2);

    arena->t_shared_base = vss_sys_type_shape(arena, "Shared", opt_params, 1);
    arena->t_sync_shared_base = vss_sys_type_shape(arena, "SyncShared", opt_params, 1);
    arena->t_mutex_base = vss_sys_type_shape(arena, "Mutex", opt_params, 1);
    arena->t_channel_base = vss_sys_type_shape(arena, "Channel", opt_params, 1);
    arena->t_join_handle_base = vss_sys_type_shape(arena, "JoinHandle", opt_params, 1);
}

void vss_type_arena_free(VSS_TypeArena *arena) {
    VSS_TypeArenaBlock *blk = arena->head;
    while (blk) {
        VSS_TypeArenaBlock *next = blk->next;
        free(blk->data);
        free(blk);
        blk = next;
    }
    free(arena->all_types);
    memset(arena, 0, sizeof(*arena));
}

VSS_SysType *vss_sys_type_lookup_primitive(VSS_TypeArena *arena, const char *name) {
    if (!arena || !name) return NULL;
    if (strcmp(name, "Empty") == 0 || strcmp(name, "Unit") == 0) return arena->t_unit;
    if (strcmp(name, "bool") == 0 || strcmp(name, "Bool") == 0) return arena->t_bool;
    if (strcmp(name, "i8") == 0) return arena->t_i8;
    if (strcmp(name, "i16") == 0) return arena->t_i16;
    if (strcmp(name, "i32") == 0) return arena->t_i32;
    if (strcmp(name, "i64") == 0) return arena->t_i64;
    if (strcmp(name, "u8") == 0) return arena->t_u8;
    if (strcmp(name, "u16") == 0) return arena->t_u16;
    if (strcmp(name, "u32") == 0) return arena->t_u32;
    if (strcmp(name, "u64") == 0) return arena->t_u64;
    if (strcmp(name, "f32") == 0) return arena->t_f32;
    if (strcmp(name, "f64") == 0) return arena->t_f64;
    if (strcmp(name, "char") == 0 || strcmp(name, "Char") == 0) return arena->t_char;
    if (strcmp(name, "Text") == 0 || strcmp(name, "text") == 0) return arena->t_text;
    return NULL;
}

VSS_SysType *vss_sys_type_array(VSS_TypeArena *arena, VSS_SysType *elem, size_t len) {
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_ARRAY && t->as.array.len == len && vss_sys_type_equals(t->as.array.elem, elem)) {
            return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_ARRAY);
    t->as.array.elem = elem;
    t->as.array.len = len;
    return t;
}

VSS_SysType *vss_sys_type_slice(VSS_TypeArena *arena, VSS_SysType *elem) {
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_SLICE && vss_sys_type_equals(t->as.slice.elem, elem)) {
            return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_SLICE);
    t->as.slice.elem = elem;
    return t;
}

VSS_SysType *vss_sys_type_tuple(VSS_TypeArena *arena, VSS_SysType **elems, size_t count) {
    if (count == 0) return arena->t_unit;
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_TUPLE && t->as.tuple.count == count) {
            bool match = true;
            for (size_t j = 0; j < count; j++) {
                if (!vss_sys_type_equals(t->as.tuple.elems[j], elems[j])) {
                    match = false;
                    break;
                }
            }
            if (match) return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_TUPLE);
    t->as.tuple.count = count;
    t->as.tuple.elems = (VSS_SysType **)arena_alloc(arena, count * sizeof(VSS_SysType *), sizeof(void *));
    memcpy(t->as.tuple.elems, elems, count * sizeof(VSS_SysType *));
    return t;
}

static bool types_exact_with_regions(const VSS_SysType *a, const VSS_SysType *b) {
    if (a == b) return true;
    if (!a || !b || a->kind != b->kind) return false;
    if (a->kind == VSS_SYS_TYPE_REF) {
        return a->as.ref.is_mut == b->as.ref.is_mut &&
               a->as.ref.region_id == b->as.ref.region_id &&
               types_exact_with_regions(a->as.ref.inner, b->as.ref.inner);
    }
    if (a->kind == VSS_SYS_TYPE_LIFETIME) {
        return a->as.lifetime.region_id == b->as.lifetime.region_id;
    }
    return vss_sys_type_equals(a, b);
}

VSS_SysType *vss_sys_type_fn(VSS_TypeArena *arena, VSS_SysType **params, size_t param_count, VSS_SysType *ret) {
    if (!ret) ret = arena->t_unit;
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_FN &&
            t->as.fn.lifetime_param_count == 0 &&
            t->as.fn.outlives_count == 0 &&
            t->as.fn.param_count == param_count &&
            types_exact_with_regions(t->as.fn.ret, ret)) {
            bool match = true;
            for (size_t j = 0; j < param_count; j++) {
                if (!types_exact_with_regions(t->as.fn.params[j], params[j])) {
                    match = false;
                    break;
                }
            }
            if (match) return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_FN);
    t->as.fn.param_count = param_count;
    if (param_count > 0) {
        t->as.fn.params = (VSS_SysType **)arena_alloc(arena, param_count * sizeof(VSS_SysType *), sizeof(void *));
        memcpy(t->as.fn.params, params, param_count * sizeof(VSS_SysType *));
    }
    t->as.fn.ret = ret;
    return t;
}

VSS_SysType *vss_sys_type_shape(VSS_TypeArena *arena, const char *name, const char **generic_params, size_t generic_count) {
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_SHAPE);
    t->as.shape.name = arena_strdup(arena, name);
    t->as.shape.generic_param_count = generic_count;
    if (generic_count > 0 && generic_params) {
        t->as.shape.generic_params = (char **)arena_alloc(arena, generic_count * sizeof(char *), sizeof(void *));
        for (size_t i = 0; i < generic_count; i++) {
            t->as.shape.generic_params[i] = arena_strdup(arena, generic_params[i]);
        }
    }
    return t;
}

void vss_sys_type_shape_set_fields(VSS_TypeArena *arena, VSS_SysType *shape, const VSS_SysField *fields, size_t field_count) {
    if (!shape || shape->kind != VSS_SYS_TYPE_SHAPE) return;
    shape->as.shape.field_count = field_count;
    if (field_count == 0) {
        shape->as.shape.fields = NULL;
        return;
    }
    shape->as.shape.fields = (VSS_SysField *)arena_alloc(arena, field_count * sizeof(VSS_SysField), sizeof(void *));
    for (size_t i = 0; i < field_count; i++) {
        shape->as.shape.fields[i].name = arena_strdup(arena, fields[i].name);
        shape->as.shape.fields[i].type = fields[i].type;
    }
}

VSS_SysType *vss_sys_type_choices(VSS_TypeArena *arena, const char *name, const char **generic_params, size_t generic_count) {
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_CHOICES);
    t->as.choices.name = arena_strdup(arena, name);
    t->as.choices.generic_param_count = generic_count;
    if (generic_count > 0 && generic_params) {
        t->as.choices.generic_params = (char **)arena_alloc(arena, generic_count * sizeof(char *), sizeof(void *));
        for (size_t i = 0; i < generic_count; i++) {
            t->as.choices.generic_params[i] = arena_strdup(arena, generic_params[i]);
        }
    }
    return t;
}

void vss_sys_type_choices_set_variants(VSS_TypeArena *arena, VSS_SysType *choices, const VSS_SysVariant *variants, size_t variant_count) {
    if (!choices || choices->kind != VSS_SYS_TYPE_CHOICES) return;
    choices->as.choices.variant_count = variant_count;
    if (variant_count == 0) {
        choices->as.choices.variants = NULL;
        return;
    }
    choices->as.choices.variants = (VSS_SysVariant *)arena_alloc(arena, variant_count * sizeof(VSS_SysVariant), sizeof(void *));
    for (size_t i = 0; i < variant_count; i++) {
        choices->as.choices.variants[i].name = arena_strdup(arena, variants[i].name);
        choices->as.choices.variants[i].payload_count = variants[i].payload_count;
        if (variants[i].payload_count > 0 && variants[i].payload_types) {
            choices->as.choices.variants[i].payload_types =
                (VSS_SysType **)arena_alloc(arena, variants[i].payload_count * sizeof(VSS_SysType *), sizeof(void *));
            memcpy(choices->as.choices.variants[i].payload_types,
                   variants[i].payload_types,
                   variants[i].payload_count * sizeof(VSS_SysType *));
        }
    }
}

VSS_SysType *vss_sys_type_generic_param(VSS_TypeArena *arena, const char *name, uint32_t index) {
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_GENERIC_PARAM);
    t->as.generic_param.name = arena_strdup(arena, name);
    t->as.generic_param.index = index;
    return t;
}

VSS_SysType *vss_sys_type_generic_app(VSS_TypeArena *arena, VSS_SysType *base, VSS_SysType **args, size_t arg_count) {
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_GENERIC_APP &&
            t->as.generic_app.base == base &&
            t->as.generic_app.arg_count == arg_count) {
            bool match = true;
            for (size_t j = 0; j < arg_count; j++) {
                if (!vss_sys_type_equals(t->as.generic_app.args[j], args[j])) {
                    match = false;
                    break;
                }
            }
            if (match) return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_GENERIC_APP);
    t->as.generic_app.base = base;
    t->as.generic_app.arg_count = arg_count;
    if (arg_count > 0 && args) {
        t->as.generic_app.args = (VSS_SysType **)arena_alloc(arena, arg_count * sizeof(VSS_SysType *), sizeof(void *));
        memcpy(t->as.generic_app.args, args, arg_count * sizeof(VSS_SysType *));
    }
    return t;
}

VSS_SysType *vss_sys_type_option(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_option_base, args, 1);
}

VSS_SysType *vss_sys_type_result(VSS_TypeArena *arena, VSS_SysType *ok_type, VSS_SysType *err_type) {
    VSS_SysType *args[2] = {ok_type, err_type};
    return vss_sys_type_generic_app(arena, arena->t_result_base, args, 2);
}

VSS_SysType *vss_sys_type_shared(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_shared_base, args, 1);
}

VSS_SysType *vss_sys_type_sync_shared(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_sync_shared_base, args, 1);
}

VSS_SysType *vss_sys_type_mutex(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_mutex_base, args, 1);
}

VSS_SysType *vss_sys_type_channel(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_channel_base, args, 1);
}

VSS_SysType *vss_sys_type_join_handle(VSS_TypeArena *arena, VSS_SysType *inner) {
    VSS_SysType *args[1] = {inner};
    return vss_sys_type_generic_app(arena, arena->t_join_handle_base, args, 1);
}

VSS_SysType *vss_sys_type_ref_with_region(VSS_TypeArena *arena,
                                          VSS_SysType *inner,
                                          bool is_mut,
                                          uint32_t region_id,
                                          const char *region_name) {
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_REF &&
            t->as.ref.is_mut == is_mut &&
            t->as.ref.region_id == region_id &&
            types_exact_with_regions(t->as.ref.inner, inner)) {
            if (!t->as.ref.region_name && region_name) {
                t->as.ref.region_name = arena_strdup(arena, region_name);
            }
            return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_REF);
    t->as.ref.inner = inner;
    t->as.ref.is_mut = is_mut;
    t->as.ref.region_id = region_id;
    t->as.ref.region_name = region_name ? arena_strdup(arena, region_name) : NULL;
    return t;
}

VSS_SysType *vss_sys_type_ref(VSS_TypeArena *arena, VSS_SysType *inner, bool is_mut) {
    return vss_sys_type_ref_with_region(arena, inner, is_mut, VSS_REGION_ANONYMOUS, NULL);
}

VSS_SysType *vss_sys_type_lifetime(VSS_TypeArena *arena, const char *name, uint32_t region_id) {
    for (size_t i = 0; i < arena->type_count; i++) {
        VSS_SysType *t = arena->all_types[i];
        if (t->kind == VSS_SYS_TYPE_LIFETIME && t->as.lifetime.region_id == region_id &&
            ((!t->as.lifetime.name && !name) ||
             (t->as.lifetime.name && name && strcmp(t->as.lifetime.name, name) == 0))) {
            return t;
        }
    }
    VSS_SysType *t = arena_new_type(arena, VSS_SYS_TYPE_LIFETIME);
    t->as.lifetime.name = arena_strdup(arena, name ? name : "'_");
    t->as.lifetime.region_id = region_id;
    return t;
}

void vss_sys_type_fn_set_lifetimes(VSS_TypeArena *arena,
                                   VSS_SysType *fn_type,
                                   const char **lt_names,
                                   const uint32_t *lt_ids,
                                   size_t lt_count,
                                   const uint32_t *outlives_lhs,
                                   const uint32_t *outlives_rhs,
                                   size_t outlives_count) {
    if (!arena || !fn_type || fn_type->kind != VSS_SYS_TYPE_FN) return;
    fn_type->as.fn.lifetime_param_count = lt_count;
    if (lt_count > 0 && lt_names && lt_ids) {
        fn_type->as.fn.lifetime_params = (char **)arena_alloc(arena, lt_count * sizeof(char *), sizeof(void *));
        fn_type->as.fn.lifetime_ids = (uint32_t *)arena_alloc(arena, lt_count * sizeof(uint32_t), sizeof(uint32_t));
        for (size_t i = 0; i < lt_count; i++) {
            fn_type->as.fn.lifetime_params[i] = arena_strdup(arena, lt_names[i]);
            fn_type->as.fn.lifetime_ids[i] = lt_ids[i];
        }
    }
    fn_type->as.fn.outlives_count = outlives_count;
    if (outlives_count > 0 && outlives_lhs && outlives_rhs) {
        fn_type->as.fn.outlives_lhs = (uint32_t *)arena_alloc(arena, outlives_count * sizeof(uint32_t), sizeof(uint32_t));
        fn_type->as.fn.outlives_rhs = (uint32_t *)arena_alloc(arena, outlives_count * sizeof(uint32_t), sizeof(uint32_t));
        memcpy(fn_type->as.fn.outlives_lhs, outlives_lhs, outlives_count * sizeof(uint32_t));
        memcpy(fn_type->as.fn.outlives_rhs, outlives_rhs, outlives_count * sizeof(uint32_t));
    }
}

void vss_sys_type_shape_set_has_drop(VSS_SysType *shape, bool has_drop) {
    if (shape && shape->kind == VSS_SYS_TYPE_SHAPE) {
        shape->as.shape.has_drop = has_drop;
    }
}

static VSS_SysType *substitute_shape_region(VSS_TypeArena *arena,
                                            VSS_SysType *field_t,
                                            const VSS_SysType *shape,
                                            const VSS_SysType *app) {
    if (!field_t || !shape || shape->kind != VSS_SYS_TYPE_SHAPE || !app || app->kind != VSS_SYS_TYPE_GENERIC_APP) {
        return field_t;
    }
    if (field_t->kind == VSS_SYS_TYPE_REF && field_t->as.ref.region_name) {
        for (size_t i = 0; i < shape->as.shape.generic_param_count && i < app->as.generic_app.arg_count; i++) {
            if (strcmp(shape->as.shape.generic_params[i], field_t->as.ref.region_name) == 0 &&
                app->as.generic_app.args[i]->kind == VSS_SYS_TYPE_LIFETIME) {
                const VSS_SysType *lt = app->as.generic_app.args[i];
                return vss_sys_type_ref_with_region(arena, field_t->as.ref.inner, field_t->as.ref.is_mut,
                                                    lt->as.lifetime.region_id, lt->as.lifetime.name);
            }
        }
    }
    return field_t;
}

VSS_SysType *vss_sys_type_shape_field(VSS_TypeArena *arena, const VSS_SysType *shape_or_app, const char *field_name) {
    if (!shape_or_app || !field_name) return NULL;
    const VSS_SysType *shp = shape_or_app;
    const VSS_SysType *app = NULL;
    if (shape_or_app->kind == VSS_SYS_TYPE_GENERIC_APP &&
        shape_or_app->as.generic_app.base &&
        shape_or_app->as.generic_app.base->kind == VSS_SYS_TYPE_SHAPE) {
        app = shape_or_app;
        shp = shape_or_app->as.generic_app.base;
    }
    if (shp->kind != VSS_SYS_TYPE_SHAPE) return NULL;
    for (size_t i = 0; i < shp->as.shape.field_count; i++) {
        if (strcmp(shp->as.shape.fields[i].name, field_name) == 0) {
            return app ? substitute_shape_region(arena, shp->as.shape.fields[i].type, shp, app)
                       : shp->as.shape.fields[i].type;
        }
    }
    return NULL;
}

bool vss_sys_type_contains_ref(const VSS_SysType *t) {
    if (!t) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_REF:
            return true;
        case VSS_SYS_TYPE_ARRAY:
            return vss_sys_type_contains_ref(t->as.array.elem);
        case VSS_SYS_TYPE_SLICE:
            return true;
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (vss_sys_type_contains_ref(t->as.tuple.elems[i])) return true;
            }
            return false;
        case VSS_SYS_TYPE_SHAPE:
            for (size_t i = 0; i < t->as.shape.field_count; i++) {
                if (vss_sys_type_contains_ref(t->as.shape.fields[i].type)) return true;
            }
            return false;
        case VSS_SYS_TYPE_GENERIC_APP:
            if (t->as.generic_app.base && vss_sys_type_contains_ref(t->as.generic_app.base)) return true;
            for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                if (vss_sys_type_contains_ref(t->as.generic_app.args[i])) return true;
            }
            return false;
        default:
            return false;
    }
}

bool vss_sys_type_requires_dropck(const VSS_SysType *t) {
    if (!t) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_SHAPE:
            if (t->as.shape.has_drop && vss_sys_type_contains_ref(t)) return true;
            for (size_t i = 0; i < t->as.shape.field_count; i++) {
                if (vss_sys_type_requires_dropck(t->as.shape.fields[i].type)) return true;
            }
            return false;
        case VSS_SYS_TYPE_GENERIC_APP:
            if (t->as.generic_app.base && vss_sys_type_requires_dropck(t->as.generic_app.base)) return true;
            for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                if (vss_sys_type_requires_dropck(t->as.generic_app.args[i])) return true;
            }
            return false;
        case VSS_SYS_TYPE_ARRAY:
            return vss_sys_type_requires_dropck(t->as.array.elem);
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (vss_sys_type_requires_dropck(t->as.tuple.elems[i])) return true;
            }
            return false;
        default:
            return false;
    }
}

uint32_t vss_sys_type_primary_region(const VSS_SysType *t) {
    if (!t) return VSS_REGION_ANONYMOUS;
    if (t->kind == VSS_SYS_TYPE_REF) return t->as.ref.region_id;
    if (t->kind == VSS_SYS_TYPE_LIFETIME) return t->as.lifetime.region_id;
    if (t->kind == VSS_SYS_TYPE_GENERIC_APP) {
        for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
            uint32_t r = vss_sys_type_primary_region(t->as.generic_app.args[i]);
            if (r != VSS_REGION_ANONYMOUS) return r;
        }
        return vss_sys_type_primary_region(t->as.generic_app.base);
    }
    if (t->kind == VSS_SYS_TYPE_SHAPE) {
        for (size_t i = 0; i < t->as.shape.field_count; i++) {
            uint32_t r = vss_sys_type_primary_region(t->as.shape.fields[i].type);
            if (r != VSS_REGION_ANONYMOUS) return r;
        }
    }
    return VSS_REGION_ANONYMOUS;
}

bool vss_sys_type_is_signed(const VSS_SysType *t) {
    if (!t) return false;
    return t->kind == VSS_SYS_TYPE_I8 || t->kind == VSS_SYS_TYPE_I16 ||
           t->kind == VSS_SYS_TYPE_I32 || t->kind == VSS_SYS_TYPE_I64 ||
           t->kind == VSS_SYS_TYPE_INT_LIT;
}

bool vss_sys_type_is_unsigned(const VSS_SysType *t) {
    if (!t) return false;
    return t->kind == VSS_SYS_TYPE_U8 || t->kind == VSS_SYS_TYPE_U16 ||
           t->kind == VSS_SYS_TYPE_U32 || t->kind == VSS_SYS_TYPE_U64;
}

bool vss_sys_type_is_integer(const VSS_SysType *t) {
    return vss_sys_type_is_signed(t) || vss_sys_type_is_unsigned(t);
}

bool vss_sys_type_is_float(const VSS_SysType *t) {
    if (!t) return false;
    return t->kind == VSS_SYS_TYPE_F32 || t->kind == VSS_SYS_TYPE_F64 ||
           t->kind == VSS_SYS_TYPE_FLOAT_LIT;
}

bool vss_sys_type_is_numeric(const VSS_SysType *t) {
    return vss_sys_type_is_integer(t) || vss_sys_type_is_float(t);
}

bool vss_sys_type_is_copy(const VSS_SysType *t) {
    if (!t) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_ERROR:
        case VSS_SYS_TYPE_UNIT:
        case VSS_SYS_TYPE_BOOL:
        case VSS_SYS_TYPE_I8:
        case VSS_SYS_TYPE_I16:
        case VSS_SYS_TYPE_I32:
        case VSS_SYS_TYPE_I64:
        case VSS_SYS_TYPE_U8:
        case VSS_SYS_TYPE_U16:
        case VSS_SYS_TYPE_U32:
        case VSS_SYS_TYPE_U64:
        case VSS_SYS_TYPE_F32:
        case VSS_SYS_TYPE_F64:
        case VSS_SYS_TYPE_CHAR:
        case VSS_SYS_TYPE_INT_LIT:
        case VSS_SYS_TYPE_FLOAT_LIT:
        case VSS_SYS_TYPE_FN:
            return true;
        case VSS_SYS_TYPE_TEXT:
        case VSS_SYS_TYPE_SLICE:
        case VSS_SYS_TYPE_SHAPE:
        case VSS_SYS_TYPE_GENERIC_PARAM:
            return false;
        case VSS_SYS_TYPE_CHOICES:
            for (size_t i = 0; i < t->as.choices.variant_count; i++) {
                for (size_t j = 0; j < t->as.choices.variants[i].payload_count; j++) {
                    if (!vss_sys_type_is_copy(t->as.choices.variants[i].payload_types[j])) return false;
                }
            }
            return true;
        case VSS_SYS_TYPE_ARRAY:
            return vss_sys_type_is_copy(t->as.array.elem);
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (!vss_sys_type_is_copy(t->as.tuple.elems[i])) return false;
            }
            return true;
        case VSS_SYS_TYPE_GENERIC_APP:
            /* Option[T] / Result[T, E] are Copy iff all type args are Copy */
            if (t->as.generic_app.base && t->as.generic_app.base->kind == VSS_SYS_TYPE_CHOICES) {
                for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                    if (!vss_sys_type_is_copy(t->as.generic_app.args[i])) return false;
                }
                return true;
            }
            return false;
        case VSS_SYS_TYPE_REF:
            return !t->as.ref.is_mut;
        case VSS_SYS_TYPE_LIFETIME:
            return true;
    }
    return false;
}

static bool is_named_generic_base(const VSS_SysType *base, const char *name) {
    if (!base || !name) return false;
    if (base->kind == VSS_SYS_TYPE_SHAPE && base->as.shape.name) {
        return strcmp(base->as.shape.name, name) == 0;
    }
    if (base->kind == VSS_SYS_TYPE_CHOICES && base->as.choices.name) {
        return strcmp(base->as.choices.name, name) == 0;
    }
    return false;
}

static bool type_is_send_depth(const VSS_SysType *t, int depth);
static bool type_is_sync_depth(const VSS_SysType *t, int depth);

static bool type_is_send_depth(const VSS_SysType *t, int depth) {
    if (!t || depth > 64) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_UNIT:
        case VSS_SYS_TYPE_BOOL:
        case VSS_SYS_TYPE_I8:
        case VSS_SYS_TYPE_I16:
        case VSS_SYS_TYPE_I32:
        case VSS_SYS_TYPE_I64:
        case VSS_SYS_TYPE_U8:
        case VSS_SYS_TYPE_U16:
        case VSS_SYS_TYPE_U32:
        case VSS_SYS_TYPE_U64:
        case VSS_SYS_TYPE_F32:
        case VSS_SYS_TYPE_F64:
        case VSS_SYS_TYPE_CHAR:
        case VSS_SYS_TYPE_TEXT:
        case VSS_SYS_TYPE_INT_LIT:
        case VSS_SYS_TYPE_FLOAT_LIT:
        case VSS_SYS_TYPE_FN:
        case VSS_SYS_TYPE_LIFETIME:
            return true;
        case VSS_SYS_TYPE_ARRAY:
            return type_is_send_depth(t->as.array.elem, depth + 1);
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (!type_is_send_depth(t->as.tuple.elems[i], depth + 1)) return false;
            }
            return true;
        case VSS_SYS_TYPE_SHAPE:
            for (size_t i = 0; i < t->as.shape.field_count; i++) {
                if (!type_is_send_depth(t->as.shape.fields[i].type, depth + 1)) return false;
            }
            return true;
        case VSS_SYS_TYPE_CHOICES:
            for (size_t i = 0; i < t->as.choices.variant_count; i++) {
                for (size_t j = 0; j < t->as.choices.variants[i].payload_count; j++) {
                    if (!type_is_send_depth(t->as.choices.variants[i].payload_types[j], depth + 1)) return false;
                }
            }
            return true;
        case VSS_SYS_TYPE_REF:
            /* view T is Send iff T: Sync; edit T is Send iff T: Send (and lifetime checked at spawn) */
            if (!t->as.ref.is_mut) {
                return type_is_sync_depth(t->as.ref.inner, depth + 1);
            }
            return type_is_send_depth(t->as.ref.inner, depth + 1);
        case VSS_SYS_TYPE_GENERIC_APP: {
            const VSS_SysType *base = t->as.generic_app.base;
            if (is_named_generic_base(base, "Shared")) {
                return false; /* Non-atomic RC is strictly !Send */
            }
            if (is_named_generic_base(base, "SyncShared")) {
                return t->as.generic_app.arg_count == 1 &&
                       type_is_send_depth(t->as.generic_app.args[0], depth + 1) &&
                       type_is_sync_depth(t->as.generic_app.args[0], depth + 1);
            }
            if (is_named_generic_base(base, "Mutex") ||
                is_named_generic_base(base, "Channel") ||
                is_named_generic_base(base, "JoinHandle")) {
                return t->as.generic_app.arg_count == 1 &&
                       type_is_send_depth(t->as.generic_app.args[0], depth + 1);
            }
            if (is_named_generic_base(base, "Option") ||
                is_named_generic_base(base, "Result")) {
                for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                    if (!type_is_send_depth(t->as.generic_app.args[i], depth + 1)) return false;
                }
                return true;
            }
            return false;
        }
        default:
            return false;
    }
}

bool vss_sys_type_is_send(const VSS_SysType *t) {
    return type_is_send_depth(t, 0);
}

bool vss_sys_type_is_sync(const VSS_SysType *t) {
    return type_is_sync_depth(t, 0);
}

static bool type_is_sync_depth(const VSS_SysType *t, int depth) {
    if (!t || depth > 64) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_UNIT:
        case VSS_SYS_TYPE_BOOL:
        case VSS_SYS_TYPE_I8:
        case VSS_SYS_TYPE_I16:
        case VSS_SYS_TYPE_I32:
        case VSS_SYS_TYPE_I64:
        case VSS_SYS_TYPE_U8:
        case VSS_SYS_TYPE_U16:
        case VSS_SYS_TYPE_U32:
        case VSS_SYS_TYPE_U64:
        case VSS_SYS_TYPE_F32:
        case VSS_SYS_TYPE_F64:
        case VSS_SYS_TYPE_CHAR:
        case VSS_SYS_TYPE_TEXT:
        case VSS_SYS_TYPE_INT_LIT:
        case VSS_SYS_TYPE_FLOAT_LIT:
        case VSS_SYS_TYPE_FN:
        case VSS_SYS_TYPE_LIFETIME:
            return true;
        case VSS_SYS_TYPE_ARRAY:
            return type_is_sync_depth(t->as.array.elem, depth + 1);
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (!type_is_sync_depth(t->as.tuple.elems[i], depth + 1)) return false;
            }
            return true;
        case VSS_SYS_TYPE_SHAPE:
            for (size_t i = 0; i < t->as.shape.field_count; i++) {
                if (!type_is_sync_depth(t->as.shape.fields[i].type, depth + 1)) return false;
            }
            return true;
        case VSS_SYS_TYPE_CHOICES:
            for (size_t i = 0; i < t->as.choices.variant_count; i++) {
                for (size_t j = 0; j < t->as.choices.variants[i].payload_count; j++) {
                    if (!type_is_sync_depth(t->as.choices.variants[i].payload_types[j], depth + 1)) return false;
                }
            }
            return true;
        case VSS_SYS_TYPE_REF:
            /* edit T is NEVER Sync; view T is Sync iff T: Sync */
            if (t->as.ref.is_mut) return false;
            return type_is_sync_depth(t->as.ref.inner, depth + 1);
        case VSS_SYS_TYPE_GENERIC_APP: {
            const VSS_SysType *base = t->as.generic_app.base;
            if (is_named_generic_base(base, "Shared") ||
                is_named_generic_base(base, "JoinHandle")) {
                return false;
            }
            if (is_named_generic_base(base, "SyncShared")) {
                return t->as.generic_app.arg_count == 1 &&
                       type_is_send_depth(t->as.generic_app.args[0], depth + 1) &&
                       type_is_sync_depth(t->as.generic_app.args[0], depth + 1);
            }
            if (is_named_generic_base(base, "Mutex") ||
                is_named_generic_base(base, "Channel")) {
                /* Mutual exclusion / synchronized queue makes Mutex[T] and Channel[T] Sync iff T: Send */
                return t->as.generic_app.arg_count == 1 &&
                       type_is_send_depth(t->as.generic_app.args[0], depth + 1);
            }
            if (is_named_generic_base(base, "Option") ||
                is_named_generic_base(base, "Result")) {
                for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                    if (!type_is_sync_depth(t->as.generic_app.args[i], depth + 1)) return false;
                }
                return true;
            }
            return false;
        }
        default:
            return false;
    }
}

bool vss_sys_type_is_cast_valid(const VSS_SysType *from, const VSS_SysType *to) {
    if (!from || !to) return false;
    if (from->kind == VSS_SYS_TYPE_ERROR || to->kind == VSS_SYS_TYPE_ERROR) return true;
    if (vss_sys_type_equals(from, to)) return true;

    /* Numeric <-> Numeric */
    if (vss_sys_type_is_numeric(from) && vss_sys_type_is_numeric(to)) return true;
    /* Bool -> Integer */
    if (from->kind == VSS_SYS_TYPE_BOOL && vss_sys_type_is_integer(to)) return true;
    /* Char <-> u8 / u32 / i32 / i64 */
    if (from->kind == VSS_SYS_TYPE_CHAR && vss_sys_type_is_integer(to)) return true;
    if (from->kind == VSS_SYS_TYPE_U8 && to->kind == VSS_SYS_TYPE_CHAR) return true;
    if (from->kind == VSS_SYS_TYPE_U32 && to->kind == VSS_SYS_TYPE_CHAR) return true;

    return false;
}

bool vss_sys_type_equals(const VSS_SysType *a, const VSS_SysType *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;

    switch (a->kind) {
        case VSS_SYS_TYPE_ARRAY:
            return a->as.array.len == b->as.array.len &&
                   vss_sys_type_equals(a->as.array.elem, b->as.array.elem);
        case VSS_SYS_TYPE_SLICE:
            return vss_sys_type_equals(a->as.slice.elem, b->as.slice.elem);
        case VSS_SYS_TYPE_TUPLE:
            if (a->as.tuple.count != b->as.tuple.count) return false;
            for (size_t i = 0; i < a->as.tuple.count; i++) {
                if (!vss_sys_type_equals(a->as.tuple.elems[i], b->as.tuple.elems[i])) return false;
            }
            return true;
        case VSS_SYS_TYPE_FN:
            if (a->as.fn.param_count != b->as.fn.param_count) return false;
            if (!vss_sys_type_equals(a->as.fn.ret, b->as.fn.ret)) return false;
            for (size_t i = 0; i < a->as.fn.param_count; i++) {
                if (!vss_sys_type_equals(a->as.fn.params[i], b->as.fn.params[i])) return false;
            }
            return true;
        case VSS_SYS_TYPE_SHAPE:
        case VSS_SYS_TYPE_CHOICES:
            return a->id == b->id;
        case VSS_SYS_TYPE_GENERIC_PARAM:
            return a->as.generic_param.index == b->as.generic_param.index &&
                   strcmp(a->as.generic_param.name, b->as.generic_param.name) == 0;
        case VSS_SYS_TYPE_GENERIC_APP:
            if (!vss_sys_type_equals(a->as.generic_app.base, b->as.generic_app.base)) return false;
            if (a->as.generic_app.arg_count != b->as.generic_app.arg_count) return false;
            for (size_t i = 0; i < a->as.generic_app.arg_count; i++) {
                if (!vss_sys_type_equals(a->as.generic_app.args[i], b->as.generic_app.args[i])) return false;
            }
            return true;
        case VSS_SYS_TYPE_REF:
            return a->as.ref.is_mut == b->as.ref.is_mut &&
                   vss_sys_type_equals(a->as.ref.inner, b->as.ref.inner);
        case VSS_SYS_TYPE_LIFETIME:
            return true;
        default:
            return true;
    }
}

VSS_SysType *vss_sys_type_unify(VSS_TypeArena *arena, VSS_SysType *expected, VSS_SysType *actual) {
    if (!expected || !actual) return NULL;
    if (expected->kind == VSS_SYS_TYPE_ERROR || actual->kind == VSS_SYS_TYPE_ERROR) return arena->t_error;
    if (vss_sys_type_equals(expected, actual)) return expected;

    /* Integer literal inference unification */
    if (actual->kind == VSS_SYS_TYPE_INT_LIT && vss_sys_type_is_integer(expected)) return expected;
    if (expected->kind == VSS_SYS_TYPE_INT_LIT && vss_sys_type_is_integer(actual)) return actual;

    /* Float literal inference unification */
    if (actual->kind == VSS_SYS_TYPE_FLOAT_LIT && vss_sys_type_is_float(expected)) return expected;
    if (expected->kind == VSS_SYS_TYPE_FLOAT_LIT && vss_sys_type_is_float(actual)) return actual;

    /* Recursive unification for arrays, slices, tuples, generic apps */
    if (expected->kind == VSS_SYS_TYPE_ARRAY && actual->kind == VSS_SYS_TYPE_ARRAY &&
        expected->as.array.len == actual->as.array.len) {
        VSS_SysType *u = vss_sys_type_unify(arena, expected->as.array.elem, actual->as.array.elem);
        return u ? vss_sys_type_array(arena, u, expected->as.array.len) : NULL;
    }
    if (expected->kind == VSS_SYS_TYPE_SLICE && actual->kind == VSS_SYS_TYPE_SLICE) {
        VSS_SysType *u = vss_sys_type_unify(arena, expected->as.slice.elem, actual->as.slice.elem);
        return u ? vss_sys_type_slice(arena, u) : NULL;
    }
    if (expected->kind == VSS_SYS_TYPE_REF && actual->kind == VSS_SYS_TYPE_REF &&
        expected->as.ref.is_mut == actual->as.ref.is_mut) {
        VSS_SysType *u = vss_sys_type_unify(arena, expected->as.ref.inner, actual->as.ref.inner);
        if (!u) return NULL;
        uint32_t rid = expected->as.ref.region_id ? expected->as.ref.region_id : actual->as.ref.region_id;
        const char *rname = expected->as.ref.region_name ? expected->as.ref.region_name : actual->as.ref.region_name;
        return vss_sys_type_ref_with_region(arena, u, expected->as.ref.is_mut, rid, rname);
    }
    /* Allow lifetime-parameterized shape literal (VSS_SYS_TYPE_SHAPE) to unify with Holder['a] (GENERIC_APP). */
    if (expected->kind == VSS_SYS_TYPE_GENERIC_APP && actual->kind == VSS_SYS_TYPE_SHAPE &&
        vss_sys_type_equals(expected->as.generic_app.base, actual)) {
        return expected;
    }
    if (actual->kind == VSS_SYS_TYPE_GENERIC_APP && expected->kind == VSS_SYS_TYPE_SHAPE &&
        vss_sys_type_equals(actual->as.generic_app.base, expected)) {
        return actual;
    }
    if (expected->kind == VSS_SYS_TYPE_TUPLE && actual->kind == VSS_SYS_TYPE_TUPLE &&
        expected->as.tuple.count == actual->as.tuple.count) {
        size_t n = expected->as.tuple.count;
        VSS_SysType **elems = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
        for (size_t i = 0; i < n; i++) {
            elems[i] = vss_sys_type_unify(arena, expected->as.tuple.elems[i], actual->as.tuple.elems[i]);
            if (!elems[i]) {
                free(elems);
                return NULL;
            }
        }
        VSS_SysType *res = vss_sys_type_tuple(arena, elems, n);
        free(elems);
        return res;
    }
    if (expected->kind == VSS_SYS_TYPE_GENERIC_APP && actual->kind == VSS_SYS_TYPE_GENERIC_APP &&
        vss_sys_type_equals(expected->as.generic_app.base, actual->as.generic_app.base) &&
        expected->as.generic_app.arg_count == actual->as.generic_app.arg_count) {
        size_t n = expected->as.generic_app.arg_count;
        VSS_SysType **args = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
        for (size_t i = 0; i < n; i++) {
            args[i] = vss_sys_type_unify(arena, expected->as.generic_app.args[i], actual->as.generic_app.args[i]);
            if (!args[i]) {
                free(args);
                return NULL;
            }
        }
        VSS_SysType *res = vss_sys_type_generic_app(arena, expected->as.generic_app.base, args, n);
        free(args);
        return res;
    }
    return NULL;
}

VSS_SysType *vss_sys_type_resolve_defaults(VSS_TypeArena *arena, VSS_SysType *t) {
    if (!t) return NULL;
    if (t->kind == VSS_SYS_TYPE_INT_LIT) return arena->t_i64;
    if (t->kind == VSS_SYS_TYPE_FLOAT_LIT) return arena->t_f64;
    if (t->kind == VSS_SYS_TYPE_ARRAY) {
        return vss_sys_type_array(arena, vss_sys_type_resolve_defaults(arena, t->as.array.elem), t->as.array.len);
    }
    if (t->kind == VSS_SYS_TYPE_TUPLE) {
        size_t n = t->as.tuple.count;
        VSS_SysType **elems = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
        for (size_t i = 0; i < n; i++) {
            elems[i] = vss_sys_type_resolve_defaults(arena, t->as.tuple.elems[i]);
        }
        VSS_SysType *res = vss_sys_type_tuple(arena, elems, n);
        free(elems);
        return res;
    }
    if (t->kind == VSS_SYS_TYPE_GENERIC_APP) {
        size_t n = t->as.generic_app.arg_count;
        VSS_SysType **args = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
        for (size_t i = 0; i < n; i++) {
            args[i] = vss_sys_type_resolve_defaults(arena, t->as.generic_app.args[i]);
        }
        VSS_SysType *res = vss_sys_type_generic_app(arena, t->as.generic_app.base, args, n);
        free(args);
        return res;
    }
    return t;
}

VSS_SysType *vss_sys_type_substitute(VSS_TypeArena *arena, VSS_SysType *t, VSS_SysType **args, size_t arg_count) {
    if (!t) return NULL;
    switch (t->kind) {
        case VSS_SYS_TYPE_GENERIC_PARAM:
            if (t->as.generic_param.index < arg_count) return args[t->as.generic_param.index];
            return t;
        case VSS_SYS_TYPE_ARRAY:
            return vss_sys_type_array(arena, vss_sys_type_substitute(arena, t->as.array.elem, args, arg_count), t->as.array.len);
        case VSS_SYS_TYPE_SLICE:
            return vss_sys_type_slice(arena, vss_sys_type_substitute(arena, t->as.slice.elem, args, arg_count));
        case VSS_SYS_TYPE_TUPLE: {
            size_t n = t->as.tuple.count;
            VSS_SysType **elems = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
            for (size_t i = 0; i < n; i++) {
                elems[i] = vss_sys_type_substitute(arena, t->as.tuple.elems[i], args, arg_count);
            }
            VSS_SysType *res = vss_sys_type_tuple(arena, elems, n);
            free(elems);
            return res;
        }
        case VSS_SYS_TYPE_GENERIC_APP: {
            size_t n = t->as.generic_app.arg_count;
            VSS_SysType **new_args = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
            for (size_t i = 0; i < n; i++) {
                new_args[i] = vss_sys_type_substitute(arena, t->as.generic_app.args[i], args, arg_count);
            }
            VSS_SysType *res = vss_sys_type_generic_app(arena, t->as.generic_app.base, new_args, n);
            free(new_args);
            return res;
        }
        case VSS_SYS_TYPE_REF:
            return vss_sys_type_ref_with_region(
                arena,
                vss_sys_type_substitute(arena, t->as.ref.inner, args, arg_count),
                t->as.ref.is_mut,
                t->as.ref.region_id,
                t->as.ref.region_name);
        default:
            return t;
    }
}

static void fmt_append(char **p, size_t *rem, const char *s) {
    if (*rem <= 1) return;
    size_t n = strlen(s);
    if (n >= *rem) n = *rem - 1;
    memcpy(*p, s, n);
    *p += n;
    *rem -= n;
    **p = '\0';
}

static void fmt_type(const VSS_SysType *t, char **p, size_t *rem) {
    if (!t) {
        fmt_append(p, rem, "<null>");
        return;
    }
    switch (t->kind) {
        case VSS_SYS_TYPE_ERROR:     fmt_append(p, rem, "<error>"); break;
        case VSS_SYS_TYPE_UNIT:      fmt_append(p, rem, "Empty"); break;
        case VSS_SYS_TYPE_BOOL:      fmt_append(p, rem, "Bool"); break;
        case VSS_SYS_TYPE_I8:        fmt_append(p, rem, "i8"); break;
        case VSS_SYS_TYPE_I16:       fmt_append(p, rem, "i16"); break;
        case VSS_SYS_TYPE_I32:       fmt_append(p, rem, "i32"); break;
        case VSS_SYS_TYPE_I64:       fmt_append(p, rem, "i64"); break;
        case VSS_SYS_TYPE_U8:        fmt_append(p, rem, "u8"); break;
        case VSS_SYS_TYPE_U16:       fmt_append(p, rem, "u16"); break;
        case VSS_SYS_TYPE_U32:       fmt_append(p, rem, "u32"); break;
        case VSS_SYS_TYPE_U64:       fmt_append(p, rem, "u64"); break;
        case VSS_SYS_TYPE_F32:       fmt_append(p, rem, "f32"); break;
        case VSS_SYS_TYPE_F64:       fmt_append(p, rem, "f64"); break;
        case VSS_SYS_TYPE_CHAR:      fmt_append(p, rem, "Char"); break;
        case VSS_SYS_TYPE_TEXT:      fmt_append(p, rem, "Text"); break;
        case VSS_SYS_TYPE_INT_LIT:   fmt_append(p, rem, "{integer}"); break;
        case VSS_SYS_TYPE_FLOAT_LIT: fmt_append(p, rem, "{float}"); break;
        case VSS_SYS_TYPE_ARRAY: {
            char num[32];
            fmt_append(p, rem, "[");
            fmt_type(t->as.array.elem, p, rem);
            snprintf(num, sizeof(num), "; %zu]", t->as.array.len);
            fmt_append(p, rem, num);
            break;
        }
        case VSS_SYS_TYPE_SLICE:
            fmt_append(p, rem, "Slice[");
            fmt_type(t->as.slice.elem, p, rem);
            fmt_append(p, rem, "]");
            break;
        case VSS_SYS_TYPE_TUPLE:
            fmt_append(p, rem, "(");
            for (size_t i = 0; i < t->as.tuple.count; i++) {
                if (i > 0) fmt_append(p, rem, ", ");
                fmt_type(t->as.tuple.elems[i], p, rem);
            }
            fmt_append(p, rem, ")");
            break;
        case VSS_SYS_TYPE_FN:
            fmt_append(p, rem, "task(");
            for (size_t i = 0; i < t->as.fn.param_count; i++) {
                if (i > 0) fmt_append(p, rem, ", ");
                fmt_type(t->as.fn.params[i], p, rem);
            }
            fmt_append(p, rem, ") -> ");
            fmt_type(t->as.fn.ret, p, rem);
            break;
        case VSS_SYS_TYPE_SHAPE:
            fmt_append(p, rem, t->as.shape.name ? t->as.shape.name : "<shape>");
            break;
        case VSS_SYS_TYPE_CHOICES:
            fmt_append(p, rem, t->as.choices.name ? t->as.choices.name : "<choices>");
            break;
        case VSS_SYS_TYPE_GENERIC_PARAM:
            fmt_append(p, rem, t->as.generic_param.name ? t->as.generic_param.name : "T");
            break;
        case VSS_SYS_TYPE_GENERIC_APP:
            fmt_type(t->as.generic_app.base, p, rem);
            fmt_append(p, rem, "[");
            for (size_t i = 0; i < t->as.generic_app.arg_count; i++) {
                if (i > 0) fmt_append(p, rem, ", ");
                fmt_type(t->as.generic_app.args[i], p, rem);
            }
            fmt_append(p, rem, "]");
            break;
        case VSS_SYS_TYPE_REF:
            fmt_append(p, rem, t->as.ref.is_mut ? "edit " : "view ");
            if (t->as.ref.region_name) {
                fmt_append(p, rem, t->as.ref.region_name);
                fmt_append(p, rem, " ");
            }
            fmt_type(t->as.ref.inner, p, rem);
            break;
        case VSS_SYS_TYPE_LIFETIME:
            fmt_append(p, rem, t->as.lifetime.name ? t->as.lifetime.name : "'_");
            break;
    }
}

const char *vss_sys_type_to_string(const VSS_SysType *t, char *buf, size_t buf_size) {
    if (!buf || buf_size == 0) return "";
    char *p = buf;
    size_t rem = buf_size;
    *p = '\0';
    fmt_type(t, &p, &rem);
    return buf;
}
