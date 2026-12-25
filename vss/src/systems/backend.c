#include "systems/backend.h"

#include "systems/cranelift_bridge.h"
#include "systems/layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Type Mapping ---- */

static bool is_concurrency_handle_type(const VSS_SysType *t, const char **out_name) {
    if (!t || t->kind != VSS_SYS_TYPE_GENERIC_APP || !t->as.generic_app.base ||
        t->as.generic_app.base->kind != VSS_SYS_TYPE_SHAPE ||
        !t->as.generic_app.base->as.shape.name ||
        t->as.generic_app.arg_count != 1) {
        return false;
    }
    const char *nm = t->as.generic_app.base->as.shape.name;
    if (strcmp(nm, "Shared") == 0 || strcmp(nm, "SyncShared") == 0 ||
        strcmp(nm, "Mutex") == 0 || strcmp(nm, "Channel") == 0 ||
        strcmp(nm, "JoinHandle") == 0) {
        if (out_name) *out_name = nm;
        return true;
    }
    return false;
}

static bool is_agg_type(const VSS_SysType *t) {
    if (!t) return false;
    if (is_concurrency_handle_type(t, NULL)) return true;
    switch (t->kind) {
        case VSS_SYS_TYPE_TEXT:
        case VSS_SYS_TYPE_ARRAY:
        case VSS_SYS_TYPE_TUPLE:
        case VSS_SYS_TYPE_SHAPE:
            return true;
        case VSS_SYS_TYPE_GENERIC_APP:
            return (t->as.generic_app.base &&
                    ((t->as.generic_app.base->kind == VSS_SYS_TYPE_CHOICES &&
                      t->as.generic_app.base->as.choices.name &&
                      strcmp(t->as.generic_app.base->as.choices.name, "Option") == 0 &&
                      t->as.generic_app.arg_count == 1) ||
                     t->as.generic_app.base->kind == VSS_SYS_TYPE_SHAPE));
        default:
            return false;
    }
}

static bool map_scalar_type(const VSS_SysType *t, VssClType *out_ty) {
    if (!t) return false;
    switch (t->kind) {
        case VSS_SYS_TYPE_UNIT:    *out_ty = VSS_CL_TYPE_UNIT; return true;
        case VSS_SYS_TYPE_BOOL:    *out_ty = VSS_CL_TYPE_BOOL; return true;
        case VSS_SYS_TYPE_I8:      *out_ty = VSS_CL_TYPE_I8;   return true;
        case VSS_SYS_TYPE_I16:     *out_ty = VSS_CL_TYPE_I16;  return true;
        case VSS_SYS_TYPE_I32:
        case VSS_SYS_TYPE_CHAR:    *out_ty = VSS_CL_TYPE_I32;  return true;
        case VSS_SYS_TYPE_I64:     *out_ty = VSS_CL_TYPE_I64;  return true;
        case VSS_SYS_TYPE_U8:      *out_ty = VSS_CL_TYPE_U8;   return true;
        case VSS_SYS_TYPE_U16:     *out_ty = VSS_CL_TYPE_U16;  return true;
        case VSS_SYS_TYPE_U32:
        case VSS_SYS_TYPE_CHOICES: *out_ty = VSS_CL_TYPE_U32;  return true;
        case VSS_SYS_TYPE_U64:     *out_ty = VSS_CL_TYPE_U64;  return true;
        case VSS_SYS_TYPE_F32:     *out_ty = VSS_CL_TYPE_F32;  return true;
        case VSS_SYS_TYPE_F64:     *out_ty = VSS_CL_TYPE_F64;  return true;
        case VSS_SYS_TYPE_REF: {
            VssClType dummy;
            if (!map_scalar_type(t->as.ref.inner, &dummy) && !is_agg_type(t->as.ref.inner)) return false;
            *out_ty = VSS_CL_TYPE_PTR;
            return true;
        }
        default:
            return false;
    }
}

static bool map_abi_type(const VSS_SysType *t, VssClType *out_ty) {
    if (is_agg_type(t)) {
        *out_ty = VSS_CL_TYPE_PTR;
        return true;
    }
    return map_scalar_type(t, out_ty);
}

static bool map_bin_op(VSS_TokenType tok, uint32_t *out_op) {
    switch (tok) {
        case VSS_TOKEN_PLUS:        *out_op = VSS_CL_BIN_ADD; return true;
        case VSS_TOKEN_MINUS:       *out_op = VSS_CL_BIN_SUB; return true;
        case VSS_TOKEN_STAR:        *out_op = VSS_CL_BIN_MUL; return true;
        case VSS_TOKEN_SLASH:       *out_op = VSS_CL_BIN_DIV; return true;
        case VSS_TOKEN_PERCENT:     *out_op = VSS_CL_BIN_REM; return true;
        case VSS_TOKEN_SAME_AS:     *out_op = VSS_CL_BIN_EQ;  return true;
        case VSS_TOKEN_NOT_SAME_AS: *out_op = VSS_CL_BIN_NE;  return true;
        case VSS_TOKEN_BELOW:       *out_op = VSS_CL_BIN_LT;  return true;
        case VSS_TOKEN_AT_MOST:     *out_op = VSS_CL_BIN_LE;  return true;
        case VSS_TOKEN_ABOVE:       *out_op = VSS_CL_BIN_GT;  return true;
        case VSS_TOKEN_AT_LEAST:    *out_op = VSS_CL_BIN_GE;  return true;
        case VSS_TOKEN_AND:         *out_op = VSS_CL_BIN_AND; return true;
        case VSS_TOKEN_OR:          *out_op = VSS_CL_BIN_OR;  return true;
        default: return false;
    }
}

/* ---- Cranelift Backend Context ---- */

typedef struct {
    VssClContext *cl;
    VSS_TargetConfig target;
    uint32_t str_counter;
    bool declared_say_i64;
    bool declared_say_u64;
    bool declared_say_f64;
    bool declared_say_bool;
    bool declared_say_text;
    bool declared_text_from_lit;
    bool declared_text_drop;
    bool declared_rt_has_error;
    bool module_uses_text;
    uint64_t m11_mask;
    uint32_t tramp_counter;
} CraneliftBackendCtx;

static void emit_bridge_err(VSS_TypeDiagList *diags, const char *code, int line, int col, char *err) {
    vss_type_diag_emit(diags, code, line, col, NULL, NULL, "%s", err ? err : "Unknown Cranelift bridge error.");
    if (err) vss_cl_free_string(err);
}

static bool ensure_ext_fn(CraneliftBackendCtx *ctx,
                          bool *flag,
                          const char *sym,
                          const uint32_t *ptys,
                          size_t pcount,
                          uint32_t rty,
                          VSS_TypeDiagList *diags,
                          int line,
                          int col) {
    if (*flag) return true;
    VssClFuncDecl decl = { sym, ptys, pcount, rty, 1 };
    char *err = NULL;
    if (!vss_cl_declare_function(ctx->cl, &decl, &err)) {
        emit_bridge_err(diags, "E0703", line, col, err);
        return false;
    }
    *flag = true;
    return true;
}

