#include "systems/type_check.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void register_builtin_types_and_fns(VSS_SysTypeChecker *tc) {
    vss_type_env_define(&tc->env, "Option", VSS_SYM_TYPE, tc->arena.t_option_base, false, 0, 0);
    vss_type_env_define(&tc->env, "Result", VSS_SYM_TYPE, tc->arena.t_result_base, false, 0, 0);
    vss_type_env_define(&tc->env, "Shared", VSS_SYM_TYPE, tc->arena.t_shared_base, false, 0, 0);
    vss_type_env_define(&tc->env, "SyncShared", VSS_SYM_TYPE, tc->arena.t_sync_shared_base, false, 0, 0);
    vss_type_env_define(&tc->env, "Mutex", VSS_SYM_TYPE, tc->arena.t_mutex_base, false, 0, 0);
    vss_type_env_define(&tc->env, "Channel", VSS_SYM_TYPE, tc->arena.t_channel_base, false, 0, 0);
    vss_type_env_define(&tc->env, "JoinHandle", VSS_SYM_TYPE, tc->arena.t_join_handle_base, false, 0, 0);
}

void vss_sys_checker_init(VSS_SysTypeChecker *tc, const char *source_text) {
    vss_type_arena_init(&tc->arena);
    vss_type_env_init(&tc->env);
    vss_type_diag_init(&tc->diags, source_text);
    tc->current_return_type = tc->arena.t_unit;
    tc->current_self_type = NULL;
    tc->lifetimes = NULL;
    tc->lifetime_count = 0;
    tc->lifetime_capacity = 0;
    tc->next_region_id = VSS_REGION_PARAM_BASE;
    tc->in_loop = false;
    register_builtin_types_and_fns(tc);
}

void vss_sys_checker_free(VSS_SysTypeChecker *tc) {
    vss_type_diag_free(&tc->diags);
    vss_type_env_free(&tc->env);
    vss_type_arena_free(&tc->arena);
    for (size_t i = 0; i < tc->lifetime_count; i++) {
        free(tc->lifetimes[i].name);
    }
    free(tc->lifetimes);
    tc->lifetimes = NULL;
    tc->lifetime_count = 0;
    tc->lifetime_capacity = 0;
    tc->current_return_type = NULL;
    tc->current_self_type = NULL;
    tc->in_loop = false;
}

void vss_sys_checker_push_lifetimes(VSS_SysTypeChecker *tc,
                                    const char **names,
                                    const uint32_t *ids,
                                    size_t count,
                                    size_t *out_mark) {
    if (out_mark) *out_mark = tc->lifetime_count;
    for (size_t i = 0; i < count; i++) {
        if (tc->lifetime_count >= tc->lifetime_capacity) {
            size_t cap = tc->lifetime_capacity == 0 ? 8 : tc->lifetime_capacity * 2;
            tc->lifetimes = (VSS_SysLifetimeBinding *)realloc(tc->lifetimes, cap * sizeof(VSS_SysLifetimeBinding));
            tc->lifetime_capacity = cap;
        }
        size_t len = names[i] ? strlen(names[i]) : 0;
        char *copy = (char *)malloc(len + 1);
        if (names[i]) memcpy(copy, names[i], len + 1);
        else copy[0] = '\0';
        tc->lifetimes[tc->lifetime_count].name = copy;
        tc->lifetimes[tc->lifetime_count].region_id = ids[i];
        tc->lifetime_count++;
    }
}

void vss_sys_checker_pop_lifetimes(VSS_SysTypeChecker *tc, size_t mark) {
    while (tc->lifetime_count > mark) {
        tc->lifetime_count--;
        free(tc->lifetimes[tc->lifetime_count].name);
    }
}

uint32_t vss_sys_checker_lookup_lifetime(const VSS_SysTypeChecker *tc, const char *name) {
    if (!name) return 0;
    if (strcmp(name, "'static") == 0) return VSS_REGION_STATIC;
    if (!tc) return 0;
    for (size_t i = tc->lifetime_count; i > 0; i--) {
        if (strcmp(tc->lifetimes[i - 1].name, name) == 0) {
            return tc->lifetimes[i - 1].region_id;
        }
    }
    return 0;
}

bool vss_sys_source_has_systems_profile(const char *source_text) {
    if (!source_text) return false;
    const char *p = source_text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (strncmp(p, "note", 4) == 0 && (p[4] == ' ' || p[4] == '\t' || p[4] == '\r' || p[4] == '\n' || p[4] == '\0')) {
            while (*p && *p != '\n') p++;
            continue;
        }
        break;
    }
    if (strncmp(p, "profile", 7) != 0) return false;
    p += 7;
    if (*p != ' ' && *p != '\t') return false;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "systems", 7) != 0) return false;
    p += 7;
    return *p == '\0' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n';
}

/* Helper to split top-level comma-separated type args respecting nested [...] and (...) */
static size_t split_top_level(const char *s, size_t len, char ***out_parts) {
    size_t cap = 4, count = 0;
    char **parts = (char **)malloc(cap * sizeof(char *));
    int depth = 0;
    size_t start = 0;

    for (size_t i = 0; i <= len; i++) {
        char c = (i < len) ? s[i] : ',';
        if (c == '[' || c == '(') depth++;
        else if (c == ']' || c == ')') depth--;
        else if (c == ',' && depth == 0) {
            size_t a = start, b = i;
            while (a < b && isspace((unsigned char)s[a])) a++;
            while (b > a && isspace((unsigned char)s[b - 1])) b--;
            if (count >= cap) {
                cap *= 2;
                parts = (char **)realloc(parts, cap * sizeof(char *));
            }
            size_t plen = b - a;
            parts[count] = (char *)malloc(plen + 1);
            memcpy(parts[count], s + a, plen);
            parts[count][plen] = '\0';
            count++;
            start = i + 1;
        }
    }
    *out_parts = parts;
    return count;
}

