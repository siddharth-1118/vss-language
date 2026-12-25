#include "systems/mir_builder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *name;
    VSS_MirLocalId local;
} MirVarEntry;

typedef struct MirScope {
    MirVarEntry *vars;
    size_t count;
    size_t capacity;
    uint32_t depth;
    struct MirScope *parent;
} MirScope;

typedef struct MirLoopCtx {
    VSS_MirBlockId header_bb;
    VSS_MirBlockId exit_bb;
    MirScope *outer_scope;
    struct MirLoopCtx *parent;
} MirLoopCtx;

typedef struct {
    VSS_SysTypeChecker *tc;
    VSS_MirProgram *prog;
    VSS_MirFunction *fn;
    VSS_MirBlockId curr_bb;
    MirScope *scope;
    MirLoopCtx *loop;
    bool had_error;
} MirBuilder;

static char *mb_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *d = (char *)malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static VSS_MirBasicBlock *curr_block(MirBuilder *mb) {
    return &mb->fn->blocks[mb->curr_bb];
}

static bool curr_terminated(MirBuilder *mb) {
    return curr_block(mb)->terminator.kind != VSS_MIR_TERM_NONE;
}

static void emit_stmt(MirBuilder *mb, VSS_MirStmt stmt) {
    if (curr_terminated(mb)) return;
    vss_mir_block_append_stmt(curr_block(mb), stmt);
}

static void emit_term(MirBuilder *mb, VSS_MirTerminator term) {
    if (curr_terminated(mb)) return;
    vss_mir_block_set_terminator(curr_block(mb), term);
}

static void emit_assign_local(MirBuilder *mb, VSS_MirLocalId dst, VSS_MirRvalue rv, int line, int col) {
    VSS_MirStmt s;
    memset(&s, 0, sizeof(s));
    s.kind = VSS_MIR_STMT_ASSIGN;
    s.line = line;
    s.col = col;
    s.as.assign.dest = vss_mir_place_local(dst);
    s.as.assign.rvalue = rv;
    emit_stmt(mb, s);
}

static void emit_storage_live(MirBuilder *mb, VSS_MirLocalId id, int line, int col) {
    VSS_MirStmt s;
    memset(&s, 0, sizeof(s));
    s.kind = VSS_MIR_STMT_STORAGE_LIVE;
    s.line = line;
    s.col = col;
    s.as.storage.local = id;
    emit_stmt(mb, s);
}

static void emit_storage_dead(MirBuilder *mb, VSS_MirLocalId id, int line, int col) {
    VSS_MirStmt s;
    memset(&s, 0, sizeof(s));
    s.kind = VSS_MIR_STMT_STORAGE_DEAD;
    s.line = line;
    s.col = col;
    s.as.storage.local = id;
    emit_stmt(mb, s);
}

static void emit_drop_local(MirBuilder *mb, VSS_MirLocalId id, int line, int col) {
    VSS_MirStmt s;
    memset(&s, 0, sizeof(s));
    s.kind = VSS_MIR_STMT_DROP;
    s.line = line;
    s.col = col;
    s.as.drop.place = vss_mir_place_local(id);
    emit_stmt(mb, s);
}

static void push_scope(MirBuilder *mb) {
    MirScope *s = (MirScope *)calloc(1, sizeof(MirScope));
    s->parent = mb->scope;
    s->depth = mb->scope ? mb->scope->depth + 1 : 0;
    mb->scope = s;
}

static void bind_var(MirBuilder *mb, const char *name, VSS_MirLocalId local) {
    MirScope *s = mb->scope;
    if (s->count >= s->capacity) {
        size_t cap = s->capacity == 0 ? 8 : s->capacity * 2;
        s->vars = (MirVarEntry *)realloc(s->vars, cap * sizeof(MirVarEntry));
        s->capacity = cap;
    }
    s->vars[s->count].name = mb_strdup(name);
    s->vars[s->count].local = local;
    s->count++;
}

static VSS_MirLocalId lookup_var(MirBuilder *mb, const char *name) {
    for (MirScope *s = mb->scope; s != NULL; s = s->parent) {
        for (size_t i = s->count; i > 0; i--) {
            if (strcmp(s->vars[i - 1].name, name) == 0) {
                return s->vars[i - 1].local;
            }
        }
    }
    return VSS_MIR_INVALID_LOCAL;
}

/* Emits reverse-declaration-order drops & StorageDead for the current scope. */
static void emit_scope_drops(MirBuilder *mb, MirScope *s, int line, int col) {
    if (!s || curr_terminated(mb)) return;
    /* First drop and end lifetimes of any temporaries created in this scope. */
    for (size_t i = mb->fn->local_count; i > 0; i--) {
        const VSS_MirLocal *loc = &mb->fn->locals[i - 1];
        if (loc->is_temp && !loc->is_param && loc->scope_depth == s->depth && loc->id != mb->fn->return_local) {
            if (!vss_sys_type_is_copy(loc->type)) {
                emit_drop_local(mb, loc->id, line, col);
            }
            emit_storage_dead(mb, loc->id, line, col);
        }
    }
    for (size_t i = s->count; i > 0; i--) {
        VSS_MirLocalId id = s->vars[i - 1].local;
        emit_drop_local(mb, id, line, col);
        emit_storage_dead(mb, id, line, col);
    }
}

static void pop_scope(MirBuilder *mb, bool emit_drops, int line, int col) {
    MirScope *s = mb->scope;
    if (!s) return;
    if (emit_drops) emit_scope_drops(mb, s, line, col);
    mb->scope = s->parent;
    for (size_t i = 0; i < s->count; i++) free(s->vars[i].name);
    free(s->vars);
    free(s);
}

static VSS_SysType *expr_type(MirBuilder *mb, VSS_Expr *expr);

static VSS_SysType *infer_builtin_call_ret_type(MirBuilder *mb,
                                                const char *callee_name,
                                                VSS_Expr **args,
                                                size_t argc,
                                                VSS_SysType *hint_type) {
    if (!callee_name) return hint_type ? hint_type : mb->tc->arena.t_unit;
    if (strcmp(callee_name, "Some") == 0 && argc == 1) {
        VSS_SysType *inner_hint = (hint_type && hint_type->kind == VSS_SYS_TYPE_GENERIC_APP &&
                                   hint_type->as.generic_app.arg_count == 1)
                                      ? hint_type->as.generic_app.args[0]
                                      : NULL;
        VSS_SysType *a0 = inner_hint ? inner_hint : vss_sys_type_resolve_defaults(&mb->tc->arena, expr_type(mb, args[0]));
        return hint_type ? hint_type : vss_sys_type_option(&mb->tc->arena, a0);
    }
    VSS_SysType *a0t = (argc > 0 && args) ? expr_type(mb, args[0]) : NULL;
    if (a0t && a0t->kind == VSS_SYS_TYPE_REF) a0t = a0t->as.ref.inner;
    if (strcmp(callee_name, "shared_new") == 0 && a0t) {
        return vss_sys_type_shared(&mb->tc->arena, vss_sys_type_resolve_defaults(&mb->tc->arena, a0t));
    }
    if (strcmp(callee_name, "sync_shared_new") == 0 && a0t) {
        return vss_sys_type_sync_shared(&mb->tc->arena, vss_sys_type_resolve_defaults(&mb->tc->arena, a0t));
    }
    if (strcmp(callee_name, "sync_shared_clone") == 0 && a0t) {
        return a0t;
    }
    if (strcmp(callee_name, "sync_shared_inner") == 0 && a0t &&
        a0t->kind == VSS_SYS_TYPE_GENERIC_APP && a0t->as.generic_app.arg_count == 1) {
        return vss_sys_type_ref(&mb->tc->arena, a0t->as.generic_app.args[0], false);
    }
    if ((strcmp(callee_name, "sync_shared_get") == 0 ||
         strcmp(callee_name, "mutex_get") == 0 ||
         strcmp(callee_name, "mutex_add") == 0 ||
         strcmp(callee_name, "channel_recv") == 0 ||
         strcmp(callee_name, "thread_join") == 0) &&
        a0t && a0t->kind == VSS_SYS_TYPE_GENERIC_APP && a0t->as.generic_app.arg_count == 1) {
        return a0t->as.generic_app.args[0];
    }
    if (strcmp(callee_name, "mutex_new") == 0 && a0t) {
        return vss_sys_type_mutex(&mb->tc->arena, vss_sys_type_resolve_defaults(&mb->tc->arena, a0t));
    }
    if (strcmp(callee_name, "channel_new_i64") == 0) {
        return vss_sys_type_channel(&mb->tc->arena, mb->tc->arena.t_i64);
    }
    if (strcmp(callee_name, "channel_new_text") == 0) {
        return vss_sys_type_channel(&mb->tc->arena, mb->tc->arena.t_text);
    }
    if (strcmp(callee_name, "channel_send") == 0) {
        return mb->tc->arena.t_bool;
    }
    if (strcmp(callee_name, "thread_spawn") == 0 && a0t && a0t->kind == VSS_SYS_TYPE_FN) {
        return vss_sys_type_join_handle(&mb->tc->arena, a0t->as.fn.ret);
    }
    if (strcmp(callee_name, "mutex_set") == 0 || strcmp(callee_name, "channel_close") == 0) {
        return mb->tc->arena.t_unit;
    }
    return hint_type ? hint_type : mb->tc->arena.t_unit;
}

