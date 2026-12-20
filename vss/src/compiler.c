#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compiler.h"
#include "chunk.h"
#include "explorer.h"

static void compile_expr(VSS_Expr *expr);
static void compile_stmt(VSS_Stmt *stmt);
static void compile_expr_inner(VSS_Expr *expr);
static void compile_stmt_inner(VSS_Stmt *stmt);
static void compile_closure_expr(VSS_Expr *expr);
static void compile_comprehension(VSS_Expr *expr, bool is_map);

// Scope & Local tracking
typedef struct {
    char *name;
    int depth;
    bool is_constant;
    bool is_captured;
} Local;

typedef struct {
    int index;
    bool is_local;
} UpvalueInfo;

typedef enum {
    TYPE_MAIN,
    TYPE_TASK
} FunctionType;

// Loop & Attempt tracking
typedef struct LoopCompiler LoopCompiler;
struct LoopCompiler {
    LoopCompiler *enclosing;
    bool is_during;
    int start_offset;
    int body_local_count;
    int *leave_jumps;
    int leave_count;
    int leave_capacity;
    int *skip_jumps;
    int skip_count;
    int skip_capacity;
};

typedef struct AttemptCompiler AttemptCompiler;
struct AttemptCompiler {
    AttemptCompiler *enclosing;
    LoopCompiler *enclosing_loop;
    bool has_rescue;
    bool has_always;
    bool in_try_body;
    int r_slot;
    int v_slot;
    int l_slot;
    int body_local_count;
    int *to_always_jumps;
    int to_always_count;
    int to_always_capacity;
};

typedef struct Compiler Compiler;
struct Compiler {
    Compiler *enclosing;
    VSS_ObjFunction *function;
    FunctionType type;
    
    Local locals[256];
    int local_count;
    UpvalueInfo upvalues[256];
    
    int scope_depth;
    int owner_ast_id;
    int owner_token_id;
    LoopCompiler *prev_loop;
    AttemptCompiler *prev_attempt;
};

// Global compile state
static Compiler *current_compiler = NULL;
static LoopCompiler *current_loop = NULL;
static AttemptCompiler *current_attempt = NULL;
static const char *current_compile_source_path = NULL;

static char *compiler_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) strcpy(dup, s);
    return dup;
}

static void compiler_init(Compiler *compiler, const char *name, FunctionType type) {
    compiler->enclosing = current_compiler;
    compiler->function = vss_function_new(name, 0);
    if (current_compile_source_path) {
        compiler->function->source_path = compiler_strdup(current_compile_source_path);
    }
    compiler->type = type;
    compiler->local_count = 0;
    compiler->scope_depth = 0;
    compiler->owner_ast_id = -1;
    compiler->owner_token_id = -1;
    compiler->prev_loop = current_loop;
    compiler->prev_attempt = current_attempt;
    current_loop = NULL;
    current_attempt = NULL;
    if (vss_explorer_is_active()) {
        vss_explorer_get_current_provenance(&compiler->owner_ast_id, &compiler->owner_token_id);
    }
    
    current_compiler = compiler;
    
    // Claim local slot 0 for function context/self (or closure)
    Local *local = &compiler->locals[compiler->local_count++];
    local->depth = 0;
    local->is_constant = true;
    local->is_captured = false;
    if (type == TYPE_MAIN) {
        local->name = malloc(1);
        local->name[0] = '\0';
    } else {
        local->name = malloc(5);
        strcpy(local->name, "self");
    }
}

static VSS_ObjFunction *compiler_end(void) {
    VSS_ObjFunction *func = current_compiler->function;
    if (vss_explorer_is_active()) {
        vss_explorer_record_function(func, current_compiler->owner_ast_id, current_compiler->owner_token_id);
    }
    
    // Free all remaining local names in this compiler frame
    for (int i = 0; i < current_compiler->local_count; i++) {
        free(current_compiler->locals[i].name);
    }
    current_compiler->local_count = 0;
    
    current_loop = current_compiler->prev_loop;
    current_attempt = current_compiler->prev_attempt;
    current_compiler = current_compiler->enclosing;
    return func;
}

static VSS_Chunk *current_chunk(void) {
    return &current_compiler->function->chunk;
}

static void emit_byte(uint8_t byte, int line) {
    vss_chunk_write(current_chunk(), byte, line);
}

static void emit_bytes(uint8_t byte1, uint8_t byte2, int line) {
    emit_byte(byte1, line);
    emit_byte(byte2, line);
}

static void emit_return(int line) {
    emit_byte(VSS_OP_EMPTY, line);
    emit_byte(VSS_OP_RETURN, line);
}

static int make_constant(VSS_Value value, int line) {
    (void)line;
    int constant = vss_chunk_add_constant(current_chunk(), value);
    vss_value_release(value);
    return constant;
}

static void emit_constant(VSS_Value value, int line) {
    int constant = make_constant(value, line);
    if (constant <= 255) {
        emit_bytes(VSS_OP_CONSTANT, (uint8_t)constant, line);
    } else {
        emit_byte(VSS_OP_CONSTANT_LONG, line);
        emit_byte(constant & 0xff, line);
        emit_byte((constant >> 8) & 0xff, line);
        emit_byte((constant >> 16) & 0xff, line);
    }
}