VSS_SysType *vss_sys_resolve_type_name(VSS_SysTypeChecker *tc, const char *type_str, int line, int col) {
    if (!tc || !type_str) return tc ? tc->arena.t_error : NULL;

    size_t len = strlen(type_str);
    while (len > 0 && isspace((unsigned char)type_str[0])) {
        type_str++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)type_str[len - 1])) {
        len--;
    }
    if (len == 0) {
        vss_type_diag_emit(&tc->diags, "E0205", line, col, NULL, NULL, "Empty type annotation.");
        return tc->arena.t_error;
    }

    char *trimmed = (char *)malloc(len + 1);
    memcpy(trimmed, type_str, len);
    trimmed[len] = '\0';

    /* 0. Reference types: view ['a] T / edit ['a] T */
    if (strncmp(trimmed, "view ", 5) == 0 || strncmp(trimmed, "edit ", 5) == 0) {
        bool is_mut = (trimmed[0] == 'e');
        const char *rest = trimmed + 5;
        while (*rest == ' ' || *rest == '\t') rest++;
        uint32_t rid = VSS_REGION_ANONYMOUS;
        char *lt_name = NULL;
        if (*rest == '\'') {
            const char *lt_start = rest;
            while (*rest && !isspace((unsigned char)*rest)) rest++;
            size_t lt_len = (size_t)(rest - lt_start);
            lt_name = (char *)malloc(lt_len + 1);
            memcpy(lt_name, lt_start, lt_len);
            lt_name[lt_len] = '\0';
            rid = vss_sys_checker_lookup_lifetime(tc, lt_name);
            if (rid == 0) {
                vss_type_diag_emit(&tc->diags, "E0322", line, col, NULL, lt_name,
                                   "Undeclared lifetime '%s'.", lt_name);
                free(lt_name);
                free(trimmed);
                return tc->arena.t_error;
            }
            while (*rest == ' ' || *rest == '\t') rest++;
        }
        VSS_SysType *inner = vss_sys_resolve_type_name(tc, rest, line, col);
        VSS_SysType *ref_t = vss_sys_type_ref_with_region(&tc->arena, inner, is_mut, rid, lt_name);
        free(lt_name);
        free(trimmed);
        return ref_t;
    }

    /* 0b. Self type inside shape methods */
    if (strcmp(trimmed, "Self") == 0 && tc->current_self_type) {
        free(trimmed);
        return tc->current_self_type;
    }

    /* 0c. Explicit lifetime argument in generic application */
    if (trimmed[0] == '\'') {
        uint32_t rid = vss_sys_checker_lookup_lifetime(tc, trimmed);
        if (rid == 0) {
            vss_type_diag_emit(&tc->diags, "E0322", line, col, NULL, trimmed,
                               "Undeclared lifetime '%s'.", trimmed);
            free(trimmed);
            return tc->arena.t_error;
        }
        VSS_SysType *lt_t = vss_sys_type_lifetime(&tc->arena, trimmed, rid);
        free(trimmed);
        return lt_t;
    }

    /* 1. Primitive lookup */
    VSS_SysType *prim = vss_sys_type_lookup_primitive(&tc->arena, trimmed);
    if (prim) {
        free(trimmed);
        return prim;
    }

    /* 2. Fixed array syntax: [T; N] */
    if (trimmed[0] == '[' && trimmed[len - 1] == ']') {
        char *semi = NULL;
        int depth = 0;
        for (size_t i = 1; i < len - 1; i++) {
            if (trimmed[i] == '[' || trimmed[i] == '(') depth++;
            else if (trimmed[i] == ']' || trimmed[i] == ')') depth--;
            else if (trimmed[i] == ';' && depth == 0) {
                semi = trimmed + i;
                break;
            }
        }
        if (semi) {
            *semi = '\0';
            VSS_SysType *elem = vss_sys_resolve_type_name(tc, trimmed + 1, line, col);
            char *len_str = semi + 1;
            trimmed[len - 1] = '\0';
            long arr_len = strtol(len_str, NULL, 10);
            free(trimmed);
            if (arr_len < 0) {
                vss_type_diag_emit(&tc->diags, "E0205", line, col, NULL, NULL, "Array length must be non-negative.");
                return tc->arena.t_error;
            }
            return vss_sys_type_array(&tc->arena, elem, (size_t)arr_len);
        }
    }

    /* 3. Tuple syntax: (T1, T2, ...) */
    if (trimmed[0] == '(' && trimmed[len - 1] == ')') {
        if (len == 2) {
            free(trimmed);
            return tc->arena.t_unit;
        }
        char **parts = NULL;
        size_t n = split_top_level(trimmed + 1, len - 2, &parts);
        VSS_SysType **elems = (VSS_SysType **)malloc(n * sizeof(VSS_SysType *));
        for (size_t i = 0; i < n; i++) {
            elems[i] = vss_sys_resolve_type_name(tc, parts[i], line, col);
            free(parts[i]);
        }
        free(parts);
        free(trimmed);
        VSS_SysType *tup = vss_sys_type_tuple(&tc->arena, elems, n);
        free(elems);
        return tup;
    }

    /* 4. Generic application: Base[Arg1, Arg2, ...] */
    char *lbrack = strchr(trimmed, '[');
    if (lbrack && trimmed[len - 1] == ']') {
        *lbrack = '\0';
        const char *base_name = trimmed;
        char **parts = NULL;
        size_t argc = split_top_level(lbrack + 1, (size_t)((trimmed + len - 1) - (lbrack + 1)), &parts);

        if (strcmp(base_name, "Slice") == 0) {
            if (argc != 1) {
                vss_type_diag_emit(&tc->diags, "E0245", line, col, NULL, NULL,
                                   "Slice expects 1 type argument, got %zu.", argc);
                for (size_t i = 0; i < argc; i++) free(parts[i]);
                free(parts);
                free(trimmed);
                return tc->arena.t_error;
            }
            VSS_SysType *elem = vss_sys_resolve_type_name(tc, parts[0], line, col);
            free(parts[0]);
            free(parts);
            free(trimmed);
            return vss_sys_type_slice(&tc->arena, elem);
        }

        VSS_SysType **args = (VSS_SysType **)malloc(argc * sizeof(VSS_SysType *));
        for (size_t i = 0; i < argc; i++) {
            args[i] = vss_sys_resolve_type_name(tc, parts[i], line, col);
            free(parts[i]);
        }
        free(parts);
        VSS_SysType *res = vss_sys_check_generic_app(tc, base_name, args, argc, line, col);
        free(args);
        free(trimmed);
        return res;
    }

    /* 5. Nominal type lookup in environment (shape, choices, generic param) */
    const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, trimmed);
    if (sym && (sym->kind == VSS_SYM_TYPE || sym->kind == VSS_SYM_GENERIC_PARAM)) {
        free(trimmed);
        return sym->type;
    }

    vss_type_diag_emit(&tc->diags, "E0205", line, col, NULL, trimmed, "Unknown type '%s'.", trimmed);
    free(trimmed);
    return tc->arena.t_error;
}

VSS_SysType *vss_sys_check_cast(VSS_SysTypeChecker *tc, VSS_SysType *from, VSS_SysType *to, int line, int col) {
    if (!from || !to) return tc->arena.t_error;
    if (from->kind == VSS_SYS_TYPE_ERROR || to->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;

    if (!vss_sys_type_is_cast_valid(from, to)) {
        char fbuf[128], tbuf[128];
        vss_sys_type_to_string(from, fbuf, sizeof(fbuf));
        vss_sys_type_to_string(to, tbuf, sizeof(tbuf));
        vss_type_diag_emit(&tc->diags, "E0204", line, col, tbuf, fbuf,
                           "Invalid explicit cast from '%s' to '%s'.", fbuf, tbuf);
        return tc->arena.t_error;
    }
    return to;
}

VSS_SysType *vss_sys_check_tuple(VSS_SysTypeChecker *tc, VSS_SysType **elems, size_t count, int line, int col) {
    (void)line;
    (void)col;
    return vss_sys_type_tuple(&tc->arena, elems, count);
}

VSS_SysType *vss_sys_check_generic_app(VSS_SysTypeChecker *tc,
                                       const char *base_name,
                                       VSS_SysType **args,
                                       size_t arg_count,
                                       int line,
                                       int col) {
    const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, base_name);
    if (!sym || sym->kind != VSS_SYM_TYPE || !sym->type) {
        vss_type_diag_emit(&tc->diags, "E0205", line, col, NULL, base_name,
                           "Unknown generic type '%s'.", base_name ? base_name : "<null>");
        return tc->arena.t_error;
    }
    size_t expected_params = 0;
    if (sym->type->kind == VSS_SYS_TYPE_SHAPE) expected_params = sym->type->as.shape.generic_param_count;
    else if (sym->type->kind == VSS_SYS_TYPE_CHOICES) expected_params = sym->type->as.choices.generic_param_count;

    if (expected_params != arg_count) {
        vss_type_diag_emit(&tc->diags, "E0245", line, col, NULL, NULL,
                           "Generic type '%s' expects %zu type argument(s), got %zu.",
                           base_name, expected_params, arg_count);
        return tc->arena.t_error;
    }
    return vss_sys_type_generic_app(&tc->arena, sym->type, args, arg_count);
}