static bool ensure_say_helper(CraneliftBackendCtx *ctx,
                              const VSS_SysType *arg_sys_ty,
                              VssClType arg_ty,
                              const char **out_sym,
                              VSS_TypeDiagList *diags,
                              int line,
                              int col) {
    if (arg_sys_ty && arg_sys_ty->kind == VSS_SYS_TYPE_TEXT) {
        uint32_t p = VSS_CL_TYPE_PTR;
        *out_sym = "__vss_say_text";
        return ensure_ext_fn(ctx, &ctx->declared_say_text, *out_sym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
    }
    if (arg_ty == VSS_CL_TYPE_BOOL) {
        uint32_t p = VSS_CL_TYPE_BOOL;
        *out_sym = "__vss_say_bool";
        return ensure_ext_fn(ctx, &ctx->declared_say_bool, *out_sym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
    }
    if (arg_ty == VSS_CL_TYPE_F32 || arg_ty == VSS_CL_TYPE_F64) {
        uint32_t p = VSS_CL_TYPE_F64;
        *out_sym = "__vss_say_f64";
        return ensure_ext_fn(ctx, &ctx->declared_say_f64, *out_sym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
    }
    if (arg_ty == VSS_CL_TYPE_U8 || arg_ty == VSS_CL_TYPE_U16 ||
        arg_ty == VSS_CL_TYPE_U32 || arg_ty == VSS_CL_TYPE_U64) {
        uint32_t p = VSS_CL_TYPE_U64;
        *out_sym = "__vss_say_u64";
        return ensure_ext_fn(ctx, &ctx->declared_say_u64, *out_sym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
    }
    if (arg_ty == VSS_CL_TYPE_I8 || arg_ty == VSS_CL_TYPE_I16 ||
        arg_ty == VSS_CL_TYPE_I32 || arg_ty == VSS_CL_TYPE_I64) {
        uint32_t p = VSS_CL_TYPE_I64;
        *out_sym = "__vss_say_i64";
        return ensure_ext_fn(ctx, &ctx->declared_say_i64, *out_sym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
    }
    vss_type_diag_emit(diags, "E0702", line, col, NULL, NULL,
                       "Unsupported 'say' argument type in native backend.");
    return false;
}

static bool ensure_text_from_lit(CraneliftBackendCtx *ctx, VSS_TypeDiagList *diags, int line, int col) {
    uint32_t ptys[3] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_U64, VSS_CL_TYPE_PTR };
    return ensure_ext_fn(ctx, &ctx->declared_text_from_lit, "__vss_text_from_literal", ptys, 3, VSS_CL_TYPE_BOOL, diags, line, col);
}

static bool ensure_text_drop(CraneliftBackendCtx *ctx, VSS_TypeDiagList *diags, int line, int col) {
    uint32_t p = VSS_CL_TYPE_PTR;
    return ensure_ext_fn(ctx, &ctx->declared_text_drop, "__vss_text_drop", &p, 1, VSS_CL_TYPE_UNIT, diags, line, col);
}

static bool ensure_rt_has_error(CraneliftBackendCtx *ctx, VSS_TypeDiagList *diags, int line, int col) {
    return ensure_ext_fn(ctx, &ctx->declared_rt_has_error, "__vss_rt_has_error", NULL, 0, VSS_CL_TYPE_BOOL, diags, line, col);
}

static bool ensure_m11_fn(CraneliftBackendCtx *ctx,
                          uint32_t bit,
                          const char *sym,
                          const uint32_t *ptys,
                          size_t pcount,
                          uint32_t rty,
                          VSS_TypeDiagList *diags,
                          int line,
                          int col) {
    if (ctx->m11_mask & (1ULL << bit)) return true;
    bool dummy = false;
    if (!ensure_ext_fn(ctx, &dummy, sym, ptys, pcount, rty, diags, line, col)) return false;
    ctx->m11_mask |= (1ULL << bit);
    return true;
}

/* ---- Dynamic M10 Function Builder ---- */

typedef struct {
    VssClStmt *stmts;
    size_t stmt_count;
    size_t stmt_cap;
    VssClTerm term;
    bool terminated;
} M10Block;

typedef struct {
    CraneliftBackendCtx *bctx;
    const VSS_MirFunction *mir_fn;
    VSS_TypeDiagList *diags;

    VssClLocal *locals;
    size_t local_count;
    size_t local_cap;

    M10Block *blocks;
    size_t block_count;
    size_t block_cap;
    uint32_t curr_bb;

    uint32_t *mir_to_cl_local;
    uint32_t *mir_to_cl_bb;
    uint32_t sret_cl_local;
    bool has_sret;
    uint32_t err_bb;
    bool has_err_bb;

    char **str_syms;
    size_t str_sym_count;
    VssClOperand **arg_allocs;
    size_t arg_alloc_count;
} M10FnBuilder;

static uint32_t m10_add_local(M10FnBuilder *b, uint32_t ty, uint8_t is_param, uint8_t needs_slot, uint32_t sz, uint32_t align) {
    if (b->local_count >= b->local_cap) {
        b->local_cap = b->local_cap == 0 ? 16 : b->local_cap * 2;
        b->locals = (VssClLocal *)realloc(b->locals, b->local_cap * sizeof(VssClLocal));
    }
    uint32_t id = (uint32_t)b->local_count++;
    b->locals[id].id = id;
    b->locals[id].ty = ty;
    b->locals[id].is_param = is_param;
    b->locals[id].needs_stack_slot = needs_slot;
    b->locals[id].size = sz;
    b->locals[id].align = align;
    return id;
}

static uint32_t m10_new_block(M10FnBuilder *b) {
    if (b->block_count >= b->block_cap) {
        b->block_cap = b->block_cap == 0 ? 16 : b->block_cap * 2;
        b->blocks = (M10Block *)realloc(b->blocks, b->block_cap * sizeof(M10Block));
    }
    uint32_t id = (uint32_t)b->block_count++;
    memset(&b->blocks[id], 0, sizeof(M10Block));
    return id;
}

static void m10_emit_stmt(M10FnBuilder *b, VssClStmt s) {
    M10Block *blk = &b->blocks[b->curr_bb];
    if (blk->stmt_count >= blk->stmt_cap) {
        blk->stmt_cap = blk->stmt_cap == 0 ? 16 : blk->stmt_cap * 2;
        blk->stmts = (VssClStmt *)realloc(blk->stmts, blk->stmt_cap * sizeof(VssClStmt));
    }
    blk->stmts[blk->stmt_count++] = s;
}

static VssClOperand *m10_alloc_args(M10FnBuilder *b, size_t count) {
    if (count == 0) return NULL;
    VssClOperand *arr = (VssClOperand *)calloc(count, sizeof(VssClOperand));
    b->arg_allocs = (VssClOperand **)realloc(b->arg_allocs, (b->arg_alloc_count + 1) * sizeof(VssClOperand *));
    b->arg_allocs[b->arg_alloc_count++] = arr;
    return arr;
}

static void m10_emit_call(M10FnBuilder *b,
                          const char *callee,
                          const VssClOperand *args,
                          size_t arg_count,
                          bool has_dest,
                          uint32_t dest_local,
                          int line,
                          int col) {
    uint32_t next_bb = m10_new_block(b);
    M10Block *blk = &b->blocks[b->curr_bb];
    memset(&blk->term, 0, sizeof(blk->term));
    blk->term.kind = VSS_CL_TERM_CALL;
    blk->term.callee = callee;
    blk->term.args = args;
    blk->term.arg_count = arg_count;
    blk->term.has_dest = has_dest ? 1 : 0;
    blk->term.dest_local = dest_local;
    blk->term.target_bb = next_bb;
    blk->term.line = line;
    blk->term.col = col;
    blk->terminated = true;
    b->curr_bb = next_bb;
}

static const char *m10_intern_str(M10FnBuilder *b, const char *s, size_t *out_len) {
    const char *txt = s ? s : "";
    size_t len = strlen(txt);
    if (out_len) *out_len = len;
    char sym[64];
    snprintf(sym, sizeof(sym), "__vss_str_%u", b->bctx->str_counter++);
    char *dup = (char *)malloc(strlen(sym) + 1);
    strcpy(dup, sym);
    b->str_syms = (char **)realloc(b->str_syms, (b->str_sym_count + 1) * sizeof(char *));
    b->str_syms[b->str_sym_count++] = dup;

    VssClGlobalDecl g = { dup, len + 1, 1, 0, (const uint8_t *)txt, len + 1 };
    char *err = NULL;
    if (!vss_cl_declare_global(b->bctx->cl, &g, &err)) {
        emit_bridge_err(b->diags, "E0703", 0, 0, err);
        return NULL;
    }
    return dup;
}

static void m10_emit_zero_local(M10FnBuilder *b, uint32_t cl_local, bool is_slot, size_t size, int line, int col) {
    if (size == 0) return;
    VssClStmt zr;
    memset(&zr, 0, sizeof(zr));
    zr.kind = VSS_CL_STMT_MEM_ZERO;
    zr.dest_local = cl_local;
    zr.line = line; zr.col = col;
    zr.rvalue.target_ty = is_slot ? 1 : 0;
    zr.rvalue.aux_u64 = size;
    zr.rvalue.aux_u64_2 = 0;
    m10_emit_stmt(b, zr);
}

static uint32_t m10_get_err_bb(M10FnBuilder *b) {
    if (!b->has_err_bb) {
        uint32_t saved_bb = b->curr_bb;
        b->err_bb = m10_new_block(b);
        b->has_err_bb = true;
        b->curr_bb = saved_bb;
    }
    return b->err_bb;
}

static uint32_t m10_materialize_text_lit(M10FnBuilder *b, const char *s, int line, int col) {
    if (!ensure_text_from_lit(b->bctx, b->diags, line, col)) return UINT32_MAX;
    size_t len = 0;
    const char *sym = m10_intern_str(b, s, &len);
    if (!sym) return UINT32_MAX;

    /* Text layout: ptr_size + 16, align 8 */
    size_t psz = b->bctx->target.pointer_size ? b->bctx->target.pointer_size : 8;
    uint32_t tmp = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 1, (uint32_t)(psz + 16), 8);
    m10_emit_zero_local(b, tmp, true, psz + 16, line, col);
    uint32_t ok_bool = m10_add_local(b, VSS_CL_TYPE_BOOL, 0, 0, 0, 0);
    uint32_t cont_bb = m10_new_block(b);

    VssClOperand *args = m10_alloc_args(b, 3);
    args[0].kind = VSS_CL_OP_DATA_ADDR;
    args[0].ty = VSS_CL_TYPE_PTR;
    args[0].data_sym = sym;
    args[1].kind = VSS_CL_OP_CONST_INT;
    args[1].ty = VSS_CL_TYPE_U64;
    args[1].int_val = (int64_t)len;
    args[2].kind = VSS_CL_OP_LOCAL_ADDR;
    args[2].ty = VSS_CL_TYPE_PTR;
    args[2].local = tmp;

    m10_emit_call(b, "__vss_text_from_literal", args, 3, true, ok_bool, line, col);
    /* Rewire m10_emit_call's cont_bb to chk_bb so we can check ok_bool -> cont_bb / err_bb */
    /* Wait: m10_emit_call already set cur->term.target_bb = new_bb and b->curr_bb = new_bb! */
    /* Let's check ok_bool in b->curr_bb and switch to cont_bb / err_bb */
    uint32_t ebb = m10_get_err_bb(b);
    M10Block *chk = &b->blocks[b->curr_bb];
    chk->term.kind = VSS_CL_TERM_SWITCH_BOOL;
    chk->term.line = line; chk->term.col = col;
    chk->term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
    chk->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
    chk->term.cond_or_ret.local = ok_bool;
    chk->term.target_bb = cont_bb;
    chk->term.false_bb = ebb;
    chk->terminated = true;
    b->curr_bb = cont_bb;
    return tmp;
}

/* Compute the address of any MIR place into a PTR local, and return its resolved VSS_SysType. */
static bool m10_lower_place_addr(M10FnBuilder *b,
                                 const VSS_MirPlace *p,
                                 uint32_t *out_ptr_local,
                                 const VSS_SysType **out_ty,
                                 int line,
                                 int col) {
    if (!p || p->local >= b->mir_fn->local_count) {
        vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "Invalid MIR local id in projected place.");
        return false;
    }
    const VSS_SysType *cur_ty = b->mir_fn->locals[p->local].type;
    uint32_t cl_loc = b->mir_to_cl_local[p->local];
    uint32_t cur_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);

    VssClStmt s0;
    memset(&s0, 0, sizeof(s0));
    s0.kind = VSS_CL_STMT_ASSIGN;
    s0.dest_local = cur_ptr;
    s0.line = line;
    s0.col = col;
    s0.rvalue.kind = VSS_CL_RVAL_USE;
    if (is_agg_type(cur_ty)) {
        s0.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
        s0.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
        s0.rvalue.lhs.local = cl_loc;
    } else if (cur_ty && cur_ty->kind == VSS_SYS_TYPE_REF) {
        s0.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
        s0.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
        s0.rvalue.lhs.local = cl_loc;
    } else {
        s0.rvalue.kind = VSS_CL_RVAL_STACK_ADDR;
        s0.rvalue.addr_local = cl_loc;
        b->locals[cl_loc].needs_stack_slot = 1;
    }
    m10_emit_stmt(b, s0);

    for (size_t i = 0; i < p->proj_count; i++) {
        const VSS_MirProjection *pr = &p->projections[i];
        if (pr->kind == VSS_MIR_PROJ_DEREF) {
            if (!cur_ty || cur_ty->kind != VSS_SYS_TYPE_REF) {
                vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "DEREF projection on non-reference type.");
                return false;
            }
            if (i > 0) {
                /* Nested reference: load pointer from cur_ptr */
                uint32_t next_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
                VssClStmt ld;
                memset(&ld, 0, sizeof(ld));
                ld.kind = VSS_CL_STMT_ASSIGN;
                ld.dest_local = next_ptr;
                ld.line = line; ld.col = col;
                ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
                ld.rvalue.target_ty = VSS_CL_TYPE_PTR;
                ld.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                ld.rvalue.lhs.local = cur_ptr;
                m10_emit_stmt(b, ld);
                cur_ptr = next_ptr;
            }
            cur_ty = cur_ty->as.ref.inner;
        } else if (pr->kind == VSS_MIR_PROJ_FIELD) {
            VSS_TypeLayout lay;
            if (!vss_layout_compute(&b->bctx->target, cur_ty, &lay)) {
                vss_type_diag_emit(b->diags, "E0701", line, col, NULL, NULL, "Unsupported shape/tuple layout for field projection.");
                return false;
            }
            size_t fidx = 0;
            const VSS_SysType *ft = NULL;
            const VSS_SysType *base_shp = (cur_ty->kind == VSS_SYS_TYPE_GENERIC_APP) ? cur_ty->as.generic_app.base : cur_ty;
            if (base_shp && base_shp->kind == VSS_SYS_TYPE_SHAPE && pr->as.field.name) {
                bool found = false;
                for (size_t f = 0; f < base_shp->as.shape.field_count; f++) {
                    if (strcmp(base_shp->as.shape.fields[f].name, pr->as.field.name) == 0) {
                        fidx = f;
                        ft = vss_sys_type_shape_field((VSS_TypeArena *)NULL, cur_ty, pr->as.field.name);
                        if (!ft) ft = base_shp->as.shape.fields[f].type;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    vss_layout_free(&lay);
                    vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "Unknown field '%s' in MIR lowering.", pr->as.field.name);
                    return false;
                }
            } else if (cur_ty->kind == VSS_SYS_TYPE_TUPLE) {
                fidx = pr->as.field.index;
                if (fidx >= cur_ty->as.tuple.count) {
                    vss_layout_free(&lay);
                    vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "Tuple index %zu out of bounds.", fidx);
                    return false;
                }
                ft = cur_ty->as.tuple.elems[fidx];
            } else {
                vss_layout_free(&lay);
                vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "Field projection on unsupported type.");
                return false;
            }
            size_t off = lay.field_offsets[fidx];
            vss_layout_free(&lay);
            if (off > 0) {
                uint32_t next_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
                VssClStmt add;
                memset(&add, 0, sizeof(add));
                add.kind = VSS_CL_STMT_ASSIGN;
                add.dest_local = next_ptr;
                add.line = line; add.col = col;
                add.rvalue.kind = VSS_CL_RVAL_ADDR_OFFSET;
                add.rvalue.aux_u64 = off;
                add.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                add.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                add.rvalue.lhs.local = cur_ptr;
                m10_emit_stmt(b, add);
                cur_ptr = next_ptr;
            }
            cur_ty = ft;
        } else if (pr->kind == VSS_MIR_PROJ_INDEX) {
            if (!cur_ty || cur_ty->kind != VSS_SYS_TYPE_ARRAY) {
                vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "INDEX projection requires fixed-size array.");
                return false;
            }
            VSS_TypeLayout lay;
            if (!vss_layout_compute(&b->bctx->target, cur_ty, &lay)) return false;
            VSS_MirLocalId idx_mir = pr->as.index_local;
            if (idx_mir >= b->mir_fn->local_count) {
                vss_layout_free(&lay);
                return false;
            }
            VssClType idx_cl_ty = VSS_CL_TYPE_I64;
            map_scalar_type(b->mir_fn->locals[idx_mir].type, &idx_cl_ty);

            uint32_t next_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
            VssClStmt ix;
            memset(&ix, 0, sizeof(ix));
            ix.kind = VSS_CL_STMT_ASSIGN;
            ix.dest_local = next_ptr;
            ix.line = line; ix.col = col;
            ix.rvalue.kind = VSS_CL_RVAL_INDEX_ADDR;
            ix.rvalue.aux_u64 = lay.stride;
            ix.rvalue.aux_u64_2 = cur_ty->as.array.len;
            ix.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
            ix.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
            ix.rvalue.lhs.local = cur_ptr;
            ix.rvalue.rhs.kind = VSS_CL_OP_COPY_LOCAL;
            ix.rvalue.rhs.ty = idx_cl_ty;
            ix.rvalue.rhs.local = b->mir_to_cl_local[idx_mir];
            m10_emit_stmt(b, ix);
            vss_layout_free(&lay);
            cur_ptr = next_ptr;
            cur_ty = cur_ty->as.array.elem;
        }
    }

    *out_ptr_local = cur_ptr;
    *out_ty = cur_ty;
    return true;
}

static bool m10_emit_drop_at_ptr(M10FnBuilder *b,
                                 uint32_t ptr_local,
                                 const VSS_SysType *ty,
                                 int line,
                                 int col) {
    if (!ty || !vss_layout_type_needs_drop(ty)) return true;

    if (ty->kind == VSS_SYS_TYPE_TEXT) {
        if (!ensure_text_drop(b->bctx, b->diags, line, col)) return false;
        VssClOperand *args = m10_alloc_args(b, 1);
        args[0].kind = VSS_CL_OP_COPY_LOCAL;
        args[0].ty = VSS_CL_TYPE_PTR;
        args[0].local = ptr_local;
        m10_emit_call(b, "__vss_text_drop", args, 1, false, 0, line, col);
        return true;
    }

    const char *hname = NULL;
    if (is_concurrency_handle_type(ty, &hname)) {
        const char *dsym = NULL;
        uint32_t bit = 0;
        if (strcmp(hname, "Shared") == 0) { dsym = "__vss_shared_drop"; bit = 0; }
        else if (strcmp(hname, "SyncShared") == 0) { dsym = "__vss_sync_shared_drop"; bit = 1; }
        else if (strcmp(hname, "Mutex") == 0) { dsym = "__vss_mutex_drop"; bit = 2; }
        else if (strcmp(hname, "Channel") == 0) { dsym = "__vss_channel_drop"; bit = 3; }
        else if (strcmp(hname, "JoinHandle") == 0) { dsym = "__vss_join_handle_drop"; bit = 4; }
        if (dsym) {
            uint32_t p = VSS_CL_TYPE_PTR;
            if (!ensure_m11_fn(b->bctx, bit, dsym, &p, 1, VSS_CL_TYPE_UNIT, b->diags, line, col)) return false;
            VssClOperand *args = m10_alloc_args(b, 1);
            args[0].kind = VSS_CL_OP_COPY_LOCAL;
            args[0].ty = VSS_CL_TYPE_PTR;
            args[0].local = ptr_local;
            m10_emit_call(b, dsym, args, 1, false, 0, line, col);
            return true;
        }
    }

    if (ty->kind == VSS_SYS_TYPE_ARRAY) {
        VSS_TypeLayout lay;
        if (!vss_layout_compute(&b->bctx->target, ty, &lay)) return false;
        for (size_t idx = ty->as.array.len; idx > 0; idx--) {
            size_t i = idx - 1;
            uint32_t ep = ptr_local;
            if (i > 0) {
                ep = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
                VssClStmt add;
                memset(&add, 0, sizeof(add));
                add.kind = VSS_CL_STMT_ASSIGN;
                add.dest_local = ep;
                add.line = line; add.col = col;
                add.rvalue.kind = VSS_CL_RVAL_ADDR_OFFSET;
                add.rvalue.aux_u64 = i * lay.stride;
                add.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                add.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                add.rvalue.lhs.local = ptr_local;
                m10_emit_stmt(b, add);
            }
            if (!m10_emit_drop_at_ptr(b, ep, ty->as.array.elem, line, col)) {
                vss_layout_free(&lay);
                return false;
            }
        }
        vss_layout_free(&lay);
        return true;
    }

    if (ty->kind == VSS_SYS_TYPE_TUPLE || ty->kind == VSS_SYS_TYPE_SHAPE ||
        (ty->kind == VSS_SYS_TYPE_GENERIC_APP && ty->as.generic_app.base &&
         ty->as.generic_app.base->kind == VSS_SYS_TYPE_SHAPE)) {
        const VSS_SysType *shp = (ty->kind == VSS_SYS_TYPE_GENERIC_APP) ? ty->as.generic_app.base : ty;
        if (shp->kind == VSS_SYS_TYPE_SHAPE && shp->as.shape.has_drop) {
            vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL,
                               "Custom 'task drop' body lowering is not yet supported in M10.");
            return false;
        }
        VSS_TypeLayout lay;
        if (!vss_layout_compute(&b->bctx->target, ty, &lay)) return false;
        size_t cnt = (ty->kind == VSS_SYS_TYPE_TUPLE) ? ty->as.tuple.count : shp->as.shape.field_count;
        for (size_t idx = cnt; idx > 0; idx--) {
            size_t i = idx - 1;
            const VSS_SysType *ft = (ty->kind == VSS_SYS_TYPE_TUPLE) ? ty->as.tuple.elems[i] : shp->as.shape.fields[i].type;
            if (!vss_layout_type_needs_drop(ft)) continue;
            uint32_t fp = ptr_local;
            if (lay.field_offsets[i] > 0) {
                fp = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
                VssClStmt add;
                memset(&add, 0, sizeof(add));
                add.kind = VSS_CL_STMT_ASSIGN;
                add.dest_local = fp;
                add.line = line; add.col = col;
                add.rvalue.kind = VSS_CL_RVAL_ADDR_OFFSET;
                add.rvalue.aux_u64 = lay.field_offsets[i];
                add.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                add.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                add.rvalue.lhs.local = ptr_local;
                m10_emit_stmt(b, add);
            }
            if (!m10_emit_drop_at_ptr(b, fp, ft, line, col)) {
                vss_layout_free(&lay);
                return false;
            }
        }
        vss_layout_free(&lay);
        return true;
    }

    if (ty->kind == VSS_SYS_TYPE_GENERIC_APP && is_agg_type(ty)) {
        VSS_TypeLayout lay;
        if (!vss_layout_compute(&b->bctx->target, ty, &lay)) return false;
        uint32_t tag = m10_add_local(b, VSS_CL_TYPE_BOOL, 0, 0, 0, 0);
        VssClStmt ld;
        memset(&ld, 0, sizeof(ld));
        ld.kind = VSS_CL_STMT_ASSIGN;
        ld.dest_local = tag;
        ld.line = line; ld.col = col;
        ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
        ld.rvalue.target_ty = VSS_CL_TYPE_BOOL;
        ld.rvalue.aux_u64 = lay.field_offsets[0];
        ld.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
        ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
        ld.rvalue.lhs.local = ptr_local;
        m10_emit_stmt(b, ld);

        uint32_t drop_bb = m10_new_block(b);
        uint32_t cont_bb = m10_new_block(b);
        M10Block *cur = &b->blocks[b->curr_bb];
        memset(&cur->term, 0, sizeof(cur->term));
        cur->term.kind = VSS_CL_TERM_SWITCH_BOOL;
        cur->term.target_bb = drop_bb;
        cur->term.false_bb = cont_bb;
        cur->term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
        cur->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
        cur->term.cond_or_ret.local = tag;
        cur->terminated = true;

        b->curr_bb = drop_bb;
        uint32_t pp = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        VssClStmt add;
        memset(&add, 0, sizeof(add));
        add.kind = VSS_CL_STMT_ASSIGN;
        add.dest_local = pp;
        add.line = line; add.col = col;
        add.rvalue.kind = VSS_CL_RVAL_ADDR_OFFSET;
        add.rvalue.aux_u64 = lay.field_offsets[1];
        add.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
        add.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
        add.rvalue.lhs.local = ptr_local;
        m10_emit_stmt(b, add);

        if (!m10_emit_drop_at_ptr(b, pp, ty->as.generic_app.args[0], line, col)) {
            vss_layout_free(&lay);
            return false;
        }
        M10Block *db = &b->blocks[b->curr_bb];
        memset(&db->term, 0, sizeof(db->term));
        db->term.kind = VSS_CL_TERM_GOTO;
        db->term.target_bb = cont_bb;
        db->terminated = true;

        b->curr_bb = cont_bb;
        vss_layout_free(&lay);
        return true;
    }

    vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL,
                       "Unsupported non-trivial DROP type in M10 backend.");
    return false;
}

