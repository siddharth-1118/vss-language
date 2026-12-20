#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "interpreter.h"
#include "parser.h"
#include "lexer.h"
#include "platform.h"

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

static VSS_FlowResult flow_normal(void) {
    VSS_FlowResult res;
    res.type = VSS_FLOW_NORMAL;
    res.value = vss_value_new_empty();
    res.error_msg = NULL;
    res.line = 0;
    res.column = 0;
    return res;
}

static VSS_FlowResult flow_error(int line, int col, const char *format, ...) {
    VSS_FlowResult res;
    res.type = VSS_FLOW_ERROR;
    res.value = vss_value_new_empty();
    res.line = line;
    res.column = col;

    va_list args;
    va_start(args, format);
    // Determine size
    int len = vsnprintf(NULL, 0, format, args);
    va_end(args);

    res.error_msg = malloc(len + 1);
    va_start(args, format);
    vsnprintf(res.error_msg, len + 1, format, args);
    va_end(args);

    return res;
}

// Forward declarations of evaluation helpers
static VSS_FlowResult eval_expr(VSS_Expr *expr, VSS_Env *env, VSS_Value *out_val);
static bool match_pattern_eval(const VSS_MatchPattern *pat, VSS_Value target, VSS_Env *eval_env, VSS_Env *bind_env, VSS_FlowResult *out_err);

// Built-in Native Functions are registered from builtins.c