VSS_SysType *vss_sys_check_call_types(VSS_SysTypeChecker *tc,
                                      const char *fn_name,
                                      VSS_SysType *fn_type,
                                      VSS_SysType **arg_types,
                                      size_t arg_count,
                                      int line,
                                      int col) {
    if (!fn_type || fn_type->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
    if (fn_type->kind != VSS_SYS_TYPE_FN) {
        char abuf[128];
        vss_sys_type_to_string(fn_type, abuf, sizeof(abuf));
        vss_type_diag_emit(&tc->diags, "E0206", line, col, "task(...)", abuf,
                           "'%s' of type '%s' is not callable.", fn_name ? fn_name : "<expr>", abuf);
        return tc->arena.t_error;
    }
    if (fn_type->as.fn.param_count != arg_count) {
        vss_type_diag_emit(&tc->diags, "E0206", line, col, NULL, NULL,
                           "Task '%s' expects %zu argument(s), got %zu.",
                           fn_name ? fn_name : "<task>", fn_type->as.fn.param_count, arg_count);
        return tc->arena.t_error;
    }
    for (size_t i = 0; i < arg_count; i++) {
        VSS_SysType *expected = fn_type->as.fn.params[i];
        VSS_SysType *actual = arg_types[i];
        if (!vss_sys_type_unify(&tc->arena, expected, actual)) {
            char ebuf[128], abuf[128];
            vss_sys_type_to_string(expected, ebuf, sizeof(ebuf));
            vss_sys_type_to_string(actual, abuf, sizeof(abuf));
            vss_type_diag_emit(&tc->diags, "E0201", line, col, ebuf, abuf,
                               "Argument %zu to '%s' has type '%s', expected '%s'.",
                               i + 1, fn_name ? fn_name : "<task>", abuf, ebuf);
            return tc->arena.t_error;
        }
    }
    return fn_type->as.fn.ret;
}

static bool block_has_send(VSS_Block block) {
    for (size_t i = 0; i < block.count; i++) {
        VSS_Stmt *s = block.statements[i];
        if (!s) continue;
        if (s->kind == VSS_STMT_SEND) return true;
        if (s->kind == VSS_STMT_WHEN) {
            if (s->as.when.otherwise_branch.count == 0) continue;
            bool all_branches = true;
            for (size_t b = 0; b < s->as.when.branch_count; b++) {
                if (!block_has_send(s->as.when.branches[b].block)) {
                    all_branches = false;
                    break;
                }
            }
            if (all_branches && block_has_send(s->as.when.otherwise_branch)) {
                return true;
            }
        }
    }
    return false;
}

static bool check_static_array_bounds(VSS_SysTypeChecker *tc,
                                      const VSS_SysType *seq_t,
                                      VSS_Expr *idx_expr,
                                      int line,
                                      int col) {
    if (!seq_t || seq_t->kind != VSS_SYS_TYPE_ARRAY || !idx_expr) return true;
    bool has_const = false;
    long long const_idx = 0;
    if (idx_expr->kind == VSS_EXPR_NUMBER && !idx_expr->is_float_literal) {
        has_const = true;
        const_idx = idx_expr->has_int_val ? (long long)idx_expr->int_val : (long long)idx_expr->as.number;
    } else if (idx_expr->kind == VSS_EXPR_UNARY &&
               idx_expr->as.unary.op == VSS_TOKEN_MINUS &&
               idx_expr->as.unary.operand &&
               idx_expr->as.unary.operand->kind == VSS_EXPR_NUMBER &&
               !idx_expr->as.unary.operand->is_float_literal) {
        has_const = true;
        VSS_Expr *op = idx_expr->as.unary.operand;
        const_idx = -(op->has_int_val ? (long long)op->int_val : (long long)op->as.number);
    }
    if (has_const && (const_idx < 0 || (size_t)const_idx >= seq_t->as.array.len)) {
        vss_type_diag_emit(&tc->diags, "E0215", line, col, NULL, NULL,
                           "Array index %lld is out of bounds for array of length %zu.",
                           const_idx, seq_t->as.array.len);
        return false;
    }
    return true;
}

static bool check_place_mutability(VSS_SysTypeChecker *tc,
                                   VSS_Expr *tgt,
                                   const char *immutable_code,
                                   const char *view_code,
                                   const char *action_desc,
                                   int line,
                                   int col) {
    VSS_Expr *base = tgt;
    while (base && (base->kind == VSS_EXPR_FIELD_ACCESS || base->kind == VSS_EXPR_ITEM_ACCESS)) {
        base = (base->kind == VSS_EXPR_FIELD_ACCESS) ? base->as.field_access.map : base->as.item_access.list;
    }
    if (base && base->kind == VSS_EXPR_NAME) {
        const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, base->as.name);
        if (sym && sym->type && sym->type->kind == VSS_SYS_TYPE_REF) {
            if (!sym->type->as.ref.is_mut) {
                vss_type_diag_emit(&tc->diags, view_code, line, col, "edit", "view",
                                   "Cannot %s behind immutable 'view' reference '%s'.",
                                   action_desc, base->as.name);
                return false;
            }
            return true;
        }
        if (sym && !sym->is_mutable) {
            vss_type_diag_emit(&tc->diags, immutable_code, line, col, NULL, NULL,
                               "Cannot %s immutable binding '%s'.",
                               action_desc, base->as.name);
            return false;
        }
    } else if (base && base->kind == VSS_EXPR_DEREF) {
        VSS_SysType *rt = vss_sys_check_expr(tc, base->as.deref.target);
        if (rt->kind == VSS_SYS_TYPE_ERROR) return false;
        if (rt->kind == VSS_SYS_TYPE_REF && !rt->as.ref.is_mut) {
            vss_type_diag_emit(&tc->diags, view_code, line, col, "edit", "view",
                               "Cannot %s behind an immutable 'view' reference.", action_desc);
            return false;
        }
    } else if (base && base->kind == VSS_EXPR_MINE) {
        const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, "mine");
        if (sym && sym->type && sym->type->kind == VSS_SYS_TYPE_REF && !sym->type->as.ref.is_mut) {
            vss_type_diag_emit(&tc->diags, view_code, line, col, "edit", "view",
                               "Cannot %s behind an immutable 'view' reference 'mine'.", action_desc);
            return false;
        }
    }
    return true;
}