/* Lower a MIR operand to a VssClOperand (materializing projected loads or Text literals if needed). */
static bool m10_lower_operand(M10FnBuilder *b,
                              const VSS_MirOperand *op,
                              VssClOperand *out_op,
                              const VSS_SysType **out_sys_ty,
                              int line,
                              int col) {
    memset(out_op, 0, sizeof(*out_op));
    if (!op) return false;
    if (op->kind == VSS_MIR_OP_CONST) {
        const VSS_MirConstant *c = &op->as.constant;
        if (out_sys_ty) *out_sys_ty = c->type;
        switch (c->kind) {
            case VSS_MIR_CONST_UNIT:
                out_op->kind = VSS_CL_OP_CONST_UNIT;
                out_op->ty = VSS_CL_TYPE_UNIT;
                return true;
            case VSS_MIR_CONST_BOOL:
                out_op->kind = VSS_CL_OP_CONST_BOOL;
                out_op->ty = VSS_CL_TYPE_BOOL;
                out_op->bool_val = c->val.boolean ? 1 : 0;
                return true;
            case VSS_MIR_CONST_INT: {
                VssClType ct = VSS_CL_TYPE_I64;
                if (c->type && !map_scalar_type(c->type, &ct)) {
                    vss_type_diag_emit(b->diags, "E0701", line, col, NULL, NULL, "Unsupported integer constant type.");
                    return false;
                }
                out_op->kind = VSS_CL_OP_CONST_INT;
                out_op->ty = ct;
                out_op->int_val = c->val.i64;
                return true;
            }
            case VSS_MIR_CONST_FLOAT: {
                VssClType ft = VSS_CL_TYPE_F64;
                if (c->type && !map_scalar_type(c->type, &ft)) {
                    vss_type_diag_emit(b->diags, "E0701", line, col, NULL, NULL, "Unsupported float constant type.");
                    return false;
                }
                out_op->kind = VSS_CL_OP_CONST_FLOAT;
                out_op->ty = ft;
                out_op->float_val = c->val.f64;
                return true;
            }
            case VSS_MIR_CONST_TEXT: {
                uint32_t tmp = m10_materialize_text_lit(b, c->val.text, line, col);
                if (tmp == UINT32_MAX) return false;
                out_op->kind = VSS_CL_OP_LOCAL_ADDR;
                out_op->ty = VSS_CL_TYPE_PTR;
                out_op->local = tmp;
                return true;
            }
        }
    }

    const VSS_MirPlace *p = &op->as.place;
    if (p->local >= b->mir_fn->local_count) {
        vss_type_diag_emit(b->diags, "E0702", line, col, NULL, NULL, "Invalid MIR local id %u.", p->local);
        return false;
    }
    const VSS_SysType *lt_sys = b->mir_fn->locals[p->local].type;
    if (p->proj_count == 0) {
        if (out_sys_ty) *out_sys_ty = lt_sys;
        if (is_agg_type(lt_sys)) {
            out_op->kind = VSS_CL_OP_LOCAL_ADDR;
            out_op->ty = VSS_CL_TYPE_PTR;
            out_op->local = b->mir_to_cl_local[p->local];
            return true;
        }
        VssClType ct = VSS_CL_TYPE_UNIT;
        if (!map_scalar_type(lt_sys, &ct)) {
            vss_type_diag_emit(b->diags, "E0701", line, col, NULL, NULL, "Unsupported local type in native backend.");
            return false;
        }
        out_op->kind = (op->kind == VSS_MIR_OP_MOVE) ? VSS_CL_OP_MOVE_LOCAL : VSS_CL_OP_COPY_LOCAL;
        out_op->ty = ct;
        out_op->local = b->mir_to_cl_local[p->local];
        return true;
    }

    /* Projected operand */
    uint32_t addr_loc = 0;
    const VSS_SysType *res_ty = NULL;
    if (!m10_lower_place_addr(b, p, &addr_loc, &res_ty, line, col)) return false;
    if (out_sys_ty) *out_sys_ty = res_ty;

    if (is_agg_type(res_ty)) {
        out_op->kind = VSS_CL_OP_COPY_LOCAL;
        out_op->ty = VSS_CL_TYPE_PTR;
        out_op->local = addr_loc;
        return true;
    }

    VssClType sc_ty = VSS_CL_TYPE_UNIT;
    if (!map_scalar_type(res_ty, &sc_ty)) {
        vss_type_diag_emit(b->diags, "E0701", line, col, NULL, NULL, "Unsupported projected value type.");
        return false;
    }
    uint32_t tmp = m10_add_local(b, sc_ty, 0, 0, 0, 0);
    VssClStmt ld;
    memset(&ld, 0, sizeof(ld));
    ld.kind = VSS_CL_STMT_ASSIGN;
    ld.dest_local = tmp;
    ld.line = line; ld.col = col;
    ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
    ld.rvalue.target_ty = sc_ty;
    ld.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
    ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
    ld.rvalue.lhs.local = addr_loc;
    m10_emit_stmt(b, ld);

    out_op->kind = VSS_CL_OP_COPY_LOCAL;
    out_op->ty = sc_ty;
    out_op->local = tmp;
    return true;
}

/* Store a MIR operand into destination address (or stack slot) at dst_off; zeroes source if moved non-Copy. */
static bool m10_store_mir_operand_to_addr(M10FnBuilder *b,
                                          uint32_t dst_local,
                                          bool dst_is_slot,
                                          size_t dst_off,
                                          const VSS_SysType *dst_ty,
                                          const VSS_MirOperand *src_op,
                                          int line,
                                          int col) {
    VssClOperand cl_src;
    const VSS_SysType *src_ty = NULL;
    if (!m10_lower_operand(b, src_op, &cl_src, &src_ty, line, col)) return false;
    const VSS_SysType *eff_ty = dst_ty ? dst_ty : src_ty;

    if (is_agg_type(eff_ty)) {
        VSS_TypeLayout lay;
        if (!vss_layout_compute(&b->bctx->target, eff_ty, &lay)) return false;
        VssClStmt cp;
        memset(&cp, 0, sizeof(cp));
        cp.kind = VSS_CL_STMT_MEM_COPY;
        cp.dest_local = dst_local;
        cp.line = line; cp.col = col;
        cp.rvalue.target_ty = dst_is_slot ? 1 : 0;
        cp.rvalue.aux_u64 = lay.size;
        cp.rvalue.aux_u64_2 = dst_off;
        cp.rvalue.lhs = cl_src;
        m10_emit_stmt(b, cp);

        /* Zero source on MOVE of a drop-bearing aggregate to prevent double-free! */
        if (src_op->kind == VSS_MIR_OP_MOVE && vss_layout_type_needs_drop(eff_ty)) {
            VssClStmt zr;
            memset(&zr, 0, sizeof(zr));
            zr.kind = VSS_CL_STMT_MEM_ZERO;
            zr.line = line; zr.col = col;
            zr.rvalue.aux_u64 = lay.size;
            zr.rvalue.aux_u64_2 = 0;
            if (src_op->as.place.proj_count == 0) {
                zr.dest_local = b->mir_to_cl_local[src_op->as.place.local];
                zr.rvalue.target_ty = 1;
            } else {
                zr.dest_local = cl_src.local;
                zr.rvalue.target_ty = 0;
            }
            m10_emit_stmt(b, zr);
        }
        vss_layout_free(&lay);
        return true;
    }

    VssClStmt st;
    memset(&st, 0, sizeof(st));
    st.kind = VSS_CL_STMT_MEM_STORE;
    st.dest_local = dst_local;
    st.line = line; st.col = col;
    st.rvalue.target_ty = dst_is_slot ? 1 : 0;
    st.rvalue.aux_u64 = dst_off;
    st.rvalue.lhs = cl_src;
    m10_emit_stmt(b, st);
    return true;
}

static bool cl_backend_init(const VSS_TargetConfig *target,
                            const char *module_name,
                            void **out_ctx,
                            VSS_TypeDiagList *diags) {
    char *err = NULL;
    VssClContext *cl = vss_cl_context_create(target->triple, module_name, target->is_pic ? 1 : 0, &err);
    if (!cl) {
        emit_bridge_err(diags, "E0703", 0, 0, err);
        return false;
    }
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)calloc(1, sizeof(CraneliftBackendCtx));
    bctx->cl = cl;
    bctx->target = *target;
    *out_ctx = bctx;
    return true;
}

static bool cl_backend_declare_global(void *raw_ctx,
                                      const char *name,
                                      size_t size,
                                      size_t align,
                                      bool is_mut,
                                      VSS_TypeDiagList *diags) {
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)raw_ctx;
    VssClGlobalDecl decl = { name, size, align, is_mut ? 1 : 0, NULL, 0 };
    char *err = NULL;
    if (!vss_cl_declare_global(bctx->cl, &decl, &err)) {
        emit_bridge_err(diags, "E0703", 0, 0, err);
        return false;
    }
    return true;
}

static bool cl_backend_declare_function(void *raw_ctx,
                                        const VSS_BackendFuncSig *sig,
                                        VSS_TypeDiagList *diags) {
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)raw_ctx;
    bool sret = is_agg_type(sig->return_type);
    size_t total_params = sig->param_count + (sret ? 1 : 0);
    uint32_t *ptys = total_params > 0 ? (uint32_t *)calloc(total_params, sizeof(uint32_t)) : NULL;
    size_t pi = 0;
    if (sret) ptys[pi++] = VSS_CL_TYPE_PTR;
    for (size_t i = 0; i < sig->param_count; i++) {
        VssClType pt = VSS_CL_TYPE_UNIT;
        if (!map_abi_type(sig->param_types[i], &pt)) {
            char tbuf[128];
            vss_sys_type_to_string(sig->param_types[i], tbuf, sizeof(tbuf));
            vss_type_diag_emit(diags, "E0701", 0, 0, NULL, NULL,
                               "Unsupported parameter type '%s' in function '%s'.", tbuf, sig->name);
            free(ptys);
            return false;
        }
        ptys[pi++] = pt;
    }
    VssClType rty = VSS_CL_TYPE_UNIT;
    if (!sret && !map_abi_type(sig->return_type, &rty)) {
        char tbuf[128];
        vss_sys_type_to_string(sig->return_type, tbuf, sizeof(tbuf));
        vss_type_diag_emit(diags, "E0701", 0, 0, NULL, NULL,
                           "Unsupported return type '%s' in function '%s'.", tbuf, sig->name);
        free(ptys);
        return false;
    }

    VssClFuncDecl decl = { sig->name, ptys, total_params, rty, sig->is_external ? 1 : 0 };
    char *err = NULL;
    bool ok = vss_cl_declare_function(bctx->cl, &decl, &err) != 0;
    free(ptys);
    if (!ok) emit_bridge_err(diags, "E0703", 0, 0, err);
    return ok;
}

