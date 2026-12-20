/**
 * VSS Compiler Explorer Pipeline & JSON Serializer (ISO C99)
 *
 * This module connects the VSS compilation stages so that a browser or CLI
 * tool can inspect a program moving through the nine compilation phases:
 *   1. Source Reading (line-by-line indexing)
 *   2. Lexical Analysis (tokenization with pre-assigned sequential token IDs)
 *   3. Parsing (AST nodes with stable IDs linked to source token spans)
 *   4. Symbol Collection (Pass 1: blueprint, interface, object, shape symbols)
 *   5. Inheritance & Interface Checks (Pass 2: acyclic hierarchy and arity checks)
 *   6. Type Checking (Pass 3: static & inferred type compatibility)
 *   7. Bytecode Generation (functions, opcodes, operands, and provenance)
 *   8. Constant Pool & Chunk Layout (raw bytes, constant pool, line/ast/tok maps)
 *   9. VM Execution (output buffer capture, step limits, and execution trace)
 *
 * Cross-stage linked highlighting works because:
 *   - Each token gets an integer ID: 0, 1, 2, ...
 *   - Each AST node gets an integer ID: 0, 1, 2, ...
 *   - Bytecode instructions inherit the AST ID and token ID of the AST node
 *     that generated them.
 *   - The browser UI matches elements sharing the same data-tok-id or data-ast-id.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "explorer.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "compiler.h"
#include "chunk.h"
#include "vm.h"
#include "interpreter.h"
#include "value.h"

/* -------------------------------------------------------------------------
 * Growable UTF-8 / JSON String Buffer Helpers
 * ------------------------------------------------------------------------- */

void vss_json_buf_init(VSS_JsonBuf *buf) {
    buf->data = NULL;
    buf->len = 0;
    buf->cap = 0;
}

void vss_json_buf_free(VSS_JsonBuf *buf) {
    free(buf->data);
    buf->data = NULL;
    buf->len = 0;
    buf->cap = 0;
}

static void json_buf_ensure(VSS_JsonBuf *buf, size_t extra) {
    size_t needed = buf->len + extra + 1;
    if (needed <= buf->cap) return;
    size_t new_cap = buf->cap == 0 ? 512 : buf->cap;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    char *grown = realloc(buf->data, new_cap);
    if (!grown) return;
    buf->data = grown;
    buf->cap = new_cap;
    if (buf->len == 0) {
        buf->data[0] = '\0';
    }
}

void vss_json_buf_append_n(VSS_JsonBuf *buf, const char *str, size_t n) {
    if (!str && n == 0) {
        json_buf_ensure(buf, 0);
        return;
    }
    if (!str) return;
    json_buf_ensure(buf, n);
    if (!buf->data) return;
    memcpy(buf->data + buf->len, str, n);
    buf->len += n;
    buf->data[buf->len] = '\0';
}

void vss_json_buf_append(VSS_JsonBuf *buf, const char *str) {
    if (!str) return;
    vss_json_buf_append_n(buf, str, strlen(str));
}

void vss_json_buf_appendf(VSS_JsonBuf *buf, const char *fmt, ...) {
    va_list args1, args2;
    va_start(args1, fmt);
    va_copy(args2, args1);
    int n = vsnprintf(NULL, 0, fmt, args1);
    va_end(args1);
    if (n < 0) {
        va_end(args2);
        return;
    }
    json_buf_ensure(buf, (size_t)n);
    if (buf->data) {
        vsnprintf(buf->data + buf->len, (size_t)n + 1, fmt, args2);
        buf->len += (size_t)n;
    }
    va_end(args2);
}

void vss_json_buf_append_json_str_n(VSS_JsonBuf *buf, const char *str, size_t n) {
    vss_json_buf_append_n(buf, "\"", 1);
    if (str) {
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)str[i];
            switch (c) {
                case '\"': vss_json_buf_append(buf, "\\\""); break;
                case '\\': vss_json_buf_append(buf, "\\\\"); break;
                case '\b': vss_json_buf_append(buf, "\\b"); break;
                case '\f': vss_json_buf_append(buf, "\\f"); break;
                case '\n': vss_json_buf_append(buf, "\\n"); break;
                case '\r': vss_json_buf_append(buf, "\\r"); break;
                case '\t': vss_json_buf_append(buf, "\\t"); break;
                default:
                    if (c < 0x20) {
                        vss_json_buf_appendf(buf, "\\u%04x", (unsigned int)c);
                    } else {
                        char ch = (char)c;
                        vss_json_buf_append_n(buf, &ch, 1);
                    }
                    break;
            }
        }
    }
    vss_json_buf_append_n(buf, "\"", 1);
}

void vss_json_buf_append_json_str(VSS_JsonBuf *buf, const char *str) {
    if (!str) {
        vss_json_buf_append(buf, "null");
        return;
    }
    vss_json_buf_append_json_str_n(buf, str, strlen(str));
}

/* -------------------------------------------------------------------------
 * Explorer Session State
 * ------------------------------------------------------------------------- */

typedef struct {
    VSS_ObjFunction *func;
    int ast_id;
    int token_id;
} ExplorerFuncEntry;

static struct {
    bool active;
    bool paused;

    /* Pre-lexed tokens */
    VSS_Token *tokens;
    size_t token_count;

    /* ID allocation & compiler provenance */
    int next_ast_id;
    int cur_ast_id;
    int cur_token_id;

    /* First error encountered */
    bool has_error;
    char *error_stage;
    int error_line;
    int error_column;
    char *error_message;

    /* Stage 4, 5, 6 accumulated JSON array element streams */
    VSS_JsonBuf pass1_items;
    bool pass1_has_item;
    VSS_JsonBuf pass2_items;
    bool pass2_has_item;
    VSS_JsonBuf pass3_items;
    bool pass3_has_item;

    /* Stage 7 & 8 recorded compiled functions */
    ExplorerFuncEntry *funcs;
    size_t func_count;
    size_t func_cap;

    /* Stage 9 VM Execution tracking */
    long step_count;
    long step_limit;
    VSS_JsonBuf say_output;
    VSS_JsonBuf say_events;
    bool say_events_has_item;
    VSS_JsonBuf trace_items;
    bool trace_has_item;
    int trace_count;
    bool trace_truncated;
    jmp_buf *vm_abort_jmp;

    /* Latest serialized JSON result (reused across explorer invocations) */
    VSS_JsonBuf result_json;
} g_exp = {0};

#define EXPLORER_TRACE_CAP 2000

static char *exp_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *copy = malloc(n + 1);
    if (copy) memcpy(copy, s, n + 1);
    return copy;
}

static void reset_run_state(void) {
    free(g_exp.tokens);
    g_exp.tokens = NULL;
    g_exp.token_count = 0;

    g_exp.next_ast_id = 0;
    g_exp.cur_ast_id = -1;
    g_exp.cur_token_id = -1;

    g_exp.has_error = false;
    free(g_exp.error_stage);
    g_exp.error_stage = NULL;
    g_exp.error_line = 0;
    g_exp.error_column = 0;
    free(g_exp.error_message);
    g_exp.error_message = NULL;

    vss_json_buf_free(&g_exp.pass1_items);
    vss_json_buf_init(&g_exp.pass1_items);
    g_exp.pass1_has_item = false;

    vss_json_buf_free(&g_exp.pass2_items);
    vss_json_buf_init(&g_exp.pass2_items);
    g_exp.pass2_has_item = false;

    vss_json_buf_free(&g_exp.pass3_items);
    vss_json_buf_init(&g_exp.pass3_items);
    g_exp.pass3_has_item = false;

    for (size_t i = 0; i < g_exp.func_count; i++) {
        vss_function_release(g_exp.funcs[i].func);
    }
    free(g_exp.funcs);
    g_exp.funcs = NULL;
    g_exp.func_count = 0;
    g_exp.func_cap = 0;

    g_exp.step_count = 0;
    g_exp.step_limit = VSS_EXPLORER_DEFAULT_STEP_LIMIT;

    vss_json_buf_free(&g_exp.say_output);
    vss_json_buf_init(&g_exp.say_output);

    vss_json_buf_free(&g_exp.say_events);
    vss_json_buf_init(&g_exp.say_events);
    g_exp.say_events_has_item = false;

    vss_json_buf_free(&g_exp.trace_items);
    vss_json_buf_init(&g_exp.trace_items);
    g_exp.trace_has_item = false;
    g_exp.trace_count = 0;
    g_exp.trace_truncated = false;
    g_exp.vm_abort_jmp = NULL;
}

bool vss_explorer_is_active(void) {
    return g_exp.active && !g_exp.paused;
}

void vss_explorer_set_paused(bool paused) {
    g_exp.paused = paused;
}

bool vss_explorer_has_error(void) {
    return g_exp.has_error;
}

void vss_explorer_report_error(const char *stage, int line, int column, const char *message) {
    if (!g_exp.active || g_exp.paused || g_exp.has_error) return;
    g_exp.has_error = true;
    g_exp.error_stage = exp_strdup(stage ? stage : "Unknown Stage");
    g_exp.error_line = line;
    g_exp.error_column = column;
    g_exp.error_message = exp_strdup(message ? message : "Unknown error");
}