static VSS_SysType *expr_type(MirBuilder *mb, VSS_Expr *expr) {
    /* Query M4 type checker in a side-effect-free way when possible, or resolve from local env. */
    if (!expr) return mb->tc->arena.t_unit;
    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
            return expr->is_float_literal ? mb->tc->arena.t_float_lit : mb->tc->arena.t_int_lit;
        case VSS_EXPR_STRING:
            return mb->tc->arena.t_text;
        case VSS_EXPR_BOOL:
            return mb->tc->arena.t_bool;
        case VSS_EXPR_EMPTY:
            return mb->tc->arena.t_unit;
        case VSS_EXPR_MINE: {
            VSS_MirLocalId id = lookup_var(mb, "mine");
            if (id != VSS_MIR_INVALID_LOCAL) return mb->fn->locals[id].type;
            const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, "mine");
            return sym ? sym->type : mb->tc->arena.t_error;
        }
        case VSS_EXPR_NAME: {
            VSS_MirLocalId id = lookup_var(mb, expr->as.name);
            if (id != VSS_MIR_INVALID_LOCAL) return mb->fn->locals[id].type;
            const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.name);
            return sym ? sym->type : mb->tc->arena.t_error;
        }
        case VSS_EXPR_CAST:
            return vss_sys_resolve_type_name(mb->tc, expr->as.cast.target_type, expr->line, expr->column);
        case VSS_EXPR_BORROW: {
            VSS_SysType *inner = expr_type(mb, expr->as.borrow.target);
            return vss_sys_type_ref(&mb->tc->arena, inner, expr->as.borrow.is_mut);
        }
        case VSS_EXPR_DEREF: {
            VSS_SysType *rt = expr_type(mb, expr->as.deref.target);
            return (rt && rt->kind == VSS_SYS_TYPE_REF) ? rt->as.ref.inner : mb->tc->arena.t_error;
        }
        case VSS_EXPR_UNARY:
            return (expr->as.unary.op == VSS_TOKEN_NOT) ? mb->tc->arena.t_bool : expr_type(mb, expr->as.unary.operand);
        case VSS_EXPR_BINARY: {
            VSS_TokenType op = expr->as.binary.op;
            if (op == VSS_TOKEN_AND || op == VSS_TOKEN_OR ||
                op == VSS_TOKEN_ABOVE || op == VSS_TOKEN_BELOW ||
                op == VSS_TOKEN_AT_LEAST || op == VSS_TOKEN_AT_MOST ||
                op == VSS_TOKEN_SAME_AS || op == VSS_TOKEN_NOT_SAME_AS) {
                return mb->tc->arena.t_bool;
            }
            VSS_SysType *lt = expr_type(mb, expr->as.binary.left);
            VSS_SysType *rt = expr_type(mb, expr->as.binary.right);
            VSS_SysType *u = vss_sys_type_unify(&mb->tc->arena, lt, rt);
            return u ? u : lt;
        }
        case VSS_EXPR_LIST: {
            if (expr->as.list.count == 0) return mb->tc->arena.t_error;
            VSS_SysType *et = expr_type(mb, expr->as.list.elements[0]);
            for (size_t i = 1; i < expr->as.list.count; i++) {
                VSS_SysType *nt = expr_type(mb, expr->as.list.elements[i]);
                VSS_SysType *u = vss_sys_type_unify(&mb->tc->arena, et, nt);
                if (u) et = u;
            }
            et = vss_sys_type_resolve_defaults(&mb->tc->arena, et);
            return vss_sys_type_array(&mb->tc->arena, et, expr->as.list.count);
        }
        case VSS_EXPR_TUPLE: {
            size_t cnt = expr->as.tuple.count;
            if (cnt == 0) return mb->tc->arena.t_unit;
            VSS_SysType **et = (VSS_SysType **)malloc(cnt * sizeof(VSS_SysType *));
            for (size_t i = 0; i < cnt; i++) {
                et[i] = vss_sys_type_resolve_defaults(&mb->tc->arena, expr_type(mb, expr->as.tuple.elements[i]));
            }
            VSS_SysType *tup_t = vss_sys_type_tuple(&mb->tc->arena, et, cnt);
            free(et);
            return tup_t;
        }
        case VSS_EXPR_STRUCT_LITERAL: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.struct_literal.name);
            return (sym && sym->type) ? sym->type : mb->tc->arena.t_error;
        }
        case VSS_EXPR_FIELD_ACCESS: {
            const char *fname = (expr->as.field_access.field && expr->as.field_access.field->kind == VSS_EXPR_STRING)
                                    ? expr->as.field_access.field->as.string
                                    : "";
            if (expr->as.field_access.map && expr->as.field_access.map->kind == VSS_EXPR_NAME) {
                const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.field_access.map->as.name);
                if (sym && sym->kind == VSS_SYM_TYPE && sym->type && sym->type->kind == VSS_SYS_TYPE_CHOICES) {
                    return sym->type;
                }
            }
            VSS_SysType *bt = expr_type(mb, expr->as.field_access.map);
            if (bt && bt->kind == VSS_SYS_TYPE_REF) bt = bt->as.ref.inner;
            VSS_SysType *ft = vss_sys_type_shape_field(&mb->tc->arena, bt, fname);
            return ft ? ft : mb->tc->arena.t_i64;
        }
        case VSS_EXPR_ITEM_ACCESS: {
            VSS_SysType *bt = expr_type(mb, expr->as.item_access.list);
            if (bt && bt->kind == VSS_SYS_TYPE_REF) bt = bt->as.ref.inner;
            if (bt && bt->kind == VSS_SYS_TYPE_ARRAY) return bt->as.array.elem;
            if (bt && bt->kind == VSS_SYS_TYPE_SLICE) return bt->as.slice.elem;
            return mb->tc->arena.t_i64;
        }
        case VSS_EXPR_CALL: {
            const char *callee_name = (expr->as.call.callee && expr->as.call.callee->kind == VSS_EXPR_NAME)
                                          ? expr->as.call.callee->as.name
                                          : NULL;
            if (callee_name) {
                const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, callee_name);
                if (sym && sym->type && sym->type->kind == VSS_SYS_TYPE_FN && sym->type->as.fn.ret) {
                    return sym->type->as.fn.ret;
                }
                return infer_builtin_call_ret_type(mb, callee_name, expr->as.call.args, expr->as.call.count, NULL);
            }
            VSS_SysType *ct = expr_type(mb, expr->as.call.callee);
            return (ct && ct->kind == VSS_SYS_TYPE_FN && ct->as.fn.ret) ? ct->as.fn.ret : mb->tc->arena.t_i64;
        }
        default:
            return mb->tc->arena.t_i64;
    }
}