static const char *m11_drop_fn_for_type(CraneliftBackendCtx *ctx,
                                           const VSS_SysType *ty,
                                           VSS_TypeDiagList *diags,
                                           int line,
                                           int col,
                                           bool *out_ok) {
    *out_ok = true;
    if (!ty || !vss_layout_type_needs_drop(ty)) return NULL;
    if (ty->kind == VSS_SYS_TYPE_TEXT) {
        if (!ensure_text_drop(ctx, diags, line, col)) { *out_ok = false; return NULL; }
        return "__vss_text_drop";
    }
    const char *hn = NULL;
    if (is_concurrency_handle_type(ty, &hn)) {
        const char *dsym = NULL;
        uint32_t bit = 0;
        if (strcmp(hn, "Shared") == 0) { dsym = "__vss_shared_drop"; bit = 0; }
        else if (strcmp(hn, "SyncShared") == 0) { dsym = "__vss_sync_shared_drop"; bit = 1; }
        else if (strcmp(hn, "Mutex") == 0) { dsym = "__vss_mutex_drop"; bit = 2; }
        else if (strcmp(hn, "Channel") == 0) { dsym = "__vss_channel_drop"; bit = 3; }
        else if (strcmp(hn, "JoinHandle") == 0) { dsym = "__vss_join_handle_drop"; bit = 4; }
        if (dsym) {
            uint32_t p = VSS_CL_TYPE_PTR;
            if (!ensure_m11_fn(ctx, bit, dsym, &p, 1, VSS_CL_TYPE_UNIT, diags, line, col)) {
                *out_ok = false;
                return NULL;
            }
            return dsym;
        }
    }
    *out_ok = false;
    vss_type_diag_emit(diags, "E0701", line, col, NULL, NULL,
                       "Shared/SyncShared/Mutex inner type with custom nested drop is not yet supported in M11.");
    return NULL;
}

static bool m11_operand_to_ptr(M10FnBuilder *b,
                               const VSS_MirOperand *op,
                               uint32_t *out_ptr_local,
                               const VSS_SysType **out_sys_ty,
                               size_t *out_size,
                               int line,
                               int col) {
    VssClOperand cl_op;
    const VSS_SysType *sys_ty = NULL;
    if (!m10_lower_operand(b, op, &cl_op, &sys_ty, line, col)) return false;
    VSS_TypeLayout lay;
    if (!vss_layout_compute(&b->bctx->target, sys_ty, &lay)) return false;
    if (out_sys_ty) *out_sys_ty = sys_ty;
    if (out_size) *out_size = lay.size;

    if (is_agg_type(sys_ty)) {
        uint32_t p = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        VssClStmt st;
        memset(&st, 0, sizeof(st));
        st.kind = VSS_CL_STMT_ASSIGN;
        st.dest_local = p;
        st.line = line; st.col = col;
        st.rvalue.kind = VSS_CL_RVAL_USE;
        st.rvalue.lhs = cl_op;
        m10_emit_stmt(b, st);
        *out_ptr_local = p;
        vss_layout_free(&lay);
        return true;
    }

    uint32_t slot = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 1, (uint32_t)(lay.size ? lay.size : 8), (uint32_t)(lay.align ? lay.align : 8));
    VssClStmt ms;
    memset(&ms, 0, sizeof(ms));
    ms.kind = VSS_CL_STMT_MEM_STORE;
    ms.dest_local = slot;
    ms.line = line; ms.col = col;
    ms.rvalue.target_ty = 1;
    ms.rvalue.aux_u64 = 0;
    ms.rvalue.lhs = cl_op;
    m10_emit_stmt(b, ms);

    uint32_t p = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
    VssClStmt addr_st;
    memset(&addr_st, 0, sizeof(addr_st));
    addr_st.kind = VSS_CL_STMT_ASSIGN;
    addr_st.dest_local = p;
    addr_st.line = line; addr_st.col = col;
    addr_st.rvalue.kind = VSS_CL_RVAL_USE;
    addr_st.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
    addr_st.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
    addr_st.rvalue.lhs.local = slot;
    m10_emit_stmt(b, addr_st);
    *out_ptr_local = p;
    vss_layout_free(&lay);
    return true;
}

static bool m11_load_handle_ptr(M10FnBuilder *b,
                                const VSS_MirOperand *op,
                                uint32_t *out_ptr_local,
                                int line,
                                int col) {
    VssClOperand cl_op;
    const VSS_SysType *sys_ty = NULL;
    if (!m10_lower_operand(b, op, &cl_op, &sys_ty, line, col)) return false;
    uint32_t addr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
    VssClStmt as;
    memset(&as, 0, sizeof(as));
    as.kind = VSS_CL_STMT_ASSIGN;
    as.dest_local = addr;
    as.line = line; as.col = col;
    as.rvalue.kind = VSS_CL_RVAL_USE;
    as.rvalue.lhs = cl_op;
    m10_emit_stmt(b, as);

    uint32_t ptr_val = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
    VssClStmt ld;
    memset(&ld, 0, sizeof(ld));
    ld.kind = VSS_CL_STMT_ASSIGN;
    ld.dest_local = ptr_val;
    ld.line = line; ld.col = col;
    ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
    ld.rvalue.target_ty = VSS_CL_TYPE_PTR;
    ld.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
    ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
    ld.rvalue.lhs.local = addr;
    m10_emit_stmt(b, ld);
    *out_ptr_local = ptr_val;
    return true;
}

static void m11_store_ptr_to_dest_slot(M10FnBuilder *b, uint32_t dest_mir_local, uint32_t ptr_val, int line, int col) {
    VssClStmt ms;
    memset(&ms, 0, sizeof(ms));
    ms.kind = VSS_CL_STMT_MEM_STORE;
    ms.dest_local = b->mir_to_cl_local[dest_mir_local];
    ms.line = line; ms.col = col;
    ms.rvalue.target_ty = 1;
    ms.rvalue.aux_u64 = 0;
    ms.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
    ms.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
    ms.rvalue.lhs.local = ptr_val;
    m10_emit_stmt(b, ms);
}

static void m11_finish_call_bb(M10FnBuilder *b, const VSS_MirTerminator *t, bool check_err) {
    if (check_err && ensure_rt_has_error(b->bctx, b->diags, t->line, t->col)) {
        uint32_t err_flag = m10_add_local(b, VSS_CL_TYPE_BOOL, 0, 0, 0, 0);
        m10_emit_call(b, "__vss_rt_has_error", NULL, 0, true, err_flag, t->line, t->col);
        uint32_t ebb = m10_get_err_bb(b);
        M10Block *cur = &b->blocks[b->curr_bb];
        cur->term.kind = VSS_CL_TERM_SWITCH_BOOL;
        cur->term.line = t->line; cur->term.col = t->col;
        cur->term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
        cur->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
        cur->term.cond_or_ret.local = err_flag;
        cur->term.target_bb = ebb;
        cur->term.false_bb = b->mir_to_cl_bb[t->as.call.next_bb];
        cur->terminated = true;
    } else {
        M10Block *cur = &b->blocks[b->curr_bb];
        cur->term.kind = VSS_CL_TERM_GOTO;
        cur->term.target_bb = b->mir_to_cl_bb[t->as.call.next_bb];
        cur->terminated = true;
    }
}

static bool m11_compile_thread_trampoline(CraneliftBackendCtx *ctx,
                                          const char *tramp_name,
                                          const char *worker_name,
                                          const VSS_SysType *arg_ty,
                                          const VSS_SysType *ret_ty,
                                          VSS_TypeDiagList *diags,
                                          int line,
                                          int col) {
    uint32_t t_params[2] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR };
    VssClFuncDecl decl = { tramp_name, t_params, 2, VSS_CL_TYPE_UNIT, 0 };
    char *err = NULL;
    if (!vss_cl_declare_function(ctx->cl, &decl, &err)) {
        emit_bridge_err(diags, "E0703", line, col, err);
        return false;
    }

    VssClLocal locs[4];
    memset(locs, 0, sizeof(locs));
    locs[0].ty = VSS_CL_TYPE_PTR; locs[0].is_param = 1; /* arg_buf */
    locs[1].ty = VSS_CL_TYPE_PTR; locs[1].is_param = 1; /* ret_buf */
    size_t loc_cnt = 2;

    VssClStmt stmts[2];
    memset(stmts, 0, sizeof(stmts));
    size_t stmt_cnt = 0;

    bool arg_agg = is_agg_type(arg_ty);
    bool ret_agg = is_agg_type(ret_ty);
    VssClOperand call_args[2];
    memset(call_args, 0, sizeof(call_args));
    size_t call_argc = 0;

    if (ret_agg) {
        call_args[call_argc].kind = VSS_CL_OP_COPY_LOCAL;
        call_args[call_argc].ty = VSS_CL_TYPE_PTR;
        call_args[call_argc].local = 1; /* ret_buf as sret */
        call_argc++;
    }

    if (arg_agg) {
        call_args[call_argc].kind = VSS_CL_OP_COPY_LOCAL;
        call_args[call_argc].ty = VSS_CL_TYPE_PTR;
        call_args[call_argc].local = 0;
        call_argc++;
    } else {
        VssClType act = VSS_CL_TYPE_UNIT;
        if (!map_scalar_type(arg_ty, &act)) return false;
        if (act != VSS_CL_TYPE_UNIT) {
            uint32_t al = (uint32_t)loc_cnt++;
            locs[al].ty = act;
            stmts[stmt_cnt].kind = VSS_CL_STMT_ASSIGN;
            stmts[stmt_cnt].dest_local = al;
            stmts[stmt_cnt].rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
            stmts[stmt_cnt].rvalue.target_ty = act;
            stmts[stmt_cnt].rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
            stmts[stmt_cnt].rvalue.lhs.ty = VSS_CL_TYPE_PTR;
            stmts[stmt_cnt].rvalue.lhs.local = 0;
            stmt_cnt++;
            call_args[call_argc].kind = VSS_CL_OP_COPY_LOCAL;
            call_args[call_argc].ty = act;
            call_args[call_argc].local = al;
            call_argc++;
        }
    }

    VssClBlock blks[2];
    memset(blks, 0, sizeof(blks));
    blks[0].id = 0;
    blks[0].stmts = stmt_cnt > 0 ? stmts : NULL;
    blks[0].stmt_count = stmt_cnt;
    blks[0].term.kind = VSS_CL_TERM_CALL;
    blks[0].term.callee = worker_name;
    blks[0].term.args = call_argc > 0 ? call_args : NULL;
    blks[0].term.arg_count = call_argc;
    blks[0].term.target_bb = 1;

    VssClStmt ret_store;
    memset(&ret_store, 0, sizeof(ret_store));
    size_t b1_stmts = 0;
    if (!ret_agg) {
        VssClType rct = VSS_CL_TYPE_UNIT;
        if (!map_scalar_type(ret_ty, &rct)) return false;
        if (rct != VSS_CL_TYPE_UNIT) {
            uint32_t rl = (uint32_t)loc_cnt++;
            locs[rl].ty = rct;
            blks[0].term.has_dest = 1;
            blks[0].term.dest_local = rl;
            ret_store.kind = VSS_CL_STMT_MEM_STORE;
            ret_store.dest_local = 1; /* ret_buf */
            ret_store.rvalue.target_ty = 0;
            ret_store.rvalue.aux_u64 = 0;
            ret_store.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
            ret_store.rvalue.lhs.ty = rct;
            ret_store.rvalue.lhs.local = rl;
            b1_stmts = 1;
        }
    }

    blks[1].id = 1;
    blks[1].stmts = b1_stmts > 0 ? &ret_store : NULL;
    blks[1].stmt_count = b1_stmts;
    blks[1].term.kind = VSS_CL_TERM_RETURN;
    blks[1].term.has_dest = 0;

    VssClFunction cl_fn = { tramp_name, VSS_CL_TYPE_UNIT, locs, loc_cnt, blks, 2, 0 };
    if (!vss_cl_compile_function(ctx->cl, &cl_fn, &err)) {
        emit_bridge_err(diags, "E0703", line, col, err);
        return false;
    }
    return true;
}

static bool m11_emit_copy_box_get(M10FnBuilder *b,
                                  const VSS_MirTerminator *t,
                                  uint32_t box_ptr,
                                  const char *rsym,
                                  uint32_t bit) {
    const VSS_SysType *dst_ty = (t->as.call.has_dest && t->as.call.dest.local < b->mir_fn->local_count)
                                    ? b->mir_fn->locals[t->as.call.dest.local].type
                                    : NULL;
    VSS_TypeLayout lay;
    if (!dst_ty || !vss_layout_compute(&b->bctx->target, dst_ty, &lay)) {
        vss_type_diag_emit(b->diags, "E0701", t->line, t->col, NULL, NULL,
                           "Unsupported inner type in box get.");
        return false;
    }
    size_t val_sz = lay.size;
    size_t val_align = lay.align ? lay.align : 8;
    vss_layout_free(&lay);

    uint32_t ptys[3] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR, VSS_CL_TYPE_U64 };
    if (!ensure_m11_fn(b->bctx, bit, rsym, ptys, 3, VSS_CL_TYPE_UNIT, b->diags, t->line, t->col)) return false;

    if (is_agg_type(dst_ty)) {
        VssClOperand *args = m10_alloc_args(b, 3);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = box_ptr;
        args[1].kind = VSS_CL_OP_LOCAL_ADDR; args[1].ty = VSS_CL_TYPE_PTR;
        args[1].local = b->mir_to_cl_local[t->as.call.dest.local];
        args[2].kind = VSS_CL_OP_CONST_INT; args[2].ty = VSS_CL_TYPE_U64; args[2].int_val = (int64_t)val_sz;
        m10_emit_call(b, rsym, args, 3, false, 0, t->line, t->col);
        m11_finish_call_bb(b, t, false);
        return true;
    }

    uint32_t tmp_slot = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 1,
                                      (uint32_t)(val_sz ? val_sz : 8), (uint32_t)val_align);
    m10_emit_zero_local(b, tmp_slot, true, val_sz ? val_sz : 8, t->line, t->col);
    VssClOperand *args = m10_alloc_args(b, 3);
    args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = box_ptr;
    args[1].kind = VSS_CL_OP_LOCAL_ADDR; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = tmp_slot;
    args[2].kind = VSS_CL_OP_CONST_INT; args[2].ty = VSS_CL_TYPE_U64; args[2].int_val = (int64_t)val_sz;
    m10_emit_call(b, rsym, args, 3, false, 0, t->line, t->col);
    if (t->as.call.has_dest && dst_ty->kind != VSS_SYS_TYPE_UNIT) {
        VssClType sc_ty = VSS_CL_TYPE_I64;
        if (!map_scalar_type(dst_ty, &sc_ty)) return false;
        VssClStmt ld;
        memset(&ld, 0, sizeof(ld));
        ld.kind = VSS_CL_STMT_ASSIGN;
        ld.dest_local = b->mir_to_cl_local[t->as.call.dest.local];
        ld.line = t->line; ld.col = t->col;
        ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
        ld.rvalue.target_ty = sc_ty;
        ld.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
        ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
        ld.rvalue.lhs.local = tmp_slot;
        m10_emit_stmt(b, ld);
    }
    m11_finish_call_bb(b, t, false);
    return true;
}