VSS_SysType *vss_sys_check_expr(VSS_SysTypeChecker *tc, VSS_Expr *expr) {
    if (!expr) return tc->arena.t_unit;

    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
            return expr->is_float_literal ? tc->arena.t_float_lit : tc->arena.t_int_lit;
        case VSS_EXPR_STRING:
            return tc->arena.t_text;
        case VSS_EXPR_BOOL:
            return tc->arena.t_bool;
        case VSS_EXPR_EMPTY:
            return tc->arena.t_unit;

        case VSS_EXPR_MINE: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, "mine");
            if (!sym) {
                vss_type_diag_emit(&tc->diags, "E0102", expr->line, expr->column, NULL, NULL,
                                   "Use of 'mine' outside method scope.");
                return tc->arena.t_error;
            }
            return sym->type ? sym->type : tc->arena.t_error;
        }

        case VSS_EXPR_NAME: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, expr->as.name);
            if (!sym) {
                vss_type_diag_emit(&tc->diags, "E0102", expr->line, expr->column, NULL, NULL,
                                   "Undefined identifier '%s'.", expr->as.name);
                return tc->arena.t_error;
            }
            return sym->type ? sym->type : tc->arena.t_error;
        }

        case VSS_EXPR_UNARY: {
            VSS_SysType *op_t = vss_sys_check_expr(tc, expr->as.unary.operand);
            if (op_t->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
            if (expr->as.unary.op == VSS_TOKEN_MINUS) {
                if (!vss_sys_type_is_numeric(op_t) || vss_sys_type_is_unsigned(op_t)) {
                    char abuf[128];
                    vss_sys_type_to_string(op_t, abuf, sizeof(abuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "signed numeric", abuf,
                                       "Unary '-' cannot be applied to type '%s'.", abuf);
                    return tc->arena.t_error;
                }
                return op_t;
            }
            if (expr->as.unary.op == VSS_TOKEN_NOT) {
                if (op_t->kind != VSS_SYS_TYPE_BOOL) {
                    char abuf[128];
                    vss_sys_type_to_string(op_t, abuf, sizeof(abuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "Bool", abuf,
                                       "Unary 'not' requires 'Bool', got '%s'.", abuf);
                    return tc->arena.t_error;
                }
                return tc->arena.t_bool;
            }
            vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, NULL, NULL,
                               "Unsupported unary operator in Systems mode.");
            return tc->arena.t_error;
        }

        case VSS_EXPR_BINARY: {
            VSS_TokenType op = expr->as.binary.op;
            VSS_SysType *lt = vss_sys_check_expr(tc, expr->as.binary.left);
            VSS_SysType *rt = vss_sys_check_expr(tc, expr->as.binary.right);
            if (lt->kind == VSS_SYS_TYPE_ERROR || rt->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;

            if (op == VSS_TOKEN_AND || op == VSS_TOKEN_OR) {
                if (lt->kind != VSS_SYS_TYPE_BOOL || rt->kind != VSS_SYS_TYPE_BOOL) {
                    char lbuf[128], rbuf[128];
                    vss_sys_type_to_string(lt, lbuf, sizeof(lbuf));
                    vss_sys_type_to_string(rt, rbuf, sizeof(rbuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "Bool",
                                       (lt->kind != VSS_SYS_TYPE_BOOL) ? lbuf : rbuf,
                                       "Logical operator requires 'Bool' operands, got '%s' and '%s'.", lbuf, rbuf);
                    return tc->arena.t_error;
                }
                return tc->arena.t_bool;
            }

            if (op == VSS_TOKEN_PLUS || op == VSS_TOKEN_MINUS ||
                op == VSS_TOKEN_STAR || op == VSS_TOKEN_SLASH || op == VSS_TOKEN_PERCENT) {
                VSS_SysType *unified = vss_sys_type_unify(&tc->arena, lt, rt);
                if (!unified || !vss_sys_type_is_numeric(unified)) {
                    char lbuf[128], rbuf[128];
                    vss_sys_type_to_string(lt, lbuf, sizeof(lbuf));
                    vss_sys_type_to_string(rt, rbuf, sizeof(rbuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, lbuf, rbuf,
                                       "Arithmetic operator cannot be applied to '%s' and '%s'.", lbuf, rbuf);
                    return tc->arena.t_error;
                }
                return unified;
            }

            if (op == VSS_TOKEN_ABOVE || op == VSS_TOKEN_BELOW ||
                op == VSS_TOKEN_AT_LEAST || op == VSS_TOKEN_AT_MOST ||
                op == VSS_TOKEN_SAME_AS || op == VSS_TOKEN_NOT_SAME_AS) {
                VSS_SysType *unified = vss_sys_type_unify(&tc->arena, lt, rt);
                if (!unified) {
                    char lbuf[128], rbuf[128];
                    vss_sys_type_to_string(lt, lbuf, sizeof(lbuf));
                    vss_sys_type_to_string(rt, rbuf, sizeof(rbuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, lbuf, rbuf,
                                       "Cannot compare values of incompatible types '%s' and '%s'.", lbuf, rbuf);
                    return tc->arena.t_error;
                }
                if ((op != VSS_TOKEN_SAME_AS && op != VSS_TOKEN_NOT_SAME_AS) &&
                    !vss_sys_type_is_numeric(unified) && unified->kind != VSS_SYS_TYPE_CHAR) {
                    char ubuf[128];
                    vss_sys_type_to_string(unified, ubuf, sizeof(ubuf));
                    vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "ordered type", ubuf,
                                       "Ordering comparison not supported for type '%s'.", ubuf);
                    return tc->arena.t_error;
                }
                return tc->arena.t_bool;
            }

            vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, NULL, NULL,
                               "Unsupported binary operator in Systems mode.");
            return tc->arena.t_error;
        }

        case VSS_EXPR_LIST: {
            if (expr->as.list.count == 0) {
                vss_type_diag_emit(&tc->diags, "E0202", expr->line, expr->column, NULL, NULL,
                                   "Cannot infer element type of empty array literal without type annotation.");
                return tc->arena.t_error;
            }
            VSS_SysType *elem_t = vss_sys_check_expr(tc, expr->as.list.elements[0]);
            for (size_t i = 1; i < expr->as.list.count; i++) {
                VSS_SysType *next_t = vss_sys_check_expr(tc, expr->as.list.elements[i]);
                VSS_SysType *u = vss_sys_type_unify(&tc->arena, elem_t, next_t);
                if (!u) {
                    char ebuf[128], nbuf[128];
                    vss_sys_type_to_string(elem_t, ebuf, sizeof(ebuf));
                    vss_sys_type_to_string(next_t, nbuf, sizeof(nbuf));
                    vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, ebuf, nbuf,
                                       "Array element %zu has type '%s', expected '%s'.", i, nbuf, ebuf);
                    return tc->arena.t_error;
                }
                elem_t = u;
            }
            return vss_sys_type_array(&tc->arena, elem_t, expr->as.list.count);
        }

        case VSS_EXPR_ITEM_ACCESS: {
            VSS_SysType *seq_t = vss_sys_check_expr(tc, expr->as.item_access.list);
            VSS_SysType *idx_t = vss_sys_check_expr(tc, expr->as.item_access.index);
            if (seq_t->kind == VSS_SYS_TYPE_ERROR || idx_t->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
            if (!vss_sys_type_is_integer(idx_t)) {
                char ibuf[128];
                vss_sys_type_to_string(idx_t, ibuf, sizeof(ibuf));
                vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "integer", ibuf,
                                   "Array/slice index must be an integer, got '%s'.", ibuf);
                return tc->arena.t_error;
            }
            if (seq_t->kind == VSS_SYS_TYPE_ARRAY) {
                if (!check_static_array_bounds(tc, seq_t, expr->as.item_access.index, expr->line, expr->column)) {
                    return tc->arena.t_error;
                }
                return seq_t->as.array.elem;
            }
            if (seq_t->kind == VSS_SYS_TYPE_SLICE) return seq_t->as.slice.elem;
            char sbuf[128];
            vss_sys_type_to_string(seq_t, sbuf, sizeof(sbuf));
            vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "array or slice", sbuf,
                               "Cannot index into type '%s'.", sbuf);
            return tc->arena.t_error;
        }

        case VSS_EXPR_FIELD_ACCESS: {
            VSS_SysType *recv_t = vss_sys_check_expr(tc, expr->as.field_access.map);
            if (recv_t->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
            if (recv_t->kind == VSS_SYS_TYPE_REF) recv_t = recv_t->as.ref.inner;
            const char *fname = (expr->as.field_access.field && expr->as.field_access.field->kind == VSS_EXPR_STRING)
                                    ? expr->as.field_access.field->as.string
                                    : NULL;
            if ((recv_t->kind == VSS_SYS_TYPE_SHAPE || recv_t->kind == VSS_SYS_TYPE_GENERIC_APP) && fname) {
                VSS_SysType *ft = vss_sys_type_shape_field(&tc->arena, recv_t, fname);
                if (ft) return ft;
                const char *sname = (recv_t->kind == VSS_SYS_TYPE_SHAPE)
                                        ? recv_t->as.shape.name
                                        : recv_t->as.generic_app.base->as.shape.name;
                vss_type_diag_emit(&tc->diags, "E0212", expr->line, expr->column, NULL, NULL,
                                   "Shape '%s' has no field '%s'.", sname, fname);
                return tc->arena.t_error;
            }
            if (recv_t->kind == VSS_SYS_TYPE_CHOICES && fname) {
                for (size_t i = 0; i < recv_t->as.choices.variant_count; i++) {
                    if (strcmp(recv_t->as.choices.variants[i].name, fname) == 0) {
                        return recv_t;
                    }
                }
                vss_type_diag_emit(&tc->diags, "E0212", expr->line, expr->column, NULL, NULL,
                                   "Choices '%s' has no variant '%s'.", recv_t->as.choices.name, fname);
                return tc->arena.t_error;
            }
            vss_type_diag_emit(&tc->diags, "E0212", expr->line, expr->column, NULL, NULL,
                               "Field access not valid on this type.");
            return tc->arena.t_error;
        }

        case VSS_EXPR_STRUCT_LITERAL: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, expr->as.struct_literal.name);
            if (!sym || sym->kind != VSS_SYM_TYPE || sym->type->kind != VSS_SYS_TYPE_SHAPE) {
                vss_type_diag_emit(&tc->diags, "E0205", expr->line, expr->column, NULL, expr->as.struct_literal.name,
                                   "Unknown shape '%s'.", expr->as.struct_literal.name);
                return tc->arena.t_error;
            }
            VSS_SysType *shp = sym->type;
            if (expr->as.struct_literal.count != shp->as.shape.field_count) {
                vss_type_diag_emit(&tc->diags, "E0210", expr->line, expr->column, NULL, NULL,
                                   "Shape '%s' expects %zu field(s), got %zu.",
                                   shp->as.shape.name, shp->as.shape.field_count, expr->as.struct_literal.count);
                return tc->arena.t_error;
            }
            for (size_t i = 0; i < expr->as.struct_literal.count; i++) {
                const char *k = expr->as.struct_literal.keys[i];
                VSS_SysType *val_t = vss_sys_check_expr(tc, expr->as.struct_literal.values[i]);
                VSS_SysType *field_t = NULL;
                for (size_t f = 0; f < shp->as.shape.field_count; f++) {
                    if (strcmp(shp->as.shape.fields[f].name, k) == 0) {
                        field_t = shp->as.shape.fields[f].type;
                        break;
                    }
                }
                if (!field_t) {
                    vss_type_diag_emit(&tc->diags, "E0212", expr->line, expr->column, NULL, NULL,
                                       "Unknown field '%s' on shape '%s'.", k, shp->as.shape.name);
                    return tc->arena.t_error;
                }
                if (!vss_sys_type_unify(&tc->arena, field_t, val_t)) {
                    char ebuf[128], abuf[128];
                    vss_sys_type_to_string(field_t, ebuf, sizeof(ebuf));
                    vss_sys_type_to_string(val_t, abuf, sizeof(abuf));
                    vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, ebuf, abuf,
                                       "Field '%s' expects '%s', got '%s'.", k, ebuf, abuf);
                    return tc->arena.t_error;
                }
            }
            return shp;
        }

        case VSS_EXPR_CALL: {
            const char *fn_name = (expr->as.call.callee && expr->as.call.callee->kind == VSS_EXPR_NAME)
                                      ? expr->as.call.callee->as.name
                                      : NULL;
            if (fn_name && !vss_type_env_lookup(&tc->env, fn_name)) {
                if (strcmp(fn_name, "Some") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "Some(...) expects 1 argument, got %zu.", expr->as.call.count);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (inner->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    return vss_sys_type_option(&tc->arena, inner);
                }
                if (strcmp(fn_name, "shared_new") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "shared_new(...) expects 1 argument, got %zu.", expr->as.call.count);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (inner->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    inner = vss_sys_type_resolve_defaults(&tc->arena, inner);
                    return vss_sys_type_shared(&tc->arena, inner);
                }
                if (strcmp(fn_name, "sync_shared_new") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "sync_shared_new(...) expects 1 argument, got %zu.", expr->as.call.count);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (inner->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    inner = vss_sys_type_resolve_defaults(&tc->arena, inner);
                    if (!vss_sys_type_is_send(inner) || !vss_sys_type_is_sync(inner) || vss_sys_type_contains_ref(inner)) {
                        char tbuf[128];
                        vss_sys_type_to_string(inner, tbuf, sizeof(tbuf));
                        vss_type_diag_emit(&tc->diags, "E0601", expr->line, expr->column, "Send + Sync (no borrowed refs)", tbuf,
                                           "Type '%s' does not implement Send + Sync (or contains non-'static reference) for SyncShared[T].", tbuf);
                        return tc->arena.t_error;
                    }
                    return vss_sys_type_sync_shared(&tc->arena, inner);
                }
                if (strcmp(fn_name, "sync_shared_clone") == 0 ||
                    strcmp(fn_name, "sync_shared_get") == 0 ||
                    strcmp(fn_name, "sync_shared_inner") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "%s(...) expects 1 argument, got %zu.", fn_name, expr->as.call.count);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *at = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (at->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (at->kind == VSS_SYS_TYPE_REF && !at->as.ref.is_mut) at = at->as.ref.inner;
                    if (at->kind != VSS_SYS_TYPE_GENERIC_APP || at->as.generic_app.base != tc->arena.t_sync_shared_base ||
                        at->as.generic_app.arg_count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "view SyncShared[T]", NULL,
                                           "%s(...) expects 'view SyncShared[T]'.", fn_name);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = at->as.generic_app.args[0];
                    if (strcmp(fn_name, "sync_shared_clone") == 0) {
                        return vss_sys_type_sync_shared(&tc->arena, inner);
                    }
                    if (strcmp(fn_name, "sync_shared_inner") == 0) {
                        return vss_sys_type_ref(&tc->arena, inner, false);
                    }
                    if (!vss_sys_type_is_copy(inner)) {
                        char tbuf[128];
                        vss_sys_type_to_string(inner, tbuf, sizeof(tbuf));
                        vss_type_diag_emit(&tc->diags, "E0303", expr->line, expr->column, "Copy", tbuf,
                                           "Cannot copy non-Copy value of type '%s' out of SyncShared[T].", tbuf);
                        return tc->arena.t_error;
                    }
                    return inner;
                }
                if (strcmp(fn_name, "mutex_new") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "mutex_new(...) expects 1 argument, got %zu.", expr->as.call.count);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (inner->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    inner = vss_sys_type_resolve_defaults(&tc->arena, inner);
                    if (!vss_sys_type_is_send(inner) || vss_sys_type_contains_ref(inner)) {
                        char tbuf[128];
                        vss_sys_type_to_string(inner, tbuf, sizeof(tbuf));
                        vss_type_diag_emit(&tc->diags, "E0601", expr->line, expr->column, "Send (no borrowed refs)", tbuf,
                                           "Type '%s' does not implement Send (or contains non-'static reference) for Mutex[T].", tbuf);
                        return tc->arena.t_error;
                    }
                    return vss_sys_type_mutex(&tc->arena, inner);
                }
                if (strcmp(fn_name, "mutex_get") == 0 || strcmp(fn_name, "mutex_set") == 0 || strcmp(fn_name, "mutex_add") == 0) {
                    size_t exp_argc = (strcmp(fn_name, "mutex_get") == 0) ? 1 : 2;
                    if (expr->as.call.count != exp_argc) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "%s(...) expects %zu argument(s).", fn_name, exp_argc);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *mt = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (mt->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (mt->kind == VSS_SYS_TYPE_REF && !mt->as.ref.is_mut) mt = mt->as.ref.inner;
                    if (mt->kind != VSS_SYS_TYPE_GENERIC_APP || mt->as.generic_app.base != tc->arena.t_mutex_base ||
                        mt->as.generic_app.arg_count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "view Mutex[T]", NULL,
                                           "%s(...) expects 'view Mutex[T]'.", fn_name);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *inner = mt->as.generic_app.args[0];
                    if (strcmp(fn_name, "mutex_get") == 0) {
                        if (!vss_sys_type_is_copy(inner)) {
                            vss_type_diag_emit(&tc->diags, "E0303", expr->line, expr->column, "Copy", NULL,
                                               "mutex_get requires Copy inner type.");
                            return tc->arena.t_error;
                        }
                        return inner;
                    }
                    VSS_SysType *vt = vss_sys_check_expr(tc, expr->as.call.args[1]);
                    if (vt->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (!vss_sys_type_unify(&tc->arena, inner, vt)) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, NULL, NULL,
                                           "Value type mismatch in %s(...).", fn_name);
                        return tc->arena.t_error;
                    }
                    if (strcmp(fn_name, "mutex_add") == 0) {
                        if (!vss_sys_type_is_numeric(inner)) {
                            char tbuf[128];
                            vss_sys_type_to_string(inner, tbuf, sizeof(tbuf));
                            vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "numeric", tbuf,
                                               "mutex_add requires numeric inner type, got '%s'.", tbuf);
                            return tc->arena.t_error;
                        }
                        return inner;
                    }
                    return tc->arena.t_unit;
                }
                if (strcmp(fn_name, "channel_new_i64") == 0 || strcmp(fn_name, "channel_new_text") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "%s(cap) expects 1 argument.", fn_name);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *ct = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (ct->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (!vss_sys_type_is_integer(ct)) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "i64", NULL,
                                           "Channel capacity must be an integer.");
                        return tc->arena.t_error;
                    }
                    VSS_SysType *elem = (strcmp(fn_name, "channel_new_text") == 0) ? tc->arena.t_text : tc->arena.t_i64;
                    return vss_sys_type_channel(&tc->arena, elem);
                }
                if (strcmp(fn_name, "channel_send") == 0 || strcmp(fn_name, "channel_recv") == 0 || strcmp(fn_name, "channel_close") == 0) {
                    size_t exp_argc = (strcmp(fn_name, "channel_send") == 0) ? 2 : 1;
                    if (expr->as.call.count != exp_argc) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "%s(...) expects %zu argument(s).", fn_name, exp_argc);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *cht = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (cht->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (cht->kind == VSS_SYS_TYPE_REF && !cht->as.ref.is_mut) cht = cht->as.ref.inner;
                    if (cht->kind != VSS_SYS_TYPE_GENERIC_APP || cht->as.generic_app.base != tc->arena.t_channel_base ||
                        cht->as.generic_app.arg_count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "view Channel[T]", NULL,
                                           "%s(...) expects 'view Channel[T]'.", fn_name);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *elem = cht->as.generic_app.args[0];
                    if (strcmp(fn_name, "channel_send") == 0) {
                        VSS_SysType *vt = vss_sys_check_expr(tc, expr->as.call.args[1]);
                        if (vt->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                        if (!vss_sys_type_unify(&tc->arena, elem, vt)) {
                            vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, NULL, NULL,
                                               "Channel send value type mismatch.");
                            return tc->arena.t_error;
                        }
                        if (!vss_sys_type_is_send(elem)) {
                            vss_type_diag_emit(&tc->diags, "E0601", expr->line, expr->column, "Send", NULL,
                                               "Channel element type does not implement Send.");
                            return tc->arena.t_error;
                        }
                        return tc->arena.t_bool;
                    }
                    if (strcmp(fn_name, "channel_recv") == 0) return elem;
                    return tc->arena.t_unit;
                }
                if (strcmp(fn_name, "thread_spawn") == 0) {
                    if (expr->as.call.count != 2) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "thread_spawn(task_fn, arg) expects 2 arguments.");
                        return tc->arena.t_error;
                    }
                    VSS_SysType *fnt = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    VSS_SysType *argt = vss_sys_check_expr(tc, expr->as.call.args[1]);
                    if (fnt->kind == VSS_SYS_TYPE_ERROR || argt->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (fnt->kind != VSS_SYS_TYPE_FN || fnt->as.fn.param_count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "task(T) -> R", NULL,
                                           "thread_spawn expects a single-argument task.");
                        return tc->arena.t_error;
                    }
                    VSS_SysType *param_t = fnt->as.fn.params[0];
                    if (!vss_sys_type_unify(&tc->arena, param_t, argt)) {
                        char pbuf[128], abuf[128];
                        vss_sys_type_to_string(param_t, pbuf, sizeof(pbuf));
                        vss_sys_type_to_string(argt, abuf, sizeof(abuf));
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, pbuf, abuf,
                                           "thread_spawn argument has type '%s', expected '%s'.", abuf, pbuf);
                        return tc->arena.t_error;
                    }
                    if (!vss_sys_type_is_send(param_t) || vss_sys_type_contains_ref(param_t)) {
                        char tbuf[128];
                        vss_sys_type_to_string(param_t, tbuf, sizeof(tbuf));
                        vss_type_diag_emit(&tc->diags, "E0601", expr->line, expr->column, "Send (no borrowed refs)", tbuf,
                                           "Cannot transfer '%s' across thread boundary: type is !Send or contains non-'static reference.", tbuf);
                        return tc->arena.t_error;
                    }
                    VSS_SysType *ret_t = fnt->as.fn.ret;
                    if (!vss_sys_type_is_send(ret_t) || vss_sys_type_contains_ref(ret_t)) {
                        char tbuf[128];
                        vss_sys_type_to_string(ret_t, tbuf, sizeof(tbuf));
                        vss_type_diag_emit(&tc->diags, "E0601", expr->line, expr->column, "Send", tbuf,
                                           "Thread return type '%s' does not implement Send.", tbuf);
                        return tc->arena.t_error;
                    }
                    return vss_sys_type_join_handle(&tc->arena, ret_t);
                }
                if (strcmp(fn_name, "thread_join") == 0) {
                    if (expr->as.call.count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0206", expr->line, expr->column, NULL, NULL,
                                           "thread_join(handle) expects 1 argument.");
                        return tc->arena.t_error;
                    }
                    VSS_SysType *ht = vss_sys_check_expr(tc, expr->as.call.args[0]);
                    if (ht->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
                    if (ht->kind != VSS_SYS_TYPE_GENERIC_APP || ht->as.generic_app.base != tc->arena.t_join_handle_base ||
                        ht->as.generic_app.arg_count != 1) {
                        vss_type_diag_emit(&tc->diags, "E0201", expr->line, expr->column, "JoinHandle[T]", NULL,
                                           "thread_join expects a JoinHandle[T].");
                        return tc->arena.t_error;
                    }
                    return ht->as.generic_app.args[0];
                }
            }
            VSS_SysType *callee_t = vss_sys_check_expr(tc, expr->as.call.callee);
            size_t argc = expr->as.call.count;
            VSS_SysType **arg_t = argc > 0 ? (VSS_SysType **)malloc(argc * sizeof(VSS_SysType *)) : NULL;
            for (size_t i = 0; i < argc; i++) {
                arg_t[i] = vss_sys_check_expr(tc, expr->as.call.args[i]);
            }
            VSS_SysType *ret = vss_sys_check_call_types(tc, fn_name, callee_t, arg_t, argc, expr->line, expr->column);
            free(arg_t);
            return ret;
        }

        case VSS_EXPR_CAST: {
            VSS_SysType *inner = vss_sys_check_expr(tc, expr->as.cast.expr);
            VSS_SysType *target = vss_sys_resolve_type_name(tc, expr->as.cast.target_type, expr->line, expr->column);
            return vss_sys_check_cast(tc, inner, target, expr->line, expr->column);
        }

        case VSS_EXPR_TUPLE: {
            size_t cnt = expr->as.tuple.count;
            VSS_SysType **elems = cnt > 0 ? (VSS_SysType **)malloc(cnt * sizeof(VSS_SysType *)) : NULL;
            for (size_t i = 0; i < cnt; i++) {
                elems[i] = vss_sys_check_expr(tc, expr->as.tuple.elements[i]);
                if (elems[i]->kind == VSS_SYS_TYPE_ERROR) {
                    free(elems);
                    return tc->arena.t_error;
                }
            }
            VSS_SysType *tup = vss_sys_check_tuple(tc, elems, cnt, expr->line, expr->column);
            free(elems);
            return tup;
        }

        case VSS_EXPR_BORROW: {
            VSS_Expr *tgt = expr->as.borrow.target;
            if (!tgt || (tgt->kind != VSS_EXPR_NAME && tgt->kind != VSS_EXPR_FIELD_ACCESS &&
                         tgt->kind != VSS_EXPR_ITEM_ACCESS && tgt->kind != VSS_EXPR_DEREF)) {
                vss_type_diag_emit(&tc->diags, "E0310", expr->line, expr->column, NULL, NULL,
                                   "Cannot borrow a temporary or non-place expression.");
                return tc->arena.t_error;
            }
            VSS_SysType *inner_t = vss_sys_check_expr(tc, tgt);
            if (inner_t->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
            if (expr->as.borrow.is_mut) {
                /* Check base mutability for `edit` borrow. */
                if (!check_place_mutability(tc, tgt, "E0310", "E0310", "take 'edit' borrow on",
                                            expr->line, expr->column)) {
                    return tc->arena.t_error;
                }
            }
            return vss_sys_type_ref(&tc->arena, inner_t, expr->as.borrow.is_mut);
        }

        case VSS_EXPR_DEREF: {
            VSS_SysType *tgt_t = vss_sys_check_expr(tc, expr->as.deref.target);
            if (tgt_t->kind == VSS_SYS_TYPE_ERROR) return tc->arena.t_error;
            if (tgt_t->kind != VSS_SYS_TYPE_REF) {
                char abuf[128];
                vss_sys_type_to_string(tgt_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0203", expr->line, expr->column, "view/edit reference", abuf,
                                   "Cannot dereference non-reference type '%s'.", abuf);
                return tc->arena.t_error;
            }
            return tgt_t->as.ref.inner;
        }

        default:
            vss_type_diag_emit(&tc->diags, "E0200", expr->line, expr->column, NULL, NULL,
                               "Expression kind not yet supported in M3 Systems prototype.");
            return tc->arena.t_error;
    }
}