static VSS_MirLocalId new_temp(MirBuilder *mb, VSS_SysType *t, int line, int col) {
    VSS_MirLocalId id = vss_mir_add_local(mb->fn, "_tmp", t, true, false, true,
                                          mb->scope ? mb->scope->depth : 0, line, col);
    emit_storage_live(mb, id, line, col);
    return id;
}

static VSS_MirPlace clone_mir_place(const VSS_MirPlace *src) {
    VSS_MirPlace dst = vss_mir_place_local(src->local);
    for (size_t i = 0; i < src->proj_count; i++) {
        const VSS_MirProjection *pr = &src->projections[i];
        if (pr->kind == VSS_MIR_PROJ_DEREF) {
            vss_mir_place_add_deref(&dst);
        } else if (pr->kind == VSS_MIR_PROJ_FIELD) {
            vss_mir_place_add_field(&dst, pr->as.field.name, pr->as.field.index);
        } else if (pr->kind == VSS_MIR_PROJ_INDEX) {
            vss_mir_place_add_index(&dst, pr->as.index_local);
        }
    }
    return dst;
}

/* Materializes rhs before dropping old non-Copy place value so `x = f(x)` is sound. */
static void prepare_noncopy_overwrite(MirBuilder *mb,
                                      const VSS_MirPlace *target_place,
                                      VSS_SysType *val_ty,
                                      VSS_MirOperand *rhs_io,
                                      int line,
                                      int col) {
    if (!val_ty || vss_sys_type_is_copy(val_ty)) return;
    VSS_MirLocalId rhs_tmp = new_temp(mb, val_ty, line, col);
    VSS_MirRvalue trv;
    memset(&trv, 0, sizeof(trv));
    trv.kind = VSS_MIR_RVAL_USE;
    trv.as.use = *rhs_io;
    emit_assign_local(mb, rhs_tmp, trv, line, col);

    VSS_MirStmt ds;
    memset(&ds, 0, sizeof(ds));
    ds.kind = VSS_MIR_STMT_DROP;
    ds.line = line;
    ds.col = col;
    ds.as.drop.place = clone_mir_place(target_place);
    emit_stmt(mb, ds);

    *rhs_io = vss_mir_op_copy_or_move(vss_mir_place_local(rhs_tmp), val_ty);
}

static VSS_MirOperand lower_expr(MirBuilder *mb, VSS_Expr *expr, VSS_SysType *hint_type);
static void lower_stmt(MirBuilder *mb, VSS_Stmt *stmt);
static void lower_block(MirBuilder *mb, VSS_Block block, bool new_scope);

static VSS_MirOperand lower_condition_expr(MirBuilder *mb, VSS_Expr *cond_expr, int line, int col) {
    push_scope(mb);
    VSS_MirOperand raw_cond = lower_expr(mb, cond_expr, mb->tc->arena.t_bool);
    VSS_MirOperand cond = raw_cond;
    if (raw_cond.kind != VSS_MIR_OP_CONST) {
        /* Copy condition scalar to outer scope before dropping condition temporaries. */
        MirScope *cond_scope = mb->scope;
        mb->scope = cond_scope->parent;
        VSS_MirLocalId cond_tmp = new_temp(mb, mb->tc->arena.t_bool, line, col);
        mb->scope = cond_scope;
        VSS_MirRvalue crv;
        memset(&crv, 0, sizeof(crv));
        crv.kind = VSS_MIR_RVAL_USE;
        crv.as.use = raw_cond;
        emit_assign_local(mb, cond_tmp, crv, line, col);
        cond = vss_mir_op_copy_or_move(vss_mir_place_local(cond_tmp), mb->tc->arena.t_bool);
    }
    pop_scope(mb, true, line, col);
    return cond;
}

static bool lower_place(MirBuilder *mb, VSS_Expr *expr, VSS_MirPlace *out_place, VSS_SysType **out_type) {
    if (!expr) return false;
    switch (expr->kind) {
        case VSS_EXPR_MINE: {
            VSS_MirLocalId id = lookup_var(mb, "mine");
            if (id == VSS_MIR_INVALID_LOCAL) {
                vss_type_diag_emit(&mb->tc->diags, "E0400", expr->line, expr->column, NULL, NULL,
                                   "MIR lowering: unresolved 'mine'.");
                mb->had_error = true;
                return false;
            }
            *out_place = vss_mir_place_local(id);
            if (out_type) *out_type = mb->fn->locals[id].type;
            return true;
        }
        case VSS_EXPR_NAME: {
            VSS_MirLocalId id = lookup_var(mb, expr->as.name);
            if (id == VSS_MIR_INVALID_LOCAL) {
                vss_type_diag_emit(&mb->tc->diags, "E0400", expr->line, expr->column, NULL, NULL,
                                   "MIR lowering: unresolved place '%s'.", expr->as.name);
                mb->had_error = true;
                return false;
            }
            *out_place = vss_mir_place_local(id);
            if (out_type) *out_type = mb->fn->locals[id].type;
            return true;
        }
        case VSS_EXPR_FIELD_ACCESS: {
            VSS_SysType *bt = NULL;
            if (!lower_place(mb, expr->as.field_access.map, out_place, &bt)) return false;
            if (bt && bt->kind == VSS_SYS_TYPE_REF) {
                vss_mir_place_add_deref(out_place);
                bt = bt->as.ref.inner;
            }
            const char *fname = (expr->as.field_access.field && expr->as.field_access.field->kind == VSS_EXPR_STRING)
                                    ? expr->as.field_access.field->as.string
                                    : "";
            vss_mir_place_add_field(out_place, fname, 0);
            if (out_type) {
                VSS_SysType *ft = vss_sys_type_shape_field(&mb->tc->arena, bt, fname);
                *out_type = ft ? ft : mb->tc->arena.t_i64;
            }
            return true;
        }
        case VSS_EXPR_ITEM_ACCESS: {
            VSS_SysType *bt = NULL;
            if (!lower_place(mb, expr->as.item_access.list, out_place, &bt)) return false;
            VSS_MirOperand idx = lower_expr(mb, expr->as.item_access.index, mb->tc->arena.t_i64);
            VSS_MirLocalId idx_tmp = new_temp(mb, mb->tc->arena.t_i64, expr->line, expr->column);
            VSS_MirRvalue irv;
            memset(&irv, 0, sizeof(irv));
            irv.kind = VSS_MIR_RVAL_USE;
            irv.as.use = idx;
            emit_assign_local(mb, idx_tmp, irv, expr->line, expr->column);
            vss_mir_place_add_index(out_place, idx_tmp);
            if (out_type) {
                *out_type = (bt && bt->kind == VSS_SYS_TYPE_ARRAY) ? bt->as.array.elem : mb->tc->arena.t_i64;
            }
            return true;
        }
        case VSS_EXPR_DEREF: {
            VSS_SysType *rt = NULL;
            if (!lower_place(mb, expr->as.deref.target, out_place, &rt)) return false;
            vss_mir_place_add_deref(out_place);
            if (out_type) {
                *out_type = (rt && rt->kind == VSS_SYS_TYPE_REF) ? rt->as.ref.inner : mb->tc->arena.t_error;
            }
            return true;
        }
        default:
            return false;
    }
}