// Expression evaluation
static VSS_FlowResult eval_expr(VSS_Expr *expr, VSS_Env *env, VSS_Value *out_val) {
    if (!expr) {
        *out_val = vss_value_new_empty();
        return flow_normal();
    }

    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
            *out_val = vss_value_new_number(expr->as.number);
            return flow_normal();
        case VSS_EXPR_STRING:
            *out_val = vss_value_new_string(expr->as.string);
            return flow_normal();
        case VSS_EXPR_BOOL:
            *out_val = vss_value_new_bool(expr->as.boolean);
            return flow_normal();
        case VSS_EXPR_EMPTY:
            *out_val = vss_value_new_empty();
            return flow_normal();
        case VSS_EXPR_NAME: {
            if (!vss_env_get(env, expr->as.name, out_val)) {
                return flow_error(expr->line, expr->column, "Undefined variable '%s'.", expr->as.name);
            }
            return flow_normal();
        }
        case VSS_EXPR_UNARY: {
            VSS_Value operand;
            VSS_FlowResult res = eval_expr(expr->as.unary.operand, env, &operand);
            if (res.type != VSS_FLOW_NORMAL) return res;

            if (expr->as.unary.op == VSS_TOKEN_MINUS) {
                if (operand.type != VSS_VAL_NUMBER) {
                    vss_value_release(operand);
                    return flow_error(expr->line, expr->column, "Operand to '-' must be a number.");
                }
                *out_val = vss_value_new_number(-operand.as.number);
                vss_value_release(operand);
                return flow_normal();
            } else if (expr->as.unary.op == VSS_TOKEN_NOT) {
                *out_val = vss_value_new_bool(!vss_value_truthy(operand));
                vss_value_release(operand);
                return flow_normal();
            }
            vss_value_release(operand);
            return flow_error(expr->line, expr->column, "Unknown unary operator.");
        }
        case VSS_EXPR_BINARY: {
            // Short-circuit logical operators
            if (expr->as.binary.op == VSS_TOKEN_OR) {
                VSS_Value left;
                VSS_FlowResult res = eval_expr(expr->as.binary.left, env, &left);
                if (res.type != VSS_FLOW_NORMAL) return res;
                if (vss_value_truthy(left)) {
                    *out_val = left;
                    return flow_normal();
                }
                vss_value_release(left);
                return eval_expr(expr->as.binary.right, env, out_val);
            }
            if (expr->as.binary.op == VSS_TOKEN_AND) {
                VSS_Value left;
                VSS_FlowResult res = eval_expr(expr->as.binary.left, env, &left);
                if (res.type != VSS_FLOW_NORMAL) return res;
                if (!vss_value_truthy(left)) {
                    *out_val = left;
                    return flow_normal();
                }
                vss_value_release(left);
                return eval_expr(expr->as.binary.right, env, out_val);
            }

            VSS_Value left, right;
            VSS_FlowResult res = eval_expr(expr->as.binary.left, env, &left);
            if (res.type != VSS_FLOW_NORMAL) return res;
            res = eval_expr(expr->as.binary.right, env, &right);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(left);
                return res;
            }

            VSS_TokenType op = expr->as.binary.op;
            if (op == VSS_TOKEN_PLUS) {
                if (left.type == VSS_VAL_NUMBER && right.type == VSS_VAL_NUMBER) {
                    *out_val = vss_value_new_number(left.as.number + right.as.number);
                    vss_value_release(left); vss_value_release(right);
                    return flow_normal();
                } else if (left.type == VSS_VAL_STRING && right.type == VSS_VAL_STRING) {
                    char *joined = malloc(strlen(left.as.string->chars) + strlen(right.as.string->chars) + 1);
                    strcpy(joined, left.as.string->chars);
                    strcat(joined, right.as.string->chars);
                    *out_val = vss_value_new_string(joined);
                    free(joined);
                    vss_value_release(left); vss_value_release(right);
                    return flow_normal();
                } else {
                    vss_value_release(left); vss_value_release(right);
                    return flow_error(expr->line, expr->column, "Can only add numbers or join strings.");
                }
            }

            // Other arithmetic operators
            if (op == VSS_TOKEN_MINUS || op == VSS_TOKEN_STAR || op == VSS_TOKEN_SLASH || op == VSS_TOKEN_PERCENT) {
                if (left.type != VSS_VAL_NUMBER || right.type != VSS_VAL_NUMBER) {
                    vss_value_release(left); vss_value_release(right);
                    return flow_error(expr->line, expr->column, "Arithmetic operands must be numbers.");
                }
                double l = left.as.number;
                double r = right.as.number;
                vss_value_release(left); vss_value_release(right);

                if (op == VSS_TOKEN_MINUS) *out_val = vss_value_new_number(l - r);
                else if (op == VSS_TOKEN_STAR) *out_val = vss_value_new_number(l * r);
                else if (op == VSS_TOKEN_SLASH) {
                    if (r == 0.0) return flow_error(expr->line, expr->column, "Division by zero.");
                    *out_val = vss_value_new_number(l / r);
                } else {
                    if (r == 0.0) return flow_error(expr->line, expr->column, "Modulo by zero.");
                    // Standard C Modulo on doubles using fmod? Let's just cast to long long, or use standard double mod.
                    // Casting to long is standard for small % operators.
                    *out_val = vss_value_new_number((long long)l % (long long)r);
                }
                return flow_normal();
            }

            // Numeric comparisons
            if (op == VSS_TOKEN_ABOVE || op == VSS_TOKEN_BELOW || op == VSS_TOKEN_AT_LEAST || op == VSS_TOKEN_AT_MOST) {
                if (left.type != VSS_VAL_NUMBER || right.type != VSS_VAL_NUMBER) {
                    vss_value_release(left); vss_value_release(right);
                    return flow_error(expr->line, expr->column, "Comparison operands must be numbers.");
                }
                double l = left.as.number;
                double r = right.as.number;
                vss_value_release(left); vss_value_release(right);

                if (op == VSS_TOKEN_ABOVE) *out_val = vss_value_new_bool(l > r);
                else if (op == VSS_TOKEN_BELOW) *out_val = vss_value_new_bool(l < r);
                else if (op == VSS_TOKEN_AT_LEAST) *out_val = vss_value_new_bool(l >= r);
                else *out_val = vss_value_new_bool(l <= r);
                return flow_normal();
            }

            // Equality comparisons
            if (op == VSS_TOKEN_SAME_AS || op == VSS_TOKEN_NOT_SAME_AS) {
                bool same = vss_value_same_as(left, right);
                *out_val = vss_value_new_bool(op == VSS_TOKEN_SAME_AS ? same : !same);
                vss_value_release(left); vss_value_release(right);
                return flow_normal();
            }

            vss_value_release(left); vss_value_release(right);
            return flow_error(expr->line, expr->column, "Unknown binary operator.");
        }
        case VSS_EXPR_LIST: {
            VSS_Value list_val = vss_value_new_list();
            for (size_t i = 0; i < expr->as.list.count; i++) {
                VSS_Value elem;
                VSS_FlowResult res = eval_expr(expr->as.list.elements[i], env, &elem);
                if (res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(list_val);
                    return res;
                }
                // Append elem to list_val
                VSS_ValList *l = list_val.as.list;
                if (l->count >= l->capacity) {
                    l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
                    l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
                }
                l->items[l->count++] = elem; // Holds reference
            }
            *out_val = list_val;
            return flow_normal();
        }
        case VSS_EXPR_MAP: {
            VSS_Value map_val = vss_value_new_map();
            for (size_t i = 0; i < expr->as.map.count; i++) {
                VSS_Value entry_val;
                VSS_FlowResult res = eval_expr(expr->as.map.values[i], env, &entry_val);
                if (res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(map_val);
                    return res;
                }
                VSS_ValMap *m = map_val.as.map;
                if (m->count >= m->capacity) {
                    m->capacity = m->capacity == 0 ? 8 : m->capacity * 2;
                    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * m->capacity);
                }
                m->entries[m->count].key = safe_strdup(expr->as.map.keys[i]);
                m->entries[m->count].value = entry_val;
                m->count++;
            }
            *out_val = map_val;
            return flow_normal();
        }
        case VSS_EXPR_ITEM_ACCESS: {
            VSS_Value col;
            VSS_FlowResult res = eval_expr(expr->as.item_access.list, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (col.type != VSS_VAL_LIST && col.type != VSS_VAL_STRING && col.type != VSS_VAL_BUFFER) {
                vss_value_release(col);
                return flow_error(expr->line, expr->column, "Item access expects list, string, or buffer.");
            }
            VSS_Value idx;
            res = eval_expr(expr->as.item_access.index, env, &idx);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col);
                return res;
            }
            if (idx.type != VSS_VAL_NUMBER) {
                vss_value_release(col); vss_value_release(idx);
                return flow_error(expr->line, expr->column, "Index must be a number.");
            }
            long long index = (long long)idx.as.number;
            vss_value_release(idx);

            if (col.type == VSS_VAL_LIST) {
                VSS_ValList *l = col.as.list;
                long long eff_index = index < 0 ? (long long)l->count + index : index;
                if (eff_index < 0 || (size_t)eff_index >= l->count) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "List index out of range: got %lld but size is %zu.", index, l->count);
                }
                *out_val = l->items[eff_index];
                vss_value_retain(*out_val);
                vss_value_release(col);
                return flow_normal();
            } else if (col.type == VSS_VAL_BUFFER) {
                VSS_ValBuffer *b = col.as.buffer;
                if (b->is_secret) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Indexed read is not permitted on SecretBuffer.");
                }
                long long eff_index = index < 0 ? (long long)b->size + index : index;
                if (eff_index < 0 || (size_t)eff_index >= b->size) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Buffer index out of range: got %lld but size is %zu.", index, b->size);
                }
                *out_val = vss_value_new_number((double)b->data[eff_index]);
                vss_value_release(col);
                return flow_normal();
            } else {
                VSS_ValString *s = col.as.string;
                size_t len = s->chars ? strlen(s->chars) : 0;
                long long eff_index = index < 0 ? (long long)len + index : index;
                if (eff_index < 0 || (size_t)eff_index >= len) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "String index out of range: got %lld but length is %zu.", index, len);
                }
                char ch_buf[2] = { s->chars[eff_index], '\0' };
                *out_val = vss_value_new_string(ch_buf);
                vss_value_release(col);
                return flow_normal();
            }
        }
        case VSS_EXPR_REAR_ACCESS: {
            VSS_Value col;
            VSS_FlowResult res = eval_expr(expr->as.rear_access.sequence, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (col.type != VSS_VAL_LIST && col.type != VSS_VAL_STRING && col.type != VSS_VAL_BUFFER) {
                vss_value_release(col);
                return flow_error(expr->line, expr->column, "Rear access expects list, string, or buffer.");
            }
            VSS_Value off_val;
            res = eval_expr(expr->as.rear_access.offset, env, &off_val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col);
                return res;
            }
            if (off_val.type != VSS_VAL_NUMBER) {
                vss_value_release(col); vss_value_release(off_val);
                return flow_error(expr->line, expr->column, "Rear offset must be a number.");
            }
            long long offset = (long long)off_val.as.number;
            vss_value_release(off_val);
            if (offset <= 0) {
                vss_value_release(col);
                return flow_error(expr->line, expr->column, "Rear offset must be at least 1 (got %lld).", offset);
            }

            if (col.type == VSS_VAL_LIST) {
                VSS_ValList *l = col.as.list;
                if ((size_t)offset > l->count) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Rear offset %lld exceeds list size %zu.", offset, l->count);
                }
                size_t index = l->count - (size_t)offset;
                *out_val = l->items[index];
                vss_value_retain(*out_val);
                vss_value_release(col);
                return flow_normal();
            } else if (col.type == VSS_VAL_BUFFER) {
                VSS_ValBuffer *b = col.as.buffer;
                if (b->is_secret) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Rear access is not permitted on SecretBuffer.");
                }
                if ((size_t)offset > b->size) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Rear offset %lld exceeds buffer size %zu.", offset, b->size);
                }
                size_t index = b->size - (size_t)offset;
                *out_val = vss_value_new_number((double)b->data[index]);
                vss_value_release(col);
                return flow_normal();
            } else {
                VSS_ValString *s = col.as.string;
                size_t len = s->chars ? strlen(s->chars) : 0;
                if ((size_t)offset > len) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Rear offset %lld exceeds string length %zu.", offset, len);
                }
                size_t index = len - (size_t)offset;
                char ch_buf[2] = { s->chars[index], '\0' };
                *out_val = vss_value_new_string(ch_buf);
                vss_value_release(col);
                return flow_normal();
            }
        }
        case VSS_EXPR_PORTION: {
            VSS_Value col;
            VSS_FlowResult res = eval_expr(expr->as.portion.sequence, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (col.type != VSS_VAL_LIST && col.type != VSS_VAL_STRING && col.type != VSS_VAL_BUFFER) {
                vss_value_release(col);
                return flow_error(expr->line, expr->column, "Portion expression expects list, string, or buffer.");
            }
            VSS_Value start_val;
            res = eval_expr(expr->as.portion.start, env, &start_val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col);
                return res;
            }
            if (start_val.type != VSS_VAL_NUMBER) {
                vss_value_release(col); vss_value_release(start_val);
                return flow_error(expr->line, expr->column, "Portion start index must be a number.");
            }
            long long start_idx = (long long)start_val.as.number;
            vss_value_release(start_val);

            long long stop_idx = 0;
            bool has_stop = (expr->as.portion.stop != NULL);
            if (has_stop) {
                VSS_Value stop_val;
                res = eval_expr(expr->as.portion.stop, env, &stop_val);
                if (res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(col);
                    return res;
                }
                if (stop_val.type != VSS_VAL_NUMBER) {
                    vss_value_release(col); vss_value_release(stop_val);
                    return flow_error(expr->line, expr->column, "Portion stop index must be a number.");
                }
                stop_idx = (long long)stop_val.as.number;
                vss_value_release(stop_val);
            }

            if (col.type == VSS_VAL_LIST) {
                VSS_ValList *l = col.as.list;
                size_t count = l->count;
                long long eff_start = start_idx < 0 ? (long long)count + start_idx : start_idx;
                if (eff_start < 0) eff_start = 0;
                if ((size_t)eff_start > count) eff_start = (long long)count;

                long long eff_stop = (long long)count;
                if (has_stop) {
                    eff_stop = stop_idx < 0 ? (long long)count + stop_idx : stop_idx;
                    if (expr->as.portion.is_inclusive) eff_stop += 1;
                    if (eff_stop < 0) eff_stop = 0;
                    if ((size_t)eff_stop > count) eff_stop = (long long)count;
                }
                if (eff_stop < eff_start) eff_stop = eff_start;

                VSS_Value sub_list = vss_value_new_list();
                size_t sub_count = (size_t)(eff_stop - eff_start);
                for (size_t i = 0; i < sub_count; i++) {
                    VSS_Value item = l->items[(size_t)eff_start + i];
                    vss_value_retain(item);
                    vss_val_list_append(sub_list.as.list, item);
                }
                *out_val = sub_list;
                vss_value_release(col);
                return flow_normal();
            } else if (col.type == VSS_VAL_BUFFER) {
                VSS_ValBuffer *b = col.as.buffer;
                if (b->is_secret) {
                    vss_value_release(col);
                    return flow_error(expr->line, expr->column, "Portion/slice is not permitted on SecretBuffer.");
                }
                size_t len = b->size;
                long long eff_start = start_idx < 0 ? (long long)len + start_idx : start_idx;
                if (eff_start < 0) eff_start = 0;
                if ((size_t)eff_start > len) eff_start = (long long)len;

                long long eff_stop = (long long)len;
                if (has_stop) {
                    eff_stop = stop_idx < 0 ? (long long)len + stop_idx : stop_idx;
                    if (expr->as.portion.is_inclusive) eff_stop += 1;
                    if (eff_stop < 0) eff_stop = 0;
                    if ((size_t)eff_stop > len) eff_stop = (long long)len;
                }
                if (eff_stop < eff_start) eff_stop = eff_start;

                size_t sub_len = (size_t)(eff_stop - eff_start);
                *out_val = vss_value_new_buffer_from_data(b->data + eff_start, sub_len);
                vss_value_release(col);
                return flow_normal();
            } else {
                VSS_ValString *s = col.as.string;
                size_t len = s->chars ? strlen(s->chars) : 0;
                long long eff_start = start_idx < 0 ? (long long)len + start_idx : start_idx;
                if (eff_start < 0) eff_start = 0;
                if ((size_t)eff_start > len) eff_start = (long long)len;

                long long eff_stop = (long long)len;
                if (has_stop) {
                    eff_stop = stop_idx < 0 ? (long long)len + stop_idx : stop_idx;
                    if (expr->as.portion.is_inclusive) eff_stop += 1;
                    if (eff_stop < 0) eff_stop = 0;
                    if ((size_t)eff_stop > len) eff_stop = (long long)len;
                }
                if (eff_stop < eff_start) eff_stop = eff_start;

                size_t sub_len = (size_t)(eff_stop - eff_start);
                char *buf = malloc(sub_len + 1);
                if (sub_len > 0 && s->chars) {
                    memcpy(buf, s->chars + eff_start, sub_len);
                }
                buf[sub_len] = '\0';
                *out_val = vss_value_new_string(buf);
                free(buf);
                vss_value_release(col);
                return flow_normal();
            }
        }
        case VSS_EXPR_FIELD_ACCESS: {
            VSS_Value col;
            VSS_FlowResult res = eval_expr(expr->as.field_access.map, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (col.type != VSS_VAL_MAP && col.type != VSS_VAL_STRING && col.type != VSS_VAL_LIST && col.type != VSS_VAL_BUFFER) {
                vss_value_release(col);
                return flow_error(expr->line, expr->column, "Field access expects a map, string, list, or buffer.");
            }
            VSS_Value field_val;
            res = eval_expr(expr->as.field_access.field, env, &field_val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col);
                return res;
            }
            if (field_val.type != VSS_VAL_STRING) {
                vss_value_release(col); vss_value_release(field_val);
                return flow_error(expr->line, expr->column, "Field key must be a string.");
            }
            const char *key = field_val.as.string->chars;

            bool found = false;
            if (col.type == VSS_VAL_MAP) {
                VSS_ValMap *m = col.as.map;
                for (size_t i = 0; i < m->count; i++) {
                    if (strcmp(m->entries[i].key, key) == 0) {
                        *out_val = m->entries[i].value;
                        vss_value_retain(*out_val);
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                VSS_Value bound;
                if (vss_lookup_builtin_method(col, key, &bound)) {
                    *out_val = bound;
                    found = true;
                }
            }
            VSS_ValueType col_type = col.type;
            char *key_copy = safe_strdup(key);
            vss_value_release(field_val);
            vss_value_release(col);

            if (!found) {
                VSS_FlowResult ferr;
                if (col_type == VSS_VAL_MAP) {
                    ferr = flow_error(expr->line, expr->column, "Map key '%s' not found.", key_copy);
                } else {
                    const char *tname = (col_type == VSS_VAL_STRING) ? "string" :
                                        (col_type == VSS_VAL_LIST) ? "list" : "buffer";
                    ferr = flow_error(expr->line, expr->column, "Unknown %s method '%s'.", tname, key_copy);
                }
                free(key_copy);
                return ferr;
            }
            free(key_copy);
            return flow_normal();
        }
        case VSS_EXPR_CALL: {
            VSS_Value callee;
            VSS_FlowResult res = eval_expr(expr->as.call.callee, env, &callee);
            if (res.type != VSS_FLOW_NORMAL) return res;

            if (callee.type != VSS_VAL_TASK && callee.type != VSS_VAL_NATIVE && callee.type != VSS_VAL_BOUND_NATIVE) {
                vss_value_release(callee);
                return flow_error(expr->line, expr->column, "VSS_Value is not callable.");
            }

            // Evaluate arguments
            VSS_Value *args = malloc(sizeof(VSS_Value) * expr->as.call.count);
            for (size_t i = 0; i < expr->as.call.count; i++) {
                res = eval_expr(expr->as.call.args[i], env, &args[i]);
                if (res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(callee);
                    for (size_t j = 0; j < i; j++) vss_value_release(args[j]);
                    free(args);
                    return res;
                }
            }

            if (callee.type == VSS_VAL_TASK) {
                VSS_ValTask *task = callee.as.task;
                if (expr->as.call.count < task->min_param_count) {
                    vss_value_release(callee);
                    for (size_t i = 0; i < expr->as.call.count; i++) vss_value_release(args[i]);
                    free(args);
                    return flow_error(expr->line, expr->column, "Expected at least %zu arguments but got %zu.", task->min_param_count, expr->as.call.count);
                }
                if (!task->has_gather && expr->as.call.count > task->param_count) {
                    vss_value_release(callee);
                    for (size_t i = 0; i < expr->as.call.count; i++) vss_value_release(args[i]);
                    free(args);
                    return flow_error(expr->line, expr->column, "Expected at most %zu arguments but got %zu.", task->param_count, expr->as.call.count);
                }

                // Create environment for call using closure environment
                VSS_Env *call_env = vss_env_new(task->closure);
                size_t fixed_count = task->has_gather ? (task->param_count - 1) : task->param_count;
                for (size_t i = 0; i < fixed_count; i++) {
                    if (i < expr->as.call.count) {
                        vss_env_define(call_env, task->params[i], args[i]);
                    } else if (task->defaults && task->defaults[i]) {
                        VSS_Value def_val;
                        VSS_FlowResult def_res = eval_expr(task->defaults[i], env, &def_val);
                        if (def_res.type != VSS_FLOW_NORMAL) {
                            vss_env_release(call_env);
                            vss_value_release(callee);
                            for (size_t j = 0; j < expr->as.call.count; j++) vss_value_release(args[j]);
                            free(args);
                            return def_res;
                        }
                        vss_env_define(call_env, task->params[i], def_val);
                        vss_value_release(def_val);
                    } else {
                        VSS_Value emp = vss_value_new_empty();
                        vss_env_define(call_env, task->params[i], emp);
                        vss_value_release(emp);
                    }
                }
                if (task->has_gather) {
                    VSS_Value gather_list = vss_value_new_list();
                    for (size_t i = fixed_count; i < expr->as.call.count; i++) {
                        vss_value_retain(args[i]);
                        vss_val_list_append(gather_list.as.list, args[i]);
                    }
                    vss_env_define(call_env, task->params[task->param_count - 1], gather_list);
                    vss_value_release(gather_list);
                }

                VSS_Block body;
                body.statements = task->body;
                body.count = task->body_count;

                VSS_FlowResult call_res = vss_interpret(body, call_env);
                vss_env_release(call_env);

                // Release args (they were retained during eval, and call_env also retained them. But call_env is released now).
                for (size_t i = 0; i < expr->as.call.count; i++) vss_value_release(args[i]);
                free(args);
                vss_value_release(callee);

                if (call_res.type == VSS_FLOW_SEND) {
                    *out_val = call_res.value; // It is already retained in send statement
                    // Convert VSS_FLOW_SEND to VSS_FLOW_NORMAL for expression result
                    call_res.type = VSS_FLOW_NORMAL;
                    call_res.value = vss_value_new_empty(); // Clear so it isn't released twice
                    return call_res;
                }

                if (call_res.type == VSS_FLOW_LEAVE || call_res.type == VSS_FLOW_SKIP) {
                    VSS_FlowResult err = flow_error(call_res.line, call_res.column, "leave or skip outside loop.");
                    return err;
                }

                if (call_res.type == VSS_FLOW_ERROR) {
                    return call_res;
                }

                *out_val = vss_value_new_empty();
                return flow_normal();
            } else if (callee.type == VSS_VAL_BOUND_NATIVE) {
                VSS_ObjBoundNative *bn = callee.as.bound_native;
                VSS_Value *full_args = malloc(sizeof(VSS_Value) * (expr->as.call.count + 1));
                full_args[0] = bn->receiver;
                for (size_t i = 0; i < expr->as.call.count; i++) {
                    full_args[i + 1] = args[i];
                }
                bool err = false;
                char *err_msg = NULL;
                VSS_Value ret_val = bn->method(expr->as.call.count + 1, full_args, &err, &err_msg);
                free(full_args);

                for (size_t i = 0; i < expr->as.call.count; i++) vss_value_release(args[i]);
                free(args);
                vss_value_release(callee);

                if (err) {
                    VSS_FlowResult flow_err = flow_error(expr->line, expr->column, "%s", err_msg ? err_msg : "Runtime error");
                    free(err_msg);
                    return flow_err;
                }
                *out_val = ret_val;
                return flow_normal();
            } else {
                // Native task
                bool err = false;
                char *err_msg = NULL;
                VSS_Value ret_val = callee.as.native(expr->as.call.count, args, &err, &err_msg);

                // Release args
                for (size_t i = 0; i < expr->as.call.count; i++) vss_value_release(args[i]);
                free(args);
                vss_value_release(callee);

                if (err) {
                    VSS_FlowResult flow_err = flow_error(expr->line, expr->column, "%s", err_msg);
                    free(err_msg);
                    return flow_err;
                }
                *out_val = ret_val;
                return flow_normal();
            }
        }
        case VSS_EXPR_MINE: {
            VSS_Value val;
            if (!vss_env_get(env, "mine", &val)) {
                return flow_error(expr->line, expr->column, "Undefined variable 'mine'.");
            }
            vss_value_retain(val);
            *out_val = val;
            return flow_normal();
        }
        case VSS_EXPR_PARENT: {
            VSS_Value val;
            if (!vss_env_get(env, "mine", &val)) {
                return flow_error(expr->line, expr->column, "Undefined variable 'parent'.");
            }
            vss_value_retain(val);
            *out_val = val;
            return flow_normal();
        }
        case VSS_EXPR_STRUCT_LITERAL:
        case VSS_EXPR_CLOSURE:
        case VSS_EXPR_LIST_COMP:
        case VSS_EXPR_MAP_COMP:
        case VSS_EXPR_CAST:
        case VSS_EXPR_TUPLE:
        case VSS_EXPR_BORROW:
        case VSS_EXPR_DEREF:
            return flow_error(expr->line, expr->column, "Not implemented in tree-walk interpreter.");
    }

    return flow_error(expr->line, expr->column, "Unknown expression kind.");
}

