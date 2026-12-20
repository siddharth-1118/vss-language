#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "explorer.h"

/* Allocate and zero-initialize an expression node with optional explorer ID */
static VSS_Expr *alloc_expr(void) {
    VSS_Expr *expr = calloc(1, sizeof(VSS_Expr));
    if (expr) {
        expr->id = vss_explorer_next_ast_id();
        expr->token_id = -1;
        expr->token_start_id = -1;
        expr->token_end_id = -1;
    }
    return expr;
}

/* Allocate and zero-initialize a statement node with optional explorer ID */
static VSS_Stmt *alloc_stmt(void) {
    VSS_Stmt *stmt = calloc(1, sizeof(VSS_Stmt));
    if (stmt) {
        stmt->id = vss_explorer_next_ast_id();
        stmt->token_id = -1;
        stmt->token_start_id = -1;
        stmt->token_end_id = -1;
    }
    return stmt;
}

static void copy_expr_span(VSS_Expr *dst, int start_id, int end_id) {
    if (!dst) return;
    dst->token_id = start_id;
    dst->token_start_id = start_id;
    dst->token_end_id = end_id;
}

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

VSS_Expr *vss_expr_new_number(double value, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_NUMBER;
        expr->line = line;
        expr->column = column;
        expr->as.number = value;
    }
    return expr;
}

VSS_Expr *vss_expr_new_string(const char *value, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_STRING;
        expr->line = line;
        expr->column = column;
        expr->as.string = safe_strdup(value);
    }
    return expr;
}

VSS_Expr *vss_expr_new_bool(bool value, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_BOOL;
        expr->line = line;
        expr->column = column;
        expr->as.boolean = value;
    }
    return expr;
}

VSS_Expr *vss_expr_new_empty(int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_EMPTY;
        expr->line = line;
        expr->column = column;
    }
    return expr;
}

VSS_Expr *vss_expr_new_name(const char *name, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_NAME;
        expr->line = line;
        expr->column = column;
        expr->as.name = safe_strdup(name);
    }
    return expr;
}

VSS_Expr *vss_expr_new_binary(VSS_TokenType op, VSS_Expr *left, VSS_Expr *right, int line, int column) {
    if (left && right) {
        if (left->kind == VSS_EXPR_NUMBER && right->kind == VSS_EXPR_NUMBER) {
            double lval = left->as.number;
            double rval = right->as.number;
            double res = 0.0;
            bool is_comp = false;
            bool comp_res = false;
            
            switch (op) {
                case VSS_TOKEN_PLUS: res = lval + rval; break;
                case VSS_TOKEN_MINUS: res = lval - rval; break;
                case VSS_TOKEN_STAR: res = lval * rval; break;
                case VSS_TOKEN_SLASH: {
                    if (rval == 0.0) goto no_fold;
                    res = lval / rval;
                    break;
                }
                case VSS_TOKEN_PERCENT: {
                    if (rval == 0.0) goto no_fold;
                    res = fmod(lval, rval);
                    break;
                }
                case VSS_TOKEN_ABOVE: comp_res = lval > rval; is_comp = true; break;
                case VSS_TOKEN_BELOW: comp_res = lval < rval; is_comp = true; break;
                case VSS_TOKEN_AT_LEAST: comp_res = lval >= rval; is_comp = true; break;
                case VSS_TOKEN_AT_MOST: comp_res = lval <= rval; is_comp = true; break;
                case VSS_TOKEN_SAME_AS: comp_res = lval == rval; is_comp = true; break;
                case VSS_TOKEN_NOT_SAME_AS: comp_res = lval != rval; is_comp = true; break;
                default: goto no_fold;
            }
            int span_start = left->token_start_id;
            int span_end = right->token_end_id;
            vss_expr_free(left);
            vss_expr_free(right);
            VSS_Expr *folded = is_comp ? vss_expr_new_bool(comp_res, line, column)
                                       : vss_expr_new_number(res, line, column);
            copy_expr_span(folded, span_start, span_end);
            return folded;
        }
        
        if (left->kind == VSS_EXPR_STRING && right->kind == VSS_EXPR_STRING && op == VSS_TOKEN_PLUS) {
            int span_start = left->token_start_id;
            int span_end = right->token_end_id;
            char *lstr = left->as.string;
            char *rstr = right->as.string;
            char *joined = malloc(strlen(lstr) + strlen(rstr) + 1);
            strcpy(joined, lstr);
            strcat(joined, rstr);
            vss_expr_free(left);
            vss_expr_free(right);
            VSS_Expr *expr = vss_expr_new_string(joined, line, column);
            free(joined);
            copy_expr_span(expr, span_start, span_end);
            return expr;
        }
        
        if (left->kind == VSS_EXPR_BOOL && right->kind == VSS_EXPR_BOOL) {
            int span_start = left->token_start_id;
            int span_end = right->token_end_id;
            bool lval = left->as.boolean;
            bool rval = right->as.boolean;
            bool res = false;
            switch (op) {
                case VSS_TOKEN_AND: res = lval && rval; break;
                case VSS_TOKEN_OR: res = lval || rval; break;
                case VSS_TOKEN_SAME_AS: res = lval == rval; break;
                case VSS_TOKEN_NOT_SAME_AS: res = lval != rval; break;
                default: goto no_fold;
            }
            vss_expr_free(left);
            vss_expr_free(right);
            VSS_Expr *folded = vss_expr_new_bool(res, line, column);
            copy_expr_span(folded, span_start, span_end);
            return folded;
        }
    }
    
no_fold:;
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_BINARY;
        expr->line = line;
        expr->column = column;
        expr->as.binary.op = op;
        expr->as.binary.left = left;
        expr->as.binary.right = right;
    }
    return expr;
}

