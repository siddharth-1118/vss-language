#ifndef VSS_SYSTEMS_TYPE_H
#define VSS_SYSTEMS_TYPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSS_SYS_TYPE_ERROR = 0,
    VSS_SYS_TYPE_UNIT,
    VSS_SYS_TYPE_BOOL,
    VSS_SYS_TYPE_I8,
    VSS_SYS_TYPE_I16,
    VSS_SYS_TYPE_I32,
    VSS_SYS_TYPE_I64,
    VSS_SYS_TYPE_U8,
    VSS_SYS_TYPE_U16,
    VSS_SYS_TYPE_U32,
    VSS_SYS_TYPE_U64,
    VSS_SYS_TYPE_F32,
    VSS_SYS_TYPE_F64,
    VSS_SYS_TYPE_CHAR,
    VSS_SYS_TYPE_TEXT,
    VSS_SYS_TYPE_INT_LIT,    /* Unconstrained integer literal; resolves to i64 */
    VSS_SYS_TYPE_FLOAT_LIT,  /* Unconstrained float literal; resolves to f64 */
    VSS_SYS_TYPE_ARRAY,      /* [T; N] */
    VSS_SYS_TYPE_SLICE,      /* Slice[T] */
    VSS_SYS_TYPE_TUPLE,      /* (T1, ..., Tn) */
    VSS_SYS_TYPE_FN,         /* task(P1, ...) -> Ret */
    VSS_SYS_TYPE_SHAPE,      /* Nominal struct */
    VSS_SYS_TYPE_CHOICES,    /* Nominal tagged enum */
    VSS_SYS_TYPE_GENERIC_PARAM, /* T */
    VSS_SYS_TYPE_GENERIC_APP,   /* Base[Arg1, ...] (e.g. Option[T], Result[T, E]) */
    VSS_SYS_TYPE_REF,           /* view T / edit T */
    VSS_SYS_TYPE_LIFETIME       /* 'a, 'static */
} VSS_SysTypeKind;

#define VSS_REGION_ANONYMOUS 0u
#define VSS_REGION_STATIC 1u
#define VSS_REGION_PARAM_BASE 2u

typedef struct VSS_SysType VSS_SysType;

typedef struct {
    char *name;
    VSS_SysType *type;
} VSS_SysField;

typedef struct {
    char *name;
    VSS_SysType **payload_types;
    size_t payload_count;
} VSS_SysVariant;

struct VSS_SysType {
    VSS_SysTypeKind kind;
    uint32_t id;
    union {
        struct {
            VSS_SysType *elem;
            size_t len;
        } array;
        struct {
            VSS_SysType *elem;
        } slice;
        struct {
            VSS_SysType **elems;
            size_t count;
        } tuple;
        struct {
            VSS_SysType **params;
            size_t param_count;
            VSS_SysType *ret;
            char **lifetime_params;
            size_t lifetime_param_count;
            uint32_t *lifetime_ids;
            uint32_t *outlives_lhs;
            uint32_t *outlives_rhs;
            size_t outlives_count;
        } fn;
        struct {
            char *name;
            VSS_SysField *fields;
            size_t field_count;
            char **generic_params;
            size_t generic_param_count;
            bool has_drop;
        } shape;
        struct {
            char *name;
            VSS_SysVariant *variants;
            size_t variant_count;
            char **generic_params;
            size_t generic_param_count;
        } choices;
        struct {
            char *name;
            uint32_t index;
        } generic_param;
        struct {
            VSS_SysType *base;
            VSS_SysType **args;
            size_t arg_count;
        } generic_app;
        struct {
            VSS_SysType *inner;
            bool is_mut;
            uint32_t region_id;
            char *region_name;
        } ref;
        struct {
            char *name;
            uint32_t region_id;
        } lifetime;
    } as;
};

/* Arena owning all allocated VSS_SysType instances and associated strings/arrays. */
typedef struct VSS_TypeArenaBlock VSS_TypeArenaBlock;

typedef struct {
    VSS_TypeArenaBlock *head;
    VSS_SysType **all_types;
    size_t type_count;
    size_t type_capacity;
    uint32_t next_id;

    /* Pre-interned singleton primitive types */
    VSS_SysType *t_error;
    VSS_SysType *t_unit;
    VSS_SysType *t_bool;
    VSS_SysType *t_i8;
    VSS_SysType *t_i16;
    VSS_SysType *t_i32;
    VSS_SysType *t_i64;
    VSS_SysType *t_u8;
    VSS_SysType *t_u16;
    VSS_SysType *t_u32;
    VSS_SysType *t_u64;
    VSS_SysType *t_f32;
    VSS_SysType *t_f64;
    VSS_SysType *t_char;
    VSS_SysType *t_text;
    VSS_SysType *t_int_lit;
    VSS_SysType *t_float_lit;

    /* Built-in generic type constructors */
    VSS_SysType *t_option_base;
    VSS_SysType *t_result_base;
    VSS_SysType *t_shared_base;
    VSS_SysType *t_sync_shared_base;
    VSS_SysType *t_mutex_base;
    VSS_SysType *t_channel_base;
    VSS_SysType *t_join_handle_base;
} VSS_TypeArena;

void vss_type_arena_init(VSS_TypeArena *arena);
void vss_type_arena_free(VSS_TypeArena *arena);