int vss_explorer_next_ast_id(void) {
    if (!g_exp.active || g_exp.paused) return -1;
    return g_exp.next_ast_id++;
}

void vss_explorer_set_current_provenance(int ast_id, int token_id) {
    g_exp.cur_ast_id = ast_id;
    g_exp.cur_token_id = token_id;
}

void vss_explorer_get_current_provenance(int *ast_id, int *token_id) {
    if (ast_id) *ast_id = g_exp.cur_ast_id;
    if (token_id) *token_id = g_exp.cur_token_id;
}

void vss_explorer_record_symbol(const char *kind, const char *name, const char *detail,
                                int ast_id, int token_id, int line, int column) {
    if (!vss_explorer_is_active()) return;
    if (g_exp.pass1_has_item) vss_json_buf_append(&g_exp.pass1_items, ",");
    g_exp.pass1_has_item = true;
    vss_json_buf_append(&g_exp.pass1_items, "{\"kind\":");
    vss_json_buf_append_json_str(&g_exp.pass1_items, kind);
    vss_json_buf_append(&g_exp.pass1_items, ",\"name\":");
    vss_json_buf_append_json_str(&g_exp.pass1_items, name);
    vss_json_buf_append(&g_exp.pass1_items, ",\"detail\":");
    vss_json_buf_append_json_str(&g_exp.pass1_items, detail ? detail : "");
    vss_json_buf_appendf(&g_exp.pass1_items,
                         ",\"ast_id\":%d,\"token_id\":%d,\"line\":%d,\"column\":%d}",
                         ast_id, token_id, line, column);
}

void vss_explorer_record_inheritance_check(const char *check_kind, const char *class_name,
                                           const char *target_name, bool passed,
                                           const char *detail, int ast_id, int token_id,
                                           int line, int column) {
    if (!vss_explorer_is_active()) return;
    if (g_exp.pass2_has_item) vss_json_buf_append(&g_exp.pass2_items, ",");
    g_exp.pass2_has_item = true;
    vss_json_buf_append(&g_exp.pass2_items, "{\"check\":");
    vss_json_buf_append_json_str(&g_exp.pass2_items, check_kind);
    vss_json_buf_append(&g_exp.pass2_items, ",\"class_name\":");
    vss_json_buf_append_json_str(&g_exp.pass2_items, class_name);
    vss_json_buf_append(&g_exp.pass2_items, ",\"target\":");
    vss_json_buf_append_json_str(&g_exp.pass2_items, target_name);
    vss_json_buf_appendf(&g_exp.pass2_items, ",\"passed\":%s,\"detail\":", passed ? "true" : "false");
    vss_json_buf_append_json_str(&g_exp.pass2_items, detail ? detail : "");
    vss_json_buf_appendf(&g_exp.pass2_items,
                         ",\"ast_id\":%d,\"token_id\":%d,\"line\":%d,\"column\":%d}",
                         ast_id, token_id, line, column);
}

void vss_explorer_record_type_check(const char *kind, const char *name,
                                    const char *declared_type, const char *inferred_type,
                                    bool compatible, int ast_id, int token_id,
                                    int line, int column) {
    if (!vss_explorer_is_active()) return;
    if (g_exp.pass3_has_item) vss_json_buf_append(&g_exp.pass3_items, ",");
    g_exp.pass3_has_item = true;
    vss_json_buf_append(&g_exp.pass3_items, "{\"kind\":");
    vss_json_buf_append_json_str(&g_exp.pass3_items, kind);
    vss_json_buf_append(&g_exp.pass3_items, ",\"name\":");
    vss_json_buf_append_json_str(&g_exp.pass3_items, name);
    vss_json_buf_append(&g_exp.pass3_items, ",\"declared_type\":");
    vss_json_buf_append_json_str(&g_exp.pass3_items, declared_type ? declared_type : "any");
    vss_json_buf_append(&g_exp.pass3_items, ",\"inferred_type\":");
    vss_json_buf_append_json_str(&g_exp.pass3_items, inferred_type ? inferred_type : "any");
    vss_json_buf_appendf(&g_exp.pass3_items,
                         ",\"compatible\":%s,\"ast_id\":%d,\"token_id\":%d,\"line\":%d,\"column\":%d}",
                         compatible ? "true" : "false", ast_id, token_id, line, column);
}

void vss_explorer_record_function(VSS_ObjFunction *func, int ast_id, int token_id) {
    if (!vss_explorer_is_active() || !func) return;
    if (g_exp.func_count >= g_exp.func_cap) {
        size_t new_cap = g_exp.func_cap == 0 ? 8 : g_exp.func_cap * 2;
        ExplorerFuncEntry *grown = realloc(g_exp.funcs, new_cap * sizeof(ExplorerFuncEntry));
        if (!grown) return;
        g_exp.funcs = grown;
        g_exp.func_cap = new_cap;
    }
    vss_function_retain(func);
    g_exp.funcs[g_exp.func_count].func = func;
    g_exp.funcs[g_exp.func_count].ast_id = ast_id;
    g_exp.funcs[g_exp.func_count].token_id = token_id;
    g_exp.func_count++;
}

void vss_explorer_append_output(const char *text, bool add_newline) {
    if (!g_exp.active) return;
    if (text) vss_json_buf_append(&g_exp.say_output, text);
    if (add_newline) vss_json_buf_append_n(&g_exp.say_output, "\n", 1);
}

void vss_explorer_record_say_event(const char *text, int line, int offset,
                                   int ast_id, int token_id) {
    if (!vss_explorer_is_active()) return;
    if (g_exp.say_events_has_item) vss_json_buf_append(&g_exp.say_events, ",");
    g_exp.say_events_has_item = true;
    vss_json_buf_append(&g_exp.say_events, "{\"text\":");
    vss_json_buf_append_json_str(&g_exp.say_events, text ? text : "");
    vss_json_buf_appendf(&g_exp.say_events,
                         ",\"line\":%d,\"offset\":%d,\"ast_id\":%d,\"token_id\":%d}",
                         line, offset, ast_id, token_id);
}

void vss_explorer_set_vm_abort_jmp(jmp_buf *env) {
    g_exp.vm_abort_jmp = env;
}

/* -------------------------------------------------------------------------
 * Opcode Naming & Instruction Length Table (matches vm.c exactly)
 * ------------------------------------------------------------------------- */