static VSS_MirOperand lower_expr(MirBuilder *mb, VSS_Expr *expr, VSS_SysType *hint_type) {
    if (!expr) return vss_mir_op_const_unit(&mb->tc->arena);

    switch (expr->kind) {
        case VSS_EXPR_NUMBER: {
            if (expr->is_float_literal) {
                VSS_SysType *t = (hint_type && vss_sys_type_is_float(hint_type)) ? hint_type : mb->tc->arena.t_f64;
                return vss_mir_op_const_float(t, expr->as.number);
            }
            VSS_SysType *t = (hint_type && vss_sys_type_is_integer(hint_type)) ? hint_type : mb->tc->arena.t_i64;
            int64_t iv = expr->has_int_val ? expr->int_val : (int64_t)expr->as.number;
            return vss_mir_op_const_int(t, iv);
        }
        case VSS_EXPR_STRING: {
            VSS_MirLocalId tmp = new_temp(mb, mb->tc->arena.t_text, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_USE;
            rv.as.use = vss_mir_op_const_text(&mb->tc->arena, expr->as.string);
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), mb->tc->arena.t_text);
        }
        case VSS_EXPR_BOOL:
            return vss_mir_op_const_bool(&mb->tc->arena, expr->as.boolean);
        case VSS_EXPR_EMPTY:
            return vss_mir_op_const_unit(&mb->tc->arena);

        case VSS_EXPR_MINE: {
            VSS_MirLocalId id = lookup_var(mb, "mine");
            if (id == VSS_MIR_INVALID_LOCAL) {
                vss_type_diag_emit(&mb->tc->diags, "E0400", expr->line, expr->column, NULL, NULL,
                                   "MIR lowering: unresolved 'mine'.");
                mb->had_error = true;
                return vss_mir_op_const_unit(&mb->tc->arena);
            }
            VSS_SysType *t = mb->fn->locals[id].type;
            return vss_mir_op_copy_or_move(vss_mir_place_local(id), t);
        }

        case VSS_EXPR_NAME: {
            VSS_MirLocalId id = lookup_var(mb, expr->as.name);
            if (id == VSS_MIR_INVALID_LOCAL) {
                const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.name);
                if (sym && sym->kind == VSS_SYM_FN) {
                    VSS_MirOperand op = vss_mir_op_const_text(&mb->tc->arena, expr->as.name);
                    op.as.constant.type = sym->type;
                    return op;
                }
                vss_type_diag_emit(&mb->tc->diags, "E0400", expr->line, expr->column, NULL, NULL,
                                   "MIR lowering: unresolved local '%s'.", expr->as.name);
                mb->had_error = true;
                return vss_mir_op_const_unit(&mb->tc->arena);
            }
            VSS_SysType *t = mb->fn->locals[id].type;
            return vss_mir_op_copy_or_move(vss_mir_place_local(id), t);
        }

        case VSS_EXPR_UNARY: {
            VSS_MirOperand inner = lower_expr(mb, expr->as.unary.operand, hint_type);
            VSS_SysType *res_t = (expr->as.unary.op == VSS_TOKEN_NOT) ? mb->tc->arena.t_bool
                                                                      : (hint_type ? hint_type : expr_type(mb, expr->as.unary.operand));
            VSS_MirLocalId tmp = new_temp(mb, res_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_UNARY;
            rv.as.unary.op = expr->as.unary.op;
            rv.as.unary.operand = inner;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), res_t);
        }

        case VSS_EXPR_BINARY: {
            VSS_TokenType op = expr->as.binary.op;
            bool is_cmp = (op == VSS_TOKEN_AND || op == VSS_TOKEN_OR ||
                           op == VSS_TOKEN_ABOVE || op == VSS_TOKEN_BELOW ||
                           op == VSS_TOKEN_AT_LEAST || op == VSS_TOKEN_AT_MOST ||
                           op == VSS_TOKEN_SAME_AS || op == VSS_TOKEN_NOT_SAME_AS);
            VSS_SysType *op_hint = is_cmp ? NULL : hint_type;
            if (!op_hint) {
                VSS_SysType *lt = expr_type(mb, expr->as.binary.left);
                VSS_SysType *rt = expr_type(mb, expr->as.binary.right);
                VSS_SysType *unified = vss_sys_type_unify(&mb->tc->arena, lt, rt);
                if (unified && unified->kind != VSS_SYS_TYPE_ERROR) {
                    op_hint = vss_sys_type_resolve_defaults(&mb->tc->arena, unified);
                }
            }
            VSS_MirOperand lhs = lower_expr(mb, expr->as.binary.left, op_hint);
            VSS_MirOperand rhs = lower_expr(mb, expr->as.binary.right, op_hint);
            VSS_SysType *res_t = is_cmp ? mb->tc->arena.t_bool
                                        : (op_hint ? op_hint : vss_sys_type_resolve_defaults(&mb->tc->arena, expr_type(mb, expr->as.binary.left)));
            VSS_MirLocalId tmp = new_temp(mb, res_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_BINARY;
            rv.as.binary.op = op;
            rv.as.binary.left = lhs;
            rv.as.binary.right = rhs;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), res_t);
        }

        case VSS_EXPR_CAST: {
            VSS_SysType *target_t = vss_sys_resolve_type_name(mb->tc, expr->as.cast.target_type, expr->line, expr->column);
            VSS_MirOperand inner = lower_expr(mb, expr->as.cast.expr, NULL);
            VSS_MirLocalId tmp = new_temp(mb, target_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_CAST;
            rv.as.cast.operand = inner;
            rv.as.cast.target_type = target_t;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), target_t);
        }

        case VSS_EXPR_LIST: {
            size_t cnt = expr->as.list.count;
            VSS_SysType *elem_hint = (hint_type && hint_type->kind == VSS_SYS_TYPE_ARRAY) ? hint_type->as.array.elem : NULL;
            VSS_MirOperand *ops = cnt > 0 ? (VSS_MirOperand *)malloc(cnt * sizeof(VSS_MirOperand)) : NULL;
            for (size_t i = 0; i < cnt; i++) {
                ops[i] = lower_expr(mb, expr->as.list.elements[i], elem_hint);
            }
            VSS_SysType *arr_t = hint_type && hint_type->kind == VSS_SYS_TYPE_ARRAY
                                     ? hint_type
                                     : vss_sys_type_array(&mb->tc->arena, elem_hint ? elem_hint : mb->tc->arena.t_i64, cnt);
            VSS_MirLocalId tmp = new_temp(mb, arr_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_ARRAY;
            rv.as.aggregate.elems = ops;
            rv.as.aggregate.count = cnt;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), arr_t);
        }

        case VSS_EXPR_TUPLE: {
            size_t cnt = expr->as.tuple.count;
            VSS_MirOperand *ops = cnt > 0 ? (VSS_MirOperand *)malloc(cnt * sizeof(VSS_MirOperand)) : NULL;
            VSS_SysType **et = cnt > 0 ? (VSS_SysType **)malloc(cnt * sizeof(VSS_SysType *)) : NULL;
            for (size_t i = 0; i < cnt; i++) {
                VSS_SysType *eh = (hint_type && hint_type->kind == VSS_SYS_TYPE_TUPLE && i < hint_type->as.tuple.count)
                                      ? hint_type->as.tuple.elems[i]
                                      : NULL;
                ops[i] = lower_expr(mb, expr->as.tuple.elements[i], eh);
                et[i] = eh ? eh : expr_type(mb, expr->as.tuple.elements[i]);
            }
            VSS_SysType *tup_t = (hint_type && hint_type->kind == VSS_SYS_TYPE_TUPLE)
                                     ? hint_type
                                     : vss_sys_type_tuple(&mb->tc->arena, et, cnt);
            free(et);
            VSS_MirLocalId tmp = new_temp(mb, tup_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_TUPLE;
            rv.as.aggregate.elems = ops;
            rv.as.aggregate.count = cnt;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), tup_t);
        }

        case VSS_EXPR_STRUCT_LITERAL: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.struct_literal.name);
            VSS_SysType *base_shp = (sym && sym->type) ? sym->type : mb->tc->arena.t_error;
            VSS_SysType *shp = (hint_type && hint_type->kind == VSS_SYS_TYPE_GENERIC_APP &&
                                vss_sys_type_equals(hint_type->as.generic_app.base, base_shp))
                                   ? hint_type
                                   : base_shp;
            VSS_SysType *resolved_shp = (shp && shp->kind == VSS_SYS_TYPE_GENERIC_APP) ? shp->as.generic_app.base : shp;
            size_t field_cnt = (resolved_shp && resolved_shp->kind == VSS_SYS_TYPE_SHAPE)
                                   ? resolved_shp->as.shape.field_count
                                   : expr->as.struct_literal.count;
            VSS_MirOperand *ops = field_cnt > 0 ? (VSS_MirOperand *)calloc(field_cnt, sizeof(VSS_MirOperand)) : NULL;
            if (resolved_shp && resolved_shp->kind == VSS_SYS_TYPE_SHAPE) {
                for (size_t f = 0; f < field_cnt; f++) {
                    const char *fname = resolved_shp->as.shape.fields[f].name;
                    VSS_SysType *fhint = vss_sys_type_shape_field(&mb->tc->arena, shp, fname);
                    VSS_Expr *val_expr = NULL;
                    for (size_t i = 0; i < expr->as.struct_literal.count; i++) {
                        if (strcmp(expr->as.struct_literal.keys[i], fname) == 0) {
                            val_expr = expr->as.struct_literal.values[i];
                            break;
                        }
                    }
                    ops[f] = val_expr ? lower_expr(mb, val_expr, fhint)
                                      : vss_mir_op_const_unit(&mb->tc->arena);
                }
            } else {
                for (size_t i = 0; i < field_cnt; i++) {
                    const char *k = expr->as.struct_literal.keys[i];
                    VSS_SysType *fhint = vss_sys_type_shape_field(&mb->tc->arena, shp, k);
                    ops[i] = lower_expr(mb, expr->as.struct_literal.values[i], fhint);
                }
            }
            VSS_MirLocalId tmp = new_temp(mb, shp, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_STRUCT_INIT;
            rv.as.struct_init.shape_type = shp;
            rv.as.struct_init.fields = ops;
            rv.as.struct_init.count = field_cnt;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), shp);
        }

        case VSS_EXPR_CALL: {
            const char *callee_name = (expr->as.call.callee && expr->as.call.callee->kind == VSS_EXPR_NAME)
                                          ? expr->as.call.callee->as.name
                                          : "<fn>";
            if (strcmp(callee_name, "Some") == 0 && expr->as.call.count == 1) {
                VSS_SysType *inner_hint = (hint_type && hint_type->kind == VSS_SYS_TYPE_GENERIC_APP &&
                                           hint_type->as.generic_app.arg_count == 1)
                                              ? hint_type->as.generic_app.args[0]
                                              : NULL;
                VSS_MirOperand inner = lower_expr(mb, expr->as.call.args[0], inner_hint);
                VSS_SysType *opt_t = hint_type ? hint_type
                                               : vss_sys_type_option(&mb->tc->arena, inner_hint ? inner_hint : mb->tc->arena.t_i64);
                VSS_MirLocalId tmp = new_temp(mb, opt_t, expr->line, expr->column);
                VSS_MirRvalue rv;
                memset(&rv, 0, sizeof(rv));
                rv.kind = VSS_MIR_RVAL_OPTION_SOME;
                rv.as.option_some.inner = inner;
                emit_assign_local(mb, tmp, rv, expr->line, expr->column);
                return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), opt_t);
            }

            const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, callee_name);
            VSS_SysType *fn_t = (sym && sym->type && sym->type->kind == VSS_SYS_TYPE_FN) ? sym->type : NULL;

            size_t argc = expr->as.call.count;
            VSS_MirOperand *args = argc > 0 ? (VSS_MirOperand *)malloc(argc * sizeof(VSS_MirOperand)) : NULL;
            for (size_t i = 0; i < argc; i++) {
                VSS_SysType *ph = (fn_t && i < fn_t->as.fn.param_count) ? fn_t->as.fn.params[i] : NULL;
                args[i] = lower_expr(mb, expr->as.call.args[i], ph);
            }

            VSS_SysType *ret_t = fn_t ? fn_t->as.fn.ret : NULL;
            if (!ret_t) {
                ret_t = infer_builtin_call_ret_type(mb, callee_name, expr->as.call.args, argc, hint_type);
            }

            VSS_MirLocalId dst = new_temp(mb, ret_t, expr->line, expr->column);
            VSS_MirBlockId next_bb = vss_mir_add_block(mb->fn, expr->line, expr->column);
            VSS_MirTerminator term;
            memset(&term, 0, sizeof(term));
            term.kind = VSS_MIR_TERM_CALL;
            term.line = expr->line;
            term.col = expr->column;
            term.as.call.callee = mb_strdup(callee_name);
            term.as.call.callee_type = fn_t;
            term.as.call.args = args;
            term.as.call.arg_count = argc;
            term.as.call.has_dest = true;
            term.as.call.dest = vss_mir_place_local(dst);
            term.as.call.next_bb = next_bb;
            emit_term(mb, term);
            mb->curr_bb = next_bb;
            return vss_mir_op_copy_or_move(vss_mir_place_local(dst), ret_t);
        }

        case VSS_EXPR_FIELD_ACCESS: {
            const char *fname = (expr->as.field_access.field && expr->as.field_access.field->kind == VSS_EXPR_STRING)
                                    ? expr->as.field_access.field->as.string
                                    : "";
            if (expr->as.field_access.map && expr->as.field_access.map->kind == VSS_EXPR_NAME) {
                const VSS_SysSymbol *sym = vss_type_env_lookup(&mb->tc->env, expr->as.field_access.map->as.name);
                if (sym && sym->kind == VSS_SYM_TYPE && sym->type && sym->type->kind == VSS_SYS_TYPE_CHOICES) {
                    for (size_t vi = 0; vi < sym->type->as.choices.variant_count; vi++) {
                        if (strcmp(sym->type->as.choices.variants[vi].name, fname) == 0) {
                            return vss_mir_op_const_int(sym->type, (int64_t)vi);
                        }
                    }
                }
            }
            VSS_MirOperand base = lower_expr(mb, expr->as.field_access.map, NULL);
            if (base.kind == VSS_MIR_OP_COPY || base.kind == VSS_MIR_OP_MOVE) {
                VSS_MirPlace p = base.as.place;
                VSS_SysType *bt = (p.local < mb->fn->local_count) ? mb->fn->locals[p.local].type : NULL;
                for (size_t pi = 0; pi < p.proj_count && bt; pi++) {
                    const VSS_MirProjection *pr = &p.projections[pi];
                    if (pr->kind == VSS_MIR_PROJ_DEREF) {
                        bt = (bt->kind == VSS_SYS_TYPE_REF) ? bt->as.ref.inner : NULL;
                    } else if (pr->kind == VSS_MIR_PROJ_FIELD) {
                        bt = pr->as.field.name ? vss_sys_type_shape_field(&mb->tc->arena, bt, pr->as.field.name) : NULL;
                    } else if (pr->kind == VSS_MIR_PROJ_INDEX) {
                        if (bt->kind == VSS_SYS_TYPE_ARRAY) bt = bt->as.array.elem;
                        else if (bt->kind == VSS_SYS_TYPE_SLICE) bt = bt->as.slice.elem;
                        else bt = NULL;
                    }
                }
                if (bt && bt->kind == VSS_SYS_TYPE_REF) {
                    vss_mir_place_add_deref(&p);
                    bt = bt->as.ref.inner;
                }
                vss_mir_place_add_field(&p, fname, 0);
                VSS_SysType *ft = vss_sys_type_shape_field(&mb->tc->arena, bt, fname);
                if (!ft) ft = mb->tc->arena.t_i64;
                return vss_mir_op_copy_or_move(p, ft);
            }
            return base;
        }

        case VSS_EXPR_ITEM_ACCESS: {
            VSS_MirOperand seq = lower_expr(mb, expr->as.item_access.list, NULL);
            VSS_MirOperand idx = lower_expr(mb, expr->as.item_access.index, mb->tc->arena.t_i64);
            VSS_MirLocalId idx_tmp = new_temp(mb, mb->tc->arena.t_i64, expr->line, expr->column);
            VSS_MirRvalue irv;
            memset(&irv, 0, sizeof(irv));
            irv.kind = VSS_MIR_RVAL_USE;
            irv.as.use = idx;
            emit_assign_local(mb, idx_tmp, irv, expr->line, expr->column);
            if (seq.kind == VSS_MIR_OP_COPY || seq.kind == VSS_MIR_OP_MOVE) {
                VSS_MirPlace p = seq.as.place;
                vss_mir_place_add_index(&p, idx_tmp);
                VSS_SysType *bt = mb->fn->locals[p.local].type;
                VSS_SysType *et = (bt && bt->kind == VSS_SYS_TYPE_ARRAY) ? bt->as.array.elem : mb->tc->arena.t_i64;
                return vss_mir_op_copy_or_move(p, et);
            }
            return seq;
        }

        case VSS_EXPR_BORROW: {
            VSS_MirPlace target_place;
            VSS_SysType *target_t = NULL;
            if (!lower_place(mb, expr->as.borrow.target, &target_place, &target_t)) {
                vss_type_diag_emit(&mb->tc->diags, "E0310", expr->line, expr->column, NULL, NULL,
                                   "Borrow target must be a valid place.");
                mb->had_error = true;
                return vss_mir_op_const_unit(&mb->tc->arena);
            }
            VSS_SysType *ref_t = vss_sys_type_ref(&mb->tc->arena, target_t, expr->as.borrow.is_mut);
            VSS_MirLocalId tmp = new_temp(mb, ref_t, expr->line, expr->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_REF;
            rv.as.ref.is_mut = expr->as.borrow.is_mut;
            rv.as.ref.place = target_place;
            emit_assign_local(mb, tmp, rv, expr->line, expr->column);
            return vss_mir_op_copy_or_move(vss_mir_place_local(tmp), ref_t);
        }

        case VSS_EXPR_DEREF: {
            VSS_MirPlace deref_place;
            VSS_SysType *inner_t = NULL;
            if (!lower_place(mb, expr, &deref_place, &inner_t)) {
                mb->had_error = true;
                return vss_mir_op_const_unit(&mb->tc->arena);
            }
            return vss_mir_op_copy_or_move(deref_place, inner_t);
        }

        default:
            vss_type_diag_emit(&mb->tc->diags, "E0400", expr->line, expr->column, NULL, NULL,
                               "Unsupported expression in M5 MIR lowering.");
            mb->had_error = true;
            return vss_mir_op_const_unit(&mb->tc->arena);
    }
}

