#ifndef VSS_EXPLORER_H
#define VSS_EXPLORER_H

#include <setjmp.h>
#include "common.h"
#include "token.h"
#include "ast.h"
#include "object.h"

/* Mark the single browser entry point so Emscripten does not dead-code-strip it */
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define VSS_EXPLORER_API EMSCRIPTEN_KEEPALIVE
#else
#define VSS_EXPLORER_API
#endif

/* Exact nine compilation stage names (also used as top-level JSON keys) */
#define VSS_STAGE_SOURCE      "Source Reading"
#define VSS_STAGE_LEXER       "Lexical Analysis (lexer.c)"
#define VSS_STAGE_PARSER      "Parsing (parser.c)"
#define VSS_STAGE_SEM_PASS1   "Symbol Collection (semantic.c, pass 1)"
#define VSS_STAGE_SEM_PASS2   "Inheritance and Interface Checks (semantic.c, pass 2)"
#define VSS_STAGE_SEM_PASS3   "Type Checking (semantic.c, pass 3)"
#define VSS_STAGE_COMPILER    "Bytecode Generation (compiler.c)"
#define VSS_STAGE_CHUNK       "Constant Pool and Chunk Layout (chunk.c)"
#define VSS_STAGE_VM          "VM Execution (vm.c)"
#define VSS_STAGE_VM_ERROR    "VM Execution"

#define VSS_EXPLORER_DEFAULT_STEP_LIMIT 100000

/* Growable UTF-8 string buffer for building JSON and capturing VM output */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} VSS_JsonBuf;

void vss_json_buf_init(VSS_JsonBuf *buf);
void vss_json_buf_free(VSS_JsonBuf *buf);
void vss_json_buf_append(VSS_JsonBuf *buf, const char *str);
void vss_json_buf_append_n(VSS_JsonBuf *buf, const char *str, size_t n);
void vss_json_buf_appendf(VSS_JsonBuf *buf, const char *fmt, ...);
void vss_json_buf_append_json_str(VSS_JsonBuf *buf, const char *str);
void vss_json_buf_append_json_str_n(VSS_JsonBuf *buf, const char *str, size_t n);

/*
 * Flag-gated entry point for Explorer / Wasm mode.
 * Compiles and executes an in-memory VSS source string through all 9 stages.
 * When step_limit <= 0, defaults to VSS_EXPLORER_DEFAULT_STEP_LIMIT (100000).
 * Returned pointer is owned by explorer internal storage and remains valid
 * until the next call to vss_explore_source_json() or vss_explorer_free_json().
 */
VSS_EXPLORER_API const char *vss_explore_source_json(const char *source, int step_limit);
void vss_explorer_free_json(void);

/* Query active state (always false during normal CLI compilation/execution) */
bool vss_explorer_is_active(void);
void vss_explorer_set_paused(bool paused);

/* First-error reporting */
bool vss_explorer_has_error(void);
void vss_explorer_report_error(const char *stage, int line, int column, const char *message);

/* AST ID allocation & compiler -> chunk provenance propagation */
int vss_explorer_next_ast_id(void);
void vss_explorer_set_current_provenance(int ast_id, int token_id);
void vss_explorer_get_current_provenance(int *ast_id, int *token_id);

/* Stage 4, 5, 6 (Semantic Analyzer) hooks */
void vss_explorer_record_symbol(const char *kind, const char *name, const char *detail,
                                int ast_id, int token_id, int line, int column);
void vss_explorer_record_inheritance_check(const char *check_kind, const char *class_name,
                                           const char *target_name, bool passed,
                                           const char *detail, int ast_id, int token_id,
                                           int line, int column);
void vss_explorer_record_type_check(const char *kind, const char *name,
                                    const char *declared_type, const char *inferred_type,
                                    bool compatible, int ast_id, int token_id,
                                    int line, int column);

/* Stage 7 & 8 (Compiler / Chunk) hook */
void vss_explorer_record_function(VSS_ObjFunction *func, int ast_id, int token_id);

/* Stage 9 (VM Execution) hooks */
void vss_explorer_append_output(const char *text, bool add_newline);
void vss_explorer_record_say_event(const char *text, int line, int offset,
                                   int ast_id, int token_id);
void vss_explorer_set_vm_abort_jmp(jmp_buf *env);
bool vss_explorer_vm_before_step(const char *func_name, int offset, uint8_t opcode,
                                 int line, int ast_id, int token_id);
void vss_explorer_vm_abort(const char *stage, int line, int column, const char *message);

#endif