static bool check_block(VSS_SysTypeChecker *tc, VSS_Block block, bool new_scope) {
    bool ok = true;
    if (new_scope) vss_type_env_push_scope(&tc->env);
    for (size_t i = 0; i < block.count; i++) {
        if (!vss_sys_check_stmt(tc, block.statements[i])) ok = false;
    }
    if (new_scope) vss_type_env_pop_scope(&tc->env);
    return ok;
}

bool vss_sys_check_stmt(VSS_SysTypeChecker *tc, VSS_Stmt *stmt) {
    if (!stmt) return true;

    switch (stmt->kind) {
        case VSS_STMT_MAKE:
        case VSS_STMT_KEEP: {
            bool is_mut = (stmt->kind == VSS_STMT_MAKE);
            const char *name = is_mut ? stmt->as.make.name : stmt->as.keep.name;
            const char *type_name = is_mut ? stmt->as.make.type_name : stmt->as.keep.type_name;
            VSS_Expr *init = is_mut ? stmt->as.make.initializer : stmt->as.keep.initializer;

            if (!init) {
                vss_type_diag_emit(&tc->diags, "E0202", stmt->line, stmt->column, NULL, NULL,
                                   "Binding '%s' must be initialized.", name);
                return false;
            }
            VSS_SysType *init_t = vss_sys_check_expr(tc, init);
            VSS_SysType *final_t = init_t;

            if (type_name) {
                VSS_SysType *decl_t = vss_sys_resolve_type_name(tc, type_name, stmt->line, stmt->column);
                VSS_SysType *u = vss_sys_type_unify(&tc->arena, decl_t, init_t);
                if (!u) {
                    char ebuf[128], abuf[128];
                    vss_sys_type_to_string(decl_t, ebuf, sizeof(ebuf));
                    vss_sys_type_to_string(init_t, abuf, sizeof(abuf));
                    vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, ebuf, abuf,
                                       "Type mismatch in '%s': declared '%s', got '%s'.", name, ebuf, abuf);
                    return false;
                }
                final_t = u;
            } else {
                final_t = vss_sys_type_resolve_defaults(&tc->arena, init_t);
                if (final_t->kind == VSS_SYS_TYPE_ERROR) return false;
            }

            if (!vss_type_env_define(&tc->env, name, VSS_SYM_VAR, final_t, is_mut, stmt->line, stmt->column)) {
                vss_type_diag_emit(&tc->diags, "E0103", stmt->line, stmt->column, NULL, NULL,
                                   "Duplicate declaration of '%s' in the same scope.", name);
                return false;
            }
            return true;
        }

        case VSS_STMT_ASSIGN: {
            const VSS_SysSymbol *sym = vss_type_env_lookup(&tc->env, stmt->as.assign.name);
            if (!sym) {
                vss_type_diag_emit(&tc->diags, "E0102", stmt->line, stmt->column, NULL, NULL,
                                   "Undeclared variable '%s'. Use 'make' to declare mutable bindings.",
                                   stmt->as.assign.name);
                return false;
            }
            if (sym->kind != VSS_SYM_VAR || !sym->is_mutable) {
                vss_type_diag_emit(&tc->diags, "E0101", stmt->line, stmt->column, NULL, NULL,
                                   "Cannot assign to immutable binding '%s'.", stmt->as.assign.name);
                return false;
            }
            VSS_SysType *val_t = vss_sys_check_expr(tc, stmt->as.assign.value);
            if (!vss_sys_type_unify(&tc->arena, sym->type, val_t)) {
                char ebuf[128], abuf[128];
                vss_sys_type_to_string(sym->type, ebuf, sizeof(ebuf));
                vss_sys_type_to_string(val_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, ebuf, abuf,
                                   "Cannot assign value of type '%s' to '%s' of type '%s'.",
                                   abuf, stmt->as.assign.name, ebuf);
                return false;
            }
            return true;
        }

        case VSS_STMT_SAY: {
            VSS_SysType *t = vss_sys_check_expr(tc, stmt->as.say.expression);
            return t->kind != VSS_SYS_TYPE_ERROR;
        }

        case VSS_STMT_WHEN: {
            bool ok = true;
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                VSS_SysType *cond_t = vss_sys_check_expr(tc, stmt->as.when.branches[i].condition);
                if (cond_t->kind != VSS_SYS_TYPE_ERROR && cond_t->kind != VSS_SYS_TYPE_BOOL) {
                    char abuf[128];
                    vss_sys_type_to_string(cond_t, abuf, sizeof(abuf));
                    vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, "Bool", abuf,
                                       "Condition in 'when' must be 'Bool', got '%s'.", abuf);
                    ok = false;
                }
                if (!check_block(tc, stmt->as.when.branches[i].block, true)) ok = false;
            }
            if (stmt->as.when.otherwise_branch.count > 0) {
                if (!check_block(tc, stmt->as.when.otherwise_branch, true)) ok = false;
            }
            return ok;
        }

        case VSS_STMT_DURING: {
            VSS_SysType *cond_t = vss_sys_check_expr(tc, stmt->as.during.condition);
            bool ok = true;
            if (cond_t->kind != VSS_SYS_TYPE_ERROR && cond_t->kind != VSS_SYS_TYPE_BOOL) {
                char abuf[128];
                vss_sys_type_to_string(cond_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, "Bool", abuf,
                                   "Condition in 'during' must be 'Bool', got '%s'.", abuf);
                ok = false;
            }
            bool prev_loop = tc->in_loop;
            tc->in_loop = true;
            if (!check_block(tc, stmt->as.during.body, true)) ok = false;
            tc->in_loop = prev_loop;
            return ok;
        }

        case VSS_STMT_LEAVE:
        case VSS_STMT_SKIP:
            if (!tc->in_loop) {
                vss_type_diag_emit(&tc->diags, "E0208", stmt->line, stmt->column, NULL, NULL,
                                   "'%s' used outside of a loop.",
                                   stmt->kind == VSS_STMT_LEAVE ? "leave" : "skip");
                return false;
            }
            return true;

        case VSS_STMT_TASK: {
            size_t lt_mark = 0;
            size_t ltc = stmt->as.task.lifetime_param_count;
            uint32_t *lt_ids = ltc > 0 ? (uint32_t *)malloc(ltc * sizeof(uint32_t)) : NULL;
            for (size_t i = 0; i < ltc; i++) {
                lt_ids[i] = tc->next_region_id++;
            }
            if (ltc > 0) {
                vss_sys_checker_push_lifetimes(tc, (const char **)stmt->as.task.lifetime_params, lt_ids, ltc, &lt_mark);
            } else {
                lt_mark = tc->lifetime_count;
            }

            size_t wc = stmt->as.task.where_count;
            uint32_t *w_lhs = wc > 0 ? (uint32_t *)malloc(wc * sizeof(uint32_t)) : NULL;
            uint32_t *w_rhs = wc > 0 ? (uint32_t *)malloc(wc * sizeof(uint32_t)) : NULL;
            bool ok = true;
            for (size_t i = 0; i < wc; i++) {
                w_lhs[i] = vss_sys_checker_lookup_lifetime(tc, stmt->as.task.where_lhs[i]);
                w_rhs[i] = vss_sys_checker_lookup_lifetime(tc, stmt->as.task.where_rhs[i]);
                if (w_lhs[i] == 0) {
                    vss_type_diag_emit(&tc->diags, "E0322", stmt->line, stmt->column, NULL, stmt->as.task.where_lhs[i],
                                       "Undeclared lifetime '%s' in 'where' clause.", stmt->as.task.where_lhs[i]);
                    ok = false;
                }
                if (w_rhs[i] == 0) {
                    vss_type_diag_emit(&tc->diags, "E0322", stmt->line, stmt->column, NULL, stmt->as.task.where_rhs[i],
                                       "Undeclared lifetime '%s' in 'where' clause.", stmt->as.task.where_rhs[i]);
                    ok = false;
                }
            }

            size_t pc = stmt->as.task.param_count;
            VSS_SysType **ptypes = pc > 0 ? (VSS_SysType **)malloc(pc * sizeof(VSS_SysType *)) : NULL;
            for (size_t i = 0; i < pc; i++) {
                const char *pt_str = (stmt->as.task.param_types && stmt->as.task.param_types[i])
                                         ? stmt->as.task.param_types[i]
                                         : NULL;
                if (!pt_str) {
                    vss_type_diag_emit(&tc->diags, "E0205", stmt->line, stmt->column, NULL, NULL,
                                       "Parameter '%s' of task '%s' requires an explicit type annotation.",
                                       stmt->as.task.params[i], stmt->as.task.name);
                    ptypes[i] = tc->arena.t_error;
                    ok = false;
                } else {
                    ptypes[i] = vss_sys_resolve_type_name(tc, pt_str, stmt->line, stmt->column);
                    if (ptypes[i]->kind == VSS_SYS_TYPE_ERROR) ok = false;
                }
            }
            VSS_SysType *ret_t = stmt->as.task.return_type
                                     ? vss_sys_resolve_type_name(tc, stmt->as.task.return_type, stmt->line, stmt->column)
                                     : tc->arena.t_unit;
            if (ret_t->kind == VSS_SYS_TYPE_ERROR) ok = false;

            VSS_SysType *fn_t = vss_sys_type_fn(&tc->arena, ptypes, pc, ret_t);
            vss_sys_type_fn_set_lifetimes(&tc->arena, fn_t,
                                          (const char **)stmt->as.task.lifetime_params, lt_ids, ltc,
                                          w_lhs, w_rhs, wc);
            free(lt_ids);
            free(w_lhs);
            free(w_rhs);

            if (!vss_type_env_define(&tc->env, stmt->as.task.name, VSS_SYM_FN, fn_t, false, stmt->line, stmt->column)) {
                vss_type_diag_emit(&tc->diags, "E0103", stmt->line, stmt->column, NULL, NULL,
                                   "Duplicate task declaration '%s'.", stmt->as.task.name);
                ok = false;
            }

            vss_type_env_push_scope(&tc->env);
            for (size_t i = 0; i < pc; i++) {
                if (!vss_type_env_define(&tc->env, stmt->as.task.params[i], VSS_SYM_VAR, ptypes[i], false, stmt->line, stmt->column)) {
                    vss_type_diag_emit(&tc->diags, "E0103", stmt->line, stmt->column, NULL, NULL,
                                       "Duplicate parameter '%s' in task '%s'.", stmt->as.task.params[i], stmt->as.task.name);
                    ok = false;
                }
            }
            free(ptypes);

            VSS_SysType *prev_ret = tc->current_return_type;
            tc->current_return_type = ret_t;
            if (!check_block(tc, stmt->as.task.body, false)) ok = false;
            if (ret_t->kind != VSS_SYS_TYPE_UNIT && ret_t->kind != VSS_SYS_TYPE_ERROR &&
                !block_has_send(stmt->as.task.body)) {
                char rbuf[128];
                vss_sys_type_to_string(ret_t, rbuf, sizeof(rbuf));
                vss_type_diag_emit(&tc->diags, "E0207", stmt->line, stmt->column, rbuf, "Empty",
                                   "Task '%s' declares return type '%s' but does not send a value.",
                                   stmt->as.task.name, rbuf);
                ok = false;
            }
            tc->current_return_type = prev_ret;
            vss_type_env_pop_scope(&tc->env);
            vss_sys_checker_pop_lifetimes(tc, lt_mark);
            return ok;
        }

        case VSS_STMT_SEND: {
            VSS_SysType *ret_t = stmt->as.send.expression
                                     ? vss_sys_check_expr(tc, stmt->as.send.expression)
                                     : tc->arena.t_unit;
            if (!vss_sys_type_unify(&tc->arena, tc->current_return_type, ret_t)) {
                char ebuf[128], abuf[128];
                vss_sys_type_to_string(tc->current_return_type, ebuf, sizeof(ebuf));
                vss_sys_type_to_string(ret_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0207", stmt->line, stmt->column, ebuf, abuf,
                                   "Return type mismatch: expected '%s', got '%s'.", ebuf, abuf);
                return false;
            }
            return ret_t->kind != VSS_SYS_TYPE_ERROR;
        }

        case VSS_STMT_SHAPE: {
            size_t ltc = stmt->as.shape_decl.lifetime_param_count;
            VSS_SysType *shp = vss_sys_type_shape(&tc->arena, stmt->as.shape_decl.name,
                                                  (const char **)stmt->as.shape_decl.lifetime_params, ltc);
            size_t lt_mark = 0;
            uint32_t *lt_ids = ltc > 0 ? (uint32_t *)malloc(ltc * sizeof(uint32_t)) : NULL;
            for (size_t i = 0; i < ltc; i++) {
                lt_ids[i] = tc->next_region_id++;
            }
            if (ltc > 0) {
                vss_sys_checker_push_lifetimes(tc, (const char **)stmt->as.shape_decl.lifetime_params, lt_ids, ltc, &lt_mark);
            } else {
                lt_mark = tc->lifetime_count;
            }
            free(lt_ids);

            size_t fc = stmt->as.shape_decl.member_count;
            VSS_SysField *fields = fc > 0 ? (VSS_SysField *)malloc(fc * sizeof(VSS_SysField)) : NULL;
            size_t actual_fc = 0;
            bool ok = true;
            for (size_t i = 0; i < fc; i++) {
                VSS_Stmt *m = stmt->as.shape_decl.members[i];
                if (m && m->kind == VSS_STMT_FIELD) {
                    fields[actual_fc].name = m->as.field_decl.name;
                    fields[actual_fc].type = m->as.field_decl.type_name
                                                 ? vss_sys_resolve_type_name(tc, m->as.field_decl.type_name, m->line, m->column)
                                                 : tc->arena.t_error;
                    if (!m->as.field_decl.type_name) {
                        vss_type_diag_emit(&tc->diags, "E0205", m->line, m->column, NULL, NULL,
                                           "Shape field '%s' requires an explicit type.", m->as.field_decl.name);
                        ok = false;
                    } else if (fields[actual_fc].type->kind == VSS_SYS_TYPE_ERROR) {
                        ok = false;
                    }
                    actual_fc++;
                }
            }
            vss_sys_type_shape_set_fields(&tc->arena, shp, fields, actual_fc);
            free(fields);

            /* Check shape methods (including `task drop`) with Self bound */
            VSS_SysType *prev_self = tc->current_self_type;
            tc->current_self_type = shp;
            vss_type_env_push_scope(&tc->env);
            for (size_t i = 0; i < fc; i++) {
                VSS_Stmt *m = stmt->as.shape_decl.members[i];
                if (m && m->kind == VSS_STMT_TASK) {
                    if (strcmp(m->as.task.name, "drop") == 0) {
                        vss_sys_type_shape_set_has_drop(shp, true);
                    }
                    if (!vss_sys_check_stmt(tc, m)) ok = false;
                }
            }
            vss_type_env_pop_scope(&tc->env);
            tc->current_self_type = prev_self;
            vss_sys_checker_pop_lifetimes(tc, lt_mark);

            if (!vss_type_env_define(&tc->env, stmt->as.shape_decl.name, VSS_SYM_TYPE, shp, false, stmt->line, stmt->column)) {
                vss_type_diag_emit(&tc->diags, "E0103", stmt->line, stmt->column, NULL, NULL,
                                   "Duplicate type '%s'.", stmt->as.shape_decl.name);
                return false;
            }
            return ok;
        }

        case VSS_STMT_CHOICES: {
            VSS_SysType *ch = vss_sys_type_choices(&tc->arena, stmt->as.choices_decl.name, NULL, 0);
            size_t vc = stmt->as.choices_decl.member_count;
            VSS_SysVariant *vars = vc > 0 ? (VSS_SysVariant *)calloc(vc, sizeof(VSS_SysVariant)) : NULL;
            for (size_t i = 0; i < vc; i++) {
                vars[i].name = stmt->as.choices_decl.members[i];
            }
            vss_sys_type_choices_set_variants(&tc->arena, ch, vars, vc);
            free(vars);
            if (!vss_type_env_define(&tc->env, stmt->as.choices_decl.name, VSS_SYM_TYPE, ch, false, stmt->line, stmt->column)) {
                vss_type_diag_emit(&tc->diags, "E0103", stmt->line, stmt->column, NULL, NULL,
                                   "Duplicate type '%s'.", stmt->as.choices_decl.name);
                return false;
            }
            return true;
        }

        case VSS_STMT_EXPR: {
            if (stmt->as.expr_stmt.expression &&
                stmt->as.expr_stmt.expression->kind == VSS_EXPR_NAME &&
                strcmp(stmt->as.expr_stmt.expression->as.name, "profile") == 0) {
                return true;
            }
            VSS_SysType *t = vss_sys_check_expr(tc, stmt->as.expr_stmt.expression);
            return t->kind != VSS_SYS_TYPE_ERROR;
        }

        case VSS_STMT_DEREF_ASSIGN: {
            VSS_SysType *ref_t = vss_sys_check_expr(tc, stmt->as.deref_assign.target);
            VSS_SysType *val_t = vss_sys_check_expr(tc, stmt->as.deref_assign.value);
            if (ref_t->kind == VSS_SYS_TYPE_ERROR || val_t->kind == VSS_SYS_TYPE_ERROR) return false;
            if (ref_t->kind != VSS_SYS_TYPE_REF) {
                vss_type_diag_emit(&tc->diags, "E0203", stmt->line, stmt->column, "edit reference", NULL,
                                   "Cannot dereference-assign to non-reference type.");
                return false;
            }
            if (!ref_t->as.ref.is_mut) {
                vss_type_diag_emit(&tc->diags, "E0312", stmt->line, stmt->column, "edit", "view",
                                   "Cannot mutate through an immutable 'view' reference.");
                return false;
            }
            if (!vss_sys_type_unify(&tc->arena, ref_t->as.ref.inner, val_t)) {
                char ebuf[128], abuf[128];
                vss_sys_type_to_string(ref_t->as.ref.inner, ebuf, sizeof(ebuf));
                vss_sys_type_to_string(val_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, ebuf, abuf,
                                   "Type mismatch in deref assignment: expected '%s', got '%s'.", ebuf, abuf);
                return false;
            }
            return true;
        }

        case VSS_STMT_SET_FIELD: {
            if (!check_place_mutability(tc, stmt->as.set_field.map, "E0101", "E0312",
                                        "mutate field of", stmt->line, stmt->column)) {
                return false;
            }
            VSS_SysType *recv_t = vss_sys_check_expr(tc, stmt->as.set_field.map);
            VSS_SysType *val_t = vss_sys_check_expr(tc, stmt->as.set_field.value);
            if (recv_t->kind == VSS_SYS_TYPE_ERROR || val_t->kind == VSS_SYS_TYPE_ERROR) return false;
            if (recv_t->kind == VSS_SYS_TYPE_REF) {
                if (!recv_t->as.ref.is_mut) {
                    vss_type_diag_emit(&tc->diags, "E0312", stmt->line, stmt->column, "edit", "view",
                                       "Cannot mutate field through an immutable 'view' reference.");
                    return false;
                }
                recv_t = recv_t->as.ref.inner;
            }
            const char *fname = (stmt->as.set_field.field && stmt->as.set_field.field->kind == VSS_EXPR_STRING)
                                    ? stmt->as.set_field.field->as.string
                                    : NULL;
            VSS_SysType *field_t = ((recv_t->kind == VSS_SYS_TYPE_SHAPE || recv_t->kind == VSS_SYS_TYPE_GENERIC_APP) && fname)
                                       ? vss_sys_type_shape_field(&tc->arena, recv_t, fname)
                                       : NULL;
            if (!field_t) {
                vss_type_diag_emit(&tc->diags, "E0212", stmt->line, stmt->column, NULL, NULL,
                                   "Field '%s' not found on target shape.", fname ? fname : "<field>");
                return false;
            }
            if (!vss_sys_type_unify(&tc->arena, field_t, val_t)) {
                char ebuf[128], abuf[128];
                vss_sys_type_to_string(field_t, ebuf, sizeof(ebuf));
                vss_sys_type_to_string(val_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, ebuf, abuf,
                                   "Type mismatch in field assignment '%s': expected '%s', got '%s'.",
                                   fname, ebuf, abuf);
                return false;
            }
            return true;
        }

        case VSS_STMT_SET_ITEM: {
            if (!check_place_mutability(tc, stmt->as.set_item.list, "E0101", "E0312",
                                        "mutate element of", stmt->line, stmt->column)) {
                return false;
            }
            VSS_SysType *seq_t = vss_sys_check_expr(tc, stmt->as.set_item.list);
            VSS_SysType *idx_t = vss_sys_check_expr(tc, stmt->as.set_item.index);
            VSS_SysType *val_t = vss_sys_check_expr(tc, stmt->as.set_item.value);
            if (seq_t->kind == VSS_SYS_TYPE_ERROR || idx_t->kind == VSS_SYS_TYPE_ERROR ||
                val_t->kind == VSS_SYS_TYPE_ERROR) {
                return false;
            }
            if (seq_t->kind == VSS_SYS_TYPE_REF) {
                if (!seq_t->as.ref.is_mut) {
                    vss_type_diag_emit(&tc->diags, "E0312", stmt->line, stmt->column, "edit", "view",
                                       "Cannot mutate element through an immutable 'view' reference.");
                    return false;
                }
                seq_t = seq_t->as.ref.inner;
            }
            if (!vss_sys_type_is_integer(idx_t)) {
                char ibuf[128];
                vss_sys_type_to_string(idx_t, ibuf, sizeof(ibuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, "integer", ibuf,
                                   "Array/slice index must be an integer, got '%s'.", ibuf);
                return false;
            }
            VSS_SysType *elem_t = NULL;
            if (seq_t->kind == VSS_SYS_TYPE_ARRAY) {
                if (!check_static_array_bounds(tc, seq_t, stmt->as.set_item.index, stmt->line, stmt->column)) {
                    return false;
                }
                elem_t = seq_t->as.array.elem;
            } else if (seq_t->kind == VSS_SYS_TYPE_SLICE) {
                elem_t = seq_t->as.slice.elem;
            } else {
                char sbuf[128];
                vss_sys_type_to_string(seq_t, sbuf, sizeof(sbuf));
                vss_type_diag_emit(&tc->diags, "E0203", stmt->line, stmt->column, "array or slice", sbuf,
                                   "Cannot index-assign into type '%s'.", sbuf);
                return false;
            }
            if (!vss_sys_type_unify(&tc->arena, elem_t, val_t)) {
                char ebuf[128], abuf[128];
                vss_sys_type_to_string(elem_t, ebuf, sizeof(ebuf));
                vss_sys_type_to_string(val_t, abuf, sizeof(abuf));
                vss_type_diag_emit(&tc->diags, "E0201", stmt->line, stmt->column, ebuf, abuf,
                                   "Type mismatch in index assignment: expected '%s', got '%s'.", ebuf, abuf);
                return false;
            }
            return true;
        }

        default:
            return true;
    }
}

bool vss_sys_check_program(VSS_SysTypeChecker *tc, VSS_Block program) {
    bool ok = check_block(tc, program, false);
    return ok && !vss_type_diag_has_errors(&tc->diags);
}