static const char *opcode_name(uint8_t op) {
    switch (op) {
        case VSS_OP_CONSTANT:           return "OP_CONSTANT";
        case VSS_OP_CONSTANT_LONG:      return "OP_CONSTANT_LONG";
        case VSS_OP_EMPTY:              return "OP_EMPTY";
        case VSS_OP_TRUE:               return "OP_TRUE";
        case VSS_OP_FALSE:              return "OP_FALSE";
        case VSS_OP_POP:                return "OP_POP";
        case VSS_OP_GET_LOCAL:          return "OP_GET_LOCAL";
        case VSS_OP_SET_LOCAL:          return "OP_SET_LOCAL";
        case VSS_OP_GET_GLOBAL:         return "OP_GET_GLOBAL";
        case VSS_OP_GET_GLOBAL_LONG:    return "OP_GET_GLOBAL_LONG";
        case VSS_OP_DEFINE_GLOBAL:      return "OP_DEFINE_GLOBAL";
        case VSS_OP_DEFINE_GLOBAL_LONG: return "OP_DEFINE_GLOBAL_LONG";
        case VSS_OP_SET_GLOBAL:         return "OP_SET_GLOBAL";
        case VSS_OP_SET_GLOBAL_LONG:    return "OP_SET_GLOBAL_LONG";
        case VSS_OP_GET_UPVALUE:        return "OP_GET_UPVALUE";
        case VSS_OP_SET_UPVALUE:        return "OP_SET_UPVALUE";
        case VSS_OP_ADD:                return "OP_ADD";
        case VSS_OP_SUB:                return "OP_SUB";
        case VSS_OP_MUL:                return "OP_MUL";
        case VSS_OP_DIV:                return "OP_DIV";
        case VSS_OP_MOD:                return "OP_MOD";
        case VSS_OP_NOT:                return "OP_NOT";
        case VSS_OP_NEGATE:             return "OP_NEGATE";
        case VSS_OP_ABOVE:              return "OP_ABOVE";
        case VSS_OP_BELOW:              return "OP_BELOW";
        case VSS_OP_AT_LEAST:           return "OP_AT_LEAST";
        case VSS_OP_AT_MOST:            return "OP_AT_MOST";
        case VSS_OP_SAME_AS:            return "OP_SAME_AS";
        case VSS_OP_NOT_SAME_AS:        return "OP_NOT_SAME_AS";
        case VSS_OP_SAY:                return "OP_SAY";
        case VSS_OP_JUMP:               return "OP_JUMP";
        case VSS_OP_JUMP_IF_FALSE:      return "OP_JUMP_IF_FALSE";
        case VSS_OP_LOOP:               return "OP_LOOP";
        case VSS_OP_CALL:               return "OP_CALL";
        case VSS_OP_CLOSURE:            return "OP_CLOSURE";
        case VSS_OP_RETURN:             return "OP_RETURN";
        case VSS_OP_YIELD:              return "OP_YIELD";
        case VSS_OP_BUILD_LIST:         return "OP_BUILD_LIST";
        case VSS_OP_BUILD_MAP:          return "OP_BUILD_MAP";
        case VSS_OP_GET_ITEM:           return "OP_GET_ITEM";
        case VSS_OP_PUT_ITEM:           return "OP_PUT_ITEM";
        case VSS_OP_GET_FIELD:          return "OP_GET_FIELD";
        case VSS_OP_SET_FIELD:          return "OP_SET_FIELD";
        case VSS_OP_SIZE_OF:            return "OP_SIZE_OF";
        case VSS_OP_EXISTS:             return "OP_EXISTS";
        case VSS_OP_READ_FILE:          return "OP_READ_FILE";
        case VSS_OP_WRITE_FILE:         return "OP_WRITE_FILE";
        case VSS_OP_ADD_FILE:           return "OP_ADD_FILE";
        case VSS_OP_ERASE_FILE:         return "OP_ERASE_FILE";
        case VSS_OP_ATTEMPT:            return "OP_ATTEMPT";
        case VSS_OP_ATTEMPT_TYPED:      return "OP_ATTEMPT_TYPED";
        case VSS_OP_RAISE:              return "OP_RAISE";
        case VSS_OP_END_ATTEMPT:        return "OP_END_ATTEMPT";
        case VSS_OP_FINALLY:            return "OP_FINALLY";
        case VSS_OP_MATCH_ERR:          return "OP_MATCH_ERR";
        case VSS_OP_RETHROW:            return "OP_RETHROW";
        case VSS_OP_RETHROW_AT:         return "OP_RETHROW_AT";
        case VSS_OP_UNWIND:             return "OP_UNWIND";
        case VSS_OP_GRAB:               return "OP_GRAB";
        case VSS_OP_GRAB_LONG:          return "OP_GRAB_LONG";
        case VSS_OP_GRAB_AS:            return "OP_GRAB_AS";
        case VSS_OP_GRAB_AS_LONG:       return "OP_GRAB_AS_LONG";
        case VSS_OP_HI_HTMVSS:          return "OP_HI_HTMVSS";
        case VSS_OP_BYE_HTMVSS:         return "OP_BYE_HTMVSS";
        case VSS_OP_CLASS:              return "OP_CLASS";
        case VSS_OP_CLASS_LONG:         return "OP_CLASS_LONG";
        case VSS_OP_ENUM:               return "OP_ENUM";
        case VSS_OP_GET_MEMBER:         return "OP_GET_MEMBER";
        case VSS_OP_SET_MEMBER:         return "OP_SET_MEMBER";
        case VSS_OP_GET_PARENT:         return "OP_GET_PARENT";
        case VSS_OP_PORTION:            return "OP_PORTION";
        case VSS_OP_GET_REAR:           return "OP_GET_REAR";
        case VSS_OP_IN:                 return "OP_IN";
        case VSS_OP_SET_ITEM:           return "OP_SET_ITEM";
        case VSS_OP_IS_LIST:            return "OP_IS_LIST";
        case VSS_OP_IS_MAP:             return "OP_IS_MAP";
        case VSS_OP_IS_TYPE:            return "OP_IS_TYPE";
        case VSS_OP_IS_TYPE_LONG:       return "OP_IS_TYPE_LONG";
        case VSS_OP_RANGE_CHECK:        return "OP_RANGE_CHECK";
        case VSS_OP_ITER_NEXT:          return "OP_ITER_NEXT";
        default:                        return "OP_UNKNOWN";
    }
}

bool vss_explorer_vm_before_step(const char *func_name, int offset, uint8_t opcode,
                                 int line, int ast_id, int token_id) {
    if (!vss_explorer_is_active()) return true;
    if (g_exp.step_count >= g_exp.step_limit) {
        return false;
    }
    g_exp.step_count++;
    if (g_exp.trace_count < EXPLORER_TRACE_CAP) {
        if (g_exp.trace_has_item) vss_json_buf_append(&g_exp.trace_items, ",");
        g_exp.trace_has_item = true;
        vss_json_buf_appendf(&g_exp.trace_items, "{\"step\":%ld,\"func\":", g_exp.step_count);
        vss_json_buf_append_json_str(&g_exp.trace_items, func_name ? func_name : "__main__");
        vss_json_buf_appendf(&g_exp.trace_items,
                             ",\"offset\":%d,\"opcode\":\"%s\",\"line\":%d,\"ast_id\":%d,\"token_id\":%d}",
                             offset, opcode_name(opcode), line, ast_id, token_id);
        g_exp.trace_count++;
    } else {
        g_exp.trace_truncated = true;
    }
    return true;
}

void vss_explorer_vm_abort(const char *stage, int line, int column, const char *message) {
    vss_explorer_report_error(stage, line, column, message);
    if (g_exp.vm_abort_jmp != NULL) {
        longjmp(*g_exp.vm_abort_jmp, 1);
    }
}

/* -------------------------------------------------------------------------
 * AST JSON Serialization (Stage 3: Parsing)
 * ------------------------------------------------------------------------- */

static const char *expr_kind_name(VSS_ExprKind k) {
    switch (k) {
        case VSS_EXPR_NUMBER:         return "Number";
        case VSS_EXPR_STRING:         return "String";
        case VSS_EXPR_BOOL:           return "Bool";
        case VSS_EXPR_EMPTY:          return "Empty";
        case VSS_EXPR_NAME:           return "Name";
        case VSS_EXPR_BINARY:         return "Binary";
        case VSS_EXPR_UNARY:          return "Unary";
        case VSS_EXPR_LIST:           return "List";
        case VSS_EXPR_MAP:            return "Map";
        case VSS_EXPR_ITEM_ACCESS:    return "ItemAccess";
        case VSS_EXPR_FIELD_ACCESS:   return "FieldAccess";
        case VSS_EXPR_CALL:           return "Call";
        case VSS_EXPR_MINE:           return "Mine";
        case VSS_EXPR_PARENT:         return "Parent";
        case VSS_EXPR_STRUCT_LITERAL: return "ShapeLiteral";
        case VSS_EXPR_CLOSURE:        return "Closure";
        case VSS_EXPR_PORTION:        return "Portion";
        case VSS_EXPR_REAR_ACCESS:    return "RearAccess";
        case VSS_EXPR_LIST_COMP:      return "ListComp";
        case VSS_EXPR_MAP_COMP:       return "MapComp";
        default:                      return "UnknownExpr";
    }
}

static const char *stmt_kind_name(VSS_StmtKind k) {
    switch (k) {
        case VSS_STMT_MAKE:         return "Make";
        case VSS_STMT_KEEP:         return "Keep";
        case VSS_STMT_ASSIGN:       return "Assign";
        case VSS_STMT_SAY:          return "Say";
        case VSS_STMT_WHEN:         return "When";
        case VSS_STMT_REPEAT_COUNT: return "RepeatCount";
        case VSS_STMT_REPEAT_RANGE: return "RepeatRange";
        case VSS_STMT_REPEAT_EACH:  return "RepeatEach";
        case VSS_STMT_DURING:       return "During";
        case VSS_STMT_LEAVE:        return "Leave";
        case VSS_STMT_SKIP:         return "Skip";
        case VSS_STMT_TASK:         return "Task";
        case VSS_STMT_SEND:         return "Send";
        case VSS_STMT_GRAB:         return "Grab";
        case VSS_STMT_ATTEMPT:      return "Attempt";
        case VSS_STMT_RAISE:        return "Raise";
        case VSS_STMT_CHOOSE:       return "Choose";
        case VSS_STMT_MATCH:        return "Match";
        case VSS_STMT_PUT:          return "Put";
        case VSS_STMT_SET_FIELD:    return "SetField";
        case VSS_STMT_SET_ITEM:     return "SetItem";
        case VSS_STMT_HI_HTMVSS:    return "HiHtmvss";
        case VSS_STMT_BYE_HTMVSS:   return "ByeHtmvss";
        case VSS_STMT_EXPR:         return "ExprStmt";
        case VSS_STMT_OBJECT:       return "Object";
        case VSS_STMT_INTERFACE:    return "Interface";
        case VSS_STMT_CHOICES:      return "Choices";
        case VSS_STMT_SHAPE:        return "Shape";
        case VSS_STMT_FIELD:        return "Field";
        case VSS_STMT_YIELD:        return "Yield";
        case VSS_STMT_UNPACK:       return "Unpack";
        default:                    return "UnknownStmt";
    }
}

static void serialize_stmt(VSS_JsonBuf *b, VSS_Stmt *stmt);