VSS_Expr *vss_expr_new_unary(VSS_TokenType op, VSS_Expr *operand, int line, int column) {
    if (operand) {
        if (op == VSS_TOKEN_MINUS && operand->kind == VSS_EXPR_NUMBER) {
            int span_start = operand->token_start_id;
            int span_end = operand->token_end_id;
            double val = -operand->as.number;
            vss_expr_free(operand);
            VSS_Expr *folded = vss_expr_new_number(val, line, column);
            copy_expr_span(folded, span_start, span_end);
            return folded;
        }
        if (op == VSS_TOKEN_NOT && operand->kind == VSS_EXPR_BOOL) {
            int span_start = operand->token_start_id;
            int span_end = operand->token_end_id;
            bool val = !operand->as.boolean;
            vss_expr_free(operand);
            VSS_Expr *folded = vss_expr_new_bool(val, line, column);
            copy_expr_span(folded, span_start, span_end);
            return folded;
        }
    }
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_UNARY;
        expr->line = line;
        expr->column = column;
        expr->as.unary.op = op;
        expr->as.unary.operand = operand;
    }
    return expr;
}

VSS_Expr *vss_expr_new_list(VSS_Expr **elements, size_t count, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_LIST;
        expr->line = line;
        expr->column = column;
        expr->as.list.elements = elements;
        expr->as.list.count = count;
    }
    return expr;
}

VSS_Expr *vss_expr_new_map(char **keys, VSS_Expr **values, size_t count, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_MAP;
        expr->line = line;
        expr->column = column;
        expr->as.map.keys = keys;
        expr->as.map.values = values;
        expr->as.map.count = count;
    }
    return expr;
}

VSS_Expr *vss_expr_new_item_access(VSS_Expr *list, VSS_Expr *index, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_ITEM_ACCESS;
        expr->line = line;
        expr->column = column;
        expr->as.item_access.list = list;
        expr->as.item_access.index = index;
    }
    return expr;
}

VSS_Expr *vss_expr_new_portion(VSS_Expr *sequence, VSS_Expr *start, VSS_Expr *stop, bool is_inclusive, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_PORTION;
        expr->line = line;
        expr->column = column;
        expr->as.portion.sequence = sequence;
        expr->as.portion.start = start;
        expr->as.portion.stop = stop;
        expr->as.portion.is_inclusive = is_inclusive;
    }
    return expr;
}

VSS_Expr *vss_expr_new_rear_access(VSS_Expr *sequence, VSS_Expr *offset, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_REAR_ACCESS;
        expr->line = line;
        expr->column = column;
        expr->as.rear_access.sequence = sequence;
        expr->as.rear_access.offset = offset;
    }
    return expr;
}

VSS_Expr *vss_expr_new_field_access(VSS_Expr *map, VSS_Expr *field, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_FIELD_ACCESS;
        expr->line = line;
        expr->column = column;
        expr->as.field_access.map = map;
        expr->as.field_access.field = field;
    }
    return expr;
}

VSS_Expr *vss_expr_new_call(VSS_Expr *callee, VSS_Expr **args, size_t count, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_CALL;
        expr->line = line;
        expr->column = column;
        expr->as.call.callee = callee;
        expr->as.call.args = args;
        expr->as.call.count = count;
    }
    return expr;
}

VSS_Expr *vss_expr_new_mine(int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_MINE;
        expr->line = line;
        expr->column = column;
    }
    return expr;
}

VSS_Expr *vss_expr_new_parent(int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_PARENT;
        expr->line = line;
        expr->column = column;
    }
    return expr;
}

VSS_Expr *vss_expr_new_struct_literal(const char *name, char **keys, VSS_Expr **values, size_t count, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_STRUCT_LITERAL;
        expr->line = line;
        expr->column = column;
        expr->as.struct_literal.name = safe_strdup(name);
        expr->as.struct_literal.keys = keys;
        expr->as.struct_literal.values = values;
        expr->as.struct_literal.count = count;
    }
    return expr;
}

VSS_Expr *vss_expr_new_closure(char **params, size_t param_count, VSS_Block body, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_CLOSURE;
        expr->line = line;
        expr->column = column;
        expr->as.closure.params = params;
        expr->as.closure.param_count = param_count;
        expr->as.closure.body = body;
    }
    return expr;
}

VSS_Expr *vss_expr_new_list_comp(VSS_Expr *expr_node, const char *var_name, VSS_Expr *collection, VSS_Expr *condition, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_LIST_COMP;
        expr->line = line;
        expr->column = column;
        expr->as.list_comp.expr = expr_node;
        expr->as.list_comp.var_name = safe_strdup(var_name);
        expr->as.list_comp.val_var = NULL;
        expr->as.list_comp.collection = collection;
        expr->as.list_comp.condition = condition;
    }
    return expr;
}

VSS_Expr *vss_expr_new_map_comp(VSS_Expr *key_expr, VSS_Expr *value_expr, const char *var_name, VSS_Expr *collection, VSS_Expr *condition, int line, int column) {
    VSS_Expr *expr = alloc_expr();
    if (expr) {
        expr->kind = VSS_EXPR_MAP_COMP;
        expr->line = line;
        expr->column = column;
        expr->as.map_comp.key_expr = key_expr;
        expr->as.map_comp.value_expr = value_expr;
        expr->as.map_comp.var_name = safe_strdup(var_name);
        expr->as.map_comp.val_var = NULL;
        expr->as.map_comp.collection = collection;
        expr->as.map_comp.condition = condition;
    }
    return expr;
}