static void lower_block(MirBuilder *mb, VSS_Block block, bool new_scope) {
    if (new_scope) push_scope(mb);
    for (size_t i = 0; i < block.count; i++) {
        if (curr_terminated(mb)) break;
        lower_stmt(mb, block.statements[i]);
    }
    if (new_scope) {
        int line = block.count > 0 ? block.statements[block.count - 1]->line : 0;
        int col = block.count > 0 ? block.statements[block.count - 1]->column : 0;
        pop_scope(mb, !curr_terminated(mb), line, col);
    }
}

static void lower_task_decl(MirBuilder *mb_parent, VSS_Stmt *stmt) {
    const VSS_SysSymbol *fn_sym = vss_type_env_lookup(&mb_parent->tc->env, stmt->as.task.name);
    VSS_SysType *fn_t = (fn_sym && fn_sym->type && fn_sym->type->kind == VSS_SYS_TYPE_FN) ? fn_sym->type : NULL;

    size_t lt_mark = mb_parent->tc->lifetime_count;
    if (fn_t && fn_t->as.fn.lifetime_param_count > 0) {
        vss_sys_checker_push_lifetimes(mb_parent->tc,
                                       (const char **)fn_t->as.fn.lifetime_params,
                                       fn_t->as.fn.lifetime_ids,
                                       fn_t->as.fn.lifetime_param_count,
                                       &lt_mark);
    }

    size_t pc = stmt->as.task.param_count;
    VSS_SysType *ret_t = fn_t ? fn_t->as.fn.ret
                              : (stmt->as.task.return_type
                                     ? vss_sys_resolve_type_name(mb_parent->tc, stmt->as.task.return_type, stmt->line, stmt->column)
                                     : mb_parent->tc->arena.t_unit);

    VSS_MirFunction *fn = vss_mir_function_new(stmt->as.task.name, ret_t, stmt->line, stmt->column);
    if (fn_t && fn_t->as.fn.outlives_count > 0) {
        fn->outlives_count = fn_t->as.fn.outlives_count;
        fn->outlives_lhs = (uint32_t *)malloc(fn->outlives_count * sizeof(uint32_t));
        fn->outlives_rhs = (uint32_t *)malloc(fn->outlives_count * sizeof(uint32_t));
        memcpy(fn->outlives_lhs, fn_t->as.fn.outlives_lhs, fn->outlives_count * sizeof(uint32_t));
        memcpy(fn->outlives_rhs, fn_t->as.fn.outlives_rhs, fn->outlives_count * sizeof(uint32_t));
    }
    vss_mir_program_add_function(mb_parent->prog, fn);

    MirBuilder mb;
    memset(&mb, 0, sizeof(mb));
    mb.tc = mb_parent->tc;
    mb.prog = mb_parent->prog;
    mb.fn = fn;
    mb.curr_bb = vss_mir_add_block(fn, stmt->line, stmt->column);
    fn->entry_bb = mb.curr_bb;

    fn->return_local = vss_mir_add_local(fn, "_ret", ret_t, true, false, true, 0, stmt->line, stmt->column);
    push_scope(&mb);

    for (size_t i = 0; i < pc; i++) {
        VSS_SysType *pt = (fn_t && i < fn_t->as.fn.param_count)
                              ? fn_t->as.fn.params[i]
                              : vss_sys_resolve_type_name(mb.tc, stmt->as.task.param_types[i], stmt->line, stmt->column);
        VSS_MirLocalId pid = vss_mir_add_local(fn, stmt->as.task.params[i], pt, false, true, false, 0, stmt->line, stmt->column);
        bind_var(&mb, stmt->as.task.params[i], pid);
    }

    lower_block(&mb, stmt->as.task.body, false);

    if (!curr_terminated(&mb)) {
        emit_scope_drops(&mb, mb.scope, stmt->line, stmt->column);
        VSS_MirTerminator ret_term;
        memset(&ret_term, 0, sizeof(ret_term));
        ret_term.kind = VSS_MIR_TERM_RETURN;
        ret_term.line = stmt->line;
        ret_term.col = stmt->column;
        ret_term.as.ret.has_value = false;
        emit_term(&mb, ret_term);
    }
    pop_scope(&mb, false, stmt->line, stmt->column);
    vss_sys_checker_pop_lifetimes(mb_parent->tc, lt_mark);
    if (mb.had_error) mb_parent->had_error = true;
}