static bool m11_try_lower_builtin_call(M10FnBuilder *b, const VSS_MirTerminator *t, bool *out_handled) {
    *out_handled = false;
    const char *callee = t->as.call.callee;
    if (!callee) return true;

    if (strcmp(callee, "shared_new") == 0 ||
        strcmp(callee, "sync_shared_new") == 0 ||
        strcmp(callee, "mutex_new") == 0) {
        *out_handled = true;
        uint32_t val_ptr = 0;
        const VSS_SysType *val_ty = NULL;
        size_t val_sz = 0;
        if (!m11_operand_to_ptr(b, &t->as.call.args[0], &val_ptr, &val_ty, &val_sz, t->line, t->col)) return false;
        bool drop_ok = true;
        const char *dfn = m11_drop_fn_for_type(b->bctx, val_ty, b->diags, t->line, t->col, &drop_ok);
        if (!drop_ok) return false;

        const char *rt_sym = (strcmp(callee, "shared_new") == 0) ? "__vss_shared_new"
                             : (strcmp(callee, "sync_shared_new") == 0) ? "__vss_sync_shared_new"
                                                                        : "__vss_mutex_new";
        uint32_t bit = (strcmp(callee, "shared_new") == 0) ? 5
                       : (strcmp(callee, "sync_shared_new") == 0) ? 6 : 7;
        uint32_t ptys[3] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_U64, VSS_CL_TYPE_PTR };
        if (!ensure_m11_fn(b->bctx, bit, rt_sym, ptys, 3, VSS_CL_TYPE_PTR, b->diags, t->line, t->col)) return false;

        VssClOperand *args = m10_alloc_args(b, 3);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = val_ptr;
        args[1].kind = VSS_CL_OP_CONST_INT; args[1].ty = VSS_CL_TYPE_U64; args[1].int_val = (int64_t)val_sz;
        if (dfn) {
            args[2].kind = VSS_CL_OP_FUNC_ADDR; args[2].ty = VSS_CL_TYPE_PTR; args[2].data_sym = dfn;
        } else {
            args[2].kind = VSS_CL_OP_CONST_INT; args[2].ty = VSS_CL_TYPE_PTR; args[2].int_val = 0;
        }
        uint32_t res_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        m10_emit_call(b, rt_sym, args, 3, true, res_ptr, t->line, t->col);

        /* Check allocation error BEFORE zeroing moved source arg so err_bb cleans up args[0]! */
        if (ensure_rt_has_error(b->bctx, b->diags, t->line, t->col)) {
            uint32_t err_flag = m10_add_local(b, VSS_CL_TYPE_BOOL, 0, 0, 0, 0);
            m10_emit_call(b, "__vss_rt_has_error", NULL, 0, true, err_flag, t->line, t->col);
            uint32_t ok_bb = m10_new_block(b);
            uint32_t ebb = m10_get_err_bb(b);
            M10Block *cur = &b->blocks[b->curr_bb];
            cur->term.kind = VSS_CL_TERM_SWITCH_BOOL;
            cur->term.line = t->line; cur->term.col = t->col;
            cur->term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
            cur->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
            cur->term.cond_or_ret.local = err_flag;
            cur->term.target_bb = ebb;
            cur->term.false_bb = ok_bb;
            cur->terminated = true;
            b->curr_bb = ok_bb;
        }

        const VSS_MirOperand *aop = &t->as.call.args[0];
        if (aop->kind == VSS_MIR_OP_MOVE && aop->as.place.proj_count == 0 &&
            aop->as.place.local < b->mir_fn->local_count && vss_layout_type_needs_drop(val_ty)) {
            m10_emit_zero_local(b, b->mir_to_cl_local[aop->as.place.local], true, val_sz, t->line, t->col);
        }
        if (t->as.call.has_dest) {
            m11_store_ptr_to_dest_slot(b, t->as.call.dest.local, res_ptr, t->line, t->col);
        }
        m11_finish_call_bb(b, t, false);
        return true;
    }

    if (strcmp(callee, "sync_shared_clone") == 0) {
        *out_handled = true;
        uint32_t box_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &box_ptr, t->line, t->col)) return false;
        uint32_t p = VSS_CL_TYPE_PTR;
        if (!ensure_m11_fn(b->bctx, 8, "__vss_sync_shared_clone", &p, 1, VSS_CL_TYPE_PTR, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 1);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = box_ptr;
        uint32_t res_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        m10_emit_call(b, "__vss_sync_shared_clone", args, 1, true, res_ptr, t->line, t->col);
        if (t->as.call.has_dest) m11_store_ptr_to_dest_slot(b, t->as.call.dest.local, res_ptr, t->line, t->col);
        m11_finish_call_bb(b, t, true);
        return true;
    }

    if (strcmp(callee, "sync_shared_get") == 0 || strcmp(callee, "sync_shared_inner") == 0) {
        *out_handled = true;
        bool is_inner = (strcmp(callee, "sync_shared_inner") == 0);
        uint32_t box_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &box_ptr, t->line, t->col)) return false;
        if (is_inner) {
            uint32_t p = VSS_CL_TYPE_PTR;
            if (!ensure_m11_fn(b->bctx, 9, "__vss_sync_shared_data_ptr", &p, 1, VSS_CL_TYPE_PTR, b->diags, t->line, t->col)) return false;
            VssClOperand *args = m10_alloc_args(b, 1);
            args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = box_ptr;
            uint32_t dst = t->as.call.has_dest ? b->mir_to_cl_local[t->as.call.dest.local] : 0;
            m10_emit_call(b, "__vss_sync_shared_data_ptr", args, 1, t->as.call.has_dest ? true : false, dst, t->line, t->col);
            m11_finish_call_bb(b, t, false);
            return true;
        }
        return m11_emit_copy_box_get(b, t, box_ptr, "__vss_sync_shared_get", 20);
    }

    if (strcmp(callee, "mutex_get") == 0 || strcmp(callee, "mutex_set") == 0 || strcmp(callee, "mutex_add") == 0) {
        *out_handled = true;
        uint32_t m_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &m_ptr, t->line, t->col)) return false;
        if (strcmp(callee, "mutex_get") == 0) {
            return m11_emit_copy_box_get(b, t, m_ptr, "__vss_mutex_get", 21);
        }
        if (strcmp(callee, "mutex_set") == 0) {
            uint32_t val_ptr = 0;
            size_t val_sz = 0;
            if (!m11_operand_to_ptr(b, &t->as.call.args[1], &val_ptr, NULL, &val_sz, t->line, t->col)) return false;
            uint32_t ptys[3] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR, VSS_CL_TYPE_U64 };
            if (!ensure_m11_fn(b->bctx, 22, "__vss_mutex_set", ptys, 3, VSS_CL_TYPE_UNIT, b->diags, t->line, t->col)) return false;
            VssClOperand *args = m10_alloc_args(b, 3);
            args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = m_ptr;
            args[1].kind = VSS_CL_OP_COPY_LOCAL; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = val_ptr;
            args[2].kind = VSS_CL_OP_CONST_INT; args[2].ty = VSS_CL_TYPE_U64; args[2].int_val = (int64_t)val_sz;
            m10_emit_call(b, "__vss_mutex_set", args, 3, false, 0, t->line, t->col);
            m11_finish_call_bb(b, t, false);
            return true;
        }
        VssClOperand vop;
        if (!m10_lower_operand(b, &t->as.call.args[1], &vop, NULL, t->line, t->col)) return false;
        const char *rsym = NULL;
        uint32_t add_bit = 12;
        switch ((VssClType)vop.ty) {
            case VSS_CL_TYPE_I8:  rsym = "__vss_mutex_add_i8";  add_bit = 23; break;
            case VSS_CL_TYPE_I16: rsym = "__vss_mutex_add_i16"; add_bit = 24; break;
            case VSS_CL_TYPE_I32: rsym = "__vss_mutex_add_i32"; add_bit = 25; break;
            case VSS_CL_TYPE_I64: rsym = "__vss_mutex_add_i64"; add_bit = 12; break;
            case VSS_CL_TYPE_U8:  rsym = "__vss_mutex_add_u8";  add_bit = 26; break;
            case VSS_CL_TYPE_U16: rsym = "__vss_mutex_add_u16"; add_bit = 27; break;
            case VSS_CL_TYPE_U32: rsym = "__vss_mutex_add_u32"; add_bit = 28; break;
            case VSS_CL_TYPE_U64: rsym = "__vss_mutex_add_u64"; add_bit = 29; break;
            case VSS_CL_TYPE_F32: rsym = "__vss_mutex_add_f32"; add_bit = 30; break;
            case VSS_CL_TYPE_F64: rsym = "__vss_mutex_add_f64"; add_bit = 31; break;
            default:
                vss_type_diag_emit(b->diags, "E0701", t->line, t->col, NULL, NULL,
                                   "Unsupported numeric type in mutex_add.");
                return false;
        }
        uint32_t ptys[2] = { VSS_CL_TYPE_PTR, vop.ty };
        if (!ensure_m11_fn(b->bctx, add_bit, rsym, ptys, 2, vop.ty, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 2);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = m_ptr;
        args[1] = vop;
        uint32_t dst = t->as.call.has_dest ? b->mir_to_cl_local[t->as.call.dest.local] : 0;
        m10_emit_call(b, rsym, args, 2, t->as.call.has_dest ? true : false, dst, t->line, t->col);
        m11_finish_call_bb(b, t, false);
        return true;
    }

    if (strcmp(callee, "channel_new_i64") == 0 || strcmp(callee, "channel_new_text") == 0) {
        *out_handled = true;
        bool is_text = (strcmp(callee, "channel_new_text") == 0);
        VssClOperand cap_op;
        if (!m10_lower_operand(b, &t->as.call.args[0], &cap_op, NULL, t->line, t->col)) return false;
        size_t psz = b->bctx->target.pointer_size ? b->bctx->target.pointer_size : 8;
        size_t esz = is_text ? (psz + 16) : 8;
        uint32_t ptys[3] = { VSS_CL_TYPE_I64, VSS_CL_TYPE_U64, VSS_CL_TYPE_BOOL };
        if (!ensure_m11_fn(b->bctx, 14, "__vss_channel_new", ptys, 3, VSS_CL_TYPE_PTR, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 3);
        args[0] = cap_op;
        args[1].kind = VSS_CL_OP_CONST_INT; args[1].ty = VSS_CL_TYPE_U64; args[1].int_val = (int64_t)esz;
        args[2].kind = VSS_CL_OP_CONST_BOOL; args[2].ty = VSS_CL_TYPE_BOOL; args[2].bool_val = is_text ? 1 : 0;
        uint32_t res_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        m10_emit_call(b, "__vss_channel_new", args, 3, true, res_ptr, t->line, t->col);
        if (t->as.call.has_dest) m11_store_ptr_to_dest_slot(b, t->as.call.dest.local, res_ptr, t->line, t->col);
        m11_finish_call_bb(b, t, true);
        return true;
    }

    if (strcmp(callee, "channel_send") == 0) {
        *out_handled = true;
        uint32_t ch_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &ch_ptr, t->line, t->col)) return false;
        uint32_t val_ptr = 0;
        if (!m11_operand_to_ptr(b, &t->as.call.args[1], &val_ptr, NULL, NULL, t->line, t->col)) return false;
        uint32_t ptys[2] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR };
        if (!ensure_m11_fn(b->bctx, 15, "__vss_channel_send", ptys, 2, VSS_CL_TYPE_BOOL, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 2);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = ch_ptr;
        args[1].kind = VSS_CL_OP_COPY_LOCAL; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = val_ptr;
        uint32_t dst = t->as.call.has_dest ? b->mir_to_cl_local[t->as.call.dest.local] : 0;
        m10_emit_call(b, "__vss_channel_send", args, 2, t->as.call.has_dest ? true : false, dst, t->line, t->col);
        m11_finish_call_bb(b, t, true);
        return true;
    }

    if (strcmp(callee, "channel_recv") == 0) {
        *out_handled = true;
        uint32_t ch_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &ch_ptr, t->line, t->col)) return false;
        const VSS_SysType *dst_ty = t->as.call.has_dest ? b->mir_fn->locals[t->as.call.dest.local].type : NULL;
        bool dst_agg = is_agg_type(dst_ty);
        uint32_t out_ptr_loc = 0;
        if (dst_agg) {
            out_ptr_loc = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
            VssClStmt as;
            memset(&as, 0, sizeof(as));
            as.kind = VSS_CL_STMT_ASSIGN;
            as.dest_local = out_ptr_loc;
            as.rvalue.kind = VSS_CL_RVAL_USE;
            as.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
            as.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
            as.rvalue.lhs.local = b->mir_to_cl_local[t->as.call.dest.local];
            m10_emit_stmt(b, as);
        } else {
            uint32_t tmp_slot = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 1, 8, 8);
            m10_emit_zero_local(b, tmp_slot, true, 8, t->line, t->col);
            out_ptr_loc = tmp_slot; /* We'll pass LOCAL_ADDR below */
            uint32_t ptys[2] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR };
            if (!ensure_m11_fn(b->bctx, 16, "__vss_channel_recv", ptys, 2, VSS_CL_TYPE_BOOL, b->diags, t->line, t->col)) return false;
            VssClOperand *args = m10_alloc_args(b, 2);
            args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = ch_ptr;
            args[1].kind = VSS_CL_OP_LOCAL_ADDR; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = tmp_slot;
            m10_emit_call(b, "__vss_channel_recv", args, 2, false, 0, t->line, t->col);
            if (t->as.call.has_dest) {
                VssClType sc_ty = VSS_CL_TYPE_I64;
                map_scalar_type(dst_ty, &sc_ty);
                VssClStmt ld;
                memset(&ld, 0, sizeof(ld));
                ld.kind = VSS_CL_STMT_ASSIGN;
                ld.dest_local = b->mir_to_cl_local[t->as.call.dest.local];
                ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
                ld.rvalue.target_ty = sc_ty;
                ld.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
                ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                ld.rvalue.lhs.local = tmp_slot;
                m10_emit_stmt(b, ld);
            }
            m11_finish_call_bb(b, t, true);
            return true;
        }
        uint32_t ptys[2] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR };
        if (!ensure_m11_fn(b->bctx, 16, "__vss_channel_recv", ptys, 2, VSS_CL_TYPE_BOOL, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 2);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = ch_ptr;
        args[1].kind = VSS_CL_OP_COPY_LOCAL; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = out_ptr_loc;
        m10_emit_call(b, "__vss_channel_recv", args, 2, false, 0, t->line, t->col);
        m11_finish_call_bb(b, t, true);
        return true;
    }

    if (strcmp(callee, "channel_close") == 0) {
        *out_handled = true;
        uint32_t ch_ptr = 0;
        if (!m11_load_handle_ptr(b, &t->as.call.args[0], &ch_ptr, t->line, t->col)) return false;
        uint32_t p = VSS_CL_TYPE_PTR;
        if (!ensure_m11_fn(b->bctx, 17, "__vss_channel_close", &p, 1, VSS_CL_TYPE_UNIT, b->diags, t->line, t->col)) return false;
        VssClOperand *args = m10_alloc_args(b, 1);
        args[0].kind = VSS_CL_OP_COPY_LOCAL; args[0].ty = VSS_CL_TYPE_PTR; args[0].local = ch_ptr;
        m10_emit_call(b, "__vss_channel_close", args, 1, false, 0, t->line, t->col);
        m11_finish_call_bb(b, t, false);
        return true;
    }

    if (strcmp(callee, "thread_spawn") == 0) {
        *out_handled = true;
        const VSS_MirOperand *fn_op = &t->as.call.args[0];
        if (fn_op->kind != VSS_MIR_OP_CONST || !fn_op->as.constant.type ||
            fn_op->as.constant.type->kind != VSS_SYS_TYPE_FN || !fn_op->as.constant.val.text) {
            vss_type_diag_emit(b->diags, "E0702", t->line, t->col, NULL, NULL,
                               "thread_spawn requires a named task function.");
            return false;
        }
        const char *worker_name = fn_op->as.constant.val.text;
        const VSS_SysType *fn_ty = fn_op->as.constant.type;
        const VSS_SysType *arg_ty = fn_ty->as.fn.params[0];
        const VSS_SysType *ret_ty = fn_ty->as.fn.ret;

        char tramp_buf[128];
        snprintf(tramp_buf, sizeof(tramp_buf), "__vss_tramp_%s_%u", worker_name, b->bctx->tramp_counter++);
        char *tramp_sym = (char *)malloc(strlen(tramp_buf) + 1);
        if (!tramp_sym) return false;
        memcpy(tramp_sym, tramp_buf, strlen(tramp_buf) + 1);
        b->str_syms = (char **)realloc(b->str_syms, (b->str_sym_count + 1) * sizeof(char *));
        b->str_syms[b->str_sym_count++] = tramp_sym;
        if (!m11_compile_thread_trampoline(b->bctx, tramp_sym, worker_name, arg_ty, ret_ty, b->diags, t->line, t->col)) {
            return false;
        }

        uint32_t arg_ptr = 0;
        const VSS_SysType *op_arg_ty = NULL;
        size_t arg_sz = 0;
        if (!m11_operand_to_ptr(b, &t->as.call.args[1], &arg_ptr, &op_arg_ty, &arg_sz, t->line, t->col)) return false;

        VSS_TypeLayout rlay;
        if (!vss_layout_compute(&b->bctx->target, ret_ty, &rlay)) return false;
        size_t ret_sz = rlay.size;
        vss_layout_free(&rlay);

        bool ret_drop_ok = true;
        const char *ret_dfn = m11_drop_fn_for_type(b->bctx, ret_ty, b->diags, t->line, t->col, &ret_drop_ok);
        if (!ret_drop_ok) return false;

        uint32_t ptys[6] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR, VSS_CL_TYPE_U64, VSS_CL_TYPE_U64, VSS_CL_TYPE_BOOL, VSS_CL_TYPE_PTR };
        if (!ensure_m11_fn(b->bctx, 18, "__vss_thread_spawn", ptys, 6, VSS_CL_TYPE_PTR, b->diags, t->line, t->col)) return false;

        bool move_arg = (t->as.call.args[1].kind == VSS_MIR_OP_MOVE &&
                         t->as.call.args[1].as.place.proj_count == 0 &&
                         vss_layout_type_needs_drop(arg_ty));
        VssClOperand *args = m10_alloc_args(b, 6);
        args[0].kind = VSS_CL_OP_FUNC_ADDR; args[0].ty = VSS_CL_TYPE_PTR; args[0].data_sym = tramp_sym;
        args[1].kind = VSS_CL_OP_COPY_LOCAL; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = arg_ptr;
        args[2].kind = VSS_CL_OP_CONST_INT; args[2].ty = VSS_CL_TYPE_U64; args[2].int_val = (int64_t)arg_sz;
        args[3].kind = VSS_CL_OP_CONST_INT; args[3].ty = VSS_CL_TYPE_U64; args[3].int_val = (int64_t)ret_sz;
        args[4].kind = VSS_CL_OP_CONST_BOOL; args[4].ty = VSS_CL_TYPE_BOOL; args[4].bool_val = move_arg ? 1 : 0;
        if (ret_dfn) {
            args[5].kind = VSS_CL_OP_FUNC_ADDR; args[5].ty = VSS_CL_TYPE_PTR; args[5].data_sym = ret_dfn;
        } else {
            args[5].kind = VSS_CL_OP_CONST_INT; args[5].ty = VSS_CL_TYPE_PTR; args[5].int_val = 0;
        }
        uint32_t jh_ptr = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
        m10_emit_call(b, "__vss_thread_spawn", args, 6, true, jh_ptr, t->line, t->col);
        if (t->as.call.has_dest) m11_store_ptr_to_dest_slot(b, t->as.call.dest.local, jh_ptr, t->line, t->col);
        m11_finish_call_bb(b, t, true);
        return true;
    }

    if (strcmp(callee, "thread_join") == 0) {
        *out_handled = true;
        VssClOperand h_op;
        if (!m10_lower_operand(b, &t->as.call.args[0], &h_op, NULL, t->line, t->col)) return false;
        const VSS_SysType *dst_ty = t->as.call.has_dest ? b->mir_fn->locals[t->as.call.dest.local].type : NULL;
        bool dst_agg = is_agg_type(dst_ty);
        uint32_t ptys[2] = { VSS_CL_TYPE_PTR, VSS_CL_TYPE_PTR };
        if (!ensure_m11_fn(b->bctx, 19, "__vss_thread_join", ptys, 2, VSS_CL_TYPE_BOOL, b->diags, t->line, t->col)) return false;

        if (dst_agg) {
            VssClOperand *args = m10_alloc_args(b, 2);
            args[0] = h_op;
            args[1].kind = VSS_CL_OP_LOCAL_ADDR; args[1].ty = VSS_CL_TYPE_PTR;
            args[1].local = b->mir_to_cl_local[t->as.call.dest.local];
            m10_emit_call(b, "__vss_thread_join", args, 2, false, 0, t->line, t->col);
        } else {
            uint32_t tmp_slot = m10_add_local(b, VSS_CL_TYPE_PTR, 0, 1, 8, 8);
            m10_emit_zero_local(b, tmp_slot, true, 8, t->line, t->col);
            VssClOperand *args = m10_alloc_args(b, 2);
            args[0] = h_op;
            args[1].kind = VSS_CL_OP_LOCAL_ADDR; args[1].ty = VSS_CL_TYPE_PTR; args[1].local = tmp_slot;
            m10_emit_call(b, "__vss_thread_join", args, 2, false, 0, t->line, t->col);
            if (t->as.call.has_dest && dst_ty && dst_ty->kind != VSS_SYS_TYPE_UNIT) {
                VssClType sc_ty = VSS_CL_TYPE_I64;
                map_scalar_type(dst_ty, &sc_ty);
                VssClStmt ld;
                memset(&ld, 0, sizeof(ld));
                ld.kind = VSS_CL_STMT_ASSIGN;
                ld.dest_local = b->mir_to_cl_local[t->as.call.dest.local];
                ld.rvalue.kind = VSS_CL_RVAL_MEM_LOAD;
                ld.rvalue.target_ty = sc_ty;
                ld.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
                ld.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                ld.rvalue.lhs.local = tmp_slot;
                m10_emit_stmt(b, ld);
            }
        }
        m11_finish_call_bb(b, t, true);
        return true;
    }

    return true;
}