void vss_expr_free(VSS_Expr *expr) {
    if (!expr) return;
    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
        case VSS_EXPR_BOOL:
        case VSS_EXPR_EMPTY:
            break;
        case VSS_EXPR_STRING:
            free(expr->as.string);
            break;
        case VSS_EXPR_NAME:
            free(expr->as.name);
            break;
        case VSS_EXPR_BINARY:
            vss_expr_free(expr->as.binary.left);
            vss_expr_free(expr->as.binary.right);
            break;
        case VSS_EXPR_UNARY:
            vss_expr_free(expr->as.unary.operand);
            break;
        case VSS_EXPR_LIST:
            for (size_t i = 0; i < expr->as.list.count; i++) {
                vss_expr_free(expr->as.list.elements[i]);
            }
            free(expr->as.list.elements);
            break;
        case VSS_EXPR_MAP:
            for (size_t i = 0; i < expr->as.map.count; i++) {
                free(expr->as.map.keys[i]);
                vss_expr_free(expr->as.map.values[i]);
            }
            free(expr->as.map.keys);
            free(expr->as.map.values);
            break;
        case VSS_EXPR_ITEM_ACCESS:
            vss_expr_free(expr->as.item_access.list);
            vss_expr_free(expr->as.item_access.index);
            break;
        case VSS_EXPR_PORTION:
            vss_expr_free(expr->as.portion.sequence);
            vss_expr_free(expr->as.portion.start);
            if (expr->as.portion.stop) {
                vss_expr_free(expr->as.portion.stop);
            }
            break;
        case VSS_EXPR_REAR_ACCESS:
            vss_expr_free(expr->as.rear_access.sequence);
            vss_expr_free(expr->as.rear_access.offset);
            break;
        case VSS_EXPR_FIELD_ACCESS:
            vss_expr_free(expr->as.field_access.map);
            vss_expr_free(expr->as.field_access.field);
            break;
        case VSS_EXPR_CALL:
            vss_expr_free(expr->as.call.callee);
            for (size_t i = 0; i < expr->as.call.count; i++) {
                vss_expr_free(expr->as.call.args[i]);
            }
            free(expr->as.call.args);
            break;
        case VSS_EXPR_MINE:
        case VSS_EXPR_PARENT:
            break;
        case VSS_EXPR_STRUCT_LITERAL:
            free(expr->as.struct_literal.name);
            for (size_t i = 0; i < expr->as.struct_literal.count; i++) {
                free(expr->as.struct_literal.keys[i]);
                vss_expr_free(expr->as.struct_literal.values[i]);
            }
            free(expr->as.struct_literal.keys);
            free(expr->as.struct_literal.values);
            break;
        case VSS_EXPR_CLOSURE:
            for (size_t i = 0; i < expr->as.closure.param_count; i++) {
                free(expr->as.closure.params[i]);
            }
            free(expr->as.closure.params);
            vss_block_free(expr->as.closure.body);
            break;
        case VSS_EXPR_LIST_COMP:
            vss_expr_free(expr->as.list_comp.expr);
            free(expr->as.list_comp.var_name);
            vss_expr_free(expr->as.list_comp.collection);
            if (expr->as.list_comp.condition) vss_expr_free(expr->as.list_comp.condition);
            break;
        case VSS_EXPR_MAP_COMP:
            vss_expr_free(expr->as.map_comp.key_expr);
            vss_expr_free(expr->as.map_comp.value_expr);
            free(expr->as.map_comp.var_name);
            vss_expr_free(expr->as.map_comp.collection);
            if (expr->as.map_comp.condition) vss_expr_free(expr->as.map_comp.condition);
            break;
        case VSS_EXPR_CAST:
            vss_expr_free(expr->as.cast.expr);
            free(expr->as.cast.target_type);
            break;
        case VSS_EXPR_TUPLE:
            for (size_t i = 0; i < expr->as.tuple.count; i++) {
                vss_expr_free(expr->as.tuple.elements[i]);
            }
            free(expr->as.tuple.elements);
            break;
        case VSS_EXPR_BORROW:
            vss_expr_free(expr->as.borrow.target);
            break;
        case VSS_EXPR_DEREF:
            vss_expr_free(expr->as.deref.target);
            break;
    }
    free(expr);
}

VSS_Expr *vss_expr_new_cast(VSS_Expr *expr, const char *target_type, int line, int column) {
    VSS_Expr *e = alloc_expr();
    if (e) {
        e->kind = VSS_EXPR_CAST;
        e->line = line;
        e->column = column;
        e->as.cast.expr = expr;
        e->as.cast.target_type = safe_strdup(target_type);
    } else {
        vss_expr_free(expr);
    }
    return e;
}

VSS_Expr *vss_expr_new_tuple(VSS_Expr **elements, size_t count, int line, int column) {
    VSS_Expr *e = alloc_expr();
    if (e) {
        e->kind = VSS_EXPR_TUPLE;
        e->line = line;
        e->column = column;
        e->as.tuple.elements = elements;
        e->as.tuple.count = count;
    } else {
        for (size_t i = 0; i < count; i++) {
            vss_expr_free(elements[i]);
        }
        free(elements);
    }
    return e;
}

VSS_Expr *vss_expr_new_borrow(bool is_mut, VSS_Expr *target, int line, int column) {
    VSS_Expr *e = alloc_expr();
    if (e) {
        e->kind = VSS_EXPR_BORROW;
        e->line = line;
        e->column = column;
        e->as.borrow.is_mut = is_mut;
        e->as.borrow.target = target;
    } else {
        vss_expr_free(target);
    }
    return e;
}

VSS_Expr *vss_expr_new_deref(VSS_Expr *target, int line, int column) {
    VSS_Expr *e = alloc_expr();
    if (e) {
        e->kind = VSS_EXPR_DEREF;
        e->line = line;
        e->column = column;
        e->as.deref.target = target;
    } else {
        vss_expr_free(target);
    }
    return e;
}

