#include "systems/layout.h"

#include <stdlib.h>
#include <string.h>

size_t vss_layout_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    if (rem == 0) return val;
    size_t pad = align - rem;
    if (val > SIZE_MAX - pad) return SIZE_MAX;
    return val + pad;
}

static bool is_option_type(const VSS_SysType *t) {
    return t && t->kind == VSS_SYS_TYPE_GENERIC_APP &&
           t->as.generic_app.base &&
           t->as.generic_app.base->kind == VSS_SYS_TYPE_CHOICES &&
           t->as.generic_app.base->as.choices.name &&
           strcmp(t->as.generic_app.base->as.choices.name, "Option") == 0 &&
           t->as.generic_app.arg_count == 1;
}

static bool is_concurrency_handle_type(const VSS_SysType *t) {
    if (!t || t->kind != VSS_SYS_TYPE_GENERIC_APP || !t->as.generic_app.base ||
        t->as.generic_app.base->kind != VSS_SYS_TYPE_SHAPE ||
        !t->as.generic_app.base->as.shape.name ||
        t->as.generic_app.arg_count != 1) {
        return false;
    }
    const char *nm = t->as.generic_app.base->as.shape.name;
    return strcmp(nm, "Shared") == 0 ||
           strcmp(nm, "SyncShared") == 0 ||
           strcmp(nm, "Mutex") == 0 ||
           strcmp(nm, "Channel") == 0 ||
           strcmp(nm, "JoinHandle") == 0;
}

static bool shape_needs_drop(const VSS_SysType *base) {
    if (!base || base->kind != VSS_SYS_TYPE_SHAPE) return false;
    if (base->as.shape.has_drop) return true;
    for (size_t i = 0; i < base->as.shape.field_count; i++) {
        if (vss_layout_type_needs_drop(base->as.shape.fields[i].type)) return true;
    }
    return false;
}

static bool compute_shape_layout(const VSS_TargetConfig *target,
                                 const VSS_SysType *base,
                                 VSS_TypeLayout *out) {
    if (!base || base->kind != VSS_SYS_TYPE_SHAPE) return false;
    size_t cnt = base->as.shape.field_count;
    out->field_count = cnt;
    out->field_offsets = cnt > 0 ? (size_t *)calloc(cnt, sizeof(size_t)) : NULL;
    size_t off = 0;
    size_t max_align = 1;
    for (size_t i = 0; i < cnt; i++) {
        VSS_TypeLayout fl;
        if (!vss_layout_compute(target, base->as.shape.fields[i].type, &fl)) {
            vss_layout_free(out);
            return false;
        }
        if (fl.align > max_align) max_align = fl.align;
        off = vss_layout_align_up(off, fl.align);
        out->field_offsets[i] = off;
        off += fl.size;
        if (fl.needs_drop) out->needs_drop = true;
        vss_layout_free(&fl);
    }
    if (base->as.shape.has_drop) out->needs_drop = true;
    out->align = max_align;
    out->size = vss_layout_align_up(off, max_align);
    if (out->size == 0) out->size = 1;
    out->is_aggregate = true;
    return true;
}

bool vss_layout_type_needs_drop(const VSS_SysType *ty) {
    if (!ty) return false;
    switch (ty->kind) {
        case VSS_SYS_TYPE_TEXT:
            return true;
        case VSS_SYS_TYPE_ARRAY:
            return vss_layout_type_needs_drop(ty->as.array.elem);
        case VSS_SYS_TYPE_TUPLE:
            for (size_t i = 0; i < ty->as.tuple.count; i++) {
                if (vss_layout_type_needs_drop(ty->as.tuple.elems[i])) return true;
            }
            return false;
        case VSS_SYS_TYPE_SHAPE:
            return shape_needs_drop(ty);
        case VSS_SYS_TYPE_GENERIC_APP:
            if (is_option_type(ty)) {
                return vss_layout_type_needs_drop(ty->as.generic_app.args[0]);
            }
            if (is_concurrency_handle_type(ty)) {
                return true;
            }
            if (ty->as.generic_app.base && ty->as.generic_app.base->kind == VSS_SYS_TYPE_SHAPE) {
                return shape_needs_drop(ty->as.generic_app.base);
            }
            return false;
        default:
            return false;
    }
}

void vss_layout_free(VSS_TypeLayout *layout) {
    if (!layout) return;
    free(layout->field_offsets);
    memset(layout, 0, sizeof(*layout));
}