static bool match_pattern_eval(const VSS_MatchPattern *pat, VSS_Value target, VSS_Env *eval_env, VSS_Env *bind_env, VSS_FlowResult *out_err) {
    if (!pat) return false;
    switch (pat->kind) {
        case VSS_PAT_WILDCARD:
            return true;
        case VSS_PAT_BIND:
            vss_env_define(bind_env, pat->as.bind_pat.name, target);
            return true;
        case VSS_PAT_EXPR: {
            VSS_Value pval;
            *out_err = eval_expr(pat->as.expr_pat.expr, eval_env, &pval);
            if (out_err->type != VSS_FLOW_NORMAL) return false;
            bool eq = vss_value_same_as(target, pval);
            vss_value_release(pval);
            return eq;
        }
        case VSS_PAT_TYPE: {
            if (!vss_value_matches_type(target, pat->as.type_pat.type_name)) return false;
            if (pat->as.type_pat.bind_name) {
                vss_env_define(bind_env, pat->as.type_pat.bind_name, target);
            }
            return true;
        }
        case VSS_PAT_RANGE: {
            VSS_Value lo, hi;
            *out_err = eval_expr(pat->as.range_pat.start, eval_env, &lo);
            if (out_err->type != VSS_FLOW_NORMAL) return false;
            *out_err = eval_expr(pat->as.range_pat.end, eval_env, &hi);
            if (out_err->type != VSS_FLOW_NORMAL) {
                vss_value_release(lo);
                return false;
            }
            bool ok = false;
            if (target.type == VSS_VAL_NUMBER && lo.type == VSS_VAL_NUMBER && hi.type == VSS_VAL_NUMBER) {
                double n = target.as.number;
                double a = lo.as.number;
                double b = hi.as.number;
                if (n == n && a == a && b == b) {
                    ok = (n >= a) && (pat->as.range_pat.is_inclusive ? (n <= b) : (n < b));
                }
            } else if (target.type == VSS_VAL_STRING && lo.type == VSS_VAL_STRING && hi.type == VSS_VAL_STRING) {
                const char *s = target.as.string->chars ? target.as.string->chars : "";
                const char *a = lo.as.string->chars ? lo.as.string->chars : "";
                const char *b = hi.as.string->chars ? hi.as.string->chars : "";
                int c1 = strcmp(s, a);
                int c2 = strcmp(s, b);
                ok = (c1 >= 0) && (pat->as.range_pat.is_inclusive ? (c2 <= 0) : (c2 < 0));
            }
            vss_value_release(lo);
            vss_value_release(hi);
            return ok;
        }
        case VSS_PAT_LIST: {
            if (target.type != VSS_VAL_LIST || !target.as.list) return false;
            VSS_ValList *l = target.as.list;
            if (pat->as.list_pat.has_gather) {
                if (l->count < pat->as.list_pat.count) return false;
            } else {
                if (l->count != pat->as.list_pat.count) return false;
            }
            size_t prefix = pat->as.list_pat.has_gather ? pat->as.list_pat.gather_index : pat->as.list_pat.count;
            size_t suffix = pat->as.list_pat.has_gather ? (pat->as.list_pat.count - prefix) : 0;
            for (size_t i = 0; i < prefix; i++) {
                if (!match_pattern_eval(pat->as.list_pat.elements[i], l->items[i], eval_env, bind_env, out_err)) {
                    return false;
                }
            }
            if (pat->as.list_pat.has_gather && pat->as.list_pat.gather_name &&
                strcmp(pat->as.list_pat.gather_name, "_") != 0) {
                VSS_Value rest = vss_value_new_list();
                size_t stop = l->count - suffix;
                for (size_t i = prefix; i < stop; i++) {
                    vss_value_retain(l->items[i]);
                    vss_val_list_append(rest.as.list, l->items[i]);
                }
                vss_env_define(bind_env, pat->as.list_pat.gather_name, rest);
                vss_value_release(rest);
            }
            for (size_t j = 0; j < suffix; j++) {
                size_t idx = l->count - suffix + j;
                if (!match_pattern_eval(pat->as.list_pat.elements[prefix + j], l->items[idx], eval_env, bind_env, out_err)) {
                    return false;
                }
            }
            return true;
        }
        case VSS_PAT_MAP: {
            if (target.type != VSS_VAL_MAP || !target.as.map) return false;
            VSS_ValMap *m = target.as.map;
            for (size_t i = 0; i < pat->as.map_pat.count; i++) {
                const char *k = pat->as.map_pat.keys[i];
                bool found = false;
                VSS_Value v = vss_value_new_empty();
                for (size_t j = 0; j < m->count; j++) {
                    if (strcmp(m->entries[j].key, k) == 0) {
                        v = m->entries[j].value;
                        found = true;
                        break;
                    }
                }
                if (!found) return false;
                if (!match_pattern_eval(pat->as.map_pat.values[i], v, eval_env, bind_env, out_err)) {
                    return false;
                }
            }
            return true;
        }
        case VSS_PAT_OR: {
            for (size_t i = 0; i < pat->as.or_pat.count; i++) {
                VSS_Env *alt_env = vss_env_new(eval_env);
                if (match_pattern_eval(pat->as.or_pat.alternatives[i], target, eval_env, alt_env, out_err)) {
                    for (size_t j = 0; j < alt_env->count; j++) {
                        vss_env_define(bind_env, alt_env->items[j].name, alt_env->items[j].value);
                    }
                    vss_env_release(alt_env);
                    return true;
                }
                vss_env_release(alt_env);
                if (out_err->type != VSS_FLOW_NORMAL) return false;
            }
            return false;
        }
    }
    return false;
}