static bool cl_backend_compile_function(void *raw_ctx,
                                        const VSS_MirFunction *fn,
                                        VSS_TypeDiagList *diags) {
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)raw_ctx;
    if (!fn || !fn->name || fn->block_count == 0) {
        vss_type_diag_emit(diags, "E0702", 0, 0, NULL, NULL, "Malformed MIR function.");
        return false;
    }

    M10FnBuilder b;
    memset(&b, 0, sizeof(b));
    b.bctx = bctx;
    b.mir_fn = fn;
    b.diags = diags;
    b.has_sret = is_agg_type(fn->return_type);
    b.mir_to_cl_local = fn->local_count > 0 ? (uint32_t *)calloc(fn->local_count, sizeof(uint32_t)) : NULL;
    b.mir_to_cl_bb = (uint32_t *)calloc(fn->block_count, sizeof(uint32_t));

    for (size_t i = 0; i < fn->block_count; i++) {
        b.mir_to_cl_bb[i] = m10_new_block(&b);
    }

    if (b.has_sret) {
        b.sret_cl_local = m10_add_local(&b, VSS_CL_TYPE_PTR, 1, 0, 0, 0);
    }

    bool ok = true;
    for (size_t i = 0; i < fn->local_count && ok; i++) {
        const VSS_SysType *lt = fn->locals[i].type;
        if (is_agg_type(lt)) {
            VSS_TypeLayout lay;
            if (!vss_layout_compute(&bctx->target, lt, &lay)) {
                ok = false;
                break;
            }
            if (fn->locals[i].is_param) {
                /* Param arrives as ptr; copy into a local stack slot in entry block */
                uint32_t p_ptr = m10_add_local(&b, VSS_CL_TYPE_PTR, 1, 0, 0, 0);
                uint32_t slot_loc = m10_add_local(&b, VSS_CL_TYPE_PTR, 0, 1, (uint32_t)lay.size, (uint32_t)lay.align);
                b.mir_to_cl_local[i] = slot_loc;
                b.curr_bb = b.mir_to_cl_bb[fn->entry_bb];
                VssClStmt cp;
                memset(&cp, 0, sizeof(cp));
                cp.kind = VSS_CL_STMT_MEM_COPY;
                cp.dest_local = slot_loc;
                cp.rvalue.target_ty = 1;
                cp.rvalue.aux_u64 = lay.size;
                cp.rvalue.aux_u64_2 = 0;
                cp.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                cp.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                cp.rvalue.lhs.local = p_ptr;
                m10_emit_stmt(&b, cp);
            } else {
                uint32_t slot_loc = m10_add_local(&b, VSS_CL_TYPE_PTR, 0, 1, (uint32_t)lay.size, (uint32_t)lay.align);
                b.mir_to_cl_local[i] = slot_loc;
                b.curr_bb = b.mir_to_cl_bb[fn->entry_bb];
                m10_emit_zero_local(&b, slot_loc, true, lay.size, fn->locals[i].decl_line, fn->locals[i].decl_col);
            }
            vss_layout_free(&lay);
        } else {
            VssClType ct = VSS_CL_TYPE_UNIT;
            if (!map_scalar_type(lt, &ct)) {
                char tbuf[128];
                vss_sys_type_to_string(lt, tbuf, sizeof(tbuf));
                vss_type_diag_emit(diags, "E0701", fn->locals[i].decl_line, fn->locals[i].decl_col, NULL, NULL,
                                   "Unsupported local type '%s' for '%s' in native backend.",
                                   tbuf, fn->locals[i].name ? fn->locals[i].name : "_");
                ok = false;
                break;
            }
            b.mir_to_cl_local[i] = m10_add_local(&b, ct, fn->locals[i].is_param ? 1 : 0, 0, 0, 0);
        }
    }

    for (size_t bi = 0; bi < fn->block_count && ok; bi++) {
        const VSS_MirBasicBlock *bb = &fn->blocks[bi];
        b.curr_bb = b.mir_to_cl_bb[bi];

        for (size_t si = 0; si < bb->stmt_count && ok; si++) {
            const VSS_MirStmt *st = &bb->stmts[si];
            switch (st->kind) {
                case VSS_MIR_STMT_STORAGE_LIVE:
                case VSS_MIR_STMT_STORAGE_DEAD:
                case VSS_MIR_STMT_NOP:
                    break;

                case VSS_MIR_STMT_DROP: {
                    const VSS_MirPlace *dp = &st->as.drop.place;
                    if (dp->local >= fn->local_count) { ok = false; break; }
                    const VSS_SysType *dt = fn->locals[dp->local].type;
                    if (vss_layout_type_needs_drop(dt) || dp->proj_count > 0) {
                        if (dp->proj_count == 0 && !vss_layout_type_needs_drop(dt)) break;
                        uint32_t dptr = 0;
                        const VSS_SysType *rty = NULL;
                        if (!m10_lower_place_addr(&b, dp, &dptr, &rty, st->line, st->col) ||
                            !m10_emit_drop_at_ptr(&b, dptr, rty, st->line, st->col)) {
                            ok = false;
                        }
                    }
                    break;
                }

                case VSS_MIR_STMT_ASSIGN: {
                    const VSS_MirPlace *dst = &st->as.assign.dest;
                    const VSS_MirRvalue *rv = &st->as.assign.rvalue;

                    if (dst->proj_count > 0) {
                        uint32_t dptr = 0;
                        const VSS_SysType *dty = NULL;
                        if (!m10_lower_place_addr(&b, dst, &dptr, &dty, st->line, st->col)) { ok = false; break; }
                        if (rv->kind != VSS_MIR_RVAL_USE) {
                            vss_type_diag_emit(diags, "E0702", st->line, st->col, NULL, NULL,
                                               "Projected assignment requires USE rvalue in M10 backend.");
                            ok = false;
                            break;
                        }
                        if (!m10_store_mir_operand_to_addr(&b, dptr, false, 0, dty, &rv->as.use, st->line, st->col)) {
                            ok = false;
                        }
                        break;
                    }

                    if (dst->local >= fn->local_count) { ok = false; break; }
                    const VSS_SysType *dst_ty = fn->locals[dst->local].type;
                    uint32_t cl_dst = b.mir_to_cl_local[dst->local];

                    switch (rv->kind) {
                        case VSS_MIR_RVAL_USE:
                            if (is_agg_type(dst_ty)) {
                                if (!m10_store_mir_operand_to_addr(&b, cl_dst, true, 0, dst_ty, &rv->as.use, st->line, st->col)) ok = false;
                            } else {
                                VssClOperand lop;
                                if (!m10_lower_operand(&b, &rv->as.use, &lop, NULL, st->line, st->col)) { ok = false; break; }
                                VssClStmt as;
                                memset(&as, 0, sizeof(as));
                                as.kind = VSS_CL_STMT_ASSIGN;
                                as.dest_local = cl_dst;
                                as.line = st->line; as.col = st->col;
                                as.rvalue.kind = VSS_CL_RVAL_USE;
                                as.rvalue.lhs = lop;
                                m10_emit_stmt(&b, as);
                            }
                            break;

                        case VSS_MIR_RVAL_BINARY: {
                            VssClOperand l, r;
                            uint32_t bop = 0;
                            if (!map_bin_op(rv->as.binary.op, &bop)) {
                                vss_type_diag_emit(diags, "E0702", st->line, st->col, NULL, NULL, "Unsupported MIR binary op.");
                                ok = false; break;
                            }
                            if (!m10_lower_operand(&b, &rv->as.binary.left, &l, NULL, st->line, st->col) ||
                                !m10_lower_operand(&b, &rv->as.binary.right, &r, NULL, st->line, st->col)) {
                                ok = false; break;
                            }
                            VssClStmt as;
                            memset(&as, 0, sizeof(as));
                            as.kind = VSS_CL_STMT_ASSIGN;
                            as.dest_local = cl_dst;
                            as.line = st->line; as.col = st->col;
                            as.rvalue.kind = VSS_CL_RVAL_BINARY;
                            as.rvalue.op = bop;
                            as.rvalue.lhs = l;
                            as.rvalue.rhs = r;
                            m10_emit_stmt(&b, as);
                            break;
                        }

                        case VSS_MIR_RVAL_UNARY: {
                            VssClOperand v;
                            if (!m10_lower_operand(&b, &rv->as.unary.operand, &v, NULL, st->line, st->col)) { ok = false; break; }
                            VssClStmt as;
                            memset(&as, 0, sizeof(as));
                            as.kind = VSS_CL_STMT_ASSIGN;
                            as.dest_local = cl_dst;
                            as.line = st->line; as.col = st->col;
                            as.rvalue.kind = VSS_CL_RVAL_UNARY;
                            if (rv->as.unary.op == VSS_TOKEN_MINUS) as.rvalue.op = VSS_CL_UN_NEG;
                            else if (rv->as.unary.op == VSS_TOKEN_NOT) as.rvalue.op = VSS_CL_UN_NOT;
                            else { ok = false; break; }
                            as.rvalue.lhs = v;
                            m10_emit_stmt(&b, as);
                            break;
                        }

                        case VSS_MIR_RVAL_CAST: {
                            VssClType tty = VSS_CL_TYPE_I64;
                            if (!map_scalar_type(rv->as.cast.target_type, &tty)) {
                                vss_type_diag_emit(diags, "E0701", st->line, st->col, NULL, NULL, "Unsupported cast target type.");
                                ok = false; break;
                            }
                            VssClOperand v;
                            if (!m10_lower_operand(&b, &rv->as.cast.operand, &v, NULL, st->line, st->col)) { ok = false; break; }
                            VssClStmt as;
                            memset(&as, 0, sizeof(as));
                            as.kind = VSS_CL_STMT_ASSIGN;
                            as.dest_local = cl_dst;
                            as.line = st->line; as.col = st->col;
                            as.rvalue.kind = VSS_CL_RVAL_CAST;
                            as.rvalue.target_ty = tty;
                            as.rvalue.lhs = v;
                            m10_emit_stmt(&b, as);
                            break;
                        }

                        case VSS_MIR_RVAL_REF: {
                            uint32_t addr_loc = 0;
                            const VSS_SysType *rty = NULL;
                            if (!m10_lower_place_addr(&b, &rv->as.ref.place, &addr_loc, &rty, st->line, st->col)) {
                                ok = false; break;
                            }
                            VssClStmt as;
                            memset(&as, 0, sizeof(as));
                            as.kind = VSS_CL_STMT_ASSIGN;
                            as.dest_local = cl_dst;
                            as.line = st->line; as.col = st->col;
                            as.rvalue.kind = VSS_CL_RVAL_USE;
                            as.rvalue.lhs.kind = VSS_CL_OP_COPY_LOCAL;
                            as.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                            as.rvalue.lhs.local = addr_loc;
                            m10_emit_stmt(&b, as);
                            break;
                        }

                        case VSS_MIR_RVAL_ARRAY: {
                            VSS_TypeLayout lay;
                            if (!vss_layout_compute(&bctx->target, dst_ty, &lay)) { ok = false; break; }
                            for (size_t e = 0; e < rv->as.aggregate.count && ok; e++) {
                                if (!m10_store_mir_operand_to_addr(&b, cl_dst, true, e * lay.stride,
                                                                   dst_ty->as.array.elem, &rv->as.aggregate.elems[e],
                                                                   st->line, st->col)) {
                                    ok = false;
                                }
                            }
                            vss_layout_free(&lay);
                            break;
                        }

                        case VSS_MIR_RVAL_TUPLE:
                        case VSS_MIR_RVAL_STRUCT_INIT: {
                            const VSS_SysType *agg_ty = (rv->kind == VSS_MIR_RVAL_STRUCT_INIT) ? rv->as.struct_init.shape_type : dst_ty;
                            const VSS_SysType *shp_base = (agg_ty && agg_ty->kind == VSS_SYS_TYPE_GENERIC_APP)
                                                              ? agg_ty->as.generic_app.base
                                                              : agg_ty;
                            const VSS_MirOperand *fops = (rv->kind == VSS_MIR_RVAL_STRUCT_INIT) ? rv->as.struct_init.fields : rv->as.aggregate.elems;
                            size_t fcnt = (rv->kind == VSS_MIR_RVAL_STRUCT_INIT) ? rv->as.struct_init.count : rv->as.aggregate.count;
                            VSS_TypeLayout lay;
                            if (!vss_layout_compute(&bctx->target, agg_ty, &lay)) { ok = false; break; }
                            for (size_t f = 0; f < fcnt && f < lay.field_count && ok; f++) {
                                const VSS_SysType *ft = (agg_ty->kind == VSS_SYS_TYPE_TUPLE)
                                                            ? agg_ty->as.tuple.elems[f]
                                                            : shp_base->as.shape.fields[f].type;
                                if (!m10_store_mir_operand_to_addr(&b, cl_dst, true, lay.field_offsets[f],
                                                                   ft, &fops[f], st->line, st->col)) {
                                    ok = false;
                                }
                            }
                            vss_layout_free(&lay);
                            break;
                        }

                        case VSS_MIR_RVAL_OPTION_SOME: {
                            VSS_TypeLayout lay;
                            if (!vss_layout_compute(&bctx->target, dst_ty, &lay)) { ok = false; break; }
                            /* Tag = 1 */
                            VssClStmt tag_st;
                            memset(&tag_st, 0, sizeof(tag_st));
                            tag_st.kind = VSS_CL_STMT_MEM_STORE;
                            tag_st.dest_local = cl_dst;
                            tag_st.line = st->line; tag_st.col = st->col;
                            tag_st.rvalue.target_ty = 1;
                            tag_st.rvalue.aux_u64 = lay.field_offsets[0];
                            tag_st.rvalue.lhs.kind = VSS_CL_OP_CONST_BOOL;
                            tag_st.rvalue.lhs.ty = VSS_CL_TYPE_BOOL;
                            tag_st.rvalue.lhs.bool_val = 1;
                            m10_emit_stmt(&b, tag_st);

                            const VSS_SysType *inner_ty = dst_ty->as.generic_app.args[0];
                            if (!m10_store_mir_operand_to_addr(&b, cl_dst, true, lay.field_offsets[1],
                                                               inner_ty, &rv->as.option_some.inner,
                                                               st->line, st->col)) {
                                ok = false;
                            }
                            vss_layout_free(&lay);
                            break;
                        }
                    }
                    break;
                }
            }
        }

        if (!ok) break;
        const VSS_MirTerminator *t = &bb->terminator;
        M10Block *cur = &b.blocks[b.curr_bb];
        cur->term.line = t->line;
        cur->term.col = t->col;

        switch (t->kind) {
            case VSS_MIR_TERM_GOTO:
                cur->term.kind = VSS_CL_TERM_GOTO;
                cur->term.target_bb = b.mir_to_cl_bb[t->as.goto_term.target];
                cur->terminated = true;
                break;

            case VSS_MIR_TERM_SWITCH_BOOL: {
                VssClOperand cond;
                if (!m10_lower_operand(&b, &t->as.switch_bool.cond, &cond, NULL, t->line, t->col)) { ok = false; break; }
                cur = &b.blocks[b.curr_bb];
                cur->term.kind = VSS_CL_TERM_SWITCH_BOOL;
                cur->term.target_bb = b.mir_to_cl_bb[t->as.switch_bool.true_bb];
                cur->term.false_bb = b.mir_to_cl_bb[t->as.switch_bool.false_bb];
                cur->term.cond_or_ret = cond;
                cur->terminated = true;
                break;
            }

            case VSS_MIR_TERM_CALL: {
                bool m11_handled = false;
                if (!m11_try_lower_builtin_call(&b, t, &m11_handled)) { ok = false; break; }
                if (m11_handled) break;

                bool is_say = (t->as.call.callee && strcmp(t->as.call.callee, "__say") == 0);
                if (is_say) {
                    if (t->as.call.arg_count != 1) {
                        vss_type_diag_emit(diags, "E0702", t->line, t->col, NULL, NULL, "Unsupported '__say' arity.");
                        ok = false; break;
                    }
                    VssClOperand a0;
                    const VSS_SysType *a0_sys = NULL;
                    if (!m10_lower_operand(&b, &t->as.call.args[0], &a0, &a0_sys, t->line, t->col)) { ok = false; break; }
                    const char *say_sym = NULL;
                    if (!ensure_say_helper(bctx, a0_sys, (VssClType)a0.ty, &say_sym, diags, t->line, t->col)) { ok = false; break; }
                    /* Widen narrow scalar operands to match __vss_say_{i64,u64,f64} ABI */
                    if (a0.ty == VSS_CL_TYPE_I8 || a0.ty == VSS_CL_TYPE_I16 || a0.ty == VSS_CL_TYPE_I32 ||
                        a0.ty == VSS_CL_TYPE_U8 || a0.ty == VSS_CL_TYPE_U16 || a0.ty == VSS_CL_TYPE_U32 ||
                        a0.ty == VSS_CL_TYPE_F32) {
                        VssClType wide_ty = (a0.ty == VSS_CL_TYPE_F32) ? VSS_CL_TYPE_F64 :
                                            ((a0.ty == VSS_CL_TYPE_U8 || a0.ty == VSS_CL_TYPE_U16 || a0.ty == VSS_CL_TYPE_U32)
                                             ? VSS_CL_TYPE_U64 : VSS_CL_TYPE_I64);
                        uint32_t wloc = m10_add_local(&b, wide_ty, 0, 0, 0, 0);
                        VssClStmt cs;
                        memset(&cs, 0, sizeof(cs));
                        cs.kind = VSS_CL_STMT_ASSIGN;
                        cs.dest_local = wloc;
                        cs.line = t->line;
                        cs.col = t->col;
                        cs.rvalue.kind = VSS_CL_RVAL_CAST;
                        cs.rvalue.target_ty = wide_ty;
                        cs.rvalue.lhs = a0;
                        m10_emit_stmt(&b, cs);
                        memset(&a0, 0, sizeof(a0));
                        a0.kind = VSS_CL_OP_COPY_LOCAL;
                        a0.ty = wide_ty;
                        a0.local = wloc;
                    }
                    VssClOperand *args = m10_alloc_args(&b, 1);
                    args[0] = a0;
                    cur = &b.blocks[b.curr_bb];
                    cur->term.kind = VSS_CL_TERM_CALL;
                    cur->term.callee = say_sym;
                    cur->term.args = args;
                    cur->term.arg_count = 1;
                    cur->term.has_dest = 0;
                    cur->term.target_bb = b.mir_to_cl_bb[t->as.call.next_bb];
                    cur->terminated = true;
                    break;
                }

                bool call_sret = (t->as.call.has_dest && t->as.call.dest.local < fn->local_count &&
                                  is_agg_type(fn->locals[t->as.call.dest.local].type));
                size_t total_args = t->as.call.arg_count + (call_sret ? 1 : 0);
                VssClOperand *args = m10_alloc_args(&b, total_args);
                size_t ai = 0;
                if (call_sret) {
                    args[ai].kind = VSS_CL_OP_LOCAL_ADDR;
                    args[ai].ty = VSS_CL_TYPE_PTR;
                    args[ai].local = b.mir_to_cl_local[t->as.call.dest.local];
                    ai++;
                }
                for (size_t k = 0; k < t->as.call.arg_count && ok; k++) {
                    if (!m10_lower_operand(&b, &t->as.call.args[k], &args[ai++], NULL, t->line, t->col)) ok = false;
                }
                if (!ok) break;
                uint32_t post_call_bb = m10_new_block(&b);
                cur = &b.blocks[b.curr_bb];
                cur->term.kind = VSS_CL_TERM_CALL;
                cur->term.callee = t->as.call.callee;
                cur->term.args = args;
                cur->term.arg_count = total_args;
                cur->term.has_dest = (!call_sret && t->as.call.has_dest) ? 1 : 0;
                if (cur->term.has_dest) cur->term.dest_local = b.mir_to_cl_local[t->as.call.dest.local];
                cur->term.target_bb = post_call_bb;
                cur->terminated = true;

                b.curr_bb = post_call_bb;
                for (size_t k = 0; k < t->as.call.arg_count; k++) {
                    const VSS_MirOperand *aop = &t->as.call.args[k];
                    if (aop->kind == VSS_MIR_OP_MOVE && aop->as.place.proj_count == 0 &&
                        aop->as.place.local < fn->local_count) {
                        const VSS_SysType *at = fn->locals[aop->as.place.local].type;
                        if (is_agg_type(at) && vss_layout_type_needs_drop(at)) {
                            VSS_TypeLayout lay;
                            vss_layout_compute(&bctx->target, at, &lay);
                            VssClStmt zr;
                            memset(&zr, 0, sizeof(zr));
                            zr.kind = VSS_CL_STMT_MEM_ZERO;
                            zr.dest_local = b.mir_to_cl_local[aop->as.place.local];
                            zr.rvalue.target_ty = 1;
                            zr.rvalue.aux_u64 = lay.size;
                            m10_emit_stmt(&b, zr);
                            vss_layout_free(&lay);
                        }
                    }
                }
                if (bctx->module_uses_text && ensure_rt_has_error(bctx, diags, t->line, t->col)) {
                    uint32_t err_flag = m10_add_local(&b, VSS_CL_TYPE_BOOL, 0, 0, 0, 0);
                    m10_emit_call(&b, "__vss_rt_has_error", NULL, 0, true, err_flag, t->line, t->col);
                    cur = &b.blocks[b.curr_bb];
                    cur->term.kind = VSS_CL_TERM_SWITCH_BOOL;
                    cur->term.line = t->line; cur->term.col = t->col;
                    cur->term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
                    cur->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
                    cur->term.cond_or_ret.local = err_flag;
                    cur->term.target_bb = m10_get_err_bb(&b);
                    cur->term.false_bb = b.mir_to_cl_bb[t->as.call.next_bb];
                    cur->terminated = true;
                } else {
                    cur = &b.blocks[b.curr_bb];
                    cur->term.kind = VSS_CL_TERM_GOTO;
                    cur->term.target_bb = b.mir_to_cl_bb[t->as.call.next_bb];
                    cur->terminated = true;
                }
                break;
            }

            case VSS_MIR_TERM_RETURN: {
                if (b.has_sret) {
                    if (t->as.ret.has_value) {
                        if (!m10_store_mir_operand_to_addr(&b, b.sret_cl_local, false, 0,
                                                           fn->return_type, &t->as.ret.value,
                                                           t->line, t->col)) {
                            ok = false; break;
                        }
                    } else if (fn->return_local < fn->local_count) {
                        VSS_TypeLayout lay;
                        vss_layout_compute(&bctx->target, fn->return_type, &lay);
                        VssClStmt cp;
                        memset(&cp, 0, sizeof(cp));
                        cp.kind = VSS_CL_STMT_MEM_COPY;
                        cp.dest_local = b.sret_cl_local;
                        cp.rvalue.target_ty = 0;
                        cp.rvalue.aux_u64 = lay.size;
                        cp.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
                        cp.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
                        cp.rvalue.lhs.local = b.mir_to_cl_local[fn->return_local];
                        m10_emit_stmt(&b, cp);
                        vss_layout_free(&lay);
                    }
                    cur = &b.blocks[b.curr_bb];
                    cur->term.kind = VSS_CL_TERM_RETURN;
                    cur->term.has_dest = 0;
                    cur->terminated = true;
                } else {
                    if (t->as.ret.has_value) {
                        VssClOperand rv;
                        if (!m10_lower_operand(&b, &t->as.ret.value, &rv, NULL, t->line, t->col)) { ok = false; break; }
                        cur = &b.blocks[b.curr_bb];
                        cur->term.cond_or_ret = rv;
                        cur->term.has_dest = 1;
                    } else {
                        cur->term.has_dest = 0;
                    }
                    cur->term.kind = VSS_CL_TERM_RETURN;
                    cur->terminated = true;
                }
                break;
            }

            case VSS_MIR_TERM_UNREACHABLE:
                cur->term.kind = VSS_CL_TERM_UNREACHABLE;
                cur->terminated = true;
                break;

            case VSS_MIR_TERM_NONE:
                vss_type_diag_emit(diags, "E0702", t->line, t->col, NULL, NULL,
                                   "Incomplete basic block terminator (TERM_NONE).");
                ok = false;
                break;
        }
    }

    if (ok && b.has_err_bb) {
        b.curr_bb = b.err_bb;
        for (size_t idx = fn->local_count; idx > 0 && ok; idx--) {
            size_t li = idx - 1;
            const VSS_SysType *lt = fn->locals[li].type;
            if (!vss_layout_type_needs_drop(lt)) continue;
            uint32_t dptr = m10_add_local(&b, VSS_CL_TYPE_PTR, 0, 0, 0, 0);
            VssClStmt addr_st;
            memset(&addr_st, 0, sizeof(addr_st));
            addr_st.kind = VSS_CL_STMT_ASSIGN;
            addr_st.dest_local = dptr;
            addr_st.rvalue.kind = VSS_CL_RVAL_USE;
            addr_st.rvalue.lhs.kind = VSS_CL_OP_LOCAL_ADDR;
            addr_st.rvalue.lhs.ty = VSS_CL_TYPE_PTR;
            addr_st.rvalue.lhs.local = b.mir_to_cl_local[li];
            m10_emit_stmt(&b, addr_st);
            if (!m10_emit_drop_at_ptr(&b, dptr, lt, fn->line, fn->col)) {
                ok = false;
                break;
            }
        }
        if (ok && b.has_sret && fn->return_type) {
            VSS_TypeLayout sl;
            if (vss_layout_compute(&bctx->target, fn->return_type, &sl)) {
                m10_emit_zero_local(&b, b.sret_cl_local, false, sl.size, fn->line, fn->col);
                vss_layout_free(&sl);
            }
        }
        M10Block *eb = &b.blocks[b.curr_bb];
        eb->term.kind = VSS_CL_TERM_RETURN;
        eb->term.line = fn->line; eb->term.col = fn->col;
        if (b.has_sret || !fn->return_type || fn->return_type->kind == VSS_SYS_TYPE_UNIT) {
            eb->term.has_dest = 0;
        } else {
            VssClType rct = VSS_CL_TYPE_UNIT;
            map_abi_type(fn->return_type, &rct);
            if (rct == VSS_CL_TYPE_UNIT) {
                eb->term.has_dest = 0;
            } else if (rct == VSS_CL_TYPE_BOOL) {
                eb->term.has_dest = 1;
                eb->term.cond_or_ret.kind = VSS_CL_OP_CONST_BOOL;
                eb->term.cond_or_ret.ty = VSS_CL_TYPE_BOOL;
                eb->term.cond_or_ret.bool_val = 0;
            } else if (rct == VSS_CL_TYPE_F32 || rct == VSS_CL_TYPE_F64) {
                eb->term.has_dest = 1;
                eb->term.cond_or_ret.kind = VSS_CL_OP_CONST_FLOAT;
                eb->term.cond_or_ret.ty = rct;
                eb->term.cond_or_ret.float_val = 0.0;
            } else {
                eb->term.has_dest = 1;
                eb->term.cond_or_ret.kind = VSS_CL_OP_CONST_INT;
                eb->term.cond_or_ret.ty = rct;
                eb->term.cond_or_ret.int_val = 0;
            }
        }
        eb->terminated = true;
    }

    if (ok) {
        VssClBlock *cl_blocks = (VssClBlock *)calloc(b.block_count, sizeof(VssClBlock));
        for (size_t i = 0; i < b.block_count; i++) {
            cl_blocks[i].id = (uint32_t)i;
            cl_blocks[i].stmts = b.blocks[i].stmts;
            cl_blocks[i].stmt_count = b.blocks[i].stmt_count;
            cl_blocks[i].term = b.blocks[i].term;
        }
        VssClType ret_cl = VSS_CL_TYPE_UNIT;
        if (!b.has_sret) map_abi_type(fn->return_type, &ret_cl);
        VssClFunction cl_fn = {
            fn->name,
            ret_cl,
            b.locals,
            b.local_count,
            cl_blocks,
            b.block_count,
            b.mir_to_cl_bb[fn->entry_bb]
        };
        char *err = NULL;
        if (!vss_cl_compile_function(bctx->cl, &cl_fn, &err)) {
            emit_bridge_err(diags, "E0703", fn->line, fn->col, err);
            ok = false;
        }
        free(cl_blocks);
    }

    for (size_t i = 0; i < b.block_count; i++) free(b.blocks[i].stmts);
    free(b.blocks);
    free(b.locals);
    free(b.mir_to_cl_local);
    free(b.mir_to_cl_bb);
    for (size_t i = 0; i < b.str_sym_count; i++) free(b.str_syms[i]);
    free(b.str_syms);
    for (size_t i = 0; i < b.arg_alloc_count; i++) free(b.arg_allocs[i]);
    free(b.arg_allocs);
    return ok;
}