static void emit_get_global(int name_const, int line) {
    if (name_const <= 255) {
        emit_bytes(VSS_OP_GET_GLOBAL, (uint8_t)name_const, line);
    } else {
        emit_byte(VSS_OP_GET_GLOBAL_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
    }
}

static void emit_define_global(int name_const, bool is_const, int line) {
    if (name_const <= 255) {
        emit_byte(VSS_OP_DEFINE_GLOBAL, line);
        emit_byte((uint8_t)name_const, line);
        emit_byte(is_const ? 1 : 0, line);
    } else {
        emit_byte(VSS_OP_DEFINE_GLOBAL_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
        emit_byte(is_const ? 1 : 0, line);
    }
}

static void emit_set_global(int name_const, int line) {
    if (name_const <= 255) {
        emit_bytes(VSS_OP_SET_GLOBAL, (uint8_t)name_const, line);
    } else {
        emit_byte(VSS_OP_SET_GLOBAL_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
    }
}

static void emit_grab(int name_const, int line) {
    if (name_const <= 255) {
        emit_bytes(VSS_OP_GRAB, (uint8_t)name_const, line);
    } else {
        emit_byte(VSS_OP_GRAB_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
    }
}

static void emit_grab_as(int name_const, int alias_const, int line) {
    if (name_const <= 255 && alias_const <= 255) {
        emit_byte(VSS_OP_GRAB_AS, line);
        emit_byte((uint8_t)name_const, line);
        emit_byte((uint8_t)alias_const, line);
    } else {
        emit_byte(VSS_OP_GRAB_AS_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
        emit_byte(alias_const & 0xff, line);
        emit_byte((alias_const >> 8) & 0xff, line);
        emit_byte((alias_const >> 16) & 0xff, line);
    }
}

static void emit_class(int name_const, int line) {
    if (name_const <= 255) {
        emit_bytes(VSS_OP_CLASS, (uint8_t)name_const, line);
    } else {
        emit_byte(VSS_OP_CLASS_LONG, line);
        emit_byte(name_const & 0xff, line);
        emit_byte((name_const >> 8) & 0xff, line);
        emit_byte((name_const >> 16) & 0xff, line);
    }
}

static void emit_closure_op(int func_const, int line) {
    if (func_const <= 255) {
        emit_bytes(VSS_OP_CLOSURE, (uint8_t)func_const, line);
    } else {
        emit_byte(VSS_OP_CLOSURE_LONG, line);
        emit_byte(func_const & 0xff, line);
        emit_byte((func_const >> 8) & 0xff, line);
        emit_byte((func_const >> 16) & 0xff, line);
    }
}

static void emit_is_type(int type_const, int line) {
    if (type_const <= 255) {
        emit_bytes(VSS_OP_IS_TYPE, (uint8_t)type_const, line);
    } else {
        emit_byte(VSS_OP_IS_TYPE_LONG, line);
        emit_byte(type_const & 0xff, line);
        emit_byte((type_const >> 8) & 0xff, line);
        emit_byte((type_const >> 16) & 0xff, line);
    }
}

static int emit_jump(uint8_t instruction, int line) {
    emit_byte(instruction, line);
    emit_byte(0xff, line);
    emit_byte(0xff, line);
    return current_chunk()->count - 2;
}

static int emit_iter_next_jump(uint8_t idx_slot, int line) {
    emit_byte(VSS_OP_ITER_NEXT, line);
    emit_byte(idx_slot, line);
    emit_byte(0xff, line);
    emit_byte(0xff, line);
    return current_chunk()->count - 2;
}

static int emit_iter_next_pair_jump(uint8_t idx_slot, int line) {
    emit_byte(VSS_OP_ITER_NEXT_PAIR, line);
    emit_byte(idx_slot, line);
    emit_byte(0xff, line);
    emit_byte(0xff, line);
    return current_chunk()->count - 2;
}

static void compile_error(int line, const char *message) {
    if (vss_explorer_is_active()) {
        vss_explorer_report_error(VSS_STAGE_COMPILER, line, 0, message);
    } else {
        fprintf(stderr, "%s\n", message);
    }
}

static void patch_jump(int offset) {
    int jump = current_chunk()->count - offset - 2;
    if (jump > 65535) {
        if (vss_explorer_is_active()) {
            compile_error(current_chunk()->count > 0 ? current_chunk()->lines[current_chunk()->count - 1] : 0,
                          "Too much code to jump over.");
            return;
        }
        fprintf(stderr, "Too much code to jump over.\n");
        exit(1);
    }
    current_chunk()->code[offset] = (jump >> 8) & 0xff;
    current_chunk()->code[offset + 1] = jump & 0xff;
}

static void emit_loop(int loop_start, int line) {
    emit_byte(VSS_OP_LOOP, line);
    
    int offset = current_chunk()->count + 2 - loop_start;
    if (offset > 65535) {
        if (vss_explorer_is_active()) {
            compile_error(line, "Loop body too large.");
            return;
        }
        fprintf(stderr, "Loop body too large.\n");
        exit(1);
    }
    emit_byte((offset >> 8) & 0xff, line);
    emit_byte(offset & 0xff, line);
}

static void begin_scope(void) {
    current_compiler->scope_depth++;
}

static void end_scope(int line) {
    current_compiler->scope_depth--;
    
    while (current_compiler->local_count > 0 &&
           current_compiler->locals[current_compiler->local_count - 1].depth > current_compiler->scope_depth) {
        emit_byte(VSS_OP_POP, line);
        free(current_compiler->locals[current_compiler->local_count - 1].name);
        current_compiler->local_count--;
    }
}

static void add_local(const char *name, bool is_const, int line) {
    (void)line;
    if (current_compiler->local_count >= 256) {
        compile_error(line, "Too many local variables in function.");
        return;
    }
    
    for (int i = current_compiler->local_count - 1; i >= 0; i--) {
        Local *local = &current_compiler->locals[i];
        if (local->depth < current_compiler->scope_depth) break;
        if (strcmp(local->name, name) == 0) {
            char msg[256];
            snprintf(msg, sizeof(msg), "Variable '%s' already defined in this scope.", name);
            compile_error(line, msg);
            return;
        }
    }
    
    Local *local = &current_compiler->locals[current_compiler->local_count++];
    local->name = malloc(strlen(name) + 1);
    strcpy(local->name, name);
    local->depth = current_compiler->scope_depth;
    local->is_constant = is_const;
    local->is_captured = false;
}

static int resolve_local(Compiler *compiler, const char *name) {
    for (int i = compiler->local_count - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (strcmp(local->name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int add_upvalue(Compiler *compiler, uint8_t index, bool is_local) {
    int count = compiler->function->upvalue_count;
    for (int i = 0; i < count; i++) {
        UpvalueInfo *upvalue = &compiler->upvalues[i];
        if (upvalue->index == index && upvalue->is_local == is_local) {
            return i;
        }
    }
    
    if (count >= 256) {
        compile_error(0, "Too many closure variables in function.");
        return 0;
    }
    
    compiler->upvalues[count].is_local = is_local;
    compiler->upvalues[count].index = index;
    compiler->function->upvalue_count++;
    return count;
}

static int resolve_upvalue(Compiler *compiler, const char *name) {
    if (compiler->enclosing == NULL) return -1;
    
    int local = resolve_local(compiler->enclosing, name);
    if (local != -1) {
        compiler->enclosing->locals[local].is_captured = true;
        return add_upvalue(compiler, (uint8_t)local, true);
    }
    
    int upvalue = resolve_upvalue(compiler->enclosing, name);
    if (upvalue != -1) {
        return add_upvalue(compiler, (uint8_t)upvalue, false);
    }
    
    return -1;
}

static void append_jump(int **arr, int *count, int *capacity, int jump) {
    if (*count >= *capacity) {
        *capacity = (*capacity < 4) ? 4 : (*capacity * 2);
        *arr = realloc(*arr, (size_t)(*capacity) * sizeof(int));
    }
    (*arr)[(*count)++] = jump;
}

static AttemptCompiler *find_enclosing_always(AttemptCompiler *start) {
    for (AttemptCompiler *a = start; a != NULL; a = a->enclosing) {
        if (a->has_always) return a;
    }
    return NULL;
}

static AttemptCompiler *find_enclosing_always_in_loop(AttemptCompiler *start, LoopCompiler *loop) {
    for (AttemptCompiler *a = start; a != NULL && a->enclosing_loop == loop; a = a->enclosing) {
        if (a->has_always) return a;
    }
    return NULL;
}

static void emit_pop_traps_between(AttemptCompiler *from, AttemptCompiler *to_inclusive, int line) {
    for (AttemptCompiler *a = from; a != NULL; a = a->enclosing) {
        if (a->has_rescue && a->in_try_body) {
            emit_byte(VSS_OP_END_ATTEMPT, line);
        }
        if (a->has_always) {
            emit_byte(VSS_OP_END_ATTEMPT, line);
        }
        if (a == to_inclusive) break;
    }
}

static void emit_pop_non_always_traps_in_loop(AttemptCompiler *from, LoopCompiler *loop, int line) {
    for (AttemptCompiler *a = from; a != NULL && a->enclosing_loop == loop; a = a->enclosing) {
        if (a->has_rescue && a->in_try_body) {
            emit_byte(VSS_OP_END_ATTEMPT, line);
        }
    }
}

static void emit_unwind_to_slot(int target_slot, int line) {
    if (current_compiler->local_count > target_slot) {
        emit_bytes(VSS_OP_UNWIND, (uint8_t)target_slot, line);
    }
}

static void emit_chain_to_always(AttemptCompiler *target, int reason, int line) {
    emit_constant(vss_value_new_number((double)reason), line);
    emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)target->r_slot, line);
    emit_byte(VSS_OP_POP, line);
    emit_pop_traps_between(current_attempt, target, line);
    emit_unwind_to_slot(target->body_local_count, line);
    int jmp = emit_jump(VSS_OP_JUMP, line);
    append_jump(&target->to_always_jumps, &target->to_always_count, &target->to_always_capacity, jmp);
}

static void emit_direct_loop_jump(LoopCompiler *loop, bool is_skip, int line) {
    emit_unwind_to_slot(loop->body_local_count, line);
    if (is_skip) {
        if (loop->is_during) {
            emit_loop(loop->start_offset, line);
        } else {
            int jmp = emit_jump(VSS_OP_JUMP, line);
            append_jump(&loop->skip_jumps, &loop->skip_count, &loop->skip_capacity, jmp);
        }
    } else {
        int jmp = emit_jump(VSS_OP_JUMP, line);
        append_jump(&loop->leave_jumps, &loop->leave_count, &loop->leave_capacity, jmp);
    }
}

static void compile_block(VSS_Block block, bool new_scope, int line);

static void compile_rescue_clauses(VSS_Stmt *stmt, bool has_always, AttemptCompiler *attempt_comp) {
    size_t rcount = stmt->as.attempt.rescue_count;
    int *end_jumps = malloc(sizeof(int) * (rcount > 0 ? rcount : 1));
    size_t end_jump_count = 0;
    bool had_catch_all = false;

    for (size_t i = 0; i < rcount; i++) {
        VSS_RescueClause *rc = &stmt->as.attempt.rescues[i];
        int next_rescue = -1;
        if (rc->error_type != NULL) {
            int type_const = make_constant(vss_value_new_string(rc->error_type), stmt->line);
            emit_byte(VSS_OP_MATCH_ERR, stmt->line);
            emit_byte((type_const >> 8) & 0xff, stmt->line);
            emit_byte(type_const & 0xff, stmt->line);
            next_rescue = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
        }

        begin_scope();
        add_local(rc->problem_var, true, stmt->line);
        compile_block(rc->body, false, stmt->line);
        end_scope(stmt->line);

        if (has_always) {
            emit_byte(VSS_OP_END_ATTEMPT, stmt->line);
            int jmp = emit_jump(VSS_OP_JUMP, stmt->line);
            append_jump(&attempt_comp->to_always_jumps,
                        &attempt_comp->to_always_count,
                        &attempt_comp->to_always_capacity, jmp);
        } else {
            end_jumps[end_jump_count++] = emit_jump(VSS_OP_JUMP, stmt->line);
        }

        if (rc->error_type != NULL) {
            patch_jump(next_rescue);
            emit_byte(VSS_OP_POP, stmt->line);
        } else {
            had_catch_all = true;
            break;
        }
    }

    if (!had_catch_all) {
        emit_byte(VSS_OP_RETHROW, stmt->line);
    }

    for (size_t i = 0; i < end_jump_count; i++) {
        patch_jump(end_jumps[i]);
    }
    free(end_jumps);
}

// Forward declarations
static void compile_stmt(VSS_Stmt *stmt);
static void compile_expr(VSS_Expr *expr);
static void compile_block(VSS_Block block, bool new_scope, int line);

static void compile_expr(VSS_Expr *expr) {
    int prev_ast = -1;
    int prev_tok = -1;
    bool track = (expr != NULL) && vss_explorer_is_active();
    if (track) {
        vss_explorer_get_current_provenance(&prev_ast, &prev_tok);
        vss_explorer_set_current_provenance(expr->id, expr->token_id >= 0 ? expr->token_id : prev_tok);
    }
    compile_expr_inner(expr);
    if (track) {
        vss_explorer_set_current_provenance(prev_ast, prev_tok);
    }
}

static void compile_expr_inner(VSS_Expr *expr) {
    if (!expr) {
        emit_byte(VSS_OP_EMPTY, 0);
        return;
    }
    
    switch (expr->kind) {
        case VSS_EXPR_NUMBER:
            emit_constant(vss_value_new_number(expr->as.number), expr->line);
            break;
        case VSS_EXPR_STRING:
            emit_constant(vss_value_new_string(expr->as.string), expr->line);
            break;
        case VSS_EXPR_BOOL:
            emit_byte(expr->as.boolean ? VSS_OP_TRUE : VSS_OP_FALSE, expr->line);
            break;
        case VSS_EXPR_EMPTY:
            emit_byte(VSS_OP_EMPTY, expr->line);
            break;
        case VSS_EXPR_NAME: {
            int arg = resolve_local(current_compiler, expr->as.name);
            if (arg != -1) {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)arg, expr->line);
            } else if ((arg = resolve_upvalue(current_compiler, expr->as.name)) != -1) {
                emit_bytes(VSS_OP_GET_UPVALUE, (uint8_t)arg, expr->line);
            } else {
                int name_const = make_constant(vss_value_new_string(expr->as.name), expr->line);
                emit_get_global(name_const, expr->line);
            }
            break;
        }
        case VSS_EXPR_UNARY: {
            if (expr->as.unary.op == VSS_TOKEN_AWAIT) {
                int await_const = make_constant(vss_value_new_string("__await"), expr->line);
                emit_get_global(await_const, expr->line);
                compile_expr(expr->as.unary.operand);
                emit_bytes(VSS_OP_CALL, 1, expr->line);
                break;
            }
            compile_expr(expr->as.unary.operand);
            if (expr->as.unary.op == VSS_TOKEN_MINUS) {
                emit_byte(VSS_OP_NEGATE, expr->line);
            } else if (expr->as.unary.op == VSS_TOKEN_NOT) {
                emit_byte(VSS_OP_NOT, expr->line);
            }
            break;
        }
        case VSS_EXPR_BINARY: {
            if (expr->as.binary.op == VSS_TOKEN_AND) {
                compile_expr(expr->as.binary.left);
                int end_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, expr->line);
                emit_byte(VSS_OP_POP, expr->line);
                compile_expr(expr->as.binary.right);
                patch_jump(end_jump);
                break;
            }
            if (expr->as.binary.op == VSS_TOKEN_OR) {
                compile_expr(expr->as.binary.left);
                int next_branch = emit_jump(VSS_OP_JUMP_IF_FALSE, expr->line);
                int end_jump = emit_jump(VSS_OP_JUMP, expr->line);
                patch_jump(next_branch);
                emit_byte(VSS_OP_POP, expr->line);
                compile_expr(expr->as.binary.right);
                patch_jump(end_jump);
                break;
            }
            
            compile_expr(expr->as.binary.left);
            compile_expr(expr->as.binary.right);
            switch (expr->as.binary.op) {
                case VSS_TOKEN_PLUS:         emit_byte(VSS_OP_ADD, expr->line); break;
                case VSS_TOKEN_MINUS:        emit_byte(VSS_OP_SUB, expr->line); break;
                case VSS_TOKEN_STAR:         emit_byte(VSS_OP_MUL, expr->line); break;
                case VSS_TOKEN_SLASH:        emit_byte(VSS_OP_DIV, expr->line); break;
                case VSS_TOKEN_PERCENT:      emit_byte(VSS_OP_MOD, expr->line); break;
                case VSS_TOKEN_ABOVE:        emit_byte(VSS_OP_ABOVE, expr->line); break;
                case VSS_TOKEN_BELOW:        emit_byte(VSS_OP_BELOW, expr->line); break;
                case VSS_TOKEN_AT_LEAST:     emit_byte(VSS_OP_AT_LEAST, expr->line); break;
                case VSS_TOKEN_AT_MOST:      emit_byte(VSS_OP_AT_MOST, expr->line); break;
                case VSS_TOKEN_SAME_AS:      emit_byte(VSS_OP_SAME_AS, expr->line); break;
                case VSS_TOKEN_NOT_SAME_AS:  emit_byte(VSS_OP_NOT_SAME_AS, expr->line); break;
                case VSS_TOKEN_IN:           emit_byte(VSS_OP_IN, expr->line); break;
                default: break;
            }
            break;
        }
        case VSS_EXPR_LIST: {
            for (size_t i = 0; i < expr->as.list.count; i++) {
                compile_expr(expr->as.list.elements[i]);
            }
            emit_bytes(VSS_OP_BUILD_LIST, (uint8_t)expr->as.list.count, expr->line);
            break;
        }
        case VSS_EXPR_MAP: {
            for (size_t i = 0; i < expr->as.map.count; i++) {
                emit_constant(vss_value_new_string(expr->as.map.keys[i]), expr->line);
                compile_expr(expr->as.map.values[i]);
            }
            emit_bytes(VSS_OP_BUILD_MAP, (uint8_t)expr->as.map.count, expr->line);
            break;
        }
        case VSS_EXPR_ITEM_ACCESS: {
            compile_expr(expr->as.item_access.list);
            compile_expr(expr->as.item_access.index);
            emit_byte(VSS_OP_GET_ITEM, expr->line);
            break;
        }
        case VSS_EXPR_PORTION: {
            compile_expr(expr->as.portion.sequence);
            compile_expr(expr->as.portion.start);
            if (expr->as.portion.stop != NULL) {
                compile_expr(expr->as.portion.stop);
                uint8_t flag = expr->as.portion.is_inclusive ? 1 : 0;
                emit_bytes(VSS_OP_PORTION, flag, expr->line);
            } else {
                emit_bytes(VSS_OP_PORTION, 2, expr->line); // 2 = onward
            }
            break;
        }
        case VSS_EXPR_REAR_ACCESS: {
            compile_expr(expr->as.rear_access.sequence);
            compile_expr(expr->as.rear_access.offset);
            emit_byte(VSS_OP_GET_REAR, expr->line);
            break;
        }
        case VSS_EXPR_MINE: {
            int arg = resolve_local(current_compiler, "mine");
            if (arg != -1) {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)arg, expr->line);
            } else if ((arg = resolve_upvalue(current_compiler, "mine")) != -1) {
                emit_bytes(VSS_OP_GET_UPVALUE, (uint8_t)arg, expr->line);
            } else {
                int name_const = make_constant(vss_value_new_string("mine"), expr->line);
                emit_get_global(name_const, expr->line);
            }
            break;
        }
        case VSS_EXPR_PARENT: {
            int arg = resolve_local(current_compiler, "mine");
            if (arg != -1) {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)arg, expr->line);
            } else if ((arg = resolve_upvalue(current_compiler, "mine")) != -1) {
                emit_bytes(VSS_OP_GET_UPVALUE, (uint8_t)arg, expr->line);
            } else {
                int name_const = make_constant(vss_value_new_string("mine"), expr->line);
                emit_get_global(name_const, expr->line);
            }
            break;
        }
        case VSS_EXPR_FIELD_ACCESS: {
            if (expr->as.field_access.map->kind == VSS_EXPR_PARENT) {
                int arg = resolve_local(current_compiler, "mine");
                if (arg != -1) {
                    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)arg, expr->line);
                } else if ((arg = resolve_upvalue(current_compiler, "mine")) != -1) {
                    emit_bytes(VSS_OP_GET_UPVALUE, (uint8_t)arg, expr->line);
                } else {
                    int name_const = make_constant(vss_value_new_string("mine"), expr->line);
                    emit_get_global(name_const, expr->line);
                }
                compile_expr(expr->as.field_access.field);
                emit_byte(VSS_OP_GET_PARENT, expr->line);
            } else {
                compile_expr(expr->as.field_access.map);
                compile_expr(expr->as.field_access.field);
                emit_byte(VSS_OP_GET_FIELD, expr->line);
            }
            break;
        }
        case VSS_EXPR_CALL: {
            compile_expr(expr->as.call.callee);
            for (size_t i = 0; i < expr->as.call.count; i++) {
                compile_expr(expr->as.call.args[i]);
            }
            emit_bytes(VSS_OP_CALL, (uint8_t)expr->as.call.count, expr->line);
            break;
        }
        case VSS_EXPR_STRUCT_LITERAL: {
            int name_const = make_constant(vss_value_new_string(expr->as.struct_literal.name), expr->line);
            emit_get_global(name_const, expr->line);
            emit_bytes(VSS_OP_CALL, 0, expr->line);
            
            begin_scope();
            add_local("$struct_temp", false, expr->line);
            int temp_slot = resolve_local(current_compiler, "$struct_temp");
            
            for (size_t i = 0; i < expr->as.struct_literal.count; i++) {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)temp_slot, expr->line);
                int field_const = make_constant(vss_value_new_string(expr->as.struct_literal.keys[i]), expr->line);
                emit_bytes(VSS_OP_CONSTANT, (uint8_t)field_const, expr->line);
                compile_expr(expr->as.struct_literal.values[i]);
                emit_byte(VSS_OP_SET_FIELD, expr->line);
            }
            
            current_compiler->scope_depth--;
            free(current_compiler->locals[current_compiler->local_count - 1].name);
            current_compiler->local_count--;
            break;
        }
        case VSS_EXPR_CLOSURE: {
            compile_closure_expr(expr);
            break;
        }
        case VSS_EXPR_LIST_COMP: {
            compile_comprehension(expr, false);
            break;
        }
        case VSS_EXPR_MAP_COMP: {
            compile_comprehension(expr, true);
            break;
        }
        case VSS_EXPR_CAST:
        case VSS_EXPR_TUPLE:
        case VSS_EXPR_BORROW:
        case VSS_EXPR_DEREF:
        default:
            emit_byte(VSS_OP_EMPTY, expr->line);
            break;
    }
}