/* Primitive lookup by canonical VSS Systems name (e.g. "i32", "Bool", "Text", "Empty"). */
VSS_SysType *vss_sys_type_lookup_primitive(VSS_TypeArena *arena, const char *name);

/* Composite & generic type constructors (arena-owned) */
VSS_SysType *vss_sys_type_array(VSS_TypeArena *arena, VSS_SysType *elem, size_t len);
VSS_SysType *vss_sys_type_slice(VSS_TypeArena *arena, VSS_SysType *elem);
VSS_SysType *vss_sys_type_tuple(VSS_TypeArena *arena, VSS_SysType **elems, size_t count);
VSS_SysType *vss_sys_type_fn(VSS_TypeArena *arena, VSS_SysType **params, size_t param_count, VSS_SysType *ret);
VSS_SysType *vss_sys_type_shape(VSS_TypeArena *arena, const char *name, const char **generic_params, size_t generic_count);
void vss_sys_type_shape_set_fields(VSS_TypeArena *arena, VSS_SysType *shape, const VSS_SysField *fields, size_t field_count);
VSS_SysType *vss_sys_type_choices(VSS_TypeArena *arena, const char *name, const char **generic_params, size_t generic_count);
void vss_sys_type_choices_set_variants(VSS_TypeArena *arena, VSS_SysType *choices, const VSS_SysVariant *variants, size_t variant_count);
VSS_SysType *vss_sys_type_generic_param(VSS_TypeArena *arena, const char *name, uint32_t index);
VSS_SysType *vss_sys_type_generic_app(VSS_TypeArena *arena, VSS_SysType *base, VSS_SysType **args, size_t arg_count);
VSS_SysType *vss_sys_type_ref(VSS_TypeArena *arena, VSS_SysType *inner, bool is_mut);
VSS_SysType *vss_sys_type_ref_with_region(VSS_TypeArena *arena,
                                          VSS_SysType *inner,
                                          bool is_mut,
                                          uint32_t region_id,
                                          const char *region_name);
VSS_SysType *vss_sys_type_lifetime(VSS_TypeArena *arena, const char *name, uint32_t region_id);
void vss_sys_type_fn_set_lifetimes(VSS_TypeArena *arena,
                                   VSS_SysType *fn_type,
                                   const char **lt_names,
                                   const uint32_t *lt_ids,
                                   size_t lt_count,
                                   const uint32_t *outlives_lhs,
                                   const uint32_t *outlives_rhs,
                                   size_t outlives_count);
void vss_sys_type_shape_set_has_drop(VSS_SysType *shape, bool has_drop);
VSS_SysType *vss_sys_type_shape_field(VSS_TypeArena *arena, const VSS_SysType *shape_or_app, const char *field_name);
bool vss_sys_type_contains_ref(const VSS_SysType *t);
bool vss_sys_type_requires_dropck(const VSS_SysType *t);
uint32_t vss_sys_type_primary_region(const VSS_SysType *t);

/* Convenience constructors for Option[T], Result[T, E], and M11 concurrency types */
VSS_SysType *vss_sys_type_option(VSS_TypeArena *arena, VSS_SysType *inner);
VSS_SysType *vss_sys_type_result(VSS_TypeArena *arena, VSS_SysType *ok_type, VSS_SysType *err_type);
VSS_SysType *vss_sys_type_shared(VSS_TypeArena *arena, VSS_SysType *inner);
VSS_SysType *vss_sys_type_sync_shared(VSS_TypeArena *arena, VSS_SysType *inner);
VSS_SysType *vss_sys_type_mutex(VSS_TypeArena *arena, VSS_SysType *inner);
VSS_SysType *vss_sys_type_channel(VSS_TypeArena *arena, VSS_SysType *inner);
VSS_SysType *vss_sys_type_join_handle(VSS_TypeArena *arena, VSS_SysType *inner);

/* Type predicates, equality, unification & formatting */
bool vss_sys_type_is_integer(const VSS_SysType *t);
bool vss_sys_type_is_signed(const VSS_SysType *t);
bool vss_sys_type_is_unsigned(const VSS_SysType *t);
bool vss_sys_type_is_float(const VSS_SysType *t);
bool vss_sys_type_is_numeric(const VSS_SysType *t);
bool vss_sys_type_is_copy(const VSS_SysType *t);
bool vss_sys_type_is_send(const VSS_SysType *t);
bool vss_sys_type_is_sync(const VSS_SysType *t);
bool vss_sys_type_is_cast_valid(const VSS_SysType *from, const VSS_SysType *to);

bool vss_sys_type_equals(const VSS_SysType *a, const VSS_SysType *b);
/* Unifies literal placeholders ({integer} / {float}) with concrete numeric types; otherwise checks exact equality. */
VSS_SysType *vss_sys_type_unify(VSS_TypeArena *arena, VSS_SysType *expected, VSS_SysType *actual);
/* Resolves unconstrained {integer} -> i64 and {float} -> f64. */
VSS_SysType *vss_sys_type_resolve_defaults(VSS_TypeArena *arena, VSS_SysType *t);
/* Substitutes generic parameters in a type using args[0..arg_count-1]. */
VSS_SysType *vss_sys_type_substitute(VSS_TypeArena *arena, VSS_SysType *t, VSS_SysType **args, size_t arg_count);

/* Writes a human-readable type name into buf; returns buf. */
const char *vss_sys_type_to_string(const VSS_SysType *t, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_TYPE_H */