static bool cl_backend_emit_object(void *raw_ctx,
                                   const char *output_path,
                                   VSS_TypeDiagList *diags) {
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)raw_ctx;
    char *err = NULL;
    if (!vss_cl_emit_object(bctx->cl, output_path, &err)) {
        emit_bridge_err(diags, "E0704", 0, 0, err);
        return false;
    }
    return true;
}

static void cl_backend_destroy(void *raw_ctx) {
    CraneliftBackendCtx *bctx = (CraneliftBackendCtx *)raw_ctx;
    if (!bctx) return;
    vss_cl_context_destroy(bctx->cl);
    free(bctx);
}

static const VSS_CodegenBackend g_cranelift_backend = {
    "cranelift",
    cl_backend_init,
    cl_backend_declare_global,
    cl_backend_declare_function,
    cl_backend_compile_function,
    cl_backend_emit_object,
    cl_backend_destroy
};

/* ---- Public Backend Registry & Pipeline ---- */

bool vss_backend_init(void) { return true; }
void vss_backend_shutdown(void) {}

const char *vss_backend_cranelift_version(void) {
    return vss_cl_version();
}

void vss_backend_detect_host_target(VSS_TargetConfig *out_cfg) {
    memset(out_cfg, 0, sizeof(*out_cfg));
#if defined(_WIN32)
    out_cfg->os = VSS_OS_WINDOWS;
    out_cfg->arch = VSS_ARCH_X86_64;
    out_cfg->pointer_size = 8;
    out_cfg->is_pic = false;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "x86_64-pc-windows-msvc");