bool vss_layout_compute(const VSS_TargetConfig *target,
                        const VSS_SysType *ty,
                        VSS_TypeLayout *out) {
    if (!target || !ty || !out) return false;
    memset(out, 0, sizeof(*out));
    size_t ptr_sz = target->pointer_size ? target->pointer_size : 8;

    switch (ty->kind) {
        case VSS_SYS_TYPE_UNIT:
            out->size = 0; out->align = 1;
            return true;
        case VSS_SYS_TYPE_BOOL:
        case VSS_SYS_TYPE_I8:
        case VSS_SYS_TYPE_U8:
            out->size = 1; out->align = 1;
            return true;
        case VSS_SYS_TYPE_I16:
        case VSS_SYS_TYPE_U16:
            out->size = 2; out->align = 2;
            return true;
        case VSS_SYS_TYPE_I32:
        case VSS_SYS_TYPE_U32:
        case VSS_SYS_TYPE_F32:
        case VSS_SYS_TYPE_CHAR:
            out->size = 4; out->align = 4;
            return true;
        case VSS_SYS_TYPE_I64:
        case VSS_SYS_TYPE_U64:
        case VSS_SYS_TYPE_F64:
            out->size = 8; out->align = 8;
            return true;
        case VSS_SYS_TYPE_REF:
            out->size = ptr_sz; out->align = ptr_sz;
            return true;

        case VSS_SYS_TYPE_TEXT:
            /* VssText = { ptr: *mut u8, len: u64, cap: u64 } */
            out->size = ptr_sz + 16;
            out->align = ptr_sz > 8 ? ptr_sz : 8;
            out->is_aggregate = true;
            out->needs_drop = true;
            out->field_count = 3;
            out->field_offsets = (size_t *)calloc(3, sizeof(size_t));
            out->field_offsets[0] = 0;
            out->field_offsets[1] = ptr_sz;
            out->field_offsets[2] = ptr_sz + 8;
            return true;

        case VSS_SYS_TYPE_ARRAY: {
            VSS_TypeLayout elem;
            if (!vss_layout_compute(target, ty->as.array.elem, &elem)) return false;
            if (elem.align > 1 && elem.size > SIZE_MAX - elem.align) {
                vss_layout_free(&elem);
                return false;
            }
            size_t stride = vss_layout_align_up(elem.size, elem.align);
            if (ty->as.array.len > 0 && stride > SIZE_MAX / ty->as.array.len) {
                vss_layout_free(&elem);
                return false;
            }
            out->align = elem.align ? elem.align : 1;
            out->stride = stride;
            out->size = stride * ty->as.array.len;
            if (out->size == 0) out->size = 1;
            out->is_aggregate = true;
            out->needs_drop = elem.needs_drop;
            vss_layout_free(&elem);
            return true;
        }

        case VSS_SYS_TYPE_TUPLE: {
            size_t cnt = ty->as.tuple.count;
            out->field_count = cnt;
            out->field_offsets = cnt > 0 ? (size_t *)calloc(cnt, sizeof(size_t)) : NULL;
            size_t off = 0;
            size_t max_align = 1;
            for (size_t i = 0; i < cnt; i++) {
                VSS_TypeLayout fl;
                if (!vss_layout_compute(target, ty->as.tuple.elems[i], &fl)) {
                    vss_layout_free(out);
                    return false;
                }
                if (fl.align > max_align) max_align = fl.align;
                off = vss_layout_align_up(off, fl.align);
                out->field_offsets[i] = off;
                off += fl.size;
                if (fl.needs_drop) out->needs_drop = true;
                vss_layout_free(&fl);
            }
            out->align = max_align;
            out->size = vss_layout_align_up(off, max_align);
            if (out->size == 0) out->size = 1;
            out->is_aggregate = true;
            return true;
        }

        case VSS_SYS_TYPE_SHAPE:
            return compute_shape_layout(target, ty, out);

        case VSS_SYS_TYPE_CHOICES:
            /* Unit-variant choices represented as u32 discriminant */
            out->size = 4;
            out->align = 4;
            return true;

        case VSS_SYS_TYPE_GENERIC_APP: {
            if (is_option_type(ty)) {
                VSS_TypeLayout inner;
                if (!vss_layout_compute(target, ty->as.generic_app.args[0], &inner)) return false;
                size_t max_align = inner.align > 1 ? inner.align : 1;
                size_t payload_off = vss_layout_align_up(1, inner.align);
                out->field_count = 2;
                out->field_offsets = (size_t *)calloc(2, sizeof(size_t));
                out->field_offsets[0] = 0;           /* u8 tag: 0 = None, 1 = Some */
                out->field_offsets[1] = payload_off; /* T payload */
                out->align = max_align;
                out->size = vss_layout_align_up(payload_off + inner.size, max_align);
                out->is_aggregate = true;
                out->needs_drop = inner.needs_drop;
                vss_layout_free(&inner);
                return true;
            }
            if (is_concurrency_handle_type(ty)) {
                out->size = ptr_sz;
                out->align = ptr_sz;
                out->is_aggregate = true;
                out->needs_drop = true;
                return true;
            }
            if (ty->as.generic_app.base && ty->as.generic_app.base->kind == VSS_SYS_TYPE_SHAPE) {
                return compute_shape_layout(target, ty->as.generic_app.base, out);
            }
            return false;
        }

        default:
            return false;
    }
}