static void lower_stmt(MirBuilder *mb, VSS_Stmt *stmt) {
    if (!stmt) return;

    switch (stmt->kind) {
        case VSS_STMT_MAKE:
        case VSS_STMT_KEEP: {
            bool is_mut = (stmt->kind == VSS_STMT_MAKE);
            const char *name = is_mut ? stmt->as.make.name : stmt->as.keep.name;
            const char *tname = is_mut ? stmt->as.make.type_name : stmt->as.keep.type_name;
            VSS_Expr *init = is_mut ? stmt->as.make.initializer : stmt->as.keep.initializer;

            VSS_SysType *var_t = tname
                                     ? vss_sys_resolve_type_name(mb->tc, tname, stmt->line, stmt->column)
                                     : vss_sys_type_resolve_defaults(&mb->tc->arena, expr_type(mb, init));
            VSS_MirOperand rhs = lower_expr(mb, init, var_t);
            VSS_MirLocalId id = vss_mir_add_local(mb->fn, name, var_t, is_mut, false, false,
                                                  mb->scope->depth, stmt->line, stmt->column);
            emit_storage_live(mb, id, stmt->line, stmt->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_USE;
            rv.as.use = rhs;
            emit_assign_local(mb, id, rv, stmt->line, stmt->column);
            bind_var(mb, name, id);
            break;
        }

        case VSS_STMT_ASSIGN: {
            VSS_MirLocalId id = lookup_var(mb, stmt->as.assign.name);
            if (id == VSS_MIR_INVALID_LOCAL) {
                vss_type_diag_emit(&mb->tc->diags, "E0400", stmt->line, stmt->column, NULL, NULL,
                                   "MIR lowering: undeclared variable '%s'.", stmt->as.assign.name);
                mb->had_error = true;
                break;
            }
            VSS_SysType *dst_ty = mb->fn->locals[id].type;
            VSS_MirOperand rhs = lower_expr(mb, stmt->as.assign.value, dst_ty);
            VSS_MirPlace dst_place = vss_mir_place_local(id);
            prepare_noncopy_overwrite(mb, &dst_place, dst_ty, &rhs, stmt->line, stmt->column);
            VSS_MirRvalue rv;
            memset(&rv, 0, sizeof(rv));
            rv.kind = VSS_MIR_RVAL_USE;
            rv.as.use = rhs;
            emit_assign_local(mb, id, rv, stmt->line, stmt->column);
            break;
        }

        case VSS_STMT_SAY: {
            VSS_MirOperand val = lower_expr(mb, stmt->as.say.expression, NULL);
            if (val.kind == VSS_MIR_OP_MOVE && val.as.place.proj_count > 0) {
                /* `say *r` / `say p.field` reads the projected value without moving out of a borrow. */
                val.kind = VSS_MIR_OP_COPY;
            }
            VSS_MirOperand *args = (VSS_MirOperand *)malloc(sizeof(VSS_MirOperand));
            args[0] = val;
            VSS_MirBlockId next_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);
            VSS_MirTerminator term;
            memset(&term, 0, sizeof(term));
            term.kind = VSS_MIR_TERM_CALL;
            term.line = stmt->line;
            term.col = stmt->column;
            term.as.call.callee = mb_strdup("__say");
            term.as.call.args = args;
            term.as.call.arg_count = 1;
            term.as.call.has_dest = false;
            term.as.call.next_bb = next_bb;
            emit_term(mb, term);
            mb->curr_bb = next_bb;
            break;
        }

        case VSS_STMT_WHEN: {
            VSS_MirBlockId join_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                VSS_MirOperand cond = lower_condition_expr(mb, stmt->as.when.branches[i].condition,
                                                           stmt->line, stmt->column);
                VSS_MirBlockId then_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);
                VSS_MirBlockId else_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);

                VSS_MirTerminator sw;
                memset(&sw, 0, sizeof(sw));
                sw.kind = VSS_MIR_TERM_SWITCH_BOOL;
                sw.line = stmt->line;
                sw.col = stmt->column;
                sw.as.switch_bool.cond = cond;
                sw.as.switch_bool.true_bb = then_bb;
                sw.as.switch_bool.false_bb = else_bb;
                emit_term(mb, sw);

                mb->curr_bb = then_bb;
                lower_block(mb, stmt->as.when.branches[i].block, true);
                if (!curr_terminated(mb)) {
                    VSS_MirTerminator gt;
                    memset(&gt, 0, sizeof(gt));
                    gt.kind = VSS_MIR_TERM_GOTO;
                    gt.line = stmt->line;
                    gt.col = stmt->column;
                    gt.as.goto_term.target = join_bb;
                    emit_term(mb, gt);
                }

                mb->curr_bb = else_bb;
            }
            if (stmt->as.when.otherwise_branch.count > 0) {
                lower_block(mb, stmt->as.when.otherwise_branch, true);
            }
            if (!curr_terminated(mb)) {
                VSS_MirTerminator gt;
                memset(&gt, 0, sizeof(gt));
                gt.kind = VSS_MIR_TERM_GOTO;
                gt.line = stmt->line;
                gt.col = stmt->column;
                gt.as.goto_term.target = join_bb;
                emit_term(mb, gt);
            }
            mb->curr_bb = join_bb;
            break;
        }

        case VSS_STMT_DURING: {
            VSS_MirBlockId header_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);
            VSS_MirBlockId body_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);
            VSS_MirBlockId exit_bb = vss_mir_add_block(mb->fn, stmt->line, stmt->column);

            VSS_MirTerminator enter_gt;
            memset(&enter_gt, 0, sizeof(enter_gt));
            enter_gt.kind = VSS_MIR_TERM_GOTO;
            enter_gt.line = stmt->line;
            enter_gt.col = stmt->column;
            enter_gt.as.goto_term.target = header_bb;
            emit_term(mb, enter_gt);

            mb->curr_bb = header_bb;
            VSS_MirOperand cond = lower_condition_expr(mb, stmt->as.during.condition, stmt->line, stmt->column);
            VSS_MirTerminator sw;
            memset(&sw, 0, sizeof(sw));
            sw.kind = VSS_MIR_TERM_SWITCH_BOOL;
            sw.line = stmt->line;
            sw.col = stmt->column;
            sw.as.switch_bool.cond = cond;
            sw.as.switch_bool.true_bb = body_bb;
            sw.as.switch_bool.false_bb = exit_bb;
            emit_term(mb, sw);

            MirLoopCtx lctx;
            lctx.header_bb = header_bb;
            lctx.exit_bb = exit_bb;
            lctx.outer_scope = mb->scope;
            lctx.parent = mb->loop;
            mb->loop = &lctx;

            mb->curr_bb = body_bb;
            lower_block(mb, stmt->as.during.body, true);
            if (!curr_terminated(mb)) {
                VSS_MirTerminator back;
                memset(&back, 0, sizeof(back));
                back.kind = VSS_MIR_TERM_GOTO;
                back.line = stmt->line;
                back.col = stmt->column;
                back.as.goto_term.target = header_bb;
                emit_term(mb, back);
            }

            mb->loop = lctx.parent;
            mb->curr_bb = exit_bb;
            break;
        }

        case VSS_STMT_LEAVE: {
            if (mb->loop) {
                for (MirScope *s = mb->scope; s != NULL && s != mb->loop->outer_scope; s = s->parent) {
                    emit_scope_drops(mb, s, stmt->line, stmt->column);
                }
                VSS_MirTerminator gt;
                memset(&gt, 0, sizeof(gt));
                gt.kind = VSS_MIR_TERM_GOTO;
                gt.line = stmt->line;
                gt.col = stmt->column;
                gt.as.goto_term.target = mb->loop->exit_bb;
                emit_term(mb, gt);
            }
            break;
        }

        case VSS_STMT_SKIP: {
            if (mb->loop) {
                for (MirScope *s = mb->scope; s != NULL && s != mb->loop->outer_scope; s = s->parent) {
                    emit_scope_drops(mb, s, stmt->line, stmt->column);
                }
                VSS_MirTerminator gt;
                memset(&gt, 0, sizeof(gt));
                gt.kind = VSS_MIR_TERM_GOTO;
                gt.line = stmt->line;
                gt.col = stmt->column;
                gt.as.goto_term.target = mb->loop->header_bb;
                emit_term(mb, gt);
            }
            break;
        }

        case VSS_STMT_SEND: {
            VSS_MirOperand val = stmt->as.send.expression
                                     ? lower_expr(mb, stmt->as.send.expression, mb->fn->return_type)
                                     : vss_mir_op_const_unit(&mb->tc->arena);
            if (mb->fn->return_local != VSS_MIR_INVALID_LOCAL) {
                VSS_MirRvalue rv;
                memset(&rv, 0, sizeof(rv));
                rv.kind = VSS_MIR_RVAL_USE;
                rv.as.use = val;
                emit_assign_local(mb, mb->fn->return_local, rv, stmt->line, stmt->column);
            }
            for (MirScope *s = mb->scope; s != NULL; s = s->parent) {
                emit_scope_drops(mb, s, stmt->line, stmt->column);
            }
            VSS_MirTerminator rt;
            memset(&rt, 0, sizeof(rt));
            rt.kind = VSS_MIR_TERM_RETURN;
            rt.line = stmt->line;
            rt.col = stmt->column;
            rt.as.ret.has_value = (stmt->as.send.expression != NULL);
            if (rt.as.ret.has_value && mb->fn->return_local != VSS_MIR_INVALID_LOCAL) {
                rt.as.ret.value = vss_mir_op_copy_or_move(vss_mir_place_local(mb->fn->return_local), mb->fn->return_type);
            }
            emit_term(mb, rt);
            break;
        }

        case VSS_STMT_TASK:
            lower_task_decl(mb, stmt);
            break;

        case VSS_STMT_SHAPE:
        case VSS_STMT_CHOICES:
            /* Type declarations produce no runtime MIR instructions. */
            break;

        case VSS_STMT_EXPR:
            (void)lower_expr(mb, stmt->as.expr_stmt.expression, NULL);
            break;

        case VSS_STMT_DEREF_ASSIGN: {
            VSS_MirPlace target_place;
            VSS_SysType *ref_t = NULL;
            if (!lower_place(mb, stmt->as.deref_assign.target, &target_place, &ref_t)) {
                mb->had_error = true;
                break;
            }
            vss_mir_place_add_deref(&target_place);
            VSS_SysType *inner_t = (ref_t && ref_t->kind == VSS_SYS_TYPE_REF) ? ref_t->as.ref.inner : NULL;
            VSS_MirOperand rhs = lower_expr(mb, stmt->as.deref_assign.value, inner_t);
            VSS_MirStmt s;
            memset(&s, 0, sizeof(s));
            s.kind = VSS_MIR_STMT_ASSIGN;
            s.line = stmt->line;
            s.col = stmt->column;
            s.as.assign.dest = target_place;
            s.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
            s.as.assign.rvalue.as.use = rhs;
            emit_stmt(mb, s);
            break;
        }

        case VSS_STMT_SET_FIELD: {
            VSS_MirPlace target_place;
            VSS_SysType *bt = NULL;
            if (!lower_place(mb, stmt->as.set_field.map, &target_place, &bt)) {
                mb->had_error = true;
                break;
            }
            if (bt && bt->kind == VSS_SYS_TYPE_REF) {
                vss_mir_place_add_deref(&target_place);
                bt = bt->as.ref.inner;
            }
            const char *fname = (stmt->as.set_field.field && stmt->as.set_field.field->kind == VSS_EXPR_STRING)
                                    ? stmt->as.set_field.field->as.string
                                    : "";
            vss_mir_place_add_field(&target_place, fname, 0);
            VSS_SysType *ft = vss_sys_type_shape_field(&mb->tc->arena, bt, fname);
            VSS_MirOperand rhs = lower_expr(mb, stmt->as.set_field.value, ft);
            prepare_noncopy_overwrite(mb, &target_place, ft, &rhs, stmt->line, stmt->column);
            VSS_MirStmt s;
            memset(&s, 0, sizeof(s));
            s.kind = VSS_MIR_STMT_ASSIGN;
            s.line = stmt->line;
            s.col = stmt->column;
            s.as.assign.dest = target_place;
            s.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
            s.as.assign.rvalue.as.use = rhs;
            emit_stmt(mb, s);
            break;
        }

        case VSS_STMT_SET_ITEM: {
            VSS_MirPlace target_place;
            VSS_SysType *bt = NULL;
            if (!lower_place(mb, stmt->as.set_item.list, &target_place, &bt)) {
                mb->had_error = true;
                break;
            }
            if (bt && bt->kind == VSS_SYS_TYPE_REF) {
                vss_mir_place_add_deref(&target_place);
                bt = bt->as.ref.inner;
            }
            VSS_MirOperand idx = lower_expr(mb, stmt->as.set_item.index, mb->tc->arena.t_i64);
            VSS_MirLocalId idx_tmp = new_temp(mb, mb->tc->arena.t_i64, stmt->line, stmt->column);
            VSS_MirRvalue irv;
            memset(&irv, 0, sizeof(irv));
            irv.kind = VSS_MIR_RVAL_USE;
            irv.as.use = idx;
            emit_assign_local(mb, idx_tmp, irv, stmt->line, stmt->column);
            vss_mir_place_add_index(&target_place, idx_tmp);
            VSS_SysType *et = (bt && bt->kind == VSS_SYS_TYPE_ARRAY) ? bt->as.array.elem : NULL;
            VSS_MirOperand rhs = lower_expr(mb, stmt->as.set_item.value, et);
            prepare_noncopy_overwrite(mb, &target_place, et, &rhs, stmt->line, stmt->column);
            VSS_MirStmt s;
            memset(&s, 0, sizeof(s));
            s.kind = VSS_MIR_STMT_ASSIGN;
            s.line = stmt->line;
            s.col = stmt->column;
            s.as.assign.dest = target_place;
            s.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
            s.as.assign.rvalue.as.use = rhs;
            emit_stmt(mb, s);
            break;
        }

        default:
            vss_type_diag_emit(&mb->tc->diags, "E0400", stmt->line, stmt->column, NULL, NULL,
                               "Unsupported statement kind (%d) in M5 MIR lowering.", (int)stmt->kind);
            mb->had_error = true;
            break;
    }
}

bool vss_mir_lower_program(VSS_SysTypeChecker *tc, VSS_Block program, VSS_MirProgram *out_prog) {
    vss_mir_program_init(out_prog);

    VSS_MirFunction *main_fn = vss_mir_function_new("__main__", tc->arena.t_unit, 1, 1);
    vss_mir_program_add_function(out_prog, main_fn);

    MirBuilder mb;
    memset(&mb, 0, sizeof(mb));
    mb.tc = tc;
    mb.prog = out_prog;
    mb.fn = main_fn;
    mb.curr_bb = vss_mir_add_block(main_fn, 1, 1);
    main_fn->entry_bb = mb.curr_bb;

    push_scope(&mb);
    lower_block(&mb, program, false);

    if (!curr_terminated(&mb)) {
        emit_scope_drops(&mb, mb.scope, 0, 0);
        VSS_MirTerminator rt;
        memset(&rt, 0, sizeof(rt));
        rt.kind = VSS_MIR_TERM_RETURN;
        rt.as.ret.has_value = false;
        emit_term(&mb, rt);
    }
    pop_scope(&mb, false, 0, 0);

    return !mb.had_error && !vss_type_diag_has_errors(&tc->diags);
}