static void compile_comprehension(VSS_Expr *expr, bool is_map) {
    int line = expr->line;
    VSS_Expr *collection = is_map ? expr->as.map_comp.collection : expr->as.list_comp.collection;
    VSS_Expr *condition = is_map ? expr->as.map_comp.condition : expr->as.list_comp.condition;
    const char *var_name = is_map ? expr->as.map_comp.var_name : expr->as.list_comp.var_name;
    const char *val_var = is_map ? expr->as.map_comp.val_var : expr->as.list_comp.val_var;

    begin_scope();
    emit_bytes(is_map ? VSS_OP_BUILD_MAP : VSS_OP_BUILD_LIST, 0, line);
    add_local("$comp_res", true, line);
    int res_slot = resolve_local(current_compiler, "$comp_res");

    begin_scope();
    compile_expr(collection);
    add_local("$comp_list", true, line);
    emit_constant(vss_value_new_number(0.0), line);
    add_local("$comp_idx", false, line);

    int list_slot = resolve_local(current_compiler, "$comp_list");
    int idx_slot = resolve_local(current_compiler, "$comp_idx");

    int loop_start = current_chunk()->count;
    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)list_slot, line);
    int exit_jump = val_var ? emit_iter_next_pair_jump((uint8_t)idx_slot, line)
                            : emit_iter_next_jump((uint8_t)idx_slot, line);

    begin_scope();
    add_local(var_name, false, line);
    if (val_var) {
        add_local(val_var, false, line);
    }

    int skip_filter = -1;
    if (condition != NULL) {
        compile_expr(condition);
        skip_filter = emit_jump(VSS_OP_JUMP_IF_FALSE, line);
        emit_byte(VSS_OP_POP, line);
    }

    if (is_map) {
        emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)res_slot, line);
        compile_expr(expr->as.map_comp.key_expr);
        compile_expr(expr->as.map_comp.value_expr);
        emit_byte(VSS_OP_SET_FIELD, line);
    } else {
        compile_expr(expr->as.list_comp.expr);
        emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)res_slot, line);
        emit_byte(VSS_OP_PUT_ITEM, line);
    }

    if (condition != NULL) {
        int after_filter = emit_jump(VSS_OP_JUMP, line);
        patch_jump(skip_filter);
        emit_byte(VSS_OP_POP, line);
        patch_jump(after_filter);
    }

    end_scope(line);

    emit_loop(loop_start, line);

    patch_jump(exit_jump);

    end_scope(line);

    current_compiler->scope_depth--;
    free(current_compiler->locals[current_compiler->local_count - 1].name);
    current_compiler->local_count--;
}