VSS_Stmt *vss_stmt_new_make(const char *name, const char *type_name, VSS_Expr *initializer, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_MAKE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.make.name = safe_strdup(name);
        stmt->as.make.type_name = safe_strdup(type_name);
        stmt->as.make.initializer = initializer;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_keep(const char *name, const char *type_name, VSS_Expr *initializer, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_KEEP;
        stmt->line = line;
        stmt->column = column;
        stmt->as.keep.name = safe_strdup(name);
        stmt->as.keep.type_name = safe_strdup(type_name);
        stmt->as.keep.initializer = initializer;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_assign(const char *name, VSS_Expr *value, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_ASSIGN;
        stmt->line = line;
        stmt->column = column;
        stmt->as.assign.name = safe_strdup(name);
        stmt->as.assign.value = value;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_say(VSS_Expr *expression, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SAY;
        stmt->line = line;
        stmt->column = column;
        stmt->as.say.expression = expression;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_when(VSS_WhenBranch *branches, size_t branch_count, VSS_Block otherwise_branch, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_WHEN;
        stmt->line = line;
        stmt->column = column;
        stmt->as.when.branches = branches;
        stmt->as.when.branch_count = branch_count;
        stmt->as.when.otherwise_branch = otherwise_branch;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_repeat_count(VSS_Expr *count_expr, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_REPEAT_COUNT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.repeat_count.count_expr = count_expr;
        stmt->as.repeat_count.body = body;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_repeat_range(const char *var_name, VSS_Expr *start, VSS_Expr *end, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_REPEAT_RANGE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.repeat_range.var_name = safe_strdup(var_name);
        stmt->as.repeat_range.start = start;
        stmt->as.repeat_range.end = end;
        stmt->as.repeat_range.body = body;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_repeat_each(const char *var_name, VSS_Expr *collection, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_REPEAT_EACH;
        stmt->line = line;
        stmt->column = column;
        stmt->as.repeat_each.var_name = safe_strdup(var_name);
        stmt->as.repeat_each.val_var = NULL;
        stmt->as.repeat_each.collection = collection;
        stmt->as.repeat_each.body = body;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_during(VSS_Expr *condition, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_DURING;
        stmt->line = line;
        stmt->column = column;
        stmt->as.during.condition = condition;
        stmt->as.during.body = body;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_leave(int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_LEAVE;
        stmt->line = line;
        stmt->column = column;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_skip(int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SKIP;
        stmt->line = line;
        stmt->column = column;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_task(const char *name, char **params, VSS_Expr **defaults, size_t param_count, size_t min_param_count, bool has_gather, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_TASK;
        stmt->line = line;
        stmt->column = column;
        stmt->as.task.name = safe_strdup(name);
        stmt->as.task.params = params;
        stmt->as.task.param_types = NULL;
        stmt->as.task.return_type = NULL;
        stmt->as.task.lifetime_params = NULL;
        stmt->as.task.lifetime_param_count = 0;
        stmt->as.task.where_lhs = NULL;
        stmt->as.task.where_rhs = NULL;
        stmt->as.task.where_count = 0;
        stmt->as.task.defaults = defaults;
        stmt->as.task.param_count = param_count;
        stmt->as.task.min_param_count = min_param_count;
        stmt->as.task.has_gather = has_gather;
        stmt->as.task.body = body;
        stmt->as.task.is_coroutine = false;
        stmt->as.task.is_async = false;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_send(VSS_Expr *expression, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SEND;
        stmt->line = line;
        stmt->column = column;
        stmt->as.send.expression = expression;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_grab_aliased(const char *module_name, const char *alias, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_GRAB;
        stmt->line = line;
        stmt->column = column;
        stmt->as.grab.module_name = safe_strdup(module_name);
        stmt->as.grab.alias = (alias && alias[0] != '\0') ? safe_strdup(alias) : NULL;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_grab(const char *module_name, int line, int column) {
    return vss_stmt_new_grab_aliased(module_name, NULL, line, column);
}

VSS_Stmt *vss_stmt_new_attempt_clauses(VSS_Block try_body, VSS_RescueClause *rescues, size_t rescue_count, VSS_Block always_body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_ATTEMPT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.attempt.try_body = try_body;
        stmt->as.attempt.rescues = rescues;
        stmt->as.attempt.rescue_count = rescue_count;
        stmt->as.attempt.always_body = always_body;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_attempt_full(VSS_Block try_body, const char *error_type, const char *problem_var, VSS_Block rescue_body, VSS_Block always_body, int line, int column) {
    VSS_RescueClause *clauses = NULL;
    size_t count = 0;
    if (problem_var != NULL) {
        clauses = malloc(sizeof(VSS_RescueClause));
        if (clauses) {
            clauses[0].error_type = error_type ? safe_strdup(error_type) : NULL;
            clauses[0].problem_var = safe_strdup(problem_var);
            clauses[0].body = rescue_body;
            count = 1;
        }
    }
    return vss_stmt_new_attempt_clauses(try_body, clauses, count, always_body, line, column);
}

VSS_Stmt *vss_stmt_new_attempt(VSS_Block try_body, const char *problem_var, VSS_Block rescue_body, int line, int column) {
    VSS_Block empty_always = {NULL, 0};
    return vss_stmt_new_attempt_full(try_body, NULL, problem_var, rescue_body, empty_always, line, column);
}

VSS_Stmt *vss_stmt_new_raise(VSS_Expr *expression, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_RAISE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.raise_stmt.expression = expression;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_choose(VSS_Expr *expr, VSS_ChooseCase *cases, size_t case_count, VSS_Block otherwise_branch, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_CHOOSE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.choose.expr = expr;
        stmt->as.choose.cases = cases;
        stmt->as.choose.case_count = case_count;
        stmt->as.choose.otherwise_branch = otherwise_branch;
    }
    return stmt;
}

static VSS_MatchPattern *alloc_pattern(VSS_MatchPatternKind kind, int line, int column) {
    VSS_MatchPattern *p = calloc(1, sizeof(VSS_MatchPattern));
    if (p) {
        p->kind = kind;
        p->line = line;
        p->column = column;
    }
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_wildcard(int line, int column) {
    return alloc_pattern(VSS_PAT_WILDCARD, line, column);
}

VSS_MatchPattern *vss_match_pattern_new_expr(VSS_Expr *expr, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_EXPR, line, column);
    if (p) p->as.expr_pat.expr = expr;
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_bind(const char *name, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_BIND, line, column);
    if (p) p->as.bind_pat.name = safe_strdup(name);
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_type(const char *bind_name, const char *type_name, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_TYPE, line, column);
    if (p) {
        p->as.type_pat.bind_name = bind_name ? safe_strdup(bind_name) : NULL;
        p->as.type_pat.type_name = safe_strdup(type_name);
    }
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_range(VSS_Expr *start, VSS_Expr *end, bool is_inclusive, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_RANGE, line, column);
    if (p) {
        p->as.range_pat.start = start;
        p->as.range_pat.end = end;
        p->as.range_pat.is_inclusive = is_inclusive;
    }
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_list(VSS_MatchPattern **elements, size_t count, bool has_gather, size_t gather_index, const char *gather_name, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_LIST, line, column);
    if (p) {
        p->as.list_pat.elements = elements;
        p->as.list_pat.count = count;
        p->as.list_pat.has_gather = has_gather;
        p->as.list_pat.gather_index = gather_index;
        p->as.list_pat.gather_name = gather_name ? safe_strdup(gather_name) : NULL;
    }
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_map(char **keys, VSS_MatchPattern **values, size_t count, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_MAP, line, column);
    if (p) {
        p->as.map_pat.keys = keys;
        p->as.map_pat.values = values;
        p->as.map_pat.count = count;
    }
    return p;
}

VSS_MatchPattern *vss_match_pattern_new_or(VSS_MatchPattern **alternatives, size_t count, int line, int column) {
    VSS_MatchPattern *p = alloc_pattern(VSS_PAT_OR, line, column);
    if (p) {
        p->as.or_pat.alternatives = alternatives;
        p->as.or_pat.count = count;
    }
    return p;
}

void vss_match_pattern_free(VSS_MatchPattern *pattern) {
    if (!pattern) return;
    switch (pattern->kind) {
        case VSS_PAT_WILDCARD:
            break;
        case VSS_PAT_EXPR:
            vss_expr_free(pattern->as.expr_pat.expr);
            break;
        case VSS_PAT_BIND:
            free(pattern->as.bind_pat.name);
            break;
        case VSS_PAT_TYPE:
            if (pattern->as.type_pat.bind_name) free(pattern->as.type_pat.bind_name);
            free(pattern->as.type_pat.type_name);
            break;
        case VSS_PAT_RANGE:
            vss_expr_free(pattern->as.range_pat.start);
            vss_expr_free(pattern->as.range_pat.end);
            break;
        case VSS_PAT_LIST:
            for (size_t i = 0; i < pattern->as.list_pat.count; i++) {
                vss_match_pattern_free(pattern->as.list_pat.elements[i]);
            }
            free(pattern->as.list_pat.elements);
            if (pattern->as.list_pat.gather_name) free(pattern->as.list_pat.gather_name);
            break;
        case VSS_PAT_MAP:
            for (size_t i = 0; i < pattern->as.map_pat.count; i++) {
                free(pattern->as.map_pat.keys[i]);
                vss_match_pattern_free(pattern->as.map_pat.values[i]);
            }
            free(pattern->as.map_pat.keys);
            free(pattern->as.map_pat.values);
            break;
        case VSS_PAT_OR:
            for (size_t i = 0; i < pattern->as.or_pat.count; i++) {
                vss_match_pattern_free(pattern->as.or_pat.alternatives[i]);
            }
            free(pattern->as.or_pat.alternatives);
            break;
    }
    free(pattern);
}

static void add_pattern_binding(VSS_PatternBindings *out, const char *name, const char *type_name) {
    if (!out || !name || strcmp(name, "_") == 0) return;
    for (size_t i = 0; i < out->count; i++) {
        if (strcmp(out->names[i], name) == 0) {
            return;
        }
    }
    if (out->count >= out->capacity) {
        size_t new_cap = out->capacity == 0 ? 8 : out->capacity * 2;
        out->names = realloc(out->names, sizeof(char *) * new_cap);
        out->types = realloc(out->types, sizeof(char *) * new_cap);
        out->capacity = new_cap;
    }
    out->names[out->count] = safe_strdup(name);
    out->types[out->count] = safe_strdup(type_name ? type_name : "any");
    out->count++;
}

void vss_match_pattern_collect_bindings(const VSS_MatchPattern *pattern, VSS_PatternBindings *out) {
    if (!pattern || !out) return;
    switch (pattern->kind) {
        case VSS_PAT_WILDCARD:
        case VSS_PAT_EXPR:
        case VSS_PAT_RANGE:
            break;
        case VSS_PAT_BIND:
            add_pattern_binding(out, pattern->as.bind_pat.name, "any");
            break;
        case VSS_PAT_TYPE:
            if (pattern->as.type_pat.bind_name) {
                add_pattern_binding(out, pattern->as.type_pat.bind_name, pattern->as.type_pat.type_name);
            }
            break;
        case VSS_PAT_LIST:
            for (size_t i = 0; i < pattern->as.list_pat.count; i++) {
                vss_match_pattern_collect_bindings(pattern->as.list_pat.elements[i], out);
            }
            if (pattern->as.list_pat.has_gather && pattern->as.list_pat.gather_name) {
                add_pattern_binding(out, pattern->as.list_pat.gather_name, "list");
            }
            break;
        case VSS_PAT_MAP:
            for (size_t i = 0; i < pattern->as.map_pat.count; i++) {
                vss_match_pattern_collect_bindings(pattern->as.map_pat.values[i], out);
            }
            break;
        case VSS_PAT_OR:
            for (size_t i = 0; i < pattern->as.or_pat.count; i++) {
                vss_match_pattern_collect_bindings(pattern->as.or_pat.alternatives[i], out);
            }
            break;
    }
}

void vss_pattern_bindings_free(VSS_PatternBindings *bindings) {
    if (!bindings) return;
    for (size_t i = 0; i < bindings->count; i++) {
        free(bindings->names[i]);
        free(bindings->types[i]);
    }
    free(bindings->names);
    free(bindings->types);
    bindings->names = NULL;
    bindings->types = NULL;
    bindings->count = 0;
    bindings->capacity = 0;
}

VSS_Stmt *vss_stmt_new_match(VSS_Expr *expr, VSS_MatchArm *arms, size_t arm_count, VSS_Block otherwise_branch, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_MATCH;
        stmt->line = line;
        stmt->column = column;
        stmt->as.match_stmt.expr = expr;
        stmt->as.match_stmt.arms = arms;
        stmt->as.match_stmt.arm_count = arm_count;
        stmt->as.match_stmt.otherwise_branch = otherwise_branch;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_put(VSS_Expr *value, VSS_Expr *list, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_PUT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.put.value = value;
        stmt->as.put.list = list;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_set_field(VSS_Expr *map, VSS_Expr *field, VSS_Expr *value, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SET_FIELD;
        stmt->line = line;
        stmt->column = column;
        stmt->as.set_field.map = map;
        stmt->as.set_field.field = field;
        stmt->as.set_field.value = value;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_set_item(VSS_Expr *list, VSS_Expr *index, VSS_Expr *value, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SET_ITEM;
        stmt->line = line;
        stmt->column = column;
        stmt->as.set_item.list = list;
        stmt->as.set_item.index = index;
        stmt->as.set_item.value = value;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_hi_htmvss(int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_HI_HTMVSS;
        stmt->line = line;
        stmt->column = column;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_bye_htmvss(int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_BYE_HTMVSS;
        stmt->line = line;
        stmt->column = column;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_expr(VSS_Expr *expression, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_EXPR;
        stmt->line = line;
        stmt->column = column;
        stmt->as.expr_stmt.expression = expression;
    }
    return stmt;
}

void vss_block_free(VSS_Block block) {
    if (block.statements) {
        for (size_t i = 0; i < block.count; i++) {
            vss_stmt_free(block.statements[i]);
        }
        free(block.statements);
    }
}

void vss_stmt_free(VSS_Stmt *stmt) {
    if (!stmt) return;
    switch (stmt->kind) {
        case VSS_STMT_MAKE:
            free(stmt->as.make.name);
            if (stmt->as.make.type_name) free(stmt->as.make.type_name);
            vss_expr_free(stmt->as.make.initializer);
            break;
        case VSS_STMT_KEEP:
            free(stmt->as.keep.name);
            if (stmt->as.keep.type_name) free(stmt->as.keep.type_name);
            vss_expr_free(stmt->as.keep.initializer);
            break;
        case VSS_STMT_ASSIGN:
            free(stmt->as.assign.name);
            vss_expr_free(stmt->as.assign.value);
            break;
        case VSS_STMT_SAY:
            vss_expr_free(stmt->as.say.expression);
            break;
        case VSS_STMT_WHEN:
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                vss_expr_free(stmt->as.when.branches[i].condition);
                vss_block_free(stmt->as.when.branches[i].block);
            }
            free(stmt->as.when.branches);
            vss_block_free(stmt->as.when.otherwise_branch);
            break;
        case VSS_STMT_REPEAT_COUNT:
            vss_expr_free(stmt->as.repeat_count.count_expr);
            vss_block_free(stmt->as.repeat_count.body);
            break;
        case VSS_STMT_REPEAT_RANGE:
            free(stmt->as.repeat_range.var_name);
            vss_expr_free(stmt->as.repeat_range.start);
            vss_expr_free(stmt->as.repeat_range.end);
            vss_block_free(stmt->as.repeat_range.body);
            break;
        case VSS_STMT_REPEAT_EACH:
            free(stmt->as.repeat_each.var_name);
            vss_expr_free(stmt->as.repeat_each.collection);
            vss_block_free(stmt->as.repeat_each.body);
            break;
        case VSS_STMT_DURING:
            vss_expr_free(stmt->as.during.condition);
            vss_block_free(stmt->as.during.body);
            break;
        case VSS_STMT_LEAVE:
        case VSS_STMT_SKIP:
            break;
        case VSS_STMT_TASK:
            free(stmt->as.task.name);
            for (size_t i = 0; i < stmt->as.task.param_count; i++) {
                free(stmt->as.task.params[i]);
                if (stmt->as.task.param_types && stmt->as.task.param_types[i]) {
                    free(stmt->as.task.param_types[i]);
                }
                if (stmt->as.task.defaults && stmt->as.task.defaults[i]) {
                    vss_expr_free(stmt->as.task.defaults[i]);
                }
            }
            free(stmt->as.task.params);
            if (stmt->as.task.param_types) free(stmt->as.task.param_types);
            if (stmt->as.task.return_type) free(stmt->as.task.return_type);
            if (stmt->as.task.lifetime_params) {
                for (size_t i = 0; i < stmt->as.task.lifetime_param_count; i++) {
                    free(stmt->as.task.lifetime_params[i]);
                }
                free(stmt->as.task.lifetime_params);
            }
            if (stmt->as.task.where_lhs) {
                for (size_t i = 0; i < stmt->as.task.where_count; i++) {
                    free(stmt->as.task.where_lhs[i]);
                }
                free(stmt->as.task.where_lhs);
            }
            if (stmt->as.task.where_rhs) {
                for (size_t i = 0; i < stmt->as.task.where_count; i++) {
                    free(stmt->as.task.where_rhs[i]);
                }
                free(stmt->as.task.where_rhs);
            }
            if (stmt->as.task.defaults) free(stmt->as.task.defaults);
            vss_block_free(stmt->as.task.body);
            break;
        case VSS_STMT_SEND:
            vss_expr_free(stmt->as.send.expression);
            break;
        case VSS_STMT_GRAB:
            free(stmt->as.grab.module_name);
            free(stmt->as.grab.alias);
            break;
        case VSS_STMT_ATTEMPT:
            vss_block_free(stmt->as.attempt.try_body);
            for (size_t i = 0; i < stmt->as.attempt.rescue_count; i++) {
                free(stmt->as.attempt.rescues[i].error_type);
                free(stmt->as.attempt.rescues[i].problem_var);
                vss_block_free(stmt->as.attempt.rescues[i].body);
            }
            free(stmt->as.attempt.rescues);
            vss_block_free(stmt->as.attempt.always_body);
            break;
        case VSS_STMT_RAISE:
            vss_expr_free(stmt->as.raise_stmt.expression);
            break;
        case VSS_STMT_CHOOSE:
            vss_expr_free(stmt->as.choose.expr);
            for (size_t i = 0; i < stmt->as.choose.case_count; i++) {
                vss_expr_free(stmt->as.choose.cases[i].expr);
                vss_block_free(stmt->as.choose.cases[i].block);
            }
            free(stmt->as.choose.cases);
            vss_block_free(stmt->as.choose.otherwise_branch);
            break;
        case VSS_STMT_MATCH:
            vss_expr_free(stmt->as.match_stmt.expr);
            for (size_t i = 0; i < stmt->as.match_stmt.arm_count; i++) {
                vss_match_pattern_free(stmt->as.match_stmt.arms[i].pattern);
                if (stmt->as.match_stmt.arms[i].guard) {
                    vss_expr_free(stmt->as.match_stmt.arms[i].guard);
                }
                vss_block_free(stmt->as.match_stmt.arms[i].block);
            }
            free(stmt->as.match_stmt.arms);
            vss_block_free(stmt->as.match_stmt.otherwise_branch);
            break;
        case VSS_STMT_PUT:
            vss_expr_free(stmt->as.put.value);
            vss_expr_free(stmt->as.put.list);
            break;
        case VSS_STMT_SET_FIELD:
            vss_expr_free(stmt->as.set_field.map);
            vss_expr_free(stmt->as.set_field.field);
            vss_expr_free(stmt->as.set_field.value);
            break;
        case VSS_STMT_SET_ITEM:
            vss_expr_free(stmt->as.set_item.list);
            vss_expr_free(stmt->as.set_item.index);
            vss_expr_free(stmt->as.set_item.value);
            break;
        case VSS_STMT_HI_HTMVSS:
        case VSS_STMT_BYE_HTMVSS:
            break;
        case VSS_STMT_EXPR:
            vss_expr_free(stmt->as.expr_stmt.expression);
            break;
        case VSS_STMT_OBJECT:
            free(stmt->as.object_decl.name);
            if (stmt->as.object_decl.parent_name) free(stmt->as.object_decl.parent_name);
            if (stmt->as.object_decl.interfaces) {
                for (size_t i = 0; i < stmt->as.object_decl.interface_count; i++) {
                    free(stmt->as.object_decl.interfaces[i]);
                }
                free(stmt->as.object_decl.interfaces);
            }
            if (stmt->as.object_decl.members) {
                for (size_t i = 0; i < stmt->as.object_decl.member_count; i++) {
                    vss_stmt_free(stmt->as.object_decl.members[i]);
                }
                free(stmt->as.object_decl.members);
            }
            break;
        case VSS_STMT_INTERFACE:
            free(stmt->as.interface_decl.name);
            if (stmt->as.interface_decl.task_decls) {
                for (size_t i = 0; i < stmt->as.interface_decl.task_count; i++) {
                    vss_stmt_free(stmt->as.interface_decl.task_decls[i]);
                }
                free(stmt->as.interface_decl.task_decls);
            }
            break;
        case VSS_STMT_CHOICES:
            free(stmt->as.choices_decl.name);
            if (stmt->as.choices_decl.members) {
                for (size_t i = 0; i < stmt->as.choices_decl.member_count; i++) {
                    free(stmt->as.choices_decl.members[i]);
                }
                free(stmt->as.choices_decl.members);
            }
            break;
        case VSS_STMT_SHAPE:
            free(stmt->as.shape_decl.name);
            if (stmt->as.shape_decl.lifetime_params) {
                for (size_t i = 0; i < stmt->as.shape_decl.lifetime_param_count; i++) {
                    free(stmt->as.shape_decl.lifetime_params[i]);
                }
                free(stmt->as.shape_decl.lifetime_params);
            }
            if (stmt->as.shape_decl.members) {
                for (size_t i = 0; i < stmt->as.shape_decl.member_count; i++) {
                    vss_stmt_free(stmt->as.shape_decl.members[i]);
                }
                free(stmt->as.shape_decl.members);
            }
            break;
        case VSS_STMT_FIELD:
            free(stmt->as.field_decl.name);
            if (stmt->as.field_decl.type_name) free(stmt->as.field_decl.type_name);
            if (stmt->as.field_decl.default_value) vss_expr_free(stmt->as.field_decl.default_value);
            break;
        case VSS_STMT_YIELD:
            if (stmt->as.yield_stmt.expression) vss_expr_free(stmt->as.yield_stmt.expression);
            break;
        case VSS_STMT_UNPACK:
            for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                free(stmt->as.unpack.names[i]);
            }
            free(stmt->as.unpack.names);
            vss_expr_free(stmt->as.unpack.initializer);
            break;
        case VSS_STMT_DEREF_ASSIGN:
            vss_expr_free(stmt->as.deref_assign.target);
            vss_expr_free(stmt->as.deref_assign.value);
            break;
        case VSS_STMT_EMIT:
            vss_expr_free(stmt->as.emit.key_expr);
            vss_expr_free(stmt->as.emit.val_expr);
            break;
        case VSS_STMT_CHECKPOINT:
            vss_expr_free(stmt->as.checkpoint.interval_expr);
            break;
        case VSS_STMT_STEP:
            free(stmt->as.step.name);
            free(stmt->as.step.out_var);
            vss_block_free(stmt->as.step.body);
            break;
        case VSS_STMT_RETRY:
            vss_expr_free(stmt->as.retry.max_attempts_expr);
            vss_expr_free(stmt->as.retry.delay_ms_expr);
            vss_block_free(stmt->as.retry.body);
            break;
    }
    free(stmt);
}

VSS_Stmt *vss_stmt_new_object(const char *name, const char *parent_name, char **interfaces, size_t interface_count, VSS_Stmt **members, size_t member_count, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_OBJECT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.object_decl.name = safe_strdup(name);
        stmt->as.object_decl.parent_name = safe_strdup(parent_name);
        stmt->as.object_decl.interfaces = interfaces;
        stmt->as.object_decl.interface_count = interface_count;
        stmt->as.object_decl.members = members;
        stmt->as.object_decl.member_count = member_count;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_interface(const char *name, VSS_Stmt **task_decls, size_t task_count, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_INTERFACE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.interface_decl.name = safe_strdup(name);
        stmt->as.interface_decl.task_decls = task_decls;
        stmt->as.interface_decl.task_count = task_count;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_choices(const char *name, char **members, size_t member_count, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_CHOICES;
        stmt->line = line;
        stmt->column = column;
        stmt->as.choices_decl.name = safe_strdup(name);
        stmt->as.choices_decl.members = members;
        stmt->as.choices_decl.member_count = member_count;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_shape(const char *name, VSS_Stmt **members, size_t member_count, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_SHAPE;
        stmt->line = line;
        stmt->column = column;
        stmt->as.shape_decl.name = safe_strdup(name);
        stmt->as.shape_decl.lifetime_params = NULL;
        stmt->as.shape_decl.lifetime_param_count = 0;
        stmt->as.shape_decl.members = members;
        stmt->as.shape_decl.member_count = member_count;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_field(const char *name, const char *type_name, VSS_Expr *default_value, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_FIELD;
        stmt->line = line;
        stmt->column = column;
        stmt->as.field_decl.name = safe_strdup(name);
        stmt->as.field_decl.type_name = safe_strdup(type_name);
        stmt->as.field_decl.default_value = default_value;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_yield(VSS_Expr *expression, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_YIELD;
        stmt->line = line;
        stmt->column = column;
        stmt->as.yield_stmt.expression = expression;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_unpack(char **names, size_t name_count, VSS_Expr *initializer, bool is_declaration, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_UNPACK;
        stmt->line = line;
        stmt->column = column;
        stmt->as.unpack.names = names;
        stmt->as.unpack.name_count = name_count;
        stmt->as.unpack.initializer = initializer;
        stmt->as.unpack.is_declaration = is_declaration;
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_deref_assign(VSS_Expr *target, VSS_Expr *value, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_DEREF_ASSIGN;
        stmt->line = line;
        stmt->column = column;
        stmt->as.deref_assign.target = target;
        stmt->as.deref_assign.value = value;
    } else {
        vss_expr_free(target);
        vss_expr_free(value);
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_emit(VSS_Expr *key_expr, VSS_Expr *val_expr, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_EMIT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.emit.key_expr = key_expr;
        stmt->as.emit.val_expr = val_expr;
    } else {
        vss_expr_free(key_expr);
        vss_expr_free(val_expr);
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_checkpoint(VSS_Expr *interval_expr, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_CHECKPOINT;
        stmt->line = line;
        stmt->column = column;
        stmt->as.checkpoint.interval_expr = interval_expr;
    } else {
        vss_expr_free(interval_expr);
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_step(const char *name, const char *out_var, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_STEP;
        stmt->line = line;
        stmt->column = column;
        stmt->as.step.name = name ? safe_strdup(name) : NULL;
        stmt->as.step.out_var = out_var ? safe_strdup(out_var) : NULL;
        stmt->as.step.body = body;
    } else {
        vss_block_free(body);
    }
    return stmt;
}

VSS_Stmt *vss_stmt_new_retry(VSS_Expr *max_attempts_expr, VSS_Expr *delay_ms_expr, VSS_Block body, int line, int column) {
    VSS_Stmt *stmt = alloc_stmt();
    if (stmt) {
        stmt->kind = VSS_STMT_RETRY;
        stmt->line = line;
        stmt->column = column;
        stmt->as.retry.max_attempts_expr = max_attempts_expr;
        stmt->as.retry.delay_ms_expr = delay_ms_expr;
        stmt->as.retry.body = body;
    } else {
        vss_expr_free(max_attempts_expr);
        vss_expr_free(delay_ms_expr);
        vss_block_free(body);
    }
    return stmt;
}