// Statement execution
static VSS_FlowResult exec_stmt(VSS_Stmt *stmt, VSS_Env *env) {
    if (!stmt) return flow_normal();

    switch (stmt->kind) {
        case VSS_STMT_MAKE: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.make.initializer, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (!vss_env_define(env, stmt->as.make.name, val)) {
                vss_value_release(val);
                return flow_error(stmt->line, stmt->column, "Variable '%s' is already defined in this scope.", stmt->as.make.name);
            }
            vss_value_release(val);
            return flow_normal();
        }
        case VSS_STMT_KEEP: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.keep.initializer, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (!vss_env_define_const(env, stmt->as.keep.name, val)) {
                vss_value_release(val);
                return flow_error(stmt->line, stmt->column, "Constant '%s' is already defined in this scope.", stmt->as.keep.name);
            }
            vss_value_release(val);
            return flow_normal();
        }
        case VSS_STMT_ASSIGN: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.assign.value, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (!vss_env_assign(env, stmt->as.assign.name, val)) {
                vss_value_release(val);
                return flow_error(stmt->line, stmt->column, "Cannot reassign to '%s' (either constant or undefined variable).", stmt->as.assign.name);
            }
            vss_value_release(val);
            return flow_normal();
        }
        case VSS_STMT_UNPACK: {
            VSS_Value init_val;
            VSS_FlowResult res = eval_expr(stmt->as.unpack.initializer, env, &init_val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (init_val.type != VSS_VAL_LIST) {
                vss_value_release(init_val);
                return flow_error(stmt->line, stmt->column, "Destructuring requires a list.");
            }
            VSS_ValList *list = init_val.as.list;
            if (list->count < stmt->as.unpack.name_count) {
                vss_value_release(init_val);
                return flow_error(stmt->line, stmt->column, "Not enough values to unpack (expected %zu, got %zu).", stmt->as.unpack.name_count, list->count);
            }
            for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                VSS_Value item = list->items[i];
                if (stmt->as.unpack.is_declaration) {
                    if (!vss_env_define(env, stmt->as.unpack.names[i], item)) {
                        vss_value_release(init_val);
                        return flow_error(stmt->line, stmt->column, "Variable '%s' is already defined in this scope.", stmt->as.unpack.names[i]);
                    }
                } else {
                    if (!vss_env_assign(env, stmt->as.unpack.names[i], item)) {
                        vss_value_release(init_val);
                        return flow_error(stmt->line, stmt->column, "Cannot reassign to '%s' (either constant or undefined variable).", stmt->as.unpack.names[i]);
                    }
                }
            }
            vss_value_release(init_val);
            return flow_normal();
        }
        case VSS_STMT_SAY: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.say.expression, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            vss_value_say(val);
            vss_value_release(val);
            return flow_normal();
        }
        case VSS_STMT_SEND: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.send.expression, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            VSS_FlowResult send_res;
            send_res.type = VSS_FLOW_SEND;
            send_res.value = val; // ownership transferred to send result
            send_res.error_msg = NULL;
            send_res.line = stmt->line;
            send_res.column = stmt->column;
            return send_res;
        }
        case VSS_STMT_LEAVE: {
            VSS_FlowResult leave_res;
            leave_res.type = VSS_FLOW_LEAVE;
            leave_res.value = vss_value_new_empty();
            leave_res.error_msg = NULL;
            leave_res.line = stmt->line;
            leave_res.column = stmt->column;
            return leave_res;
        }
        case VSS_STMT_SKIP: {
            VSS_FlowResult skip_res;
            skip_res.type = VSS_FLOW_SKIP;
            skip_res.value = vss_value_new_empty();
            skip_res.error_msg = NULL;
            skip_res.line = stmt->line;
            skip_res.column = stmt->column;
            return skip_res;
        }
        case VSS_STMT_TASK: {
            // Define task
            VSS_Value task_val = vss_value_new_task(
                stmt->as.task.params, stmt->as.task.defaults,
                stmt->as.task.param_count, stmt->as.task.min_param_count, stmt->as.task.has_gather,
                stmt->as.task.body.statements, stmt->as.task.body.count,
                env
            );
            if (!vss_env_define(env, stmt->as.task.name, task_val)) {
                vss_value_release(task_val);
                return flow_error(stmt->line, stmt->column, "Task '%s' redefines existing name in this scope.", stmt->as.task.name);
            }
            vss_value_release(task_val);
            return flow_normal();
        }
        case VSS_STMT_WHEN: {
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                VSS_Value cond;
                VSS_FlowResult res = eval_expr(stmt->as.when.branches[i].condition, env, &cond);
                if (res.type != VSS_FLOW_NORMAL) return res;
                bool is_true = vss_value_truthy(cond);
                vss_value_release(cond);

                if (is_true) {
                    VSS_Env *branch_env = vss_env_new(env);
                    VSS_FlowResult branch_res = vss_interpret(stmt->as.when.branches[i].block, branch_env);
                    vss_env_release(branch_env);
                    return branch_res;
                }
            }

            if (stmt->as.when.otherwise_branch.count > 0) {
                VSS_Env *branch_env = vss_env_new(env);
                VSS_FlowResult branch_res = vss_interpret(stmt->as.when.otherwise_branch, branch_env);
                vss_env_release(branch_env);
                return branch_res;
            }

            return flow_normal();
        }
        case VSS_STMT_REPEAT_COUNT: {
            VSS_Value count_val;
            VSS_FlowResult res = eval_expr(stmt->as.repeat_count.count_expr, env, &count_val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (count_val.type != VSS_VAL_NUMBER) {
                vss_value_release(count_val);
                return flow_error(stmt->line, stmt->column, "Repeat count must be a number.");
            }
            double c = count_val.as.number;
            vss_value_release(count_val);

            for (double i = 0; i < c; i++) {
                VSS_Env *loop_env = vss_env_new(env);
                VSS_FlowResult loop_res = vss_interpret(stmt->as.repeat_count.body, loop_env);
                vss_env_release(loop_env);

                if (loop_res.type == VSS_FLOW_LEAVE) break;
                if (loop_res.type == VSS_FLOW_SKIP) continue;
                if (loop_res.type != VSS_FLOW_NORMAL) return loop_res;
            }
            return flow_normal();
        }
        case VSS_STMT_REPEAT_RANGE: {
            VSS_Value start_val, end_val;
            VSS_FlowResult res = eval_expr(stmt->as.repeat_range.start, env, &start_val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            res = eval_expr(stmt->as.repeat_range.end, env, &end_val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(start_val);
                return res;
            }
            if (start_val.type != VSS_VAL_NUMBER || end_val.type != VSS_VAL_NUMBER) {
                vss_value_release(start_val); vss_value_release(end_val);
                return flow_error(stmt->line, stmt->column, "Range bounds must be numbers.");
            }
            double start = start_val.as.number;
            double end = end_val.as.number;
            vss_value_release(start_val); vss_value_release(end_val);

            if (start <= end) {
                for (double i = start; i <= end; i++) {
                    VSS_Env *loop_env = vss_env_new(env);
                    vss_env_define(loop_env, stmt->as.repeat_range.var_name, vss_value_new_number(i));
                    VSS_FlowResult loop_res = vss_interpret(stmt->as.repeat_range.body, loop_env);
                    vss_env_release(loop_env);

                    if (loop_res.type == VSS_FLOW_LEAVE) break;
                    if (loop_res.type == VSS_FLOW_SKIP) continue;
                    if (loop_res.type != VSS_FLOW_NORMAL) return loop_res;
                }
            } else {
                for (double i = start; i >= end; i--) {
                    VSS_Env *loop_env = vss_env_new(env);
                    vss_env_define(loop_env, stmt->as.repeat_range.var_name, vss_value_new_number(i));
                    VSS_FlowResult loop_res = vss_interpret(stmt->as.repeat_range.body, loop_env);
                    vss_env_release(loop_env);

                    if (loop_res.type == VSS_FLOW_LEAVE) break;
                    if (loop_res.type == VSS_FLOW_SKIP) continue;
                    if (loop_res.type != VSS_FLOW_NORMAL) return loop_res;
                }
            }
            return flow_normal();
        }
        case VSS_STMT_REPEAT_EACH: {
            VSS_Value col;
            VSS_FlowResult res = eval_expr(stmt->as.repeat_each.collection, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            if (col.type != VSS_VAL_LIST) {
                vss_value_release(col);
                return flow_error(stmt->line, stmt->column, "repeat each expects list.");
            }
            VSS_ValList *l = col.as.list;
            for (size_t i = 0; i < l->count; i++) {
                VSS_Env *loop_env = vss_env_new(env);
                vss_env_define(loop_env, stmt->as.repeat_each.var_name, l->items[i]);
                VSS_FlowResult loop_res = vss_interpret(stmt->as.repeat_each.body, loop_env);
                vss_env_release(loop_env);

                if (loop_res.type == VSS_FLOW_LEAVE) break;
                if (loop_res.type == VSS_FLOW_SKIP) continue;
                if (loop_res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(col);
                    return loop_res;
                }
            }
            vss_value_release(col);
            return flow_normal();
        }
        case VSS_STMT_DURING: {
            for (;;) {
                VSS_Value cond;
                VSS_FlowResult res = eval_expr(stmt->as.during.condition, env, &cond);
                if (res.type != VSS_FLOW_NORMAL) return res;
                bool is_true = vss_value_truthy(cond);
                vss_value_release(cond);

                if (!is_true) break;

                VSS_Env *loop_env = vss_env_new(env);
                VSS_FlowResult loop_res = vss_interpret(stmt->as.during.body, loop_env);
                vss_env_release(loop_env);

                if (loop_res.type == VSS_FLOW_LEAVE) break;
                if (loop_res.type == VSS_FLOW_SKIP) continue;
                if (loop_res.type != VSS_FLOW_NORMAL) return loop_res;
            }
            return flow_normal();
        }
        case VSS_STMT_ATTEMPT: {
            VSS_Env *try_env = vss_env_new(env);
            VSS_FlowResult res = vss_interpret(stmt->as.attempt.try_body, try_env);
            vss_env_release(try_env);

            if (res.type == VSS_FLOW_ERROR && stmt->as.attempt.rescue_count > 0) {
                for (size_t i = 0; i < stmt->as.attempt.rescue_count; i++) {
                    VSS_RescueClause *rc = &stmt->as.attempt.rescues[i];
                    if (rc->error_type != NULL &&
                        strcmp(rc->error_type, "Error") != 0 &&
                        strcmp(rc->error_type, "RuntimeError") != 0 &&
                        strstr(res.error_msg ? res.error_msg : "", rc->error_type) == NULL) {
                        continue;
                    }
                    VSS_Value err_str = vss_value_new_string(res.error_msg ? res.error_msg : "Runtime error");
                    free(res.error_msg);
                    res.error_msg = NULL;

                    VSS_Env *rescue_env = vss_env_new(env);
                    vss_env_define(rescue_env, rc->problem_var, err_str);
                    vss_value_release(err_str);

                    res = vss_interpret(rc->body, rescue_env);
                    vss_env_release(rescue_env);
                    break;
                }
            }

            if (stmt->as.attempt.always_body.count > 0) {
                VSS_Env *always_env = vss_env_new(env);
                VSS_FlowResult always_res = vss_interpret(stmt->as.attempt.always_body, always_env);
                vss_env_release(always_env);
                if (always_res.type != VSS_FLOW_NORMAL) {
                    if (res.type == VSS_FLOW_SEND) {
                        vss_value_release(res.value);
                    } else if (res.type == VSS_FLOW_ERROR) {
                        free(res.error_msg);
                    }
                    return always_res;
                }
            }

            return res;
        }
        case VSS_STMT_CHOOSE: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.choose.expr, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;

            bool matched = false;
            for (size_t i = 0; i < stmt->as.choose.case_count; i++) {
                VSS_Value cval;
                res = eval_expr(stmt->as.choose.cases[i].expr, env, &cval);
                if (res.type != VSS_FLOW_NORMAL) {
                    vss_value_release(val);
                    return res;
                }
                bool is_same = vss_value_same_as(val, cval);
                vss_value_release(cval);

                if (is_same) {
                    matched = true;
                    vss_value_release(val);
                    VSS_Env *case_env = vss_env_new(env);
                    VSS_FlowResult case_res = vss_interpret(stmt->as.choose.cases[i].block, case_env);
                    vss_env_release(case_env);
                    return case_res;
                }
            }

            vss_value_release(val);
            if (!matched && stmt->as.choose.otherwise_branch.count > 0) {
                VSS_Env *case_env = vss_env_new(env);
                VSS_FlowResult case_res = vss_interpret(stmt->as.choose.otherwise_branch, case_env);
                vss_env_release(case_env);
                return case_res;
            }
            return flow_normal();
        }
        case VSS_STMT_MATCH: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.match_stmt.expr, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;

            for (size_t i = 0; i < stmt->as.match_stmt.arm_count; i++) {
                VSS_MatchArm *arm = &stmt->as.match_stmt.arms[i];
                VSS_Env *arm_env = vss_env_new(env);
                VSS_FlowResult err = flow_normal();
                bool ok = match_pattern_eval(arm->pattern, val, env, arm_env, &err);
                if (err.type != VSS_FLOW_NORMAL) {
                    vss_env_release(arm_env);
                    vss_value_release(val);
                    return err;
                }
                if (ok && arm->guard) {
                    VSS_Value gval;
                    err = eval_expr(arm->guard, arm_env, &gval);
                    if (err.type != VSS_FLOW_NORMAL) {
                        vss_env_release(arm_env);
                        vss_value_release(val);
                        return err;
                    }
                    ok = vss_value_truthy(gval);
                    vss_value_release(gval);
                }
                if (ok) {
                    vss_value_release(val);
                    VSS_FlowResult arm_res = vss_interpret(arm->block, arm_env);
                    vss_env_release(arm_env);
                    return arm_res;
                }
                vss_env_release(arm_env);
            }

            vss_value_release(val);
            if (stmt->as.match_stmt.otherwise_branch.count > 0) {
                VSS_Env *case_env = vss_env_new(env);
                VSS_FlowResult case_res = vss_interpret(stmt->as.match_stmt.otherwise_branch, case_env);
                vss_env_release(case_env);
                return case_res;
            }
            return flow_normal();
        }
        case VSS_STMT_PUT: {
            VSS_Value val, col;
            VSS_FlowResult res = eval_expr(stmt->as.put.value, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            res = eval_expr(stmt->as.put.list, env, &col);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(val);
                return res;
            }
            if (col.type != VSS_VAL_LIST) {
                vss_value_release(val); vss_value_release(col);
                return flow_error(stmt->line, stmt->column, "put statement expects a list.");
            }
            VSS_ValList *l = col.as.list;
            if (l->count >= l->capacity) {
                l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
                l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
            }
            l->items[l->count++] = val; // Transfers reference (already retained by eval_expr)
            vss_value_release(col);
            return flow_normal();
        }
        case VSS_STMT_SET_FIELD: {
            VSS_Value col, field_val, val;
            VSS_FlowResult res = eval_expr(stmt->as.set_field.map, env, &col);
            if (res.type != VSS_FLOW_NORMAL) return res;
            res = eval_expr(stmt->as.set_field.field, env, &field_val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col);
                return res;
            }
            res = eval_expr(stmt->as.set_field.value, env, &val);
            if (res.type != VSS_FLOW_NORMAL) {
                vss_value_release(col); vss_value_release(field_val);
                return res;
            }
            if (col.type != VSS_VAL_MAP) {
                vss_value_release(col); vss_value_release(field_val); vss_value_release(val);
                return flow_error(stmt->line, stmt->column, "set statement expects a map.");
            }
            if (field_val.type != VSS_VAL_STRING) {
                vss_value_release(col); vss_value_release(field_val); vss_value_release(val);
                return flow_error(stmt->line, stmt->column, "map field key must be a string.");
            }

            VSS_ValMap *m = col.as.map;
            const char *key = field_val.as.string->chars;
            bool found = false;
            for (size_t i = 0; i < m->count; i++) {
                if (strcmp(m->entries[i].key, key) == 0) {
                    vss_value_release(m->entries[i].value);
                    m->entries[i].value = val; // transfers reference (already retained)
                    found = true;
                    break;
                }
            }

            if (!found) {
                if (m->count >= m->capacity) {
                    m->capacity = m->capacity == 0 ? 8 : m->capacity * 2;
                    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * m->capacity);
                }
                m->entries[m->count].key = safe_strdup(key);
                m->entries[m->count].value = val; // transfers reference
                m->count++;
            }

            vss_value_release(col); vss_value_release(field_val);
            return flow_normal();
        }
        case VSS_STMT_HI_HTMVSS: {
            printf("<!DOCTYPE html>\n<html>\n<head>\n<script src=\"https://cdn.tailwindcss.com\"></script>\n</head>\n<body class=\"bg-slate-900 text-white font-sans flex flex-col items-center justify-center min-h-screen\">\n");
            return flow_normal();
        }
        case VSS_STMT_BYE_HTMVSS: {
            printf("</body>\n</html>\n");
            return flow_normal();
        }
        case VSS_STMT_RAISE:
            return flow_error(stmt->line, stmt->column, "Unhandled raise in legacy tree-walk interpreter.");
        case VSS_STMT_EXPR: {
            VSS_Value val;
            VSS_FlowResult res = eval_expr(stmt->as.expr_stmt.expression, env, &val);
            if (res.type != VSS_FLOW_NORMAL) return res;
            vss_value_release(val);
            return flow_normal();
        }
        case VSS_STMT_GRAB: {
            char filepath[1024];
            char canonical_path[1024];
            if (!vss_resolve_module_path(stmt->as.grab.module_name, NULL,
                                         filepath, sizeof(filepath),
                                         canonical_path, sizeof(canonical_path))) {
                return flow_error(stmt->line, stmt->column, "Grab module '%s' not found.", stmt->as.grab.module_name);
            }

            // Read the file content
            FILE *file = fopen(filepath, "rb");
            if (!file) {
                return flow_error(stmt->line, stmt->column, "Could not open module '%s'.", filepath);
            }
            fseek(file, 0, SEEK_END);
            long size = ftell(file);
            rewind(file);
            char *source = malloc((size_t)size + 1);
            size_t read_bytes = fread(source, 1, (size_t)size, file);
            fclose(file);
            source[read_bytes] = '\0';

            VSS_Lexer mod_lexer;
            vss_lexer_init(&mod_lexer, source);
            VSS_Parser mod_parser;
            vss_parser_init(&mod_parser, &mod_lexer);
            VSS_Block mod_ast = vss_parse_program(&mod_parser);
            free(source);

            if (mod_parser.had_error) {
                vss_block_free(mod_ast);
                return flow_error(stmt->line, stmt->column, "Syntax error in module '%s'.", stmt->as.grab.module_name);
            }

            VSS_Env *mod_env = vss_env_new(NULL);
            vss_register_builtins(mod_env);
            
            VSS_FlowResult mod_res = vss_interpret(mod_ast, mod_env);
            vss_block_free(mod_ast);

            if (mod_res.type == VSS_FLOW_ERROR) {
                vss_env_release(mod_env);
                return mod_res;
            }

            char derived_bind[256];
            vss_derive_module_binding_name(stmt->as.grab.module_name, derived_bind, sizeof(derived_bind));

            // Create the exports map
            VSS_Value exports = vss_value_new_map();
            VSS_ValMap *m = exports.as.map;
            for (size_t i = 0; i < mod_env->count; i++) {
                if (strncmp(mod_env->items[i].name, "__", 2) == 0) continue;
                m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                m->entries[m->count].key = safe_strdup(mod_env->items[i].name);
                m->entries[m->count].value = mod_env->items[i].value;
                vss_value_retain(mod_env->items[i].value);
                m->count++;
            }
            
            // Unwrap if single exported item has the module's name
            if (m->count == 1 &&
                (strcmp(m->entries[0].key, stmt->as.grab.module_name) == 0 ||
                 strcmp(m->entries[0].key, derived_bind) == 0)) {
                VSS_Value inner = m->entries[0].value;
                vss_value_retain(inner);
                vss_value_release(exports);
                exports = inner;
            }
            
            const char *bind_name = (stmt->as.grab.alias && stmt->as.grab.alias[0] != '\0')
                                    ? stmt->as.grab.alias
                                    : derived_bind;
            vss_env_define(env, bind_name, exports);
            
            // Define individual exports in current env when unaliased
            if ((!stmt->as.grab.alias || stmt->as.grab.alias[0] == '\0') && exports.type == VSS_VAL_MAP) {
                VSS_ValMap *em = exports.as.map;
                for (size_t i = 0; i < em->count; i++) {
                    vss_env_define(env, em->entries[i].key, em->entries[i].value);
                }
            }
            
            vss_value_release(exports);
            vss_env_release(mod_env);
            return flow_normal();
        }
        case VSS_STMT_OBJECT:
        case VSS_STMT_INTERFACE:
        case VSS_STMT_CHOICES:
        case VSS_STMT_SHAPE:
        case VSS_STMT_FIELD:
        case VSS_STMT_YIELD:
        case VSS_STMT_SET_ITEM:
        case VSS_STMT_DEREF_ASSIGN:
        case VSS_STMT_EMIT:
        case VSS_STMT_CHECKPOINT:
        case VSS_STMT_STEP:
        case VSS_STMT_RETRY:
            return flow_normal();
    }

    return flow_error(stmt->line, stmt->column, "Unknown statement kind.");
}

VSS_FlowResult vss_interpret(VSS_Block block, VSS_Env *env) {
    for (size_t i = 0; i < block.count; i++) {
        VSS_FlowResult res = exec_stmt(block.statements[i], env);
        if (res.type != VSS_FLOW_NORMAL) {
            return res;
        }
    }
    return flow_normal();
}