static void compile_block(VSS_Block block, bool new_scope, int line) {
    if (new_scope) begin_scope();
    for (size_t i = 0; i < block.count; i++) {
        compile_stmt(block.statements[i]);
    }
    if (new_scope) end_scope(line);
}

static void compile_coroutine_task(VSS_Stmt *stmt) {
    Compiler body_compiler;
    compiler_init(&body_compiler, "<coroutine_body>", TYPE_TASK);
    body_compiler.function->param_count = stmt->as.task.param_count;
    body_compiler.function->min_param_count = stmt->as.task.min_param_count;
    body_compiler.function->has_gather = stmt->as.task.has_gather;
    
    begin_scope();
    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        add_local(stmt->as.task.params[i], false, stmt->line);
    }

    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        if (stmt->as.task.defaults && stmt->as.task.defaults[i] != NULL) {
            int slot = resolve_local(&body_compiler, stmt->as.task.params[i]);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)slot, stmt->line);
            emit_byte(VSS_OP_EMPTY, stmt->line);
            emit_byte(VSS_OP_SAME_AS, stmt->line);
            int skip_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            compile_expr(stmt->as.task.defaults[i]);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)slot, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            int end_jump = emit_jump(VSS_OP_JUMP, stmt->line);
            patch_jump(skip_jump);
            emit_byte(VSS_OP_POP, stmt->line);
            patch_jump(end_jump);
        }
    }
    
    compile_block(stmt->as.task.body, false, stmt->line);
    
    emit_return(stmt->line);
    VSS_ObjFunction *compiled_body = compiler_end();
    
    Compiler outer_compiler;
    compiler_init(&outer_compiler, stmt->as.task.name, TYPE_TASK);
    outer_compiler.function->param_count = stmt->as.task.param_count;
    outer_compiler.function->min_param_count = stmt->as.task.min_param_count;
    outer_compiler.function->has_gather = stmt->as.task.has_gather;
    
    begin_scope();
    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        add_local(stmt->as.task.params[i], false, stmt->line);
    }
    
    // 1. Push Generator class
    int gen_class_const = make_constant(vss_value_new_string("Generator"), stmt->line);
    emit_get_global(gen_class_const, stmt->line);
    
    // 2. Push __generator_create
    int gen_create_const = make_constant(vss_value_new_string("__generator_create"), stmt->line);
    emit_get_global(gen_create_const, stmt->line);
    
    // 3. Push body_closure
    int body_const = make_constant(vss_value_new_function(compiled_body), stmt->line);
    emit_closure_op(body_const, stmt->line);
    for (int i = 0; i < compiled_body->upvalue_count; i++) {
        emit_byte(body_compiler.upvalues[i].is_local ? 1 : 0, stmt->line);
        emit_byte((uint8_t)body_compiler.upvalues[i].index, stmt->line);
    }
    
    // 4. Push arguments
    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        int slot = resolve_local(&outer_compiler, stmt->as.task.params[i]);
        emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)slot, stmt->line);
    }
    
    // 5. Call __generator_create
    emit_bytes(VSS_OP_CALL, (uint8_t)(stmt->as.task.param_count + 1), stmt->line);
    
    // 6. Call Generator
    emit_bytes(VSS_OP_CALL, 1, stmt->line);
    
    // 7. Return the generator instance
    emit_byte(VSS_OP_RETURN, stmt->line);
    
    VSS_ObjFunction *compiled_outer = compiler_end();
    int outer_const = make_constant(vss_value_new_function(compiled_outer), stmt->line);
    emit_closure_op(outer_const, stmt->line);
    for (int i = 0; i < compiled_outer->upvalue_count; i++) {
        emit_byte(outer_compiler.upvalues[i].is_local ? 1 : 0, stmt->line);
        emit_byte((uint8_t)outer_compiler.upvalues[i].index, stmt->line);
    }
}

static void compile_task_closure(VSS_Stmt *stmt) {
    Compiler task_compiler;
    compiler_init(&task_compiler, stmt->as.task.name, TYPE_TASK);
    task_compiler.function->param_count = stmt->as.task.param_count;
    task_compiler.function->min_param_count = stmt->as.task.min_param_count;
    task_compiler.function->has_gather = stmt->as.task.has_gather;
    
    begin_scope();
    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        add_local(stmt->as.task.params[i], false, stmt->line);
    }

    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        if (stmt->as.task.defaults && stmt->as.task.defaults[i] != NULL) {
            int slot = resolve_local(&task_compiler, stmt->as.task.params[i]);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)slot, stmt->line);
            emit_byte(VSS_OP_EMPTY, stmt->line);
            emit_byte(VSS_OP_SAME_AS, stmt->line);
            int skip_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            compile_expr(stmt->as.task.defaults[i]);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)slot, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            int end_jump = emit_jump(VSS_OP_JUMP, stmt->line);
            patch_jump(skip_jump);
            emit_byte(VSS_OP_POP, stmt->line);
            patch_jump(end_jump);
        }
    }
    
    VSS_Block body;
    body.statements = stmt->as.task.body.statements;
    body.count = stmt->as.task.body.count;
    compile_block(body, false, stmt->line);
    
    emit_return(stmt->line);
    VSS_ObjFunction *compiled_func = compiler_end();
    
    int func_const = make_constant(vss_value_new_function(compiled_func), stmt->line);
    
    emit_closure_op(func_const, stmt->line);
    
    for (int i = 0; i < compiled_func->upvalue_count; i++) {
        emit_byte(task_compiler.upvalues[i].is_local ? 1 : 0, stmt->line);
        emit_byte((uint8_t)task_compiler.upvalues[i].index, stmt->line);
    }
}

static void compile_closure_expr(VSS_Expr *expr) {
    Compiler task_compiler;
    compiler_init(&task_compiler, "<closure>", TYPE_TASK);
    task_compiler.function->param_count = expr->as.closure.param_count;
    
    begin_scope();
    for (size_t i = 0; i < expr->as.closure.param_count; i++) {
        add_local(expr->as.closure.params[i], false, expr->line);
    }
    
    compile_block(expr->as.closure.body, false, expr->line);
    
    emit_return(expr->line);
    VSS_ObjFunction *compiled_func = compiler_end();
    
    int func_const = make_constant(vss_value_new_function(compiled_func), expr->line);
    
    emit_closure_op(func_const, expr->line);
    
    for (int i = 0; i < compiled_func->upvalue_count; i++) {
        emit_byte(task_compiler.upvalues[i].is_local ? 1 : 0, expr->line);
        emit_byte((uint8_t)task_compiler.upvalues[i].index, expr->line);
    }
}

static void emit_fail_if_false(int line, int **fail_jumps, int *fail_count, int *fail_cap) {
    int jf = emit_jump(VSS_OP_JUMP_IF_FALSE, line);
    emit_byte(VSS_OP_POP, line);
    int ok = emit_jump(VSS_OP_JUMP, line);
    patch_jump(jf);
    emit_byte(VSS_OP_POP, line);
    append_jump(fail_jumps, fail_count, fail_cap, emit_jump(VSS_OP_JUMP, line));
    patch_jump(ok);
}