static void serialize_block(VSS_JsonBuf *b, VSS_Block block) {
    vss_json_buf_append(b, "[");
    for (size_t i = 0; i < block.count; i++) {
        if (i > 0) vss_json_buf_append(b, ",");
        serialize_stmt(b, block.statements[i]);
    }
    vss_json_buf_append(b, "]");
}

static void serialize_expr(VSS_JsonBuf *b, VSS_Expr *expr) {
    if (!expr) {
        vss_json_buf_append(b, "null");
        return;
    }
    vss_json_buf_appendf(b,
        "{\"id\":%d,\"kind\":\"%s\",\"line\":%d,\"column\":%d,"
        "\"token_id\":%d,\"token_start_id\":%d,\"token_end_id\":%d",
        expr->id, expr_kind_name(expr->kind), expr->line, expr->column,
        expr->token_id, expr->token_start_id, expr->token_end_id);

    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
            vss_json_buf_appendf(b, ",\"value\":%.15g", expr->as.number);
            break;
        case VSS_EXPR_STRING:
            vss_json_buf_append(b, ",\"value\":");
            vss_json_buf_append_json_str(b, expr->as.string);
            break;
        case VSS_EXPR_BOOL:
            vss_json_buf_appendf(b, ",\"value\":%s", expr->as.boolean ? "true" : "false");
            break;
        case VSS_EXPR_NAME:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, expr->as.name);
            break;
        case VSS_EXPR_BINARY:
            vss_json_buf_append(b, ",\"op\":");
            vss_json_buf_append_json_str(b, vss_token_type_name(expr->as.binary.op));
            vss_json_buf_append(b, ",\"left\":");
            serialize_expr(b, expr->as.binary.left);
            vss_json_buf_append(b, ",\"right\":");
            serialize_expr(b, expr->as.binary.right);
            break;
        case VSS_EXPR_UNARY:
            vss_json_buf_append(b, ",\"op\":");
            vss_json_buf_append_json_str(b, vss_token_type_name(expr->as.unary.op));
            vss_json_buf_append(b, ",\"operand\":");
            serialize_expr(b, expr->as.unary.operand);
            break;
        case VSS_EXPR_LIST:
            vss_json_buf_append(b, ",\"elements\":[");
            for (size_t i = 0; i < expr->as.list.count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                serialize_expr(b, expr->as.list.elements[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_EXPR_MAP:
            vss_json_buf_append(b, ",\"entries\":[");
            for (size_t i = 0; i < expr->as.map.count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"key\":");
                vss_json_buf_append_json_str(b, expr->as.map.keys[i]);
                vss_json_buf_append(b, ",\"value\":");
                serialize_expr(b, expr->as.map.values[i]);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_EXPR_ITEM_ACCESS:
            vss_json_buf_append(b, ",\"target\":");
            serialize_expr(b, expr->as.item_access.list);
            vss_json_buf_append(b, ",\"index\":");
            serialize_expr(b, expr->as.item_access.index);
            break;
        case VSS_EXPR_FIELD_ACCESS:
            vss_json_buf_append(b, ",\"target\":");
            serialize_expr(b, expr->as.field_access.map);
            vss_json_buf_append(b, ",\"field\":");
            serialize_expr(b, expr->as.field_access.field);
            break;
        case VSS_EXPR_CALL:
            vss_json_buf_append(b, ",\"callee\":");
            serialize_expr(b, expr->as.call.callee);
            vss_json_buf_append(b, ",\"args\":[");
            for (size_t i = 0; i < expr->as.call.count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                serialize_expr(b, expr->as.call.args[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_EXPR_STRUCT_LITERAL:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, expr->as.struct_literal.name);
            vss_json_buf_append(b, ",\"fields\":[");
            for (size_t i = 0; i < expr->as.struct_literal.count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"key\":");
                vss_json_buf_append_json_str(b, expr->as.struct_literal.keys[i]);
                vss_json_buf_append(b, ",\"value\":");
                serialize_expr(b, expr->as.struct_literal.values[i]);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_EXPR_CLOSURE:
            vss_json_buf_append(b, ",\"params\":[");
            for (size_t i = 0; i < expr->as.closure.param_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append_json_str(b, expr->as.closure.params[i]);
            }
            vss_json_buf_append(b, "],\"body\":");
            serialize_block(b, expr->as.closure.body);
            break;
        case VSS_EXPR_PORTION:
            vss_json_buf_append(b, ",\"sequence\":");
            serialize_expr(b, expr->as.portion.sequence);
            vss_json_buf_append(b, ",\"start\":");
            serialize_expr(b, expr->as.portion.start);
            vss_json_buf_append(b, ",\"stop\":");
            serialize_expr(b, expr->as.portion.stop);
            vss_json_buf_appendf(b, ",\"inclusive\":%s", expr->as.portion.is_inclusive ? "true" : "false");
            break;
        case VSS_EXPR_REAR_ACCESS:
            vss_json_buf_append(b, ",\"sequence\":");
            serialize_expr(b, expr->as.rear_access.sequence);
            vss_json_buf_append(b, ",\"offset\":");
            serialize_expr(b, expr->as.rear_access.offset);
            break;
        case VSS_EXPR_LIST_COMP:
            vss_json_buf_append(b, ",\"expr\":");
            serialize_expr(b, expr->as.list_comp.expr);
            vss_json_buf_append(b, ",\"var_name\":");
            vss_json_buf_append_json_str(b, expr->as.list_comp.var_name);
            vss_json_buf_append(b, ",\"collection\":");
            serialize_expr(b, expr->as.list_comp.collection);
            vss_json_buf_append(b, ",\"condition\":");
            serialize_expr(b, expr->as.list_comp.condition);
            break;
        case VSS_EXPR_MAP_COMP:
            vss_json_buf_append(b, ",\"key_expr\":");
            serialize_expr(b, expr->as.map_comp.key_expr);
            vss_json_buf_append(b, ",\"value_expr\":");
            serialize_expr(b, expr->as.map_comp.value_expr);
            vss_json_buf_append(b, ",\"var_name\":");
            vss_json_buf_append_json_str(b, expr->as.map_comp.var_name);
            vss_json_buf_append(b, ",\"collection\":");
            serialize_expr(b, expr->as.map_comp.collection);
            vss_json_buf_append(b, ",\"condition\":");
            serialize_expr(b, expr->as.map_comp.condition);
            break;
        default:
            break;
    }
    vss_json_buf_append(b, "}");
}

static void serialize_stmt(VSS_JsonBuf *b, VSS_Stmt *stmt) {
    if (!stmt) {
        vss_json_buf_append(b, "null");
        return;
    }
    vss_json_buf_appendf(b,
        "{\"id\":%d,\"kind\":\"%s\",\"line\":%d,\"column\":%d,"
        "\"token_id\":%d,\"token_start_id\":%d,\"token_end_id\":%d",
        stmt->id, stmt_kind_name(stmt->kind), stmt->line, stmt->column,
        stmt->token_id, stmt->token_start_id, stmt->token_end_id);

    switch (stmt->kind) {
        case VSS_STMT_MAKE:
        case VSS_STMT_KEEP: {
            const char *name = (stmt->kind == VSS_STMT_MAKE) ? stmt->as.make.name : stmt->as.keep.name;
            const char *tname = (stmt->kind == VSS_STMT_MAKE) ? stmt->as.make.type_name : stmt->as.keep.type_name;
            VSS_Expr *init = (stmt->kind == VSS_STMT_MAKE) ? stmt->as.make.initializer : stmt->as.keep.initializer;
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, name);
            vss_json_buf_append(b, ",\"type_name\":");
            vss_json_buf_append_json_str(b, tname);
            vss_json_buf_append(b, ",\"initializer\":");
            serialize_expr(b, init);
            break;
        }
        case VSS_STMT_ASSIGN:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.assign.name);
            vss_json_buf_append(b, ",\"value\":");
            serialize_expr(b, stmt->as.assign.value);
            break;
        case VSS_STMT_SAY:
            vss_json_buf_append(b, ",\"expression\":");
            serialize_expr(b, stmt->as.say.expression);
            break;
        case VSS_STMT_WHEN:
            vss_json_buf_append(b, ",\"branches\":[");
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"condition\":");
                serialize_expr(b, stmt->as.when.branches[i].condition);
                vss_json_buf_append(b, ",\"block\":");
                serialize_block(b, stmt->as.when.branches[i].block);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "],\"otherwise\":");
            serialize_block(b, stmt->as.when.otherwise_branch);
            break;
        case VSS_STMT_REPEAT_COUNT:
            vss_json_buf_append(b, ",\"count\":");
            serialize_expr(b, stmt->as.repeat_count.count_expr);
            vss_json_buf_append(b, ",\"body\":");
            serialize_block(b, stmt->as.repeat_count.body);
            break;
        case VSS_STMT_REPEAT_RANGE:
            vss_json_buf_append(b, ",\"var_name\":");
            vss_json_buf_append_json_str(b, stmt->as.repeat_range.var_name);
            vss_json_buf_append(b, ",\"start\":");
            serialize_expr(b, stmt->as.repeat_range.start);
            vss_json_buf_append(b, ",\"end\":");
            serialize_expr(b, stmt->as.repeat_range.end);
            vss_json_buf_append(b, ",\"body\":");
            serialize_block(b, stmt->as.repeat_range.body);
            break;
        case VSS_STMT_REPEAT_EACH:
            vss_json_buf_append(b, ",\"var_name\":");
            vss_json_buf_append_json_str(b, stmt->as.repeat_each.var_name);
            vss_json_buf_append(b, ",\"collection\":");
            serialize_expr(b, stmt->as.repeat_each.collection);
            vss_json_buf_append(b, ",\"body\":");
            serialize_block(b, stmt->as.repeat_each.body);
            break;
        case VSS_STMT_DURING:
            vss_json_buf_append(b, ",\"condition\":");
            serialize_expr(b, stmt->as.during.condition);
            vss_json_buf_append(b, ",\"body\":");
            serialize_block(b, stmt->as.during.body);
            break;
        case VSS_STMT_TASK:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.task.name);
            vss_json_buf_append(b, ",\"params\":[");
            for (size_t i = 0; i < stmt->as.task.param_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append_json_str(b, stmt->as.task.params[i]);
            }
            vss_json_buf_appendf(b, "],\"is_coroutine\":%s,\"has_gather\":%s,\"body\":",
                                 stmt->as.task.is_coroutine ? "true" : "false",
                                 stmt->as.task.has_gather ? "true" : "false");
            serialize_block(b, stmt->as.task.body);
            break;
        case VSS_STMT_SEND:
            vss_json_buf_append(b, ",\"expression\":");
            serialize_expr(b, stmt->as.send.expression);
            break;
        case VSS_STMT_YIELD:
            vss_json_buf_append(b, ",\"expression\":");
            serialize_expr(b, stmt->as.yield_stmt.expression);
            break;
        case VSS_STMT_GRAB:
            vss_json_buf_append(b, ",\"module\":");
            vss_json_buf_append_json_str(b, stmt->as.grab.module_name);
            if (stmt->as.grab.alias) {
                vss_json_buf_append(b, ",\"alias\":");
                vss_json_buf_append_json_str(b, stmt->as.grab.alias);
            }
            break;
        case VSS_STMT_ATTEMPT:
            vss_json_buf_append(b, ",\"try_body\":");
            serialize_block(b, stmt->as.attempt.try_body);
            vss_json_buf_append(b, ",\"rescues\":[");
            for (size_t i = 0; i < stmt->as.attempt.rescue_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"error_type\":");
                if (stmt->as.attempt.rescues[i].error_type) {
                    vss_json_buf_append_json_str(b, stmt->as.attempt.rescues[i].error_type);
                } else {
                    vss_json_buf_append(b, "null");
                }
                vss_json_buf_append(b, ",\"problem_var\":");
                vss_json_buf_append_json_str(b, stmt->as.attempt.rescues[i].problem_var);
                vss_json_buf_append(b, ",\"rescue_body\":");
                serialize_block(b, stmt->as.attempt.rescues[i].body);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "],\"always_body\":");
            serialize_block(b, stmt->as.attempt.always_body);
            break;
        case VSS_STMT_CHOOSE:
            vss_json_buf_append(b, ",\"expr\":");
            serialize_expr(b, stmt->as.choose.expr);
            vss_json_buf_append(b, ",\"cases\":[");
            for (size_t i = 0; i < stmt->as.choose.case_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"expr\":");
                serialize_expr(b, stmt->as.choose.cases[i].expr);
                vss_json_buf_append(b, ",\"block\":");
                serialize_block(b, stmt->as.choose.cases[i].block);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "],\"otherwise\":");
            serialize_block(b, stmt->as.choose.otherwise_branch);
            break;
        case VSS_STMT_MATCH:
            vss_json_buf_append(b, ",\"expr\":");
            serialize_expr(b, stmt->as.match_stmt.expr);
            vss_json_buf_append(b, ",\"arms\":[");
            for (size_t i = 0; i < stmt->as.match_stmt.arm_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append(b, "{\"has_guard\":");
                vss_json_buf_append(b, stmt->as.match_stmt.arms[i].guard ? "true" : "false");
                if (stmt->as.match_stmt.arms[i].guard) {
                    vss_json_buf_append(b, ",\"guard\":");
                    serialize_expr(b, stmt->as.match_stmt.arms[i].guard);
                }
                vss_json_buf_append(b, ",\"block\":");
                serialize_block(b, stmt->as.match_stmt.arms[i].block);
                vss_json_buf_append(b, "}");
            }
            vss_json_buf_append(b, "],\"otherwise\":");
            serialize_block(b, stmt->as.match_stmt.otherwise_branch);
            break;
        case VSS_STMT_PUT:
            vss_json_buf_append(b, ",\"value\":");
            serialize_expr(b, stmt->as.put.value);
            vss_json_buf_append(b, ",\"list\":");
            serialize_expr(b, stmt->as.put.list);
            break;
        case VSS_STMT_SET_FIELD:
            vss_json_buf_append(b, ",\"target\":");
            serialize_expr(b, stmt->as.set_field.map);
            vss_json_buf_append(b, ",\"field\":");
            serialize_expr(b, stmt->as.set_field.field);
            vss_json_buf_append(b, ",\"value\":");
            serialize_expr(b, stmt->as.set_field.value);
            break;
        case VSS_STMT_SET_ITEM:
            vss_json_buf_append(b, ",\"target\":");
            serialize_expr(b, stmt->as.set_item.list);
            vss_json_buf_append(b, ",\"index\":");
            serialize_expr(b, stmt->as.set_item.index);
            vss_json_buf_append(b, ",\"value\":");
            serialize_expr(b, stmt->as.set_item.value);
            break;
        case VSS_STMT_EXPR:
            vss_json_buf_append(b, ",\"expression\":");
            serialize_expr(b, stmt->as.expr_stmt.expression);
            break;
        case VSS_STMT_OBJECT:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.object_decl.name);
            vss_json_buf_append(b, ",\"parent\":");
            vss_json_buf_append_json_str(b, stmt->as.object_decl.parent_name);
            vss_json_buf_append(b, ",\"interfaces\":[");
            for (size_t i = 0; i < stmt->as.object_decl.interface_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append_json_str(b, stmt->as.object_decl.interfaces[i]);
            }
            vss_json_buf_append(b, "],\"members\":[");
            for (size_t i = 0; i < stmt->as.object_decl.member_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                serialize_stmt(b, stmt->as.object_decl.members[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_STMT_INTERFACE:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.interface_decl.name);
            vss_json_buf_append(b, ",\"tasks\":[");
            for (size_t i = 0; i < stmt->as.interface_decl.task_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                serialize_stmt(b, stmt->as.interface_decl.task_decls[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_STMT_CHOICES:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.choices_decl.name);
            vss_json_buf_append(b, ",\"members\":[");
            for (size_t i = 0; i < stmt->as.choices_decl.member_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append_json_str(b, stmt->as.choices_decl.members[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_STMT_SHAPE:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.shape_decl.name);
            vss_json_buf_append(b, ",\"members\":[");
            for (size_t i = 0; i < stmt->as.shape_decl.member_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                serialize_stmt(b, stmt->as.shape_decl.members[i]);
            }
            vss_json_buf_append(b, "]");
            break;
        case VSS_STMT_FIELD:
            vss_json_buf_append(b, ",\"name\":");
            vss_json_buf_append_json_str(b, stmt->as.field_decl.name);
            vss_json_buf_append(b, ",\"type_name\":");
            vss_json_buf_append_json_str(b, stmt->as.field_decl.type_name);
            vss_json_buf_append(b, ",\"default\":");
            serialize_expr(b, stmt->as.field_decl.default_value);
            break;
        case VSS_STMT_UNPACK:
            vss_json_buf_append(b, ",\"names\":[");
            for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                if (i > 0) vss_json_buf_append(b, ",");
                vss_json_buf_append_json_str(b, stmt->as.unpack.names[i]);
            }
            vss_json_buf_appendf(b, "],\"is_declaration\":%s,\"initializer\":",
                                 stmt->as.unpack.is_declaration ? "true" : "false");
            serialize_expr(b, stmt->as.unpack.initializer);
            break;
        default:
            break;
    }
    vss_json_buf_append(b, "}");
}

/* -------------------------------------------------------------------------
 * Stage 7 & Stage 8 Chunk Decoding Helpers
 * ------------------------------------------------------------------------- */

static const char *value_type_label(VSS_Value v) {
    switch (v.type) {
        case VSS_VAL_NUMBER:   return "number";
        case VSS_VAL_STRING:   return "string";
        case VSS_VAL_BOOL:     return "boolean";
        case VSS_VAL_EMPTY:    return "empty";
        case VSS_VAL_LIST:     return "list";
        case VSS_VAL_MAP:      return "map";
        case VSS_VAL_FUNCTION: return "function";
        case VSS_VAL_CLOSURE:  return "closure";
        case VSS_VAL_NATIVE:       return "native";
        case VSS_VAL_BOUND_NATIVE: return "native";
        case VSS_VAL_CLASS:    return "class";
        case VSS_VAL_INSTANCE: return "instance";
        case VSS_VAL_ENUM:     return "enum";
        case VSS_VAL_ENUM_VAL: return "enum_value";
        case VSS_VAL_BUFFER:   return "buffer";
        default:               return "unknown";
    }
}

/* Decode one instruction at `offset` returning next offset and formatted operand */
static int decode_chunk_instruction(VSS_Chunk *chunk, int offset, char *operand_buf, size_t operand_cap) {
    uint8_t op = chunk->code[offset];
    operand_buf[0] = '\0';

    switch (op) {
        case VSS_OP_CONSTANT:
        case VSS_OP_GET_GLOBAL:
        case VSS_OP_SET_GLOBAL:
        case VSS_OP_GRAB:
        case VSS_OP_CLASS: {
            uint8_t idx = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            if (idx < chunk->const_count) {
                char *vs = vss_value_to_string(chunk->constants[idx]);
                snprintf(operand_buf, operand_cap, "const[%u] (%s)", idx, vs);
                free(vs);
            } else {
                snprintf(operand_buf, operand_cap, "const[%u]", idx);
            }
            return offset + 2;
        }
        case VSS_OP_CONSTANT_LONG:
        case VSS_OP_GET_GLOBAL_LONG:
        case VSS_OP_SET_GLOBAL_LONG:
        case VSS_OP_GRAB_LONG:
        case VSS_OP_CLASS_LONG: {
            if (offset + 3 < chunk->count) {
                uint32_t idx = (uint32_t)chunk->code[offset + 1] |
                               ((uint32_t)chunk->code[offset + 2] << 8) |
                               ((uint32_t)chunk->code[offset + 3] << 16);
                if ((int)idx < chunk->const_count) {
                    char *vs = vss_value_to_string(chunk->constants[idx]);
                    snprintf(operand_buf, operand_cap, "const[%u] (%s)", idx, vs);
                    free(vs);
                } else {
                    snprintf(operand_buf, operand_cap, "const[%u]", idx);
                }
            }
            return offset + 4;
        }
        case VSS_OP_GRAB_AS: {
            uint8_t idx = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            uint8_t alias_idx = (offset + 2 < chunk->count) ? chunk->code[offset + 2] : 0;
            if (idx < chunk->const_count && alias_idx < chunk->const_count) {
                char *vs = vss_value_to_string(chunk->constants[idx]);
                char *as = vss_value_to_string(chunk->constants[alias_idx]);
                snprintf(operand_buf, operand_cap, "const[%u] (%s) as const[%u] (%s)", idx, vs, alias_idx, as);
                free(vs);
                free(as);
            } else {
                snprintf(operand_buf, operand_cap, "const[%u] as const[%u]", idx, alias_idx);
            }
            return offset + 3;
        }
        case VSS_OP_GRAB_AS_LONG: {
            if (offset + 6 < chunk->count) {
                uint32_t idx = (uint32_t)chunk->code[offset + 1] |
                               ((uint32_t)chunk->code[offset + 2] << 8) |
                               ((uint32_t)chunk->code[offset + 3] << 16);
                uint32_t alias_idx = (uint32_t)chunk->code[offset + 4] |
                                     ((uint32_t)chunk->code[offset + 5] << 8) |
                                     ((uint32_t)chunk->code[offset + 6] << 16);
                snprintf(operand_buf, operand_cap, "const[%u] as const[%u]", idx, alias_idx);
            }
            return offset + 7;
        }
        case VSS_OP_GET_LOCAL:
        case VSS_OP_SET_LOCAL:
        case VSS_OP_GET_UPVALUE:
        case VSS_OP_SET_UPVALUE:
        case VSS_OP_CALL:
        case VSS_OP_BUILD_LIST:
        case VSS_OP_BUILD_MAP:
        case VSS_OP_PORTION:
        case VSS_OP_UNWIND: {
            uint8_t b = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            snprintf(operand_buf, operand_cap, "%u", b);
            return offset + 2;
        }
        case VSS_OP_DEFINE_GLOBAL: {
            uint8_t idx = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            uint8_t is_c = (offset + 2 < chunk->count) ? chunk->code[offset + 2] : 0;
            if (idx < chunk->const_count) {
                char *vs = vss_value_to_string(chunk->constants[idx]);
                snprintf(operand_buf, operand_cap, "const[%u] (%s)%s", idx, vs, is_c ? " keep" : "");
                free(vs);
            }
            return offset + 3;
        }
        case VSS_OP_DEFINE_GLOBAL_LONG: {
            if (offset + 4 < chunk->count) {
                uint32_t idx = (uint32_t)chunk->code[offset + 1] |
                               ((uint32_t)chunk->code[offset + 2] << 8) |
                               ((uint32_t)chunk->code[offset + 3] << 16);
                uint8_t is_c = chunk->code[offset + 4];
                snprintf(operand_buf, operand_cap, "const[%u]%s", idx, is_c ? " keep" : "");
            }
            return offset + 5;
        }
        case VSS_OP_ENUM: {
            uint8_t idx = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            uint8_t members = (offset + 2 < chunk->count) ? chunk->code[offset + 2] : 0;
            if (idx < chunk->const_count) {
                char *vs = vss_value_to_string(chunk->constants[idx]);
                snprintf(operand_buf, operand_cap, "enum %s (%u members)", vs, members);
                free(vs);
            }
            return offset + 3;
        }
        case VSS_OP_JUMP:
        case VSS_OP_JUMP_IF_FALSE:
        case VSS_OP_ATTEMPT:
        case VSS_OP_FINALLY:
        case VSS_OP_LOOP: {
            if (offset + 2 < chunk->count) {
                uint16_t jmp = (uint16_t)((chunk->code[offset + 1] << 8) | chunk->code[offset + 2]);
                int target = (op == VSS_OP_LOOP) ? (offset + 3 - jmp) : (offset + 3 + jmp);
                snprintf(operand_buf, operand_cap, "%d -> %d", offset, target);
            }
            return offset + 3;
        }
        case VSS_OP_ITER_NEXT: {
            if (offset + 3 < chunk->count) {
                uint8_t idx_slot = chunk->code[offset + 1];
                uint16_t jmp = (uint16_t)((chunk->code[offset + 2] << 8) | chunk->code[offset + 3]);
                snprintf(operand_buf, operand_cap, "slot[%u] -> %d", idx_slot, offset + 4 + jmp);
            }
            return offset + 4;
        }
        case VSS_OP_MATCH_ERR: {
            if (offset + 2 < chunk->count) {
                uint16_t idx = (uint16_t)((chunk->code[offset + 1] << 8) | chunk->code[offset + 2]);
                if ((int)idx < chunk->const_count) {
                    char *vs = vss_value_to_string(chunk->constants[idx]);
                    snprintf(operand_buf, operand_cap, "type[%u] (%s)", idx, vs);
                    free(vs);
                } else {
                    snprintf(operand_buf, operand_cap, "type[%u]", idx);
                }
            }
            return offset + 3;
        }
        case VSS_OP_ATTEMPT_TYPED: {
            if (offset + 3 < chunk->count) {
                uint16_t jmp = (uint16_t)((chunk->code[offset + 1] << 8) | chunk->code[offset + 2]);
                snprintf(operand_buf, operand_cap, "%d -> %d", offset, offset + 4 + jmp);
            }
            return offset + 4;
        }
        case VSS_OP_CLOSURE: {
            uint8_t idx = (offset + 1 < chunk->count) ? chunk->code[offset + 1] : 0;
            int upvals = 0;
            if (idx < chunk->const_count && chunk->constants[idx].type == VSS_VAL_FUNCTION &&
                chunk->constants[idx].as.function != NULL) {
                VSS_ObjFunction *fn = chunk->constants[idx].as.function;
                upvals = fn->upvalue_count;
                snprintf(operand_buf, operand_cap, "fn %s (upvalues=%d)",
                         fn->name ? fn->name : "<closure>", upvals);
            } else {
                snprintf(operand_buf, operand_cap, "const[%u]", idx);
            }
            return offset + 2 + upvals * 2;
        }
        default:
            return offset + 1;
    }
}

static void serialize_stage_source(VSS_JsonBuf *b, const char *source) {
    size_t len = strlen(source);
    vss_json_buf_append(b, "{\"source\":");
    vss_json_buf_append_json_str_n(b, source, len);
    vss_json_buf_appendf(b, ",\"length\":%zu,\"lines\":[", len);

    int line_no = 1;
    size_t pos = 0;
    bool first_line = true;
    while (pos <= len) {
        size_t start = pos;
        while (pos < len && source[pos] != '\n') pos++;
        size_t line_len = pos - start;
        if (line_len > 0 && source[start + line_len - 1] == '\r') {
            line_len--;
        }
        if (!first_line) vss_json_buf_append(b, ",");
        first_line = false;
        vss_json_buf_appendf(b, "{\"line\":%d,\"start_offset\":%zu,\"length\":%zu,\"text\":",
                             line_no, start, line_len);
        vss_json_buf_append_json_str_n(b, source + start, line_len);
        vss_json_buf_append(b, "}");
        line_no++;
        if (pos == len) break;
        pos++;
    }
    vss_json_buf_appendf(b, "],\"line_count\":%d}", line_no - 1);
}

static void serialize_stage_tokens(VSS_JsonBuf *b, const char *source,
                                   const VSS_Token *tokens, size_t token_count) {
    vss_json_buf_appendf(b, "{\"token_count\":%zu,\"tokens\":[", token_count);
    for (size_t i = 0; i < token_count; i++) {
        const VSS_Token *t = &tokens[i];
        size_t offset = 0;
        if (t->type != VSS_TOKEN_ERROR && t->start && source && t->start >= source) {
            offset = (size_t)(t->start - source);
        }
        if (i > 0) vss_json_buf_append(b, ",");
        vss_json_buf_appendf(b, "{\"id\":%d,\"type\":", t->id);
        vss_json_buf_append_json_str(b, vss_token_type_name(t->type));
        vss_json_buf_append(b, ",\"lexeme\":");
        if (t->type == VSS_TOKEN_NEWLINE) {
            vss_json_buf_append_json_str(b, "\\n");
        } else if (t->type == VSS_TOKEN_EOF) {
            vss_json_buf_append_json_str(b, "");
        } else {
            vss_json_buf_append_json_str_n(b, t->start, t->length);
        }
        vss_json_buf_appendf(b, ",\"line\":%d,\"column\":%d,\"offset\":%zu,\"length\":%zu}",
                             t->line, t->column, offset, t->length);
    }
    vss_json_buf_append(b, "]}");
}

static void serialize_stage_parser(VSS_JsonBuf *b, VSS_Block ast) {
    vss_json_buf_appendf(b, "{\"statement_count\":%zu,\"statements\":", ast.count);
    serialize_block(b, ast);
    vss_json_buf_append(b, "}");
}

static void serialize_stage_compiler(VSS_JsonBuf *b) {
    vss_json_buf_appendf(b, "{\"function_count\":%zu,\"functions\":[", g_exp.func_count);
    for (size_t f = 0; f < g_exp.func_count; f++) {
        ExplorerFuncEntry *e = &g_exp.funcs[f];
        VSS_Chunk *chunk = &e->func->chunk;
        if (f > 0) vss_json_buf_append(b, ",");
        vss_json_buf_appendf(b, "{\"func_id\":%zu,\"name\":", f);
        vss_json_buf_append_json_str(b, e->func->name ? e->func->name : "");
        vss_json_buf_appendf(b,
            ",\"param_count\":%zu,\"upvalue_count\":%d,\"byte_count\":%d,\"const_count\":%d,"
            "\"ast_id\":%d,\"token_id\":%d,\"instructions\":[",
            e->func->param_count, e->func->upvalue_count, chunk->count, chunk->const_count,
            e->ast_id, e->token_id);

        bool first_ins = true;
        char operand[256];
        for (int off = 0; off < chunk->count;) {
            int next_off = decode_chunk_instruction(chunk, off, operand, sizeof(operand));
            int line = chunk->lines ? chunk->lines[off] : 0;
            int aid = chunk->ast_ids ? chunk->ast_ids[off] : -1;
            int tid = chunk->token_ids ? chunk->token_ids[off] : -1;
            if (!first_ins) vss_json_buf_append(b, ",");
            first_ins = false;
            vss_json_buf_appendf(b, "{\"offset\":%d,\"opcode\":\"%s\",\"operand\":",
                                 off, opcode_name(chunk->code[off]));
            vss_json_buf_append_json_str(b, operand);
            vss_json_buf_appendf(b, ",\"line\":%d,\"ast_id\":%d,\"token_id\":%d}",
                                 line, aid, tid);
            off = next_off;
        }
        vss_json_buf_append(b, "]}");
    }
    vss_json_buf_append(b, "]}");
}

static void serialize_stage_chunk(VSS_JsonBuf *b) {
    vss_json_buf_appendf(b, "{\"chunk_count\":%zu,\"chunks\":[", g_exp.func_count);
    for (size_t f = 0; f < g_exp.func_count; f++) {
        ExplorerFuncEntry *e = &g_exp.funcs[f];
        VSS_Chunk *chunk = &e->func->chunk;
        if (f > 0) vss_json_buf_append(b, ",");
        vss_json_buf_appendf(b, "{\"func_id\":%zu,\"name\":", f);
        vss_json_buf_append_json_str(b, e->func->name ? e->func->name : "");
        vss_json_buf_appendf(b, ",\"ast_id\":%d,\"token_id\":%d,\"constants\":[", e->ast_id, e->token_id);

        for (int c = 0; c < chunk->const_count; c++) {
            VSS_Value val = chunk->constants[c];
            char *vs = vss_value_to_string(val);
            if (c > 0) vss_json_buf_append(b, ",");
            vss_json_buf_appendf(b, "{\"index\":%d,\"type\":\"%s\",\"value\":",
                                 c, value_type_label(val));
            vss_json_buf_append_json_str(b, vs);
            vss_json_buf_append(b, "}");
            free(vs);
        }

        vss_json_buf_append(b, "],\"bytes\":[");
        for (int i = 0; i < chunk->count; i++) {
            if (i > 0) vss_json_buf_append(b, ",");
            vss_json_buf_appendf(b, "%u", (unsigned int)chunk->code[i]);
        }

        vss_json_buf_append(b, "],\"lines\":[");
        for (int i = 0; i < chunk->count; i++) {
            if (i > 0) vss_json_buf_append(b, ",");
            vss_json_buf_appendf(b, "%d", chunk->lines ? chunk->lines[i] : 0);
        }

        vss_json_buf_append(b, "],\"ast_ids\":[");
        for (int i = 0; i < chunk->count; i++) {
            if (i > 0) vss_json_buf_append(b, ",");
            vss_json_buf_appendf(b, "%d", chunk->ast_ids ? chunk->ast_ids[i] : -1);
        }

        vss_json_buf_append(b, "],\"token_ids\":[");
        for (int i = 0; i < chunk->count; i++) {
            if (i > 0) vss_json_buf_append(b, ",");
            vss_json_buf_appendf(b, "%d", chunk->token_ids ? chunk->token_ids[i] : -1);
        }

        vss_json_buf_append(b, "],\"layout\":[");
        bool first_ins = true;
        char operand[256];
        for (int off = 0; off < chunk->count;) {
            int next_off = decode_chunk_instruction(chunk, off, operand, sizeof(operand));
            int size = next_off - off;
            int line = chunk->lines ? chunk->lines[off] : 0;
            int aid = chunk->ast_ids ? chunk->ast_ids[off] : -1;
            int tid = chunk->token_ids ? chunk->token_ids[off] : -1;
            if (!first_ins) vss_json_buf_append(b, ",");
            first_ins = false;
            vss_json_buf_appendf(b, "{\"offset\":%d,\"size\":%d,\"opcode\":\"%s\",\"operand\":",
                                 off, size, opcode_name(chunk->code[off]));
            vss_json_buf_append_json_str(b, operand);
            vss_json_buf_appendf(b, ",\"line\":%d,\"ast_id\":%d,\"token_id\":%d}",
                                 line, aid, tid);
            off = next_off;
        }
        vss_json_buf_append(b, "]}");
    }
    vss_json_buf_append(b, "]}");
}

static void serialize_stage_vm(VSS_JsonBuf *b) {
    vss_json_buf_append(b, "{\"output\":");
    vss_json_buf_append_json_str(b, g_exp.say_output.data ? g_exp.say_output.data : "");
    vss_json_buf_appendf(b,
        ",\"steps_executed\":%ld,\"step_limit\":%ld,\"completed\":true,"
        "\"say_events\":[%s],\"trace_truncated\":%s,\"trace\":[%s]}",
        g_exp.step_count, g_exp.step_limit,
        g_exp.say_events.data ? g_exp.say_events.data : "",
        g_exp.trace_truncated ? "true" : "false",
        g_exp.trace_items.data ? g_exp.trace_items.data : "");
}

/* -------------------------------------------------------------------------
 * Pre-lex All Tokens Before Parsing
 * ------------------------------------------------------------------------- */

static bool prelex_source(const char *source, VSS_Token **out_tokens, size_t *out_count) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);

    size_t cap = 64;
    size_t count = 0;
    VSS_Token *arr = malloc(cap * sizeof(VSS_Token));
    if (!arr) {
        vss_explorer_report_error(VSS_STAGE_LEXER, 1, 1, "Out of memory during lexical analysis.");
        return false;
    }

    for (;;) {
        VSS_Token tok = vss_lexer_next(&lexer);
        if (tok.type == VSS_TOKEN_ERROR) {
            vss_explorer_report_error(VSS_STAGE_LEXER, tok.line, tok.column, tok.start);
            free(arr);
            *out_tokens = NULL;
            *out_count = 0;
            return false;
        }
        if (count >= cap) {
            cap *= 2;
            VSS_Token *grown = realloc(arr, cap * sizeof(VSS_Token));
            if (!grown) {
                free(arr);
                vss_explorer_report_error(VSS_STAGE_LEXER, tok.line, tok.column, "Out of memory storing tokens.");
                return false;
            }
            arr = grown;
        }
        tok.id = (int)count;
        arr[count++] = tok;
        if (tok.type == VSS_TOKEN_EOF) break;
    }

    *out_tokens = arr;
    *out_count = count;
    return true;
}

/* -------------------------------------------------------------------------
 * Flag-Gated Pipeline Entry Point
 * ------------------------------------------------------------------------- */

void vss_explorer_free_json(void) {
    reset_run_state();
    vss_json_buf_free(&g_exp.result_json);
}

VSS_EXPLORER_API const char *vss_explore_source_json(const char *source, int step_limit) {
    const char *prev_source = vss_current_source;
    const char *safe_src = source ? source : "";

    reset_run_state();
    vss_json_buf_free(&g_exp.result_json);
    vss_json_buf_init(&g_exp.result_json);

    g_exp.active = true;
    g_exp.paused = false;
    g_exp.step_limit = (step_limit > 0) ? (long)step_limit : (long)VSS_EXPLORER_DEFAULT_STEP_LIMIT;
    vss_current_source = safe_src;

    /* Per-stage serialized JSON fragments (NULL means stage did not complete) */
    VSS_JsonBuf s1, s2, s3, s7, s8, s9;
    bool ok1 = true, ok2 = false, ok3 = false, ok4 = false, ok5 = false, ok6 = false;
    bool ok7 = false, ok8 = false, ok9 = false;
    vss_json_buf_init(&s1);
    vss_json_buf_init(&s2);
    vss_json_buf_init(&s3);
    vss_json_buf_init(&s7);
    vss_json_buf_init(&s8);
    vss_json_buf_init(&s9);

    VSS_Block ast = {NULL, 0};
    VSS_ObjFunction *main_func = NULL;
    bool ast_allocated = false;

    /* Stage 1: Source Reading */
    serialize_stage_source(&s1, safe_src);

    /* Stage 2: Lexical Analysis */
    if (!prelex_source(safe_src, &g_exp.tokens, &g_exp.token_count)) {
        goto emit_json;
    }
    serialize_stage_tokens(&s2, safe_src, g_exp.tokens, g_exp.token_count);
    ok2 = true;

    /* Stage 3: Parsing */
    {
        VSS_Parser parser;
        vss_parser_init_tokens(&parser, g_exp.tokens, g_exp.token_count);
        ast = vss_parse_program(&parser);
        ast_allocated = true;
        if (parser.had_error || g_exp.has_error) {
            goto emit_json;
        }
        serialize_stage_parser(&s3, ast);
        ok3 = true;
    }

    /* Stages 4, 5, 6: Semantic Analysis (passes 1, 2, 3) */
    if (!vss_semantic_analyze(ast)) {
        if (!g_exp.has_error) {
            vss_explorer_report_error(VSS_STAGE_SEM_PASS3, 0, 0, "Semantic analysis failed.");
        }
        /* Any earlier semantic passes before the failing pass are completed */
        if (g_exp.error_stage && strcmp(g_exp.error_stage, VSS_STAGE_SEM_PASS2) == 0) {
            ok4 = true;
        } else if (g_exp.error_stage && strcmp(g_exp.error_stage, VSS_STAGE_SEM_PASS3) == 0) {
            ok4 = true;
            ok5 = true;
        }
        goto emit_json;
    }
    ok4 = true;
    ok5 = true;
    ok6 = true;

    /* Stage 7 & Stage 8: Bytecode Generation + Chunk Layout */
    main_func = vss_compile_program(ast);
    if (!main_func || g_exp.has_error) {
        if (!g_exp.has_error) {
            vss_explorer_report_error(VSS_STAGE_COMPILER, 0, 0, "Bytecode compilation failed.");
        }
        goto emit_json;
    }
    serialize_stage_compiler(&s7);
    ok7 = true;
    serialize_stage_chunk(&s8);
    ok8 = true;

    /* Free AST early before VM run */
    vss_block_free(ast);
    ast.statements = NULL;
    ast.count = 0;
    ast_allocated = false;

    /* Stage 9: VM Execution */
    {
        VSS_Env *global_env = vss_env_new(NULL);
        /* Do not pollute user Stage 9 step count or trace while bootstrapping stdlib */
        vss_explorer_set_paused(true);
        vss_register_builtins(global_env);
        vss_explorer_set_paused(false);

        jmp_buf abort_env;
        vss_explorer_set_vm_abort_jmp(&abort_env);
        if (setjmp(abort_env) != 0) {
            /* Unwind any dangling VM frames cleanly on runtime error / step limit */
            extern VSS_THREAD_LOCAL VSS_VM *current_vm_instance;
            extern VSS_THREAD_LOCAL VSS_VM *vss_resume_vm;
            extern VSS_THREAD_LOCAL VSS_VM *vss_yield_target;
            while (current_vm_instance != NULL) {
                VSS_VM *cur = current_vm_instance;
                vss_vm_free(cur);
            }
            vss_resume_vm = NULL;
            vss_yield_target = NULL;
            vss_vm_clear_module_cache();
        } else {
            bool run_ok = vss_vm_run(main_func, global_env);
            if (run_ok && !g_exp.has_error) {
                serialize_stage_vm(&s9);
                ok9 = true;
            }
        }
        vss_explorer_set_vm_abort_jmp(NULL);
        vss_env_release(global_env);
    }

emit_json:
    if (main_func) {
        vss_function_release(main_func);
        main_func = NULL;
    }
    if (ast_allocated) {
        vss_block_free(ast);
    }

    /* Assemble single unified JSON object preserving the exact 9 stage keys & order */
    VSS_JsonBuf *out = &g_exp.result_json;
    vss_json_buf_append(out, "{");

    vss_json_buf_append(out, "\"" VSS_STAGE_SOURCE "\":");
    vss_json_buf_append(out, ok1 && s1.data ? s1.data : "null");

    vss_json_buf_append(out, ",\"" VSS_STAGE_LEXER "\":");
    vss_json_buf_append(out, ok2 && s2.data ? s2.data : "null");

    vss_json_buf_append(out, ",\"" VSS_STAGE_PARSER "\":");
    vss_json_buf_append(out, ok3 && s3.data ? s3.data : "null");

    vss_json_buf_append(out, ",\"" VSS_STAGE_SEM_PASS1 "\":");
    if (ok4) {
        vss_json_buf_appendf(out, "{\"symbols\":[%s]}",
                             g_exp.pass1_items.data ? g_exp.pass1_items.data : "");
    } else {
        vss_json_buf_append(out, "null");
    }

    vss_json_buf_append(out, ",\"" VSS_STAGE_SEM_PASS2 "\":");
    if (ok5) {
        vss_json_buf_appendf(out, "{\"checks\":[%s]}",
                             g_exp.pass2_items.data ? g_exp.pass2_items.data : "");
    } else {
        vss_json_buf_append(out, "null");
    }

    vss_json_buf_append(out, ",\"" VSS_STAGE_SEM_PASS3 "\":");
    if (ok6) {
        vss_json_buf_appendf(out, "{\"checks\":[%s]}",
                             g_exp.pass3_items.data ? g_exp.pass3_items.data : "");
    } else {
        vss_json_buf_append(out, "null");
    }

    vss_json_buf_append(out, ",\"" VSS_STAGE_COMPILER "\":");
    vss_json_buf_append(out, ok7 && s7.data ? s7.data : "null");

    vss_json_buf_append(out, ",\"" VSS_STAGE_CHUNK "\":");
    vss_json_buf_append(out, ok8 && s8.data ? s8.data : "null");

    vss_json_buf_append(out, ",\"" VSS_STAGE_VM "\":");
    vss_json_buf_append(out, ok9 && s9.data ? s9.data : "null");

    vss_json_buf_append(out, ",\"error\":");
    if (g_exp.has_error) {
        vss_json_buf_append(out, "{\"stage\":");
        vss_json_buf_append_json_str(out, g_exp.error_stage);
        vss_json_buf_appendf(out, ",\"line\":%d,\"column\":%d,\"message\":",
                             g_exp.error_line, g_exp.error_column);
        vss_json_buf_append_json_str(out, g_exp.error_message);
        vss_json_buf_append(out, "}");
    } else {
        vss_json_buf_append(out, "null");
    }

    vss_json_buf_append(out, "}\n");

    vss_json_buf_free(&s1);
    vss_json_buf_free(&s2);
    vss_json_buf_free(&s3);
    vss_json_buf_free(&s7);
    vss_json_buf_free(&s8);
    vss_json_buf_free(&s9);

    g_exp.active = false;
    g_exp.paused = false;
    reset_run_state();
    vss_current_source = prev_source;

    return out->data ? out->data : "{}";
}