#elif defined(__APPLE__)
    out_cfg->os = VSS_OS_MACOS;
#if defined(__aarch64__) || defined(__arm64__)
    out_cfg->arch = VSS_ARCH_AARCH64;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "aarch64-apple-darwin");
#else
    out_cfg->arch = VSS_ARCH_X86_64;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "x86_64-apple-darwin");
#endif
    out_cfg->pointer_size = 8;
    out_cfg->is_pic = true;
#else
    out_cfg->os = VSS_OS_LINUX;
#if defined(__aarch64__) || defined(__arm64__)
    out_cfg->arch = VSS_ARCH_AARCH64;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "aarch64-unknown-linux-gnu");
#elif defined(__x86_64__) || defined(_M_X64) || defined(__amd64__)
    out_cfg->arch = VSS_ARCH_X86_64;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "x86_64-unknown-linux-gnu");
#else
    out_cfg->arch = VSS_ARCH_UNKNOWN;
    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "unknown-unknown-linux-gnu");
#endif
    out_cfg->pointer_size = 8;
    out_cfg->is_pic = true;
#endif
}

bool vss_backend_parse_target(const char *target_str,
                              VSS_TargetConfig *out_cfg,
                              VSS_TypeDiagList *diags) {
    if (!target_str || strcmp(target_str, "host") == 0) {
        vss_backend_detect_host_target(out_cfg);
        if (out_cfg->arch == VSS_ARCH_UNKNOWN) {
            vss_type_diag_emit(diags, "E0705", 0, 0, NULL, NULL,
                               "Unsupported host architecture '%s' for native compilation.",
                               out_cfg->triple);
            return false;
        }
        return true;
    }
    memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->pointer_size = 8;

    const char *triple = target_str;
    if (strcmp(target_str, "win-x64") == 0 || strcmp(target_str, "windows-x64") == 0) {
        triple = "x86_64-pc-windows-msvc";
    } else if (strcmp(target_str, "linux-x64") == 0) {
        triple = "x86_64-unknown-linux-gnu";
    } else if (strcmp(target_str, "linux-arm64") == 0 || strcmp(target_str, "linux-aarch64") == 0) {
        triple = "aarch64-unknown-linux-gnu";
    } else if (strcmp(target_str, "macos-x64") == 0) {
        triple = "x86_64-apple-darwin";
    } else if (strcmp(target_str, "macos-arm64") == 0) {
        triple = "aarch64-apple-darwin";
    }

    if (!vss_cl_is_target_supported(triple)) {
        vss_type_diag_emit(diags, "E0705", 0, 0, NULL, NULL,
                           "Unsupported native compilation target '%s'.", target_str);
        return false;
    }

    snprintf(out_cfg->triple, sizeof(out_cfg->triple), "%s", triple);
    out_cfg->arch = (strncmp(triple, "aarch64", 7) == 0) ? VSS_ARCH_AARCH64 : VSS_ARCH_X86_64;
    if (strstr(triple, "windows")) {
        out_cfg->os = VSS_OS_WINDOWS;
        out_cfg->is_pic = false;
    } else if (strstr(triple, "apple") || strstr(triple, "darwin")) {
        out_cfg->os = VSS_OS_MACOS;
        out_cfg->is_pic = true;
    } else {
        out_cfg->os = VSS_OS_LINUX;
        out_cfg->is_pic = true;
    }
    return true;
}

const VSS_CodegenBackend *vss_backend_get(const char *name) {
    if (!name || strcmp(name, "cranelift") == 0) {
        return &g_cranelift_backend;
    }
    return NULL;
}

bool vss_backend_compile_program(const VSS_MirProgram *prog,
                                 VSS_SysTypeChecker *tc,
                                 const VSS_BackendCompileOptions *opts) {
    if (!prog || !tc || !opts || !opts->output_path) return false;

    const VSS_CodegenBackend *be = vss_backend_get(opts->backend_name);
    if (!be) {
        vss_type_diag_emit(&tc->diags, "E0705", 0, 0, NULL, NULL,
                           "Unknown native backend '%s'. Supported: cranelift.",
                           opts->backend_name ? opts->backend_name : "(null)");
        return false;
    }

    if (!opts->overwrite) {
        FILE *chk = fopen(opts->output_path, "rb");
        if (chk) {
            fclose(chk);
            vss_type_diag_emit(&tc->diags, "E0704", 0, 0, NULL, NULL,
                               "Output object '%s' already exists; pass --force to overwrite.",
                               opts->output_path);
            return false;
        }
    }

    void *ctx = NULL;
    if (!be->init(&opts->target, "vss_module", &ctx, &tc->diags)) {
        return false;
    }

    if (be == &g_cranelift_backend) {
        CraneliftBackendCtx *cb = (CraneliftBackendCtx *)ctx;
        for (size_t i = 0; i < prog->func_count && !cb->module_uses_text; i++) {
            const VSS_MirFunction *fn = prog->functions[i];
            for (size_t l = 0; l < fn->local_count; l++) {
                if (vss_layout_type_needs_drop(fn->locals[l].type)) {
                    cb->module_uses_text = true;
                    break;
                }
            }
        }
    }

    bool ok = true;
    for (size_t i = 0; i < prog->func_count && ok; i++) {
        const VSS_MirFunction *fn = prog->functions[i];
        size_t param_count = 0;
        for (size_t l = 0; l < fn->local_count; l++) {
            if (fn->locals[l].is_param) param_count++;
        }
        const VSS_SysType **ptypes = param_count > 0
                                         ? (const VSS_SysType **)calloc(param_count, sizeof(const VSS_SysType *))
                                         : NULL;
        size_t pi = 0;
        for (size_t l = 0; l < fn->local_count; l++) {
            if (fn->locals[l].is_param) ptypes[pi++] = fn->locals[l].type;
        }
        VSS_BackendFuncSig sig = { fn->name, ptypes, param_count, fn->return_type, false };
        if (!be->declare_function(ctx, &sig, &tc->diags)) ok = false;
        free((void *)ptypes);
    }

    for (size_t i = 0; i < prog->func_count && ok; i++) {
        if (opts->verbose) {
            fprintf(stderr, "[%s] compiling function '%s' (%zu blocks, %zu locals)\n",
                    be->name, prog->functions[i]->name,
                    prog->functions[i]->block_count, prog->functions[i]->local_count);
        }
        if (!be->compile_function(ctx, prog->functions[i], &tc->diags)) ok = false;
    }

    if (ok) {
        if (!be->emit_object(ctx, opts->output_path, &tc->diags)) {
            remove(opts->output_path);
            ok = false;
        }
    }

    be->destroy(ctx);
    return ok;
}