static void compile_pattern_check(int val_slot, const VSS_MatchPattern *pat, int line,
                                  int **fail_jumps, int *fail_count, int *fail_cap) {
    if (!pat) return;
    switch (pat->kind) {
        case VSS_PAT_WILDCARD:
            break;
        case VSS_PAT_BIND: {
            int slot = resolve_local(current_compiler, pat->as.bind_pat.name);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)slot, line);
            emit_byte(VSS_OP_POP, line);
            break;
        }
        case VSS_PAT_EXPR: {
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            compile_expr(pat->as.expr_pat.expr);
            emit_byte(VSS_OP_SAME_AS, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);
            break;
        }
        case VSS_PAT_TYPE: {
            VSS_Value tval = vss_value_new_string(pat->as.type_pat.type_name);
            int type_const = make_constant(tval, line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            emit_is_type(type_const, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);
            if (pat->as.type_pat.bind_name) {
                int slot = resolve_local(current_compiler, pat->as.type_pat.bind_name);
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)slot, line);
                emit_byte(VSS_OP_POP, line);
            }
            break;
        }
        case VSS_PAT_RANGE: {
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            compile_expr(pat->as.range_pat.start);
            compile_expr(pat->as.range_pat.end);
            emit_bytes(VSS_OP_RANGE_CHECK, pat->as.range_pat.is_inclusive ? 1 : 0, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);
            break;
        }
        case VSS_PAT_LIST: {
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            emit_byte(VSS_OP_IS_LIST, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);

            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            emit_byte(VSS_OP_SIZE_OF, line);
            emit_constant(vss_value_new_number((double)pat->as.list_pat.count), line);
            emit_byte(pat->as.list_pat.has_gather ? VSS_OP_AT_LEAST : VSS_OP_SAME_AS, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);

            size_t prefix_count = pat->as.list_pat.has_gather ? pat->as.list_pat.gather_index : pat->as.list_pat.count;
            size_t suffix_count = pat->as.list_pat.has_gather ? (pat->as.list_pat.count - prefix_count) : 0;

            begin_scope();
            emit_byte(VSS_OP_EMPTY, line);
            add_local("$pat_tmp", false, line);
            int tmp_slot = resolve_local(current_compiler, "$pat_tmp");

            int *sub_fails = NULL;
            int sub_fail_count = 0;
            int sub_fail_cap = 0;

            for (size_t i = 0; i < prefix_count; i++) {
                const VSS_MatchPattern *elem = pat->as.list_pat.elements[i];
                if (elem->kind == VSS_PAT_WILDCARD) continue;
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                emit_constant(vss_value_new_number((double)i), line);
                emit_byte(VSS_OP_GET_ITEM, line);
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)tmp_slot, line);
                emit_byte(VSS_OP_POP, line);
                compile_pattern_check(tmp_slot, elem, line, &sub_fails, &sub_fail_count, &sub_fail_cap);
            }

            if (pat->as.list_pat.has_gather && pat->as.list_pat.gather_name &&
                strcmp(pat->as.list_pat.gather_name, "_") != 0) {
                int gslot = resolve_local(current_compiler, pat->as.list_pat.gather_name);
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                emit_constant(vss_value_new_number((double)prefix_count), line);
                if (suffix_count == 0) {
                    emit_bytes(VSS_OP_PORTION, 2, line);
                } else {
                    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                    emit_byte(VSS_OP_SIZE_OF, line);
                    emit_constant(vss_value_new_number((double)suffix_count), line);
                    emit_byte(VSS_OP_SUB, line);
                    emit_bytes(VSS_OP_PORTION, 0, line);
                }
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)gslot, line);
                emit_byte(VSS_OP_POP, line);
            }

            for (size_t j = 0; j < suffix_count; j++) {
                const VSS_MatchPattern *elem = pat->as.list_pat.elements[prefix_count + j];
                if (elem->kind == VSS_PAT_WILDCARD) continue;
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                emit_constant(vss_value_new_number((double)(suffix_count - j)), line);
                emit_byte(VSS_OP_GET_REAR, line);
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)tmp_slot, line);
                emit_byte(VSS_OP_POP, line);
                compile_pattern_check(tmp_slot, elem, line, &sub_fails, &sub_fail_count, &sub_fail_cap);
            }

            emit_byte(VSS_OP_POP, line); /* pop $pat_tmp on success */
            int list_ok = emit_jump(VSS_OP_JUMP, line);

            for (int k = 0; k < sub_fail_count; k++) {
                patch_jump(sub_fails[k]);
            }
            free(sub_fails);
            end_scope(line); /* pops $pat_tmp on fail and updates compiler */
            append_jump(fail_jumps, fail_count, fail_cap, emit_jump(VSS_OP_JUMP, line));
            patch_jump(list_ok);
            break;
        }
        case VSS_PAT_MAP: {
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
            emit_byte(VSS_OP_IS_MAP, line);
            emit_fail_if_false(line, fail_jumps, fail_count, fail_cap);

            if (pat->as.map_pat.count == 0) break;

            begin_scope();
            emit_byte(VSS_OP_EMPTY, line);
            add_local("$pat_tmp", false, line);
            int tmp_slot = resolve_local(current_compiler, "$pat_tmp");

            int *sub_fails = NULL;
            int sub_fail_count = 0;
            int sub_fail_cap = 0;

            for (size_t i = 0; i < pat->as.map_pat.count; i++) {
                VSS_Value k_in = vss_value_new_string(pat->as.map_pat.keys[i]);
                emit_constant(k_in, line);
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                emit_byte(VSS_OP_IN, line);
                emit_fail_if_false(line, &sub_fails, &sub_fail_count, &sub_fail_cap);

                const VSS_MatchPattern *val_pat = pat->as.map_pat.values[i];
                if (val_pat->kind != VSS_PAT_WILDCARD) {
                    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)val_slot, line);
                    VSS_Value k_get = vss_value_new_string(pat->as.map_pat.keys[i]);
                    emit_constant(k_get, line);
                    emit_byte(VSS_OP_GET_FIELD, line);
                    emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)tmp_slot, line);
                    emit_byte(VSS_OP_POP, line);
                    compile_pattern_check(tmp_slot, val_pat, line, &sub_fails, &sub_fail_count, &sub_fail_cap);
                }
            }

            emit_byte(VSS_OP_POP, line); /* pop $pat_tmp on success */
            int map_ok = emit_jump(VSS_OP_JUMP, line);

            for (int k = 0; k < sub_fail_count; k++) {
                patch_jump(sub_fails[k]);
            }
            free(sub_fails);
            end_scope(line);
            append_jump(fail_jumps, fail_count, fail_cap, emit_jump(VSS_OP_JUMP, line));
            patch_jump(map_ok);
            break;
        }
        case VSS_PAT_OR: {
            int *or_ok = NULL;
            int or_ok_count = 0;
            int or_ok_cap = 0;
            for (size_t i = 0; i < pat->as.or_pat.count; i++) {
                int *alt_fails = NULL;
                int alt_fail_count = 0;
                int alt_fail_cap = 0;
                compile_pattern_check(val_slot, pat->as.or_pat.alternatives[i], line,
                                      &alt_fails, &alt_fail_count, &alt_fail_cap);
                append_jump(&or_ok, &or_ok_count, &or_ok_cap, emit_jump(VSS_OP_JUMP, line));
                for (int k = 0; k < alt_fail_count; k++) {
                    patch_jump(alt_fails[k]);
                }
                free(alt_fails);
            }
            append_jump(fail_jumps, fail_count, fail_cap, emit_jump(VSS_OP_JUMP, line));
            for (int k = 0; k < or_ok_count; k++) {
                patch_jump(or_ok[k]);
            }
            free(or_ok);
            break;
        }
    }
}

static void compile_stmt(VSS_Stmt *stmt) {
    int prev_ast = -1;
    int prev_tok = -1;
    bool track = (stmt != NULL) && vss_explorer_is_active();
    if (track) {
        vss_explorer_get_current_provenance(&prev_ast, &prev_tok);
        vss_explorer_set_current_provenance(stmt->id, stmt->token_id >= 0 ? stmt->token_id : prev_tok);
    }
    compile_stmt_inner(stmt);
    if (track) {
        vss_explorer_set_current_provenance(prev_ast, prev_tok);
    }
}

static void compile_stmt_inner(VSS_Stmt *stmt) {
    if (!stmt) return;
    
    switch (stmt->kind) {
        case VSS_STMT_MAKE:
        case VSS_STMT_KEEP: {
            bool is_const = (stmt->kind == VSS_STMT_KEEP);
            compile_expr(stmt->as.make.initializer);
            
            if (current_compiler->scope_depth == 0) {
                int name_const = make_constant(vss_value_new_string(stmt->as.make.name), stmt->line);
                emit_define_global(name_const, is_const, stmt->line);
            } else {
                add_local(stmt->as.make.name, is_const, stmt->line);
            }
            break;
        }
        case VSS_STMT_ASSIGN: {
            compile_expr(stmt->as.assign.value);
            int arg = resolve_local(current_compiler, stmt->as.assign.name);
            if (arg != -1) {
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)arg, stmt->line);
            } else if ((arg = resolve_upvalue(current_compiler, stmt->as.assign.name)) != -1) {
                emit_bytes(VSS_OP_SET_UPVALUE, (uint8_t)arg, stmt->line);
            } else {
                int name_const = make_constant(vss_value_new_string(stmt->as.assign.name), stmt->line);
                emit_set_global(name_const, stmt->line);
            }
            emit_byte(VSS_OP_POP, stmt->line);
            break;
        }
        case VSS_STMT_UNPACK: {
            static int unpack_id = 0;
            char temp_name[64];
            snprintf(temp_name, sizeof(temp_name), "$destruct_%d", unpack_id++);
            compile_expr(stmt->as.unpack.initializer);
            if (stmt->as.unpack.is_declaration) {
                if (current_compiler->scope_depth == 0) {
                    int temp_const = make_constant(vss_value_new_string(temp_name), stmt->line);
                    emit_define_global(temp_const, false, stmt->line);

                    for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                        emit_get_global(temp_const, stmt->line);
                        emit_constant(vss_value_new_number((double)i), stmt->line);
                        emit_byte(VSS_OP_GET_ITEM, stmt->line);
                        int name_const = make_constant(vss_value_new_string(stmt->as.unpack.names[i]), stmt->line);
                        emit_define_global(name_const, false, stmt->line);
                    }
                } else {
                    add_local(temp_name, true, stmt->line);
                    int temp_slot = resolve_local(current_compiler, temp_name);

                    for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                        emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)temp_slot, stmt->line);
                        emit_constant(vss_value_new_number((double)i), stmt->line);
                        emit_byte(VSS_OP_GET_ITEM, stmt->line);
                        add_local(stmt->as.unpack.names[i], false, stmt->line);
                    }
                }
            } else {
                begin_scope();
                add_local(temp_name, true, stmt->line);
                int temp_slot = resolve_local(current_compiler, temp_name);

                for (size_t i = 0; i < stmt->as.unpack.name_count; i++) {
                    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)temp_slot, stmt->line);
                    emit_constant(vss_value_new_number((double)i), stmt->line);
                    emit_byte(VSS_OP_GET_ITEM, stmt->line);
                    int arg = resolve_local(current_compiler, stmt->as.unpack.names[i]);
                    if (arg != -1) {
                        emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)arg, stmt->line);
                    } else if ((arg = resolve_upvalue(current_compiler, stmt->as.unpack.names[i])) != -1) {
                        emit_bytes(VSS_OP_SET_UPVALUE, (uint8_t)arg, stmt->line);
                    } else {
                        int name_const = make_constant(vss_value_new_string(stmt->as.unpack.names[i]), stmt->line);
                        emit_set_global(name_const, stmt->line);
                    }
                    emit_byte(VSS_OP_POP, stmt->line);
                }
                end_scope(stmt->line);
            }
            break;
        }
        case VSS_STMT_SAY: {
            compile_expr(stmt->as.say.expression);
            emit_byte(VSS_OP_SAY, stmt->line);
            break;
        }
        case VSS_STMT_SEND: {
            AttemptCompiler *target = find_enclosing_always(current_attempt);
            if (target == NULL) {
                compile_expr(stmt->as.send.expression);
                emit_byte(VSS_OP_RETURN, stmt->line);
            } else {
                compile_expr(stmt->as.send.expression);
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)target->v_slot, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                emit_chain_to_always(target, 1, stmt->line);
            }
            break;
        }
        case VSS_STMT_YIELD: {
            compile_expr(stmt->as.yield_stmt.expression);
            emit_byte(VSS_OP_YIELD, stmt->line);
            break;
        }
        case VSS_STMT_WHEN: {
            int *end_jumps = malloc(sizeof(int) * stmt->as.when.branch_count);
            
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                compile_expr(stmt->as.when.branches[i].condition);
                int false_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                
                compile_block(stmt->as.when.branches[i].block, true, stmt->line);
                end_jumps[i] = emit_jump(VSS_OP_JUMP, stmt->line);
                
                patch_jump(false_jump);
                emit_byte(VSS_OP_POP, stmt->line);
            }
            
            if (stmt->as.when.otherwise_branch.count > 0) {
                compile_block(stmt->as.when.otherwise_branch, true, stmt->line);
            }
            
            for (size_t i = 0; i < stmt->as.when.branch_count; i++) {
                patch_jump(end_jumps[i]);
            }
            free(end_jumps);
            break;
        }
        case VSS_STMT_REPEAT_COUNT: {
            compile_expr(stmt->as.repeat_count.count_expr);
            
            begin_scope();
            add_local("$limit", true, stmt->line);
            
            emit_constant(vss_value_new_number(0.0), stmt->line);
            add_local("$counter", false, stmt->line);
            
            int loop_start = current_chunk()->count;
            int counter_slot = resolve_local(current_compiler, "$counter");
            int limit_slot = resolve_local(current_compiler, "$limit");
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)counter_slot, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)limit_slot, stmt->line);
            emit_byte(VSS_OP_BELOW, stmt->line);
            
            int exit_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            LoopCompiler loop;
            loop.enclosing = current_loop;
            loop.is_during = false;
            loop.start_offset = loop_start;
            loop.body_local_count = current_compiler->local_count;
            loop.leave_jumps = NULL;
            loop.leave_count = 0;
            loop.leave_capacity = 0;
            loop.skip_jumps = NULL;
            loop.skip_count = 0;
            loop.skip_capacity = 0;
            current_loop = &loop;
            
            compile_block(stmt->as.repeat_count.body, true, stmt->line);
            
            for (int i = 0; i < loop.skip_count; i++) {
                patch_jump(loop.skip_jumps[i]);
            }
            free(loop.skip_jumps);
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)counter_slot, stmt->line);
            emit_constant(vss_value_new_number(1.0), stmt->line);
            emit_byte(VSS_OP_ADD, stmt->line);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)counter_slot, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            emit_loop(loop_start, stmt->line);
            
            patch_jump(exit_jump);
            emit_byte(VSS_OP_POP, stmt->line);
            
            for (int i = 0; i < loop.leave_count; i++) {
                patch_jump(loop.leave_jumps[i]);
            }
            free(loop.leave_jumps);
            current_loop = loop.enclosing;
            
            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_REPEAT_RANGE: {
            compile_expr(stmt->as.repeat_range.start);
            compile_expr(stmt->as.repeat_range.end);
            
            begin_scope();
            add_local("$start", true, stmt->line);
            add_local("$end", true, stmt->line);
            
            int start_slot = resolve_local(current_compiler, "$start");
            int end_slot = resolve_local(current_compiler, "$end");
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)start_slot, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)end_slot, stmt->line);
            emit_byte(VSS_OP_AT_MOST, stmt->line);
            
            int false_branch = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            // Upward
            begin_scope();
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)start_slot, stmt->line);
            add_local(stmt->as.repeat_range.var_name, false, stmt->line);
            
            int up_start = current_chunk()->count;
            int i_slot = resolve_local(current_compiler, stmt->as.repeat_range.var_name);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)end_slot, stmt->line);
            emit_byte(VSS_OP_AT_MOST, stmt->line);
            
            int up_exit = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            LoopCompiler up_loop;
            up_loop.enclosing = current_loop;
            up_loop.is_during = false;
            up_loop.start_offset = up_start;
            up_loop.body_local_count = current_compiler->local_count;
            up_loop.leave_jumps = NULL;
            up_loop.leave_count = 0;
            up_loop.leave_capacity = 0;
            up_loop.skip_jumps = NULL;
            up_loop.skip_count = 0;
            up_loop.skip_capacity = 0;
            current_loop = &up_loop;
            
            compile_block(stmt->as.repeat_range.body, true, stmt->line);
            
            for (int i = 0; i < up_loop.skip_count; i++) {
                patch_jump(up_loop.skip_jumps[i]);
            }
            free(up_loop.skip_jumps);
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_constant(vss_value_new_number(1.0), stmt->line);
            emit_byte(VSS_OP_ADD, stmt->line);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            emit_loop(up_start, stmt->line);
            
            patch_jump(up_exit);
            emit_byte(VSS_OP_POP, stmt->line);
            
            for (int k = 0; k < up_loop.leave_count; k++) {
                patch_jump(up_loop.leave_jumps[k]);
            }
            free(up_loop.leave_jumps);
            current_loop = up_loop.enclosing;
            
            end_scope(stmt->line);
            
            int end_jump = emit_jump(VSS_OP_JUMP, stmt->line);
            
            // Downward
            patch_jump(false_branch);
            emit_byte(VSS_OP_POP, stmt->line);
            
            begin_scope();
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)start_slot, stmt->line);
            add_local(stmt->as.repeat_range.var_name, false, stmt->line);
            
            int down_start = current_chunk()->count;
            i_slot = resolve_local(current_compiler, stmt->as.repeat_range.var_name);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)end_slot, stmt->line);
            emit_byte(VSS_OP_AT_LEAST, stmt->line);
            
            int down_exit = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            LoopCompiler down_loop;
            down_loop.enclosing = current_loop;
            down_loop.is_during = false;
            down_loop.start_offset = down_start;
            down_loop.body_local_count = current_compiler->local_count;
            down_loop.leave_jumps = NULL;
            down_loop.leave_count = 0;
            down_loop.leave_capacity = 0;
            down_loop.skip_jumps = NULL;
            down_loop.skip_count = 0;
            down_loop.skip_capacity = 0;
            current_loop = &down_loop;
            
            compile_block(stmt->as.repeat_range.body, true, stmt->line);
            
            for (int i = 0; i < down_loop.skip_count; i++) {
                patch_jump(down_loop.skip_jumps[i]);
            }
            free(down_loop.skip_jumps);
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_constant(vss_value_new_number(1.0), stmt->line);
            emit_byte(VSS_OP_SUB, stmt->line);
            emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)i_slot, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            emit_loop(down_start, stmt->line);
            
            patch_jump(down_exit);
            emit_byte(VSS_OP_POP, stmt->line);
            
            for (int k = 0; k < down_loop.leave_count; k++) {
                patch_jump(down_loop.leave_jumps[k]);
            }
            free(down_loop.leave_jumps);
            current_loop = down_loop.enclosing;
            
            end_scope(stmt->line);
            
            patch_jump(end_jump);
            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_REPEAT_EACH: {
            compile_expr(stmt->as.repeat_each.collection);
            
            begin_scope();
            add_local("$list", true, stmt->line);
            emit_constant(vss_value_new_number(0.0), stmt->line);
            add_local("$index", false, stmt->line);
            
            int loop_start = current_chunk()->count;
            int list_slot = resolve_local(current_compiler, "$list");
            int index_slot = resolve_local(current_compiler, "$index");
            
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)list_slot, stmt->line);
            int exit_jump = stmt->as.repeat_each.val_var
                            ? emit_iter_next_pair_jump((uint8_t)index_slot, stmt->line)
                            : emit_iter_next_jump((uint8_t)index_slot, stmt->line);
            
            LoopCompiler loop;
            loop.enclosing = current_loop;
            loop.is_during = false;
            loop.start_offset = loop_start;
            loop.body_local_count = current_compiler->local_count;
            loop.leave_jumps = NULL;
            loop.leave_count = 0;
            loop.leave_capacity = 0;
            loop.skip_jumps = NULL;
            loop.skip_count = 0;
            loop.skip_capacity = 0;
            current_loop = &loop;
            
            begin_scope();
            add_local(stmt->as.repeat_each.var_name, false, stmt->line);
            if (stmt->as.repeat_each.val_var) {
                add_local(stmt->as.repeat_each.val_var, false, stmt->line);
            }
            
            compile_block(stmt->as.repeat_each.body, false, stmt->line);
            
            end_scope(stmt->line);
            
            for (int i = 0; i < loop.skip_count; i++) {
                patch_jump(loop.skip_jumps[i]);
            }
            free(loop.skip_jumps);
            
            emit_loop(loop_start, stmt->line);
            
            patch_jump(exit_jump);
            
            for (int k = 0; k < loop.leave_count; k++) {
                patch_jump(loop.leave_jumps[k]);
            }
            free(loop.leave_jumps);
            current_loop = loop.enclosing;
            
            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_DURING: {
            int loop_start = current_chunk()->count;
            compile_expr(stmt->as.during.condition);
            int exit_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            
            LoopCompiler loop;
            loop.enclosing = current_loop;
            loop.is_during = true;
            loop.start_offset = loop_start;
            loop.body_local_count = current_compiler->local_count;
            loop.leave_jumps = NULL;
            loop.leave_count = 0;
            loop.leave_capacity = 0;
            loop.skip_jumps = NULL;
            loop.skip_count = 0;
            loop.skip_capacity = 0;
            current_loop = &loop;
            
            compile_block(stmt->as.during.body, true, stmt->line);
            
            emit_loop(loop_start, stmt->line);
            
            patch_jump(exit_jump);
            emit_byte(VSS_OP_POP, stmt->line);
            
            for (int k = 0; k < loop.leave_count; k++) {
                patch_jump(loop.leave_jumps[k]);
            }
            free(loop.leave_jumps);
            current_loop = loop.enclosing;
            break;
        }
        case VSS_STMT_LEAVE: {
            if (current_loop == NULL) {
                compile_error(stmt->line, "Leave statement outside loop.");
                break;
            }
            AttemptCompiler *target = find_enclosing_always_in_loop(current_attempt, current_loop);
            if (target != NULL) {
                emit_chain_to_always(target, 3, stmt->line);
            } else {
                emit_pop_non_always_traps_in_loop(current_attempt, current_loop, stmt->line);
                emit_direct_loop_jump(current_loop, false, stmt->line);
            }
            break;
        }
        case VSS_STMT_SKIP: {
            if (current_loop == NULL) {
                compile_error(stmt->line, "Skip statement outside loop.");
                break;
            }
            AttemptCompiler *target = find_enclosing_always_in_loop(current_attempt, current_loop);
            if (target != NULL) {
                emit_chain_to_always(target, 4, stmt->line);
            } else {
                emit_pop_non_always_traps_in_loop(current_attempt, current_loop, stmt->line);
                emit_direct_loop_jump(current_loop, true, stmt->line);
            }
            break;
        }
        case VSS_STMT_TASK: {
            if (stmt->as.task.is_coroutine || stmt->as.task.is_async) {
                compile_coroutine_task(stmt);
            } else {
                compile_task_closure(stmt);
            }
            if (current_compiler->scope_depth == 0) {
                int name_const = make_constant(vss_value_new_string(stmt->as.task.name), stmt->line);
                emit_define_global(name_const, false, stmt->line);
            } else {
                add_local(stmt->as.task.name, false, stmt->line);
            }
            break;
        }
        case VSS_STMT_RAISE: {
            compile_expr(stmt->as.raise_stmt.expression);
            emit_byte(VSS_OP_RAISE, stmt->line);
            break;
        }
        case VSS_STMT_ATTEMPT: {
            bool has_rescue = (stmt->as.attempt.rescue_count > 0);
            bool has_always = (stmt->as.attempt.always_body.count > 0);

            if (!has_rescue && !has_always) {
                compile_block(stmt->as.attempt.try_body, true, stmt->line);
                break;
            }

            if (!has_always) {
                AttemptCompiler attempt_comp;
                memset(&attempt_comp, 0, sizeof(attempt_comp));
                attempt_comp.enclosing = current_attempt;
                attempt_comp.enclosing_loop = current_loop;
                attempt_comp.has_rescue = true;
                attempt_comp.has_always = false;
                attempt_comp.in_try_body = true;
                attempt_comp.body_local_count = current_compiler->local_count;
                current_attempt = &attempt_comp;

                int rescue_jump = emit_jump(VSS_OP_ATTEMPT, stmt->line);
                compile_block(stmt->as.attempt.try_body, true, stmt->line);
                emit_byte(VSS_OP_END_ATTEMPT, stmt->line);
                int end_jump = emit_jump(VSS_OP_JUMP, stmt->line);

                patch_jump(rescue_jump);
                attempt_comp.in_try_body = false;
                compile_rescue_clauses(stmt, false, &attempt_comp);

                patch_jump(end_jump);
                current_attempt = attempt_comp.enclosing;
                break;
            }

            begin_scope();
            emit_constant(vss_value_new_number(0.0), stmt->line);
            add_local("$fin_reason", false, stmt->line);
            int r_slot = current_compiler->local_count - 1;

            emit_byte(VSS_OP_EMPTY, stmt->line);
            add_local("$fin_val", false, stmt->line);
            int v_slot = current_compiler->local_count - 1;

            emit_constant(vss_value_new_number(0.0), stmt->line);
            add_local("$fin_line", false, stmt->line);
            int l_slot = current_compiler->local_count - 1;

            int finally_jump = emit_jump(VSS_OP_FINALLY, stmt->line);

            AttemptCompiler attempt_comp;
            memset(&attempt_comp, 0, sizeof(attempt_comp));
            attempt_comp.enclosing = current_attempt;
            attempt_comp.enclosing_loop = current_loop;
            attempt_comp.has_rescue = has_rescue;
            attempt_comp.has_always = true;
            attempt_comp.in_try_body = true;
            attempt_comp.r_slot = r_slot;
            attempt_comp.v_slot = v_slot;
            attempt_comp.l_slot = l_slot;
            attempt_comp.body_local_count = current_compiler->local_count;
            current_attempt = &attempt_comp;

            int rescue_jump = -1;
            if (has_rescue) {
                rescue_jump = emit_jump(VSS_OP_ATTEMPT, stmt->line);
            }

            compile_block(stmt->as.attempt.try_body, true, stmt->line);
            if (has_rescue) {
                emit_byte(VSS_OP_END_ATTEMPT, stmt->line);
            }
            emit_byte(VSS_OP_END_ATTEMPT, stmt->line);
            int normal_jump = emit_jump(VSS_OP_JUMP, stmt->line);
            append_jump(&attempt_comp.to_always_jumps,
                        &attempt_comp.to_always_count,
                        &attempt_comp.to_always_capacity, normal_jump);

            if (has_rescue) {
                patch_jump(rescue_jump);
                attempt_comp.in_try_body = false;
                compile_rescue_clauses(stmt, true, &attempt_comp);
            }

            patch_jump(finally_jump);
            for (int i = 0; i < attempt_comp.to_always_count; i++) {
                patch_jump(attempt_comp.to_always_jumps[i]);
            }
            free(attempt_comp.to_always_jumps);

            current_attempt = attempt_comp.enclosing;
            compile_block(stmt->as.attempt.always_body, true, stmt->line);

            // Dispatch pending control flow recorded in $fin_reason
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)r_slot, stmt->line);
            emit_constant(vss_value_new_number(0.0), stmt->line);
            emit_byte(VSS_OP_SAME_AS, stmt->line);
            int not_normal = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            int done_normal = emit_jump(VSS_OP_JUMP, stmt->line);

            // Check $fin_reason == 1 (send/return)
            patch_jump(not_normal);
            emit_byte(VSS_OP_POP, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)r_slot, stmt->line);
            emit_constant(vss_value_new_number(1.0), stmt->line);
            emit_byte(VSS_OP_SAME_AS, stmt->line);
            int not_return = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            AttemptCompiler *outer_ret = find_enclosing_always(current_attempt);
            if (outer_ret != NULL) {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)v_slot, stmt->line);
                emit_bytes(VSS_OP_SET_LOCAL, (uint8_t)outer_ret->v_slot, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                emit_chain_to_always(outer_ret, 1, stmt->line);
            } else {
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)v_slot, stmt->line);
                emit_byte(VSS_OP_RETURN, stmt->line);
            }

            // Check $fin_reason == 2 (pending exception)
            patch_jump(not_return);
            emit_byte(VSS_OP_POP, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)r_slot, stmt->line);
            emit_constant(vss_value_new_number(2.0), stmt->line);
            emit_byte(VSS_OP_SAME_AS, stmt->line);
            int not_error = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
            emit_byte(VSS_OP_POP, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)v_slot, stmt->line);
            emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)l_slot, stmt->line);
            emit_byte(VSS_OP_RETHROW_AT, stmt->line);

            patch_jump(not_error);
            emit_byte(VSS_OP_POP, stmt->line);

            if (attempt_comp.enclosing_loop != NULL) {
                // Check $fin_reason == 3 (leave)
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)r_slot, stmt->line);
                emit_constant(vss_value_new_number(3.0), stmt->line);
                emit_byte(VSS_OP_SAME_AS, stmt->line);
                int not_leave = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                AttemptCompiler *outer_loop_att = find_enclosing_always_in_loop(current_attempt, attempt_comp.enclosing_loop);
                if (outer_loop_att != NULL) {
                    emit_chain_to_always(outer_loop_att, 3, stmt->line);
                } else {
                    emit_pop_non_always_traps_in_loop(current_attempt, attempt_comp.enclosing_loop, stmt->line);
                    emit_direct_loop_jump(attempt_comp.enclosing_loop, false, stmt->line);
                }

                // Check $fin_reason == 4 (skip)
                patch_jump(not_leave);
                emit_byte(VSS_OP_POP, stmt->line);
                emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)r_slot, stmt->line);
                emit_constant(vss_value_new_number(4.0), stmt->line);
                emit_byte(VSS_OP_SAME_AS, stmt->line);
                int not_skip = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                if (outer_loop_att != NULL) {
                    emit_chain_to_always(outer_loop_att, 4, stmt->line);
                } else {
                    emit_pop_non_always_traps_in_loop(current_attempt, attempt_comp.enclosing_loop, stmt->line);
                    emit_direct_loop_jump(attempt_comp.enclosing_loop, true, stmt->line);
                }

                patch_jump(not_skip);
                emit_byte(VSS_OP_POP, stmt->line);
            }

            patch_jump(done_normal);
            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_CHOOSE: {
            compile_expr(stmt->as.choose.expr);
            
            begin_scope();
            add_local("$choose_target", true, stmt->line);
            int target_slot = resolve_local(current_compiler, "$choose_target");
            
            int *end_jumps = malloc(sizeof(int) * stmt->as.choose.case_count);
            for (size_t i = 0; i < stmt->as.choose.case_count; i++) {
                VSS_Expr *case_expr = stmt->as.choose.cases[i].expr;
                if (case_expr->kind == VSS_EXPR_NAME && strcmp(case_expr->as.name, "_") == 0) {
                    emit_byte(VSS_OP_TRUE, stmt->line);
                } else {
                    emit_bytes(VSS_OP_GET_LOCAL, (uint8_t)target_slot, stmt->line);
                    compile_expr(case_expr);
                    emit_byte(VSS_OP_SAME_AS, stmt->line);
                }
                
                int false_jump = emit_jump(VSS_OP_JUMP_IF_FALSE, stmt->line);
                emit_byte(VSS_OP_POP, stmt->line);
                
                compile_block(stmt->as.choose.cases[i].block, true, stmt->line);
                end_jumps[i] = emit_jump(VSS_OP_JUMP, stmt->line);
                
                patch_jump(false_jump);
                emit_byte(VSS_OP_POP, stmt->line);
            }
            
            if (stmt->as.choose.otherwise_branch.count > 0) {
                compile_block(stmt->as.choose.otherwise_branch, true, stmt->line);
            }
            
            for (size_t i = 0; i < stmt->as.choose.case_count; i++) {
                patch_jump(end_jumps[i]);
            }
            free(end_jumps);
            
            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_MATCH: {
            compile_expr(stmt->as.match_stmt.expr);

            begin_scope();
            add_local("$match_target", true, stmt->line);
            int target_slot = resolve_local(current_compiler, "$match_target");

            int *end_jumps = stmt->as.match_stmt.arm_count > 0
                             ? malloc(sizeof(int) * stmt->as.match_stmt.arm_count)
                             : NULL;
            int end_jump_count = 0;

            for (size_t i = 0; i < stmt->as.match_stmt.arm_count; i++) {
                VSS_MatchArm *arm = &stmt->as.match_stmt.arms[i];
                VSS_PatternBindings bindings = {0};
                vss_match_pattern_collect_bindings(arm->pattern, &bindings);

                begin_scope();
                for (size_t b = 0; b < bindings.count; b++) {
                    emit_byte(VSS_OP_EMPTY, stmt->line);
                    add_local(bindings.names[b], false, stmt->line);
                }

                int *arm_fails = NULL;
                int arm_fail_count = 0;
                int arm_fail_cap = 0;

                compile_pattern_check(target_slot, arm->pattern, stmt->line,
                                      &arm_fails, &arm_fail_count, &arm_fail_cap);

                if (arm->guard) {
                    compile_expr(arm->guard);
                    emit_fail_if_false(stmt->line, &arm_fails, &arm_fail_count, &arm_fail_cap);
                }

                compile_block(arm->block, true, stmt->line);

                for (size_t b = 0; b < bindings.count; b++) {
                    emit_byte(VSS_OP_POP, stmt->line);
                }
                end_jumps[end_jump_count++] = emit_jump(VSS_OP_JUMP, stmt->line);

                for (int k = 0; k < arm_fail_count; k++) {
                    patch_jump(arm_fails[k]);
                }
                free(arm_fails);
                end_scope(stmt->line);
                vss_pattern_bindings_free(&bindings);
            }

            if (stmt->as.match_stmt.otherwise_branch.count > 0) {
                compile_block(stmt->as.match_stmt.otherwise_branch, true, stmt->line);
            }

            for (int i = 0; i < end_jump_count; i++) {
                patch_jump(end_jumps[i]);
            }
            free(end_jumps);

            end_scope(stmt->line);
            break;
        }
        case VSS_STMT_PUT: {
            compile_expr(stmt->as.put.value);
            compile_expr(stmt->as.put.list);
            emit_byte(VSS_OP_PUT_ITEM, stmt->line);
            break;
        }
        case VSS_STMT_SET_FIELD: {
            compile_expr(stmt->as.set_field.map);
            compile_expr(stmt->as.set_field.field);
            compile_expr(stmt->as.set_field.value);
            emit_byte(VSS_OP_SET_FIELD, stmt->line);
            break;
        }
        case VSS_STMT_SET_ITEM: {
            compile_expr(stmt->as.set_item.list);
            compile_expr(stmt->as.set_item.index);
            compile_expr(stmt->as.set_item.value);
            emit_byte(VSS_OP_SET_ITEM, stmt->line);
            break;
        }
        case VSS_STMT_HI_HTMVSS: {
            emit_byte(VSS_OP_HI_HTMVSS, stmt->line);
            break;
        }
        case VSS_STMT_BYE_HTMVSS: {
            emit_byte(VSS_OP_BYE_HTMVSS, stmt->line);
            break;
        }
        case VSS_STMT_EXPR: {
            compile_expr(stmt->as.expr_stmt.expression);
            emit_byte(VSS_OP_POP, stmt->line);
            break;
        }
        case VSS_STMT_GRAB: {
            int name_const = make_constant(vss_value_new_string(stmt->as.grab.module_name), stmt->line);
            if (stmt->as.grab.alias && stmt->as.grab.alias[0] != '\0') {
                int alias_const = make_constant(vss_value_new_string(stmt->as.grab.alias), stmt->line);
                emit_grab_as(name_const, alias_const, stmt->line);
            } else {
                emit_grab(name_const, stmt->line);
            }
            break;
        }
        case VSS_STMT_CHOICES: {
            int name_const = make_constant(vss_value_new_string(stmt->as.choices_decl.name), stmt->line);
            for (size_t i = 0; i < stmt->as.choices_decl.member_count; i++) {
                emit_constant(vss_value_new_string(stmt->as.choices_decl.members[i]), stmt->line);
            }
            emit_bytes(VSS_OP_ENUM, (uint8_t)name_const, stmt->line);
            emit_byte((uint8_t)stmt->as.choices_decl.member_count, stmt->line);
            
            if (current_compiler->scope_depth == 0) {
                emit_define_global(name_const, true, stmt->line);
            } else {
                add_local(stmt->as.choices_decl.name, false, stmt->line);
            }
            break;
        }
        case VSS_STMT_INTERFACE: {
            break;
        }
        case VSS_STMT_OBJECT: {
            if (stmt->as.object_decl.parent_name) {
                int parent_const = make_constant(vss_value_new_string(stmt->as.object_decl.parent_name), stmt->line);
                emit_get_global(parent_const, stmt->line);
            } else {
                emit_byte(VSS_OP_EMPTY, stmt->line);
            }
            int name_const = make_constant(vss_value_new_string(stmt->as.object_decl.name), stmt->line);
            emit_class(name_const, stmt->line);
            
            for (size_t i = 0; i < stmt->as.object_decl.member_count; i++) {
                VSS_Stmt *m = stmt->as.object_decl.members[i];
                if (m->kind == VSS_STMT_TASK) {
                    emit_constant(vss_value_new_string(m->as.task.name), m->line);
                    compile_task_closure(m);
                    emit_byte(VSS_OP_SET_MEMBER, m->line);
                }
            }
            
            if (current_compiler->scope_depth == 0) {
                emit_define_global(name_const, false, stmt->line);
            } else {
                add_local(stmt->as.object_decl.name, false, stmt->line);
            }
            break;
        }
        case VSS_STMT_SHAPE: {
            emit_byte(VSS_OP_EMPTY, stmt->line);
            int name_const = make_constant(vss_value_new_string(stmt->as.shape_decl.name), stmt->line);
            emit_class(name_const, stmt->line);
            
            if (current_compiler->scope_depth == 0) {
                emit_define_global(name_const, false, stmt->line);
            } else {
                add_local(stmt->as.shape_decl.name, false, stmt->line);
            }
            break;
        }
        case VSS_STMT_FIELD: {
            break;
        }
        case VSS_STMT_EMIT:
            compile_error(stmt->line, "'emit' can only be used inside a 'durable task'.");
            break;
        case VSS_STMT_CHECKPOINT:
            compile_error(stmt->line, "'checkpoint' can only be used inside a 'durable task'.");
            break;
        case VSS_STMT_STEP:
            compile_error(stmt->line, "'step' can only be used inside a 'durable task'.");
            break;
        case VSS_STMT_RETRY:
            compile_error(stmt->line, "'retry' can only be used inside a 'durable task'.");
            break;
        default: break;
    }
}

VSS_ObjFunction *vss_compile_program_with_path(VSS_Block program, const char *source_path) {
    if (vss_explorer_is_active()) {
        vss_explorer_set_current_provenance(-1, -1);
    }
    current_loop = NULL;
    current_attempt = NULL;
    const char *prev_source_path = current_compile_source_path;
    current_compile_source_path = source_path;
    Compiler compiler;
    compiler_init(&compiler, "__main__", TYPE_MAIN);
    
    compile_block(program, false, 0);
    
    emit_return(0);
    VSS_ObjFunction *func = compiler_end();
    current_compile_source_path = prev_source_path;
    return func;
}

VSS_ObjFunction *vss_compile_program(VSS_Block program) {
    return vss_compile_program_with_path(program, NULL);
}
