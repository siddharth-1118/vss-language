#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include "vm.h"
#include "platform.h"
#include "lexer.h"
#include "parser.h"
#include "compiler.h"
#include "interpreter.h" // for vss_register_builtins
#include "explorer.h"

typedef struct {
    char *name;
    VSS_Value exports;
    bool is_loading;
} CachedModule;

typedef struct {
    char *canonical;
    char *display;
} LoadingModuleEntry;

static VSS_THREAD_LOCAL CachedModule *module_cache = NULL;
static VSS_THREAD_LOCAL size_t module_cache_count = 0;
static VSS_THREAD_LOCAL LoadingModuleEntry *loading_stack = NULL;
static VSS_THREAD_LOCAL size_t loading_stack_count = 0;
static VSS_THREAD_LOCAL char last_vm_error_msg[512] = {0};

static void clear_module_cache(void) {
    for (size_t i = 0; i < module_cache_count; i++) {
        free(module_cache[i].name);
        vss_value_release(module_cache[i].exports);
    }
    free(module_cache);
    module_cache = NULL;
    module_cache_count = 0;

    for (size_t i = 0; i < loading_stack_count; i++) {
        free(loading_stack[i].canonical);
        free(loading_stack[i].display);
    }
    free(loading_stack);
    loading_stack = NULL;
    loading_stack_count = 0;
}

void vss_vm_clear_module_cache(void) {
    clear_module_cache();
}

static CachedModule *get_cached_module(const char *name) {
    for (size_t i = 0; i < module_cache_count; i++) {
        if (strcmp(module_cache[i].name, name) == 0) return &module_cache[i];
    }
    return NULL;
}

static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) strcpy(dup, s);
    return dup;
}

static void add_cached_module(const char *name, VSS_Value exports, bool is_loading) {
    module_cache = realloc(module_cache, sizeof(CachedModule) * (module_cache_count + 1));
    module_cache[module_cache_count].name = safe_strdup(name);
    module_cache[module_cache_count].exports = exports;
    vss_value_retain(exports);
    module_cache[module_cache_count].is_loading = is_loading;
    module_cache_count++;
}

static void remove_cached_module(const char *name) {
    for (size_t i = 0; i < module_cache_count; i++) {
        if (strcmp(module_cache[i].name, name) == 0) {
            free(module_cache[i].name);
            vss_value_release(module_cache[i].exports);
            if (i + 1 < module_cache_count) {
                module_cache[i] = module_cache[module_cache_count - 1];
            }
            module_cache_count--;
            return;
        }
    }
}

static void push_loading_module(const char *canonical, const char *display) {
    loading_stack = realloc(loading_stack, sizeof(LoadingModuleEntry) * (loading_stack_count + 1));
    loading_stack[loading_stack_count].canonical = safe_strdup(canonical);
    loading_stack[loading_stack_count].display = safe_strdup(display);
    loading_stack_count++;
}

static void pop_loading_module(void) {
    if (loading_stack_count == 0) return;
    loading_stack_count--;
    free(loading_stack[loading_stack_count].canonical);
    free(loading_stack[loading_stack_count].display);
}

static void append_bounded(char *out, size_t *pos, size_t out_size, const char *s) {
    if (!s || *pos + 1 >= out_size) return;
    size_t len = strlen(s);
    size_t avail = out_size - 1 - *pos;
    if (len > avail) len = avail;
    memcpy(out + *pos, s, len);
    *pos += len;
    out[*pos] = '\0';
}

static void format_cycle_chain(const char *canonical, const char *target_display, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
    size_t start_idx = 0;
    for (size_t i = 0; i < loading_stack_count; i++) {
        if (strcmp(loading_stack[i].canonical, canonical) == 0) {
            start_idx = i;
            break;
        }
    }
    size_t pos = 0;
    for (size_t i = start_idx; i < loading_stack_count && pos + 4 < out_size; i++) {
        const char *label = loading_stack[i].display ? loading_stack[i].display : loading_stack[i].canonical;
        if (i > start_idx) append_bounded(out, &pos, out_size, " -> ");
        append_bounded(out, &pos, out_size, label);
    }
    if (pos + 5 < out_size) {
        if (loading_stack_count > start_idx) append_bounded(out, &pos, out_size, " -> ");
        append_bounded(out, &pos, out_size, target_display ? target_display : canonical);
    }
}

VSS_THREAD_LOCAL VSS_VM *current_vm_instance = NULL;
VSS_THREAD_LOCAL VSS_VM *vss_resume_vm = NULL;
VSS_THREAD_LOCAL VSS_VM *vss_yield_target = NULL;

bool vss_vm_profile_enabled = false;

typedef struct {
    char *name;
    uint64_t calls;
    double total_ms;
} VssProfileEntry;

static VssProfileEntry *g_prof_entries = NULL;
static size_t g_prof_count = 0;

void vss_vm_profile_reset(void) {
    for (size_t i = 0; i < g_prof_count; i++) {
        free(g_prof_entries[i].name);
    }
    free(g_prof_entries);
    g_prof_entries = NULL;
    g_prof_count = 0;
}

static void prof_record(const char *fn_name, double elapsed_ms) {
    const char *n = (fn_name && fn_name[0] != '\0') ? fn_name : "<script>";
    for (size_t i = 0; i < g_prof_count; i++) {
        if (strcmp(g_prof_entries[i].name, n) == 0) {
            g_prof_entries[i].calls++;
            g_prof_entries[i].total_ms += elapsed_ms;
            return;
        }
    }
    VssProfileEntry *na = realloc(g_prof_entries, sizeof(VssProfileEntry) * (g_prof_count + 1));
    if (!na) return;
    g_prof_entries = na;
    g_prof_entries[g_prof_count].name = safe_strdup(n);
    g_prof_entries[g_prof_count].calls = 1;
    g_prof_entries[g_prof_count].total_ms = elapsed_ms;
    g_prof_count++;
}

void vss_vm_profile_print(void) {
    printf("\n=== VSS Execution Profile ===\n");
    printf("%-28s %10s %12s %12s\n", "Function", "Calls", "Total (ms)", "Avg (ms)");
    printf("------------------------------------------------------------------\n");
    for (size_t i = 0; i < g_prof_count; i++) {
        double avg = g_prof_entries[i].calls ? (g_prof_entries[i].total_ms / (double)g_prof_entries[i].calls) : 0.0;
        printf("%-28s %10llu %12.3f %12.4f\n",
               g_prof_entries[i].name,
               (unsigned long long)g_prof_entries[i].calls,
               g_prof_entries[i].total_ms,
               avg);
    }
}

static bool runtime_error(const char *format, ...);
static void close_upvalues(VSS_VM *vm, VSS_Value *last);

void vss_vm_init(VSS_VM *vm, VSS_Env *global_env) {
    vm->stack_top = vm->stack;
    vm->frame_count = 0;
    vm->trap_count = 0;
    vm->last_error_line = 0;
    vm->open_upvalues = NULL;
    vm->globals = global_env;
    if (global_env) {
        vss_env_retain(global_env);
    }
    vm->module_ns = vss_value_new_empty();
    vm->prev_vm_instance = current_vm_instance;
    vm->yielded = false;
    vm->suppress_error_print = false;
    vm->last_error = NULL;
    current_vm_instance = vm;
}

static void close_upvalues(VSS_VM *vm, VSS_Value *last);

void vss_vm_free(VSS_VM *vm) {
    close_upvalues(vm, vm->stack);
    vss_value_release(vm->module_ns);
    vm->module_ns = vss_value_new_empty();
    if (vm->globals) {
        vss_env_release(vm->globals);
    }
    while (vm->stack_top > vm->stack) {
        vm->stack_top--;
        vss_value_release(*vm->stack_top);
    }
    if (vm->last_error) {
        free(vm->last_error);
        vm->last_error = NULL;
    }
    current_vm_instance = vm->prev_vm_instance;
}

static void push(VSS_Value value) {
    if (current_vm_instance->stack_top >= current_vm_instance->stack + VSS_STACK_MAX) {
        if (vss_explorer_is_active()) {
            vss_explorer_vm_abort(VSS_STAGE_VM_ERROR, 0, 0, "Stack overflow.");
        }
        fprintf(stderr, "Stack overflow.\n");
        exit(1);
    }
    *current_vm_instance->stack_top = value;
    current_vm_instance->stack_top++;
}

static VSS_Value pop(void) {
    if (current_vm_instance->stack_top == current_vm_instance->stack) {
        if (vss_explorer_is_active()) {
            vss_explorer_vm_abort(VSS_STAGE_VM_ERROR, 0, 0, "Stack underflow.");
        }
        fprintf(stderr, "Stack underflow.\n");
        exit(1);
    }
    current_vm_instance->stack_top--;
    return *current_vm_instance->stack_top;
}

static VSS_Value peek(int distance) {
    return *(current_vm_instance->stack_top - 1 - distance);
}

static VSS_Upvalue *capture_upvalue(VSS_VM *vm, VSS_Value *local) {
    VSS_Upvalue *prev = NULL;
    VSS_Upvalue *curr = vm->open_upvalues;
    while (curr != NULL && curr->location > local) {
        prev = curr;
        curr = curr->next;
    }
    if (curr != NULL && curr->location == local) {
        return curr;
    }
    VSS_Upvalue *created = vss_upvalue_new(local);
    created->next = curr;
    if (prev == NULL) {
        vm->open_upvalues = created;
    } else {
        prev->next = created;
    }
    return created;
}

static void close_upvalues(VSS_VM *vm, VSS_Value *last) {
    while (vm->open_upvalues != NULL && vm->open_upvalues->location >= last) {
        VSS_Upvalue *uv = vm->open_upvalues;
        uv->closed_value = *uv->location;
        vss_value_retain(uv->closed_value);
        uv->location = &uv->closed_value;
        vm->open_upvalues = uv->next;
        uv->next = NULL;
        vss_upvalue_release(uv);
    }
}

static void format_error_message(VSS_Value err_val, char *err_msg, size_t cap) {
    if (err_val.type == VSS_VAL_STRING && err_val.as.string && err_val.as.string->chars) {
        snprintf(err_msg, cap, "%s", err_val.as.string->chars);
    } else if (err_val.type == VSS_VAL_INSTANCE && err_val.as.instance && err_val.as.instance->klass) {
        snprintf(err_msg, cap, "%s", err_val.as.instance->klass->name);
    } else if (err_val.type == VSS_VAL_MAP && err_val.as.map) {
        const char *name = NULL;
        const char *msg = NULL;
        for (size_t i = 0; i < err_val.as.map->count; i++) {
            VSS_ValMapEntry *e = &err_val.as.map->entries[i];
            if (!e->key || e->value.type != VSS_VAL_STRING || !e->value.as.string) continue;
            if (strcmp(e->key, "name") == 0) name = e->value.as.string->chars;
            else if (strcmp(e->key, "message") == 0) msg = e->value.as.string->chars;
        }
        if (name && msg) {
            snprintf(err_msg, cap, "%s: %s", name, msg);
            return;
        } else if (name) {
            snprintf(err_msg, cap, "%s", name);
            return;
        }
        char *s = vss_value_to_string(err_val);
        snprintf(err_msg, cap, "%s", s ? s : "Error");
        free(s);
    } else {
        char *s = vss_value_to_string(err_val);
        snprintf(err_msg, cap, "%s", s ? s : "Error");
        free(s);
    }
}

static bool error_type_matches(const char *expected, VSS_Value err_val, const char *err_msg) {
    if (!expected || expected[0] == '\0') return true;
    if (strcmp(expected, "Error") == 0 || strcmp(expected, "RuntimeError") == 0) return true;

    if (err_val.type == VSS_VAL_INSTANCE && err_val.as.instance && err_val.as.instance->klass) {
        VSS_ObjClass *k = err_val.as.instance->klass;
        while (k) {
            if (k->name && strcmp(k->name, expected) == 0) return true;
            k = k->parent;
        }
    }

    if (err_val.type == VSS_VAL_MAP && err_val.as.map) {
        for (size_t i = 0; i < err_val.as.map->count; i++) {
            VSS_ValMapEntry *e = &err_val.as.map->entries[i];
            if (!e->key || e->value.type != VSS_VAL_STRING || !e->value.as.string) continue;
            if ((strcmp(e->key, "name") == 0 || strcmp(e->key, "type") == 0) &&
                strcmp(e->value.as.string->chars, expected) == 0) {
                return true;
            }
        }
    }

    const char *msg = err_msg;
    if (!msg && err_val.type == VSS_VAL_STRING && err_val.as.string) {
        msg = err_val.as.string->chars;
    }

    if (msg) {
        if (strcmp(expected, "ZeroDivisionError") == 0 &&
            (strstr(msg, "Division by zero") || strstr(msg, "Modulo by zero"))) {
            return true;
        }
        if (strcmp(expected, "NameError") == 0 &&
            (strstr(msg, "Undefined variable") || strstr(msg, "Cannot reassign to"))) {
            return true;
        }
        if (strcmp(expected, "IOError") == 0 &&
            (strstr(msg, "Could not open file") || strstr(msg, "Failed to open") ||
             strstr(msg, "Failed to read") || strstr(msg, "Failed to write") ||
             strstr(msg, "Failed to seek file") || strstr(msg, "Failed to close") ||
             strstr(msg, "Could not determine file size") || strstr(msg, "Out of memory reading file"))) {
            return true;
        }
        if (strcmp(expected, "TypeError") == 0 &&
            (strstr(msg, "must be") || strstr(msg, "expects") || strstr(msg, "Can only add") ||
             strstr(msg, "Can only set") || strstr(msg, "is not callable") ||
             strstr(msg, "Cannot access fields") || strstr(msg, "Cannot set fields") ||
             strstr(msg, "Expected at least") || strstr(msg, "Expected at most"))) {
            return true;
        }
        if (strcmp(expected, "IndexError") == 0 &&
            (strstr(msg, "out of bounds") || strstr(msg, "bounds") ||
             strstr(msg, "index out of range") || strstr(msg, "rear offset"))) {
            return true;
        }
        if (strcmp(expected, "KeyError") == 0 &&
            (strstr(msg, "Map key") || strstr(msg, "Field or method") ||
             strstr(msg, "Enum member") || strstr(msg, "Static method") ||
             (strstr(msg, "Method '") && strstr(msg, "not found")))) {
            return true;
        }
        if (strcmp(expected, "ValueError") == 0 &&
            (strstr(msg, "finite integer") || strstr(msg, "Invalid ") ||
             strstr(msg, "size out of range"))) {
            return true;
        }
        if ((strcmp(expected, "ImportError") == 0 || strcmp(expected, "ModuleNotFoundError") == 0) &&
            (strstr(msg, "Grab module") || strstr(msg, "grabbing module") ||
             strstr(msg, "Syntax error in module"))) {
            return true;
        }
    }
    return false;
}

static bool has_enclosing_trap(VSS_VM *vm_inst) {
    VSS_VM *curr = vm_inst;
    while (curr) {
        if (curr->trap_count > 0) return true;
        curr = curr->prev_vm_instance;
    }
    return false;
}

static bool dispatch_error_to_trap(VSS_Value err_val, const char *err_msg, int line) {
    VSS_VM *vm = current_vm_instance;
    VSS_CallFrame *frame = &vm->frames[vm->frame_count - 1];
    vm->last_error_line = line;

    while (vm->trap_count > 0) {
        vm->trap_count--;
        VSS_TrapFrame trap = vm->traps[vm->trap_count];

        if (trap.kind == VSS_TRAP_FINALLY) {
            close_upvalues(vm, vm->stack + trap.depth);
            while (vm->stack_top > vm->stack + trap.depth) {
                vss_value_release(pop());
            }

            vm->frame_count = trap.frame_index;
            frame = &vm->frames[vm->frame_count - 1];

            if (trap.depth >= 3) {
                VSS_Value stored_err = (err_val.type != VSS_VAL_EMPTY)
                    ? err_val
                    : vss_value_new_string(err_msg ? err_msg : "Runtime error");
                if (err_val.type != VSS_VAL_EMPTY) {
                    vss_value_retain(stored_err);
                }
                vss_value_release(vm->stack[trap.depth - 3]);
                vm->stack[trap.depth - 3] = vss_value_new_number(2.0);
                vss_value_release(vm->stack[trap.depth - 2]);
                vm->stack[trap.depth - 2] = stored_err;
                vss_value_release(vm->stack[trap.depth - 1]);
                vm->stack[trap.depth - 1] = vss_value_new_number((double)line);
            }

            frame->ip = trap.handler_ip;
            return true;
        }

        if (!error_type_matches(trap.error_type, err_val, err_msg)) {
            continue;
        }

        close_upvalues(vm, vm->stack + trap.depth);
        while (vm->stack_top > vm->stack + trap.depth) {
            vss_value_release(pop());
        }

        vm->frame_count = trap.frame_index;
        frame = &vm->frames[vm->frame_count - 1];

        if (err_val.type != VSS_VAL_EMPTY) {
            vss_value_retain(err_val);
            push(err_val);
        } else {
            push(vss_value_new_string(err_msg ? err_msg : "Runtime error"));
        }

        frame->ip = trap.handler_ip;
        return true;
    }

    if (vss_explorer_is_active()) {
        if (!vm->suppress_error_print) {
            vss_explorer_vm_abort(VSS_STAGE_VM_ERROR, line, 0, err_msg ? err_msg : "Runtime error");
        }
    } else if (!vm->suppress_error_print && !has_enclosing_trap(vm->prev_vm_instance)) {
        fprintf(stderr, "runtime error line %d: %s\n", line, err_msg ? err_msg : "Runtime error");
        for (int i = vm->frame_count - 1; i >= 0; i--) {
            VSS_CallFrame *f = &vm->frames[i];
            VSS_ObjFunction *func = f->closure->function;
            size_t off = (f->ip > func->chunk.code) ? (size_t)(f->ip - func->chunk.code - 1) : 0;
            int fline = (off < (size_t)func->chunk.count) ? func->chunk.lines[off] : 0;
            fprintf(stderr, "  at %s() [line %d]\n", func->name[0] == '\0' ? "script" : func->name, fline);
        }
    }

    snprintf(last_vm_error_msg, sizeof(last_vm_error_msg), "%s", err_msg ? err_msg : "Runtime error");
    return false;
}

static bool runtime_error(const char *format, ...) {
    VSS_VM *vm = current_vm_instance;
    VSS_CallFrame *frame = &vm->frames[vm->frame_count - 1];
    size_t offset = frame->ip - frame->closure->function->chunk.code - 1;
    int line = frame->closure->function->chunk.lines[offset];

    char err_msg[512];
    va_list args;
    va_start(args, format);
    vsnprintf(err_msg, sizeof(err_msg), format, args);
    va_end(args);

    free(vm->last_error);
    vm->last_error = safe_strdup(err_msg);
    return dispatch_error_to_trap(vss_value_new_empty(), err_msg, line);
}

static char *read_file_text(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    char *buffer = malloc(size + 1);
    size_t read_bytes = fread(buffer, 1, size, file);
    fclose(file);
    buffer[read_bytes] = '\0';
    return buffer;
}

static bool vm_run_internal(VSS_ObjFunction *func, VSS_Env *global_env, VSS_Value module_ns) {
    if (current_vm_instance == NULL) {
        clear_module_cache();
    }
    VSS_VM *vm_ptr;
    bool is_resumed = false;
    VSS_CallFrame *frame = NULL;
    if (vss_resume_vm != NULL) {
        vm_ptr = vss_resume_vm;
        vss_resume_vm = NULL;
        is_resumed = true;
        current_vm_instance = vm_ptr;
    } else {
        vm_ptr = malloc(sizeof(VSS_VM));
        is_resumed = false;
        vss_vm_init(vm_ptr, global_env);
        if (module_ns.type == VSS_VAL_MAP) {
            vm_ptr->module_ns = module_ns;
            vss_value_retain(module_ns);
        }
        VSS_ObjClosure *closure = vss_closure_new(func);
        if (module_ns.type == VSS_VAL_MAP) {
            closure->module_ns = module_ns;
            vss_value_retain(module_ns);
        }
        push(vss_value_new_closure(closure));
        
        frame = &vm_ptr->frames[vm_ptr->frame_count++];
        frame->closure = closure;
        frame->ip = func->chunk.code;
        frame->slots = vm_ptr->stack;
        frame->prof_start_ms = vss_vm_profile_enabled ? vss_time_ms() : 0.0;
    }
    
#define vm (*vm_ptr)
#define raise_runtime_error(...) do { \
    if (runtime_error(__VA_ARGS__)) goto vm_dispatch; \
    if (!is_resumed) { \
        VSS_VM *prev = vm.prev_vm_instance; \
        vss_vm_free(vm_ptr); \
        free(vm_ptr); \
        if (prev == NULL) { clear_module_cache(); vss_generator_cleanup_thread(); } \
    } \
    return false; \
} while (0)

    for (;;) {
    vm_dispatch:
        frame = &vm.frames[vm.frame_count - 1];
        int cur_offset = (int)(frame->ip - frame->closure->function->chunk.code);
        VSS_Chunk *cur_chunk = &frame->closure->function->chunk;
        int cur_line = (cur_offset >= 0 && cur_offset < cur_chunk->count) ? cur_chunk->lines[cur_offset] : 0;
        int cur_ast_id = (cur_offset >= 0 && cur_offset < cur_chunk->count && cur_chunk->ast_ids) ? cur_chunk->ast_ids[cur_offset] : -1;
        int cur_tok_id = (cur_offset >= 0 && cur_offset < cur_chunk->count && cur_chunk->token_ids) ? cur_chunk->token_ids[cur_offset] : -1;
        if (vss_explorer_is_active()) {
            const char *fname = (frame->closure->function->name && frame->closure->function->name[0])
                                ? frame->closure->function->name : "__main__";
            if (!vss_explorer_vm_before_step(fname, cur_offset, *frame->ip, cur_line, cur_ast_id, cur_tok_id)) {
                vss_explorer_vm_abort(VSS_STAGE_VM_ERROR, cur_line, 0, "step limit exceeded");
            }
        }
        uint8_t instruction = *frame->ip++;
        // fprintf(stderr, "TRACE: opcode %d at IP %td in frame %d\n", instruction, frame->ip - frame->closure->function->chunk.code, vm.frame_count);
        switch (instruction) {
            case VSS_OP_CONSTANT: {
                uint8_t constant = *frame->ip++;
                push(frame->closure->function->chunk.constants[constant]);
                vss_value_retain(peek(0));
                break;
            }
            case VSS_OP_CONSTANT_LONG: {
                uint8_t b1 = *frame->ip++;
                uint8_t b2 = *frame->ip++;
                uint8_t b3 = *frame->ip++;
                uint32_t constant = b1 | (b2 << 8) | (b3 << 16);
                push(frame->closure->function->chunk.constants[constant]);
                vss_value_retain(peek(0));
                break;
            }
            case VSS_OP_EMPTY:
                push(vss_value_new_empty());
                break;
            case VSS_OP_TRUE:
                push(vss_value_new_bool(true));
                break;
            case VSS_OP_FALSE:
                push(vss_value_new_bool(false));
                break;
            case VSS_OP_POP:
                vss_value_release(pop());
                break;
            case VSS_OP_GET_LOCAL: {
                uint8_t slot = *frame->ip++;
                VSS_Value val = frame->slots[slot];
                vss_value_retain(val);
                push(val);
                break;
            }
            case VSS_OP_SET_LOCAL: {
                uint8_t slot = *frame->ip++;
                VSS_Value val = peek(0);
                vss_value_retain(val);
                vss_value_release(frame->slots[slot]);
                frame->slots[slot] = val;
                break;
            }
            case VSS_OP_GET_GLOBAL:
            case VSS_OP_GET_GLOBAL_LONG: {
                uint32_t constant;
                if (instruction == VSS_OP_GET_GLOBAL) {
                    constant = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    constant = b1 | (b2 << 8) | (b3 << 16);
                }
                VSS_Value name_val = frame->closure->function->chunk.constants[constant];
                const char *name = name_val.as.string->chars;
                VSS_Value val;
                if (strcmp(name, "mine") == 0 && frame->closure->receiver.type != VSS_VAL_EMPTY) {
                    val = frame->closure->receiver;
                    vss_value_retain(val);
                    push(val);
                } else {
                    bool found_mod = false;
                    if (frame->closure->module_ns.type == VSS_VAL_MAP) {
                        VSS_ValMap *ns = frame->closure->module_ns.as.map;
                        for (size_t i = 0; i < ns->count; i++) {
                            if (strcmp(ns->entries[i].key, name) == 0) {
                                val = ns->entries[i].value;
                                vss_value_retain(val);
                                push(val);
                                found_mod = true;
                                break;
                            }
                        }
                    }
                    if (!found_mod) {
                        if (!vss_env_get(vm.globals, name, &val)) {
                            raise_runtime_error("Undefined variable '%s'.", name);
                        }
                        push(val);
                    }
                }
                break;
            }
            case VSS_OP_DEFINE_GLOBAL:
            case VSS_OP_DEFINE_GLOBAL_LONG: {
                uint32_t constant;
                if (instruction == VSS_OP_DEFINE_GLOBAL) {
                    constant = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    constant = b1 | (b2 << 8) | (b3 << 16);
                }
                uint8_t is_const = *frame->ip++;
                VSS_Value name_val = frame->closure->function->chunk.constants[constant];
                const char *name = name_val.as.string->chars;
                VSS_Value val = pop();
                if (is_const) {
                    vss_env_define_const(vm.globals, name, val);
                } else {
                    vss_env_define(vm.globals, name, val);
                }
                vss_value_release(val);
                break;
            }
            case VSS_OP_SET_GLOBAL:
            case VSS_OP_SET_GLOBAL_LONG: {
                uint32_t constant;
                if (instruction == VSS_OP_SET_GLOBAL) {
                    constant = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    constant = b1 | (b2 << 8) | (b3 << 16);
                }
                VSS_Value name_val = frame->closure->function->chunk.constants[constant];
                const char *name = name_val.as.string->chars;
                VSS_Value val = peek(0);
                bool updated_mod = false;
                if (frame->closure->module_ns.type == VSS_VAL_MAP) {
                    VSS_ValMap *ns = frame->closure->module_ns.as.map;
                    for (size_t i = 0; i < ns->count; i++) {
                        if (strcmp(ns->entries[i].key, name) == 0) {
                            vss_value_release(ns->entries[i].value);
                            ns->entries[i].value = val;
                            vss_value_retain(val);
                            updated_mod = true;
                            break;
                        }
                    }
                }
                if (updated_mod) {
                    if (vm.module_ns.type == VSS_VAL_MAP) {
                        vss_env_assign(vm.globals, name, val);
                    }
                } else if (!vss_env_assign(vm.globals, name, val)) {
                    raise_runtime_error("Cannot reassign to '%s' (either constant or undefined).", name);
                }
                break;
            }
            case VSS_OP_GET_UPVALUE: {
                uint8_t slot = *frame->ip++;
                VSS_Value val = *frame->closure->upvalues[slot]->location;
                vss_value_retain(val);
                push(val);
                break;
            }
            case VSS_OP_SET_UPVALUE: {
                uint8_t slot = *frame->ip++;
                VSS_Value val = peek(0);
                vss_value_retain(val);
                vss_value_release(*frame->closure->upvalues[slot]->location);
                *frame->closure->upvalues[slot]->location = val;
                break;
            }
            case VSS_OP_ADD: {
                VSS_Value r = pop();
                VSS_Value l = pop();
                if (l.type == VSS_VAL_NUMBER && r.type == VSS_VAL_NUMBER) {
                    push(vss_value_new_number(l.as.number + r.as.number));
                } else if (l.type == VSS_VAL_STRING || r.type == VSS_VAL_STRING) {
                    char *l_str = vss_value_to_string(l);
                    char *r_str = vss_value_to_string(r);
                    char *joined = malloc(strlen(l_str) + strlen(r_str) + 1);
                    strcpy(joined, l_str);
                    strcat(joined, r_str);
                    push(vss_value_new_string(joined));
                    free(joined);
                    free(l_str);
                    free(r_str);
                } else {
                    vss_value_release(l); vss_value_release(r);
                    raise_runtime_error("Can only add numbers or join strings.");
                }
                vss_value_release(l); vss_value_release(r);
                break;
            }
            case VSS_OP_SUB:
            case VSS_OP_MUL:
            case VSS_OP_DIV:
            case VSS_OP_MOD: {
                VSS_Value r = pop();
                VSS_Value l = pop();
                if (l.type != VSS_VAL_NUMBER || r.type != VSS_VAL_NUMBER) {
                    vss_value_release(l); vss_value_release(r);
                    raise_runtime_error("Arithmetic operands must be numbers.");
                }
                double lv = l.as.number;
                double rv = r.as.number;
                vss_value_release(l); vss_value_release(r);
                if (instruction == VSS_OP_SUB) push(vss_value_new_number(lv - rv));
                else if (instruction == VSS_OP_MUL) push(vss_value_new_number(lv * rv));
                else if (instruction == VSS_OP_DIV) {
                    if (rv == 0.0) {
                        raise_runtime_error("Division by zero.");
                    }
                    push(vss_value_new_number(lv / rv));
                } else {
                    if (rv == 0.0) {
                        raise_runtime_error("Modulo by zero.");
                    }
                    push(vss_value_new_number(fmod(lv, rv)));
                }
                break;
            }
            case VSS_OP_NOT: {
                VSS_Value val = pop();
                push(vss_value_new_bool(!vss_value_truthy(val)));
                vss_value_release(val);
                break;
            }
            case VSS_OP_NEGATE: {
                VSS_Value val = pop();
                if (val.type != VSS_VAL_NUMBER) {
                    vss_value_release(val);
                    raise_runtime_error("Operand to '-' must be a number.");
                }
                push(vss_value_new_number(-val.as.number));
                vss_value_release(val);
                break;
            }
            case VSS_OP_ABOVE:
            case VSS_OP_BELOW:
            case VSS_OP_AT_LEAST:
            case VSS_OP_AT_MOST: {
                VSS_Value r = pop();
                VSS_Value l = pop();
                if (l.type != VSS_VAL_NUMBER || r.type != VSS_VAL_NUMBER) {
                    vss_value_release(l); vss_value_release(r);
                    raise_runtime_error("Comparison operands must be numbers.");
                }
                double lv = l.as.number;
                double rv = r.as.number;
                vss_value_release(l); vss_value_release(r);
                if (instruction == VSS_OP_ABOVE) push(vss_value_new_bool(lv > rv));
                else if (instruction == VSS_OP_BELOW) push(vss_value_new_bool(lv < rv));
                else if (instruction == VSS_OP_AT_LEAST) push(vss_value_new_bool(lv >= rv));
                else push(vss_value_new_bool(lv <= rv));
                break;
            }
            case VSS_OP_SAME_AS:
            case VSS_OP_NOT_SAME_AS: {
                VSS_Value r = pop();
                VSS_Value l = pop();
                bool same = vss_value_same_as(l, r);
                push(vss_value_new_bool(instruction == VSS_OP_SAME_AS ? same : !same));
                vss_value_release(l); vss_value_release(r);
                break;
            }
            case VSS_OP_IN: {
                VSS_Value container = pop();
                VSS_Value needle = pop();
                bool found = false;
                if (container.type == VSS_VAL_LIST) {
                    VSS_ValList *l = container.as.list;
                    for (size_t i = 0; i < l->count; i++) {
                        if (vss_value_same_as(l->items[i], needle)) {
                            found = true;
                            break;
                        }
                    }
                } else if (container.type == VSS_VAL_MAP) {
                    if (needle.type == VSS_VAL_STRING && needle.as.string->chars) {
                        VSS_ValMap *m = container.as.map;
                        for (size_t i = 0; i < m->count; i++) {
                            if (strcmp(m->entries[i].key, needle.as.string->chars) == 0) {
                                found = true;
                                break;
                            }
                        }
                    }
                } else if (container.type == VSS_VAL_STRING) {
                    if (needle.type != VSS_VAL_STRING) {
                        vss_value_release(container); vss_value_release(needle);
                        raise_runtime_error("String membership check with 'in' expects a string.");
                    }
                    const char *hay = container.as.string->chars ? container.as.string->chars : "";
                    const char *sub = needle.as.string->chars ? needle.as.string->chars : "";
                    found = (strstr(hay, sub) != NULL);
                } else if (container.type == VSS_VAL_BUFFER) {
                    if (container.as.buffer->is_secret) {
                        vss_value_release(container); vss_value_release(needle);
                        raise_runtime_error("Membership check with 'in' is not permitted on SecretBuffer.");
                    }
                    if (needle.type != VSS_VAL_NUMBER) {
                        vss_value_release(container); vss_value_release(needle);
                        raise_runtime_error("Buffer membership check with 'in' expects a numeric byte value.");
                    }
                    double num = needle.as.number;
                    if (num >= 0.0 && num <= 255.0) {
                        uint8_t byte_val = (uint8_t)num;
                        if ((double)byte_val == num) {
                            VSS_ValBuffer *b = container.as.buffer;
                            for (size_t i = 0; i < b->size; i++) {
                                if (b->data[i] == byte_val) {
                                    found = true;
                                    break;
                                }
                            }
                        }
                    }
                } else {
                    vss_value_release(container); vss_value_release(needle);
                    raise_runtime_error("'in' expects a list, map, string, or buffer.");
                }
                vss_value_release(container); vss_value_release(needle);
                push(vss_value_new_bool(found));
                break;
            }
            case VSS_OP_SAY: {
                VSS_Value val = pop();
                if (vss_explorer_is_active()) {
                    if (val.type == VSS_VAL_STRING) {
                        vss_explorer_record_say_event(val.as.string->chars, cur_line, cur_offset, cur_ast_id, cur_tok_id);
                    } else {
                        char *s = vss_value_to_string(val);
                        vss_explorer_record_say_event(s, cur_line, cur_offset, cur_ast_id, cur_tok_id);
                        free(s);
                    }
                }
                vss_value_say(val);
                vss_value_release(val);
                break;
            }
            case VSS_OP_JUMP: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                frame->ip += 2;
                frame->ip += offset;
                break;
            }
            case VSS_OP_JUMP_IF_FALSE: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                frame->ip += 2;
                if (!vss_value_truthy(peek(0))) {
                    frame->ip += offset;
                }
                break;
            }
            case VSS_OP_LOOP: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                frame->ip += 2;
                frame->ip -= offset;
                break;
            }
            case VSS_OP_CALL: {
                uint8_t arg_count = *frame->ip++;
                VSS_Value callee_val = peek(arg_count);
                if (callee_val.type != VSS_VAL_CLOSURE && callee_val.type != VSS_VAL_NATIVE &&
                    callee_val.type != VSS_VAL_BOUND_NATIVE && callee_val.type != VSS_VAL_CLASS) {
                    raise_runtime_error("VSS_Value is not callable.");
                }
                
                if (callee_val.type == VSS_VAL_CLASS) {
                    VSS_Value inst = vss_value_new_instance(callee_val.as.klass);
                    VSS_ObjClass *curr = callee_val.as.klass;
                    VSS_Value create_val;
                    bool found = false;
                    while (curr) {
                        for (size_t i = 0; i < curr->methods->count; i++) {
                            if (strcmp(curr->methods->entries[i].key, "create") == 0) {
                                create_val = curr->methods->entries[i].value;
                                found = true;
                                break;
                            }
                        }
                        if (found) break;
                        curr = curr->parent;
                    }
                    
                    if (found) {
                        VSS_ObjClosure *bound = NULL;
                        if (create_val.type == VSS_VAL_CLOSURE) {
                            bound = vss_closure_new(create_val.as.closure->function);
                            for (int i = 0; i < bound->upvalue_count; i++) {
                                bound->upvalues[i] = create_val.as.closure->upvalues[i];
                                if (bound->upvalues[i]) {
                                    vss_upvalue_retain(bound->upvalues[i]);
                                }
                            }
                            bound->receiver = inst;
                            vss_value_retain(inst);
                            bound->module_ns = create_val.as.closure->module_ns;
                            vss_value_retain(bound->module_ns);
                        } else if (create_val.type == VSS_VAL_FUNCTION) {
                            bound = vss_closure_new(create_val.as.function);
                            bound->receiver = inst;
                            vss_value_retain(inst);
                            bound->module_ns = create_val.as.closure->module_ns;
                            vss_value_retain(bound->module_ns);
                        } else {
                            for (int i = 0; i <= arg_count; i++) {
                                vss_value_release(pop());
                            }
                            push(inst);
                            break;
                        }
                        
                        vss_value_release(*(vm.stack_top - arg_count - 1));
                        *(vm.stack_top - arg_count - 1) = vss_value_new_closure(bound);
                        
                        VSS_ObjFunction *fn = bound->function;
                        if (arg_count < fn->min_param_count) {
                            raise_runtime_error("Expected at least %zu arguments but got %zu.", fn->min_param_count, (size_t)arg_count);
                        }
                        if (!fn->has_gather && arg_count > fn->param_count) {
                            raise_runtime_error("Expected at most %zu arguments but got %zu.", fn->param_count, (size_t)arg_count);
                        }
                        
                        if (fn->has_gather) {
                            size_t fixed_count = fn->param_count - 1;
                            if (arg_count >= fixed_count) {
                                size_t extra_count = arg_count - fixed_count;
                                VSS_Value gather_val = vss_value_new_list();
                                for (size_t i = 0; i < extra_count; i++) {
                                    vss_val_list_append(gather_val.as.list, *(vm.stack_top - extra_count + i));
                                }
                                vm.stack_top -= extra_count;
                                push(gather_val);
                            } else {
                                for (size_t i = arg_count; i < fixed_count; i++) {
                                    push(vss_value_new_empty());
                                }
                                push(vss_value_new_list());
                            }
                        } else {
                            if (arg_count < fn->param_count) {
                                for (size_t i = arg_count; i < fn->param_count; i++) {
                                    push(vss_value_new_empty());
                                }
                            }
                        }
                        
                        if (vm.frame_count >= VSS_FRAMES_MAX) {
                            raise_runtime_error("Stack overflow (max call frames reached).");
                        }
                        
                        VSS_CallFrame *next_frame = &vm.frames[vm.frame_count++];
                        next_frame->closure = bound;
                        next_frame->ip = bound->function->chunk.code;
                        next_frame->slots = vm.stack_top - fn->param_count - 1;
                        
                        frame = next_frame;
                    } else {
                        if (arg_count != 0) {
                            vss_value_release(inst);
                            raise_runtime_error("Constructor 'create' not found on class '%s'.", callee_val.as.klass->name);
                        }
                        vss_value_release(pop());
                        push(inst);
                    }
                } else if (callee_val.type == VSS_VAL_CLOSURE) {
                    VSS_ObjClosure *callee = callee_val.as.closure;
                    VSS_ObjFunction *fn = callee->function;
                    if (arg_count < fn->min_param_count) {
                        raise_runtime_error("Expected at least %zu arguments but got %zu.", fn->min_param_count, (size_t)arg_count);
                    }
                    if (!fn->has_gather && arg_count > fn->param_count) {
                        raise_runtime_error("Expected at most %zu arguments but got %zu.", fn->param_count, (size_t)arg_count);
                    }

                    if (fn->has_gather) {
                        size_t fixed_count = fn->param_count - 1;
                        if (arg_count >= fixed_count) {
                            size_t extra_count = arg_count - fixed_count;
                            VSS_Value gather_val = vss_value_new_list();
                            for (size_t i = 0; i < extra_count; i++) {
                                vss_val_list_append(gather_val.as.list, *(vm.stack_top - extra_count + i));
                            }
                            vm.stack_top -= extra_count;
                            push(gather_val);
                        } else {
                            for (size_t i = arg_count; i < fixed_count; i++) {
                                push(vss_value_new_empty());
                            }
                            push(vss_value_new_list());
                        }
                    } else {
                        if (arg_count < fn->param_count) {
                            for (size_t i = arg_count; i < fn->param_count; i++) {
                                push(vss_value_new_empty());
                            }
                        }
                    }
                    
                    if (vm.frame_count >= VSS_FRAMES_MAX) {
                        raise_runtime_error("Stack overflow (max call frames reached).");
                    }
                    
                    VSS_CallFrame *next_frame = &vm.frames[vm.frame_count++];
                    next_frame->closure = callee;
                    next_frame->ip = callee->function->chunk.code;
                    next_frame->slots = vm.stack_top - fn->param_count - 1;
                    next_frame->prof_start_ms = vss_vm_profile_enabled ? vss_time_ms() : 0.0;
                    
                    frame = next_frame;
                } else if (callee_val.type == VSS_VAL_BOUND_NATIVE) {
                    VSS_ObjBoundNative *bn = callee_val.as.bound_native;
                    VSS_Value *args = vm.stack_top - arg_count;
                    VSS_Value stack_buf[32];
                    VSS_Value *full_args = (arg_count + 1 <= 32)
                        ? stack_buf
                        : (VSS_Value *)malloc(sizeof(VSS_Value) * ((size_t)arg_count + 1));
                    full_args[0] = bn->receiver;
                    for (size_t i = 0; i < (size_t)arg_count; i++) {
                        full_args[i + 1] = args[i];
                    }

                    bool err = false;
                    char *err_msg = NULL;
                    VSS_Value ret = bn->method((size_t)arg_count + 1, full_args, &err, &err_msg);
                    if (full_args != stack_buf) {
                        free(full_args);
                    }
                    current_vm_instance = vm_ptr;

                    if (err) {
                        char err_copy[512];
                        snprintf(err_copy, sizeof(err_copy), "%s", err_msg ? err_msg : "Runtime error");
                        free(err_msg);
                        raise_runtime_error("%s", err_copy);
                    }

                    for (int i = 0; i <= arg_count; i++) {
                        vss_value_release(pop());
                    }
                    push(ret);
                } else {
                    VSS_NativeFnPtr native = callee_val.as.native;
                    VSS_Value *args = vm.stack_top - arg_count;
                    
                    bool err = false;
                    char *err_msg = NULL;
                    VSS_Value ret = native(arg_count, args, &err, &err_msg);
                    current_vm_instance = vm_ptr;
                    
                    if (err) {
                        char err_copy[512];
                        snprintf(err_copy, sizeof(err_copy), "%s", err_msg ? err_msg : "Runtime error");
                        free(err_msg);
                        raise_runtime_error("%s", err_copy);
                    }
                    
                    for (int i = 0; i <= arg_count; i++) {
                        vss_value_release(pop());
                    }
                    push(ret);
                }
                break;
            }
            case VSS_OP_CLOSURE:
            case VSS_OP_CLOSURE_LONG: {
                uint32_t func_idx;
                if (instruction == VSS_OP_CLOSURE) {
                    func_idx = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    func_idx = b1 | (b2 << 8) | (b3 << 16);
                }
                VSS_Value func_val = frame->closure->function->chunk.constants[func_idx];
                VSS_ObjFunction *func = func_val.as.function;
                
                VSS_ObjClosure *cls = vss_closure_new(func);
                cls->receiver = frame->closure->receiver;
                vss_value_retain(cls->receiver);
                if (frame->closure->module_ns.type == VSS_VAL_MAP) {
                    cls->module_ns = frame->closure->module_ns;
                    vss_value_retain(cls->module_ns);
                } else if (vm.module_ns.type == VSS_VAL_MAP) {
                    cls->module_ns = vm.module_ns;
                    vss_value_retain(cls->module_ns);
                }
                VSS_Value cls_val = vss_value_new_closure(cls);
                push(cls_val);
                
                for (int i = 0; i < func->upvalue_count; i++) {
                    uint8_t is_local = *frame->ip++;
                    uint8_t index = *frame->ip++;
                    if (is_local) {
                        cls->upvalues[i] = capture_upvalue(&vm, frame->slots + index);
                        vss_upvalue_retain(cls->upvalues[i]);
                    } else {
                        cls->upvalues[i] = frame->closure->upvalues[index];
                        vss_upvalue_retain(cls->upvalues[i]);
                    }
                }
                break;
            }
            case VSS_OP_RETURN: {
                if (vss_vm_profile_enabled) {
                    prof_record(frame->closure->function->name, vss_time_ms() - frame->prof_start_ms);
                }
                VSS_Value ret_val = pop(); // pop return value
                close_upvalues(&vm, frame->slots);
                
                if (frame->closure->receiver.type != VSS_VAL_EMPTY && strcmp(frame->closure->function->name, "create") == 0) {
                    vss_value_release(ret_val);
                    ret_val = frame->closure->receiver;
                    vss_value_retain(ret_val);
                }
                
                while (vm.trap_count > 0 && vm.traps[vm.trap_count - 1].frame_index >= vm.frame_count) {
                    vm.trap_count--;
                }
                vm.frame_count--;
                if (vm.frame_count == 0) {
                    while (vm.stack_top > frame->slots) {
                        vss_value_release(pop());
                    }
                    push(ret_val);
                    if (is_resumed) {
                        vm.yielded = false;
                        if (vss_yield_target && vss_yield_target != &vm) {
                            *vss_yield_target = vm;
                        }
                        current_vm_instance = vm.prev_vm_instance;
                        return true;
                    }
                    vss_vm_free(&vm);
                    if (vm.prev_vm_instance == NULL) {
                        clear_module_cache();
                        vss_generator_cleanup_thread();
                    }
                    if (!is_resumed) {
                        free(vm_ptr);
                    }
                    return true;
                }
                
                // pop frame locals
                while (vm.stack_top > frame->slots) {
                    vss_value_release(pop());
                }
                
                push(ret_val);
                frame = &vm.frames[vm.frame_count - 1];
                break;
            }
            case VSS_OP_YIELD: {
                VSS_Value yielded_val = pop();
                if (vss_yield_target != NULL) {
                    vm.yielded = true;
                    push(yielded_val);
                    *vss_yield_target = vm;
                    current_vm_instance = vm.prev_vm_instance;
                    return true;
                } else {
                    close_upvalues(&vm, frame->slots);
                    while (vm.trap_count > 0 && vm.traps[vm.trap_count - 1].frame_index >= vm.frame_count) {
                        vm.trap_count--;
                    }
                    vm.frame_count--;
                    if (vm.frame_count == 0) {
                        vss_value_release(pop());
                        push(yielded_val);
                        vss_vm_free(&vm);
                        if (vm.prev_vm_instance == NULL) {
                            clear_module_cache();
                            vss_generator_cleanup_thread();
                        }
                        if (!is_resumed) {
                            free(vm_ptr);
                        }
                        return true;
                    }
                    while (vm.stack_top > frame->slots) {
                        vss_value_release(pop());
                    }
                    push(yielded_val);
                    frame = &vm.frames[vm.frame_count - 1];
                    break;
                }
            }
            case VSS_OP_BUILD_LIST: {
                uint8_t count = *frame->ip++;
                VSS_Value list_val = vss_value_new_list();
                VSS_ValList *l = list_val.as.list;
                
                l->count = count;
                l->capacity = count;
                l->items = malloc(sizeof(VSS_Value) * count);
                
                // Pop items in reverse order
                for (int i = count - 1; i >= 0; i--) {
                    l->items[i] = pop();
                }
                push(list_val);
                break;
            }
            case VSS_OP_BUILD_MAP: {
                uint8_t count = *frame->ip++;
                VSS_Value map_val = vss_value_new_map();
                VSS_ValMap *m = map_val.as.map;
                
                m->count = count;
                m->capacity = count;
                m->entries = malloc(sizeof(VSS_ValMapEntry) * count);
                
                // Alternating keys and values on stack: key1, val1, key2, val2...
                // Pop them in reverse order
                for (int i = count - 1; i >= 0; i--) {
                    m->entries[i].value = pop();
                    VSS_Value key_val = pop();
                    m->entries[i].key = safe_strdup(key_val.as.string->chars);
                    vss_value_release(key_val);
                }
                push(map_val);
                break;
            }
            case VSS_OP_GET_ITEM: {
                VSS_Value idx = pop();
                VSS_Value list = pop();
                if ((list.type != VSS_VAL_LIST && list.type != VSS_VAL_STRING && list.type != VSS_VAL_BUFFER) || idx.type != VSS_VAL_NUMBER) {
                    vss_value_release(list); vss_value_release(idx);
                    raise_runtime_error("item access expects a list, string, or buffer and a numeric index.");
                }
                if (list.type == VSS_VAL_LIST || list.type == VSS_VAL_STRING || list.type == VSS_VAL_BUFFER) {
                    if (!isfinite(idx.as.number) || idx.as.number < -9007199254740991.0 || idx.as.number > 9007199254740991.0) {
                        vss_value_release(list); vss_value_release(idx);
                        raise_runtime_error("Index must be a finite integer.");
                    }
                }
                long long index = (long long)idx.as.number;
                if (list.type == VSS_VAL_LIST) {
                    VSS_ValList *l = list.as.list;
                    long long eff_index = index < 0 ? (long long)l->count + index : index;
                    if (eff_index < 0 || (size_t)eff_index >= l->count) {
                        vss_value_release(list); vss_value_release(idx);
                        raise_runtime_error("List index out of range (got %lld, size is %zu).", index, l->count);
                    }
                    VSS_Value item = l->items[eff_index];
                    vss_value_retain(item);
                    push(item);
                } else if (list.type == VSS_VAL_BUFFER) {
                    VSS_ValBuffer *b = list.as.buffer;
                    if (b->is_secret) {
                        vss_value_release(list); vss_value_release(idx);
                        raise_runtime_error("Indexed read is not permitted on SecretBuffer.");
                    }
                    long long eff_index = index < 0 ? (long long)b->size + index : index;
                    if (eff_index < 0 || (size_t)eff_index >= b->size) {
                        vss_value_release(list); vss_value_release(idx);
                        raise_runtime_error("Buffer index out of range (got %lld, size is %zu).", index, b->size);
                    }
                    push(vss_value_new_number((double)b->data[eff_index]));
                } else {
                    VSS_ValString *s = list.as.string;
                    size_t len = s->chars ? strlen(s->chars) : 0;
                    long long eff_index = index < 0 ? (long long)len + index : index;
                    if (eff_index < 0 || (size_t)eff_index >= len) {
                        vss_value_release(list); vss_value_release(idx);
                        raise_runtime_error("String index out of range (got %lld, length is %zu).", index, len);
                    }
                    char ch_buf[2] = { s->chars[eff_index], '\0' };
                    push(vss_value_new_string(ch_buf));
                }
                vss_value_release(list); vss_value_release(idx);
                break;
            }
            case VSS_OP_PUT_ITEM: {
                VSS_Value list = pop();
                VSS_Value val = pop(); // stack has val, list
                if (list.type != VSS_VAL_LIST) {
                    vss_value_release(list); vss_value_release(val);
                    raise_runtime_error("put statement expects a list.");
                }
                VSS_ValList *l = list.as.list;
                if (l->count >= l->capacity) {
                    l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
                    l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
                }
                l->items[l->count++] = val; // ownership transferred
                vss_value_release(list);
                break;
            }
            case VSS_OP_GET_FIELD: {
                VSS_Value field = pop();
                VSS_Value receiver = pop();
                if (field.type != VSS_VAL_STRING) {
                    vss_value_release(receiver); vss_value_release(field);
                    raise_runtime_error("Field access expects a string key.");
                }
                const char *key = field.as.string->chars;
                
                if (receiver.type == VSS_VAL_MAP) {
                    VSS_ValMap *m = receiver.as.map;
                    bool found = false;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, key) == 0) {
                            VSS_Value fval = m->entries[i].value;
                            vss_value_retain(fval);
                            push(fval);
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        VSS_Value bound;
                        if (vss_lookup_builtin_method(receiver, key, &bound)) {
                            push(bound);
                            found = true;
                        }
                    }
                    vss_value_release(receiver); vss_value_release(field);
                    if (!found) {
                        raise_runtime_error("Map key '%s' not found.", key);
                    }
                } else if (receiver.type == VSS_VAL_STRING || receiver.type == VSS_VAL_LIST || receiver.type == VSS_VAL_BUFFER) {
                    VSS_Value bound;
                    bool found = vss_lookup_builtin_method(receiver, key, &bound);
                    VSS_ValueType rtype = receiver.type;
                    vss_value_release(receiver); vss_value_release(field);
                    if (found) {
                        push(bound);
                    } else {
                        const char *tname = (rtype == VSS_VAL_STRING) ? "string" :
                                            (rtype == VSS_VAL_LIST) ? "list" : "buffer";
                        raise_runtime_error("Unknown %s method '%s'.", tname, key);
                    }
                } else if (receiver.type == VSS_VAL_INSTANCE) {
                    VSS_ValMap *m = receiver.as.instance->fields;
                    bool found = false;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, key) == 0) {
                            VSS_Value fval = m->entries[i].value;
                            vss_value_retain(fval);
                            push(fval);
                            found = true;
                            break;
                        }
                    }
                    if (found) {
                        vss_value_release(receiver); vss_value_release(field);
                        break;
                    }
                    
                    VSS_ObjClass *curr = receiver.as.instance->klass;
                    VSS_Value method_val;
                    while (curr) {
                        VSS_ValMap *meths = curr->methods;
                        for (size_t i = 0; i < meths->count; i++) {
                            if (strcmp(meths->entries[i].key, key) == 0) {
                                method_val = meths->entries[i].value;
                                found = true;
                                break;
                            }
                        }
                        if (found) break;
                        curr = curr->parent;
                    }
                    
                    if (found) {
                        if (method_val.type == VSS_VAL_CLOSURE) {
                            VSS_ObjClosure *bound = vss_closure_new(method_val.as.closure->function);
                            for (int i = 0; i < bound->upvalue_count; i++) {
                                bound->upvalues[i] = method_val.as.closure->upvalues[i];
                                if (bound->upvalues[i]) {
                                    vss_upvalue_retain(bound->upvalues[i]);
                                }
                            }
                            bound->receiver = receiver;
                            vss_value_retain(receiver);
                            push(vss_value_new_closure(bound));
                        } else if (method_val.type == VSS_VAL_FUNCTION) {
                            VSS_ObjClosure *bound = vss_closure_new(method_val.as.function);
                            bound->receiver = receiver;
                            vss_value_retain(receiver);
                            push(vss_value_new_closure(bound));
                        } else {
                            vss_value_retain(method_val);
                            push(method_val);
                        }
                        vss_value_release(receiver); vss_value_release(field);
                        break;
                    }
                    
                    vss_value_release(receiver); vss_value_release(field);
                    raise_runtime_error("Field or method '%s' not found on instance.", key);
                } else if (receiver.type == VSS_VAL_CLASS) {
                    VSS_ObjClass *curr = receiver.as.klass;
                    bool found = false;
                    VSS_Value method_val;
                    while (curr) {
                        VSS_ValMap *meths = curr->methods;
                        for (size_t i = 0; i < meths->count; i++) {
                            if (strcmp(meths->entries[i].key, key) == 0) {
                                method_val = meths->entries[i].value;
                                found = true;
                                break;
                            }
                        }
                        if (found) break;
                        curr = curr->parent;
                    }
                    
                    if (found) {
                        vss_value_retain(method_val);
                        push(method_val);
                        vss_value_release(receiver); vss_value_release(field);
                        break;
                    }
                    vss_value_release(receiver); vss_value_release(field);
                    raise_runtime_error("Static method '%s' not found on class.", key);
                } else if (receiver.type == VSS_VAL_ENUM) {
                    VSS_ValMap *m = receiver.as.enm->members;
                    bool found = false;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, key) == 0) {
                            VSS_Value eval = m->entries[i].value;
                            vss_value_retain(eval);
                            push(eval);
                            found = true;
                            break;
                        }
                    }
                    vss_value_release(receiver); vss_value_release(field);
                    if (!found) {
                        raise_runtime_error("Enum member '%s' not found.", key);
                    }
                } else {
                    vss_value_release(receiver); vss_value_release(field);
                    raise_runtime_error("Cannot access fields on non-map, non-instance value.");
                }
                break;
            }
            case VSS_OP_SET_FIELD: {
                VSS_Value val = pop();
                VSS_Value field = pop();
                VSS_Value receiver = pop();
                if (field.type != VSS_VAL_STRING) {
                    vss_value_release(receiver); vss_value_release(field); vss_value_release(val);
                    raise_runtime_error("Field setting expects a string key.");
                }
                const char *key = field.as.string->chars;
                
                if (receiver.type == VSS_VAL_MAP) {
                    VSS_ValMap *m = receiver.as.map;
                    bool found = false;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, key) == 0) {
                            vss_value_release(m->entries[i].value);
                            m->entries[i].value = val;
                            vss_value_retain(val);
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                        m->entries[m->count].key = safe_strdup(key);
                        m->entries[m->count].value = val;
                        vss_value_retain(val);
                        m->count++;
                    }
                } else if (receiver.type == VSS_VAL_INSTANCE) {
                    VSS_ValMap *m = receiver.as.instance->fields;
                    bool found = false;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, key) == 0) {
                            vss_value_release(m->entries[i].value);
                            m->entries[i].value = val;
                            vss_value_retain(val);
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                        m->entries[m->count].key = safe_strdup(key);
                        m->entries[m->count].value = val;
                        vss_value_retain(val);
                        m->count++;
                    }
                } else {
                    vss_value_release(receiver); vss_value_release(field); vss_value_release(val);
                    raise_runtime_error("Cannot set fields on non-map, non-instance value.");
                }
                vss_value_release(receiver); vss_value_release(field); vss_value_release(val);
                break;
            }
            case VSS_OP_SET_ITEM: {
                VSS_Value val = pop();
                VSS_Value idx = pop();
                VSS_Value target = pop();
                if ((target.type != VSS_VAL_LIST && target.type != VSS_VAL_BUFFER) || idx.type != VSS_VAL_NUMBER) {
                    vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                    raise_runtime_error("Item assignment expects a list or buffer and a numeric index.");
                }
                if (!isfinite(idx.as.number) || idx.as.number < -9007199254740991.0 || idx.as.number > 9007199254740991.0) {
                    vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                    raise_runtime_error("Index must be a finite integer.");
                }
                long long index = (long long)idx.as.number;
                if (target.type == VSS_VAL_LIST) {
                    VSS_ValList *l = target.as.list;
                    long long eff_index = index < 0 ? (long long)l->count + index : index;
                    if (eff_index < 0 || (size_t)eff_index >= l->count) {
                        vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                        raise_runtime_error("List index out of range (got %lld, size is %zu).", index, l->count);
                    }
                    vss_value_release(l->items[eff_index]);
                    vss_value_retain(val);
                    l->items[eff_index] = val;
                } else {
                    if (val.type != VSS_VAL_NUMBER) {
                        vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                        raise_runtime_error("Buffer item assignment expects a numeric byte value.");
                    }
                    VSS_ValBuffer *b = target.as.buffer;
                    if (b->is_secret) {
                        vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                        raise_runtime_error("Indexed write is not permitted on SecretBuffer.");
                    }
                    long long eff_index = index < 0 ? (long long)b->size + index : index;
                    if (eff_index < 0 || (size_t)eff_index >= b->size) {
                        vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                        raise_runtime_error("Buffer index out of range (got %lld, size is %zu).", index, b->size);
                    }
                    b->data[eff_index] = (uint8_t)val.as.number;
                }
                vss_value_release(target); vss_value_release(idx); vss_value_release(val);
                break;
            }
            case VSS_OP_CLASS:
            case VSS_OP_CLASS_LONG: {
                uint32_t constant;
                if (instruction == VSS_OP_CLASS) {
                    constant = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    constant = b1 | (b2 << 8) | (b3 << 16);
                }
                VSS_Value name_val = frame->closure->function->chunk.constants[constant];
                const char *name = name_val.as.string->chars;
                
                VSS_Value parent_val = pop();
                VSS_ObjClass *parent = NULL;
                if (parent_val.type != VSS_VAL_EMPTY) {
                    if (parent_val.type != VSS_VAL_CLASS) {
                        vss_value_release(parent_val);
                        raise_runtime_error("Parent class must be a class.");
                    }
                    parent = parent_val.as.klass;
                }
                
                VSS_Value klass = vss_value_new_class(name, parent);
                push(klass);
                
                vss_value_release(parent_val);
                break;
            }
            case VSS_OP_ENUM: {
                uint8_t name_const = *frame->ip++;
                uint8_t member_count = *frame->ip++;
                VSS_Value name_val = frame->closure->function->chunk.constants[name_const];
                const char *enum_name = name_val.as.string->chars;
                
                VSS_Value enm = vss_value_new_enum(enum_name);
                
                for (int i = (int)member_count - 1; i >= 0; i--) {
                    VSS_Value member_val = pop();
                    const char *member_name = member_val.as.string->chars;
                    VSS_Value eval = vss_value_new_enum_val(enum_name, member_name, i);
                    
                    VSS_ValMap *m = enm.as.enm->members;
                    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                    m->entries[m->count].key = safe_strdup(member_name);
                    m->entries[m->count].value = eval;
                    vss_value_retain(eval);
                    m->count++;
                    
                    vss_value_release(member_val);
                }
                push(enm);
                break;
            }
            case VSS_OP_SET_MEMBER: {
                VSS_Value method = pop();
                VSS_Value name_val = pop();
                VSS_Value klass_val = peek(0);
                
                if (klass_val.type != VSS_VAL_CLASS) {
                    vss_value_release(method); vss_value_release(name_val);
                    raise_runtime_error("Can only set methods on a class.");
                }
                
                VSS_ObjClass *klass = klass_val.as.klass;
                const char *method_name = name_val.as.string->chars;
                VSS_ValMap *m = klass->methods;
                
                bool found = false;
                for (size_t i = 0; i < m->count; i++) {
                    if (strcmp(m->entries[i].key, method_name) == 0) {
                        vss_value_release(m->entries[i].value);
                        m->entries[i].value = method;
                        vss_value_retain(method);
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                    m->entries[m->count].key = safe_strdup(method_name);
                    m->entries[m->count].value = method;
                    vss_value_retain(method);
                    m->count++;
                }
                vss_value_release(method);
                vss_value_release(name_val);
                break;
            }
            case VSS_OP_GET_PARENT: {
                VSS_Value name_val = pop();
                VSS_Value mine_val = pop();
                
                if (mine_val.type != VSS_VAL_INSTANCE) {
                    vss_value_release(name_val); vss_value_release(mine_val);
                    raise_runtime_error("Parent lookup expects a 'mine' instance.");
                }
                
                VSS_ObjClass *parent = mine_val.as.instance->klass->parent;
                if (!parent) {
                    vss_value_release(name_val); vss_value_release(mine_val);
                    raise_runtime_error("Class has no parent to perform parent lookup.");
                }
                
                const char *method_name = name_val.as.string->chars;
                VSS_Value method_val;
                bool found = false;
                VSS_ObjClass *curr = parent;
                while (curr) {
                    VSS_ValMap *m = curr->methods;
                    for (size_t i = 0; i < m->count; i++) {
                        if (strcmp(m->entries[i].key, method_name) == 0) {
                            method_val = m->entries[i].value;
                            found = true;
                            break;
                        }
                    }
                    if (found) break;
                    curr = curr->parent;
                }
                
                if (!found) {
                    vss_value_release(name_val); vss_value_release(mine_val);
                    raise_runtime_error("Method '%s' not found in parent class.", method_name);
                }
                
                if (method_val.type == VSS_VAL_CLOSURE) {
                    VSS_ObjClosure *bound = vss_closure_new(method_val.as.closure->function);
                    for (int i = 0; i < bound->upvalue_count; i++) {
                        bound->upvalues[i] = method_val.as.closure->upvalues[i];
                        if (bound->upvalues[i]) {
                            vss_upvalue_retain(bound->upvalues[i]);
                        }
                    }
                    bound->receiver = mine_val;
                    vss_value_retain(mine_val);
                    bound->module_ns = method_val.as.closure->module_ns;
                    vss_value_retain(bound->module_ns);
                    push(vss_value_new_closure(bound));
                } else if (method_val.type == VSS_VAL_FUNCTION) {
                    VSS_ObjClosure *bound = vss_closure_new(method_val.as.function);
                    bound->receiver = mine_val;
                    vss_value_retain(mine_val);
                    bound->module_ns = method_val.as.closure->module_ns;
                    vss_value_retain(bound->module_ns);
                    push(vss_value_new_closure(bound));
                } else {
                    vss_value_retain(method_val);
                    push(method_val);
                }
                
                vss_value_release(name_val);
                vss_value_release(mine_val);
                break;
            }
            case VSS_OP_SIZE_OF: {
                VSS_Value val = pop();
                if (val.type == VSS_VAL_LIST) push(vss_value_new_number(val.as.list->count));
                else if (val.type == VSS_VAL_MAP) push(vss_value_new_number(val.as.map->count));
                else if (val.type == VSS_VAL_STRING) push(vss_value_new_number(strlen(val.as.string->chars)));
                else if (val.type == VSS_VAL_BUFFER) push(vss_value_new_number((double)val.as.buffer->size));
                else {
                    vss_value_release(val);
                    raise_runtime_error("size of expects list, map, string, or buffer.");
                }
                vss_value_release(val);
                break;
            }
            case VSS_OP_ATTEMPT: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                frame->ip += 2;
                if (vm.trap_count >= VSS_TRAPS_MAX) {
                    raise_runtime_error("Too many nested rescue attempt traps.");
                }
                VSS_TrapFrame *trap = &vm.traps[vm.trap_count++];
                trap->depth = (int)(vm.stack_top - vm.stack);
                trap->frame_index = vm.frame_count;
                trap->handler_ip = frame->ip + offset;
                trap->error_type = NULL;
                trap->kind = VSS_TRAP_RESCUE;
                break;
            }
            case VSS_OP_ATTEMPT_TYPED: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                uint8_t *base_ip = frame->ip + 2;
                uint8_t type_const = frame->ip[2];
                frame->ip += 3;
                if (vm.trap_count >= VSS_TRAPS_MAX) {
                    raise_runtime_error("Too many nested rescue attempt traps.");
                }
                VSS_Value type_val = frame->closure->function->chunk.constants[type_const];
                VSS_TrapFrame *trap = &vm.traps[vm.trap_count++];
                trap->depth = (int)(vm.stack_top - vm.stack);
                trap->frame_index = vm.frame_count;
                trap->handler_ip = base_ip + offset;
                trap->error_type = (type_val.type == VSS_VAL_STRING) ? type_val.as.string->chars : NULL;
                trap->kind = VSS_TRAP_RESCUE;
                break;
            }
            case VSS_OP_FINALLY: {
                uint16_t offset = (uint16_t)(frame->ip[0] << 8) | frame->ip[1];
                frame->ip += 2;
                if (vm.trap_count >= VSS_TRAPS_MAX) {
                    raise_runtime_error("Too many nested rescue attempt traps.");
                }
                VSS_TrapFrame *trap = &vm.traps[vm.trap_count++];
                trap->depth = (int)(vm.stack_top - vm.stack);
                trap->frame_index = vm.frame_count;
                trap->handler_ip = frame->ip + offset;
                trap->error_type = NULL;
                trap->kind = VSS_TRAP_FINALLY;
                break;
            }
            case VSS_OP_MATCH_ERR: {
                uint16_t type_const = (uint16_t)((frame->ip[0] << 8) | frame->ip[1]);
                frame->ip += 2;
                VSS_Value err_val = peek(0);
                VSS_Value type_val = frame->closure->function->chunk.constants[type_const];
                const char *expected = (type_val.type == VSS_VAL_STRING && type_val.as.string)
                    ? type_val.as.string->chars : NULL;
                char err_msg[512];
                format_error_message(err_val, err_msg, sizeof(err_msg));
                bool matched = error_type_matches(expected, err_val, err_msg);
                push(vss_value_new_bool(matched));
                break;
            }
            case VSS_OP_RAISE: {
                VSS_Value err_val = pop();
                size_t off = frame->ip - frame->closure->function->chunk.code - 1;
                int line = frame->closure->function->chunk.lines[off];
                char err_msg[512];
                format_error_message(err_val, err_msg, sizeof(err_msg));
                free(vm.last_error);
                vm.last_error = safe_strdup(err_msg);
                bool trapped = dispatch_error_to_trap(err_val, err_msg, line);
                vss_value_release(err_val);
                if (!trapped) {
                    if (!is_resumed) {
                        VSS_VM *prev = vm.prev_vm_instance;
                        vss_vm_free(vm_ptr);
                        free(vm_ptr);
                        if (prev == NULL) { clear_module_cache(); vss_generator_cleanup_thread(); }
                    }
                    return false;
                }
                break;
            }
            case VSS_OP_RETHROW: {
                VSS_Value err_val = pop();
                size_t off = frame->ip - frame->closure->function->chunk.code - 1;
                int line = (vm.last_error_line > 0) ? vm.last_error_line : frame->closure->function->chunk.lines[off];
                char err_msg[512];
                format_error_message(err_val, err_msg, sizeof(err_msg));
                bool trapped = dispatch_error_to_trap(err_val, err_msg, line);
                vss_value_release(err_val);
                if (!trapped) {
                    if (!is_resumed) { vss_vm_free(vm_ptr); free(vm_ptr); }
                    return false;
                }
                break;
            }
            case VSS_OP_RETHROW_AT: {
                VSS_Value line_val = pop();
                VSS_Value err_val = pop();
                size_t off = frame->ip - frame->closure->function->chunk.code - 1;
                int line = (line_val.type == VSS_VAL_NUMBER && line_val.as.number > 0)
                    ? (int)line_val.as.number
                    : frame->closure->function->chunk.lines[off];
                vss_value_release(line_val);
                char err_msg[512];
                format_error_message(err_val, err_msg, sizeof(err_msg));
                bool trapped = dispatch_error_to_trap(err_val, err_msg, line);
                vss_value_release(err_val);
                if (!trapped) {
                    if (!is_resumed) { vss_vm_free(vm_ptr); free(vm_ptr); }
                    return false;
                }
                break;
            }
            case VSS_OP_UNWIND: {
                uint8_t slot = *frame->ip++;
                VSS_Value *target = frame->slots + slot;
                if (target < vm.stack_top) {
                    close_upvalues(&vm, target);
                    while (vm.stack_top > target) {
                        vss_value_release(pop());
                    }
                }
                break;
            }
            case VSS_OP_END_ATTEMPT: {
                if (vm.trap_count > 0) vm.trap_count--;
                break;
            }
            case VSS_OP_GRAB:
            case VSS_OP_GRAB_LONG:
            case VSS_OP_GRAB_AS:
            case VSS_OP_GRAB_AS_LONG: {
                uint32_t name_const = 0;
                const char *alias_name = NULL;
                if (instruction == VSS_OP_GRAB) {
                    name_const = *frame->ip++;
                } else if (instruction == VSS_OP_GRAB_LONG) {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    name_const = (uint32_t)b1 | ((uint32_t)b2 << 8) | ((uint32_t)b3 << 16);
                } else if (instruction == VSS_OP_GRAB_AS) {
                    name_const = *frame->ip++;
                    uint8_t alias_const = *frame->ip++;
                    alias_name = frame->closure->function->chunk.constants[alias_const].as.string->chars;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    name_const = (uint32_t)b1 | ((uint32_t)b2 << 8) | ((uint32_t)b3 << 16);
                    uint8_t a1 = *frame->ip++;
                    uint8_t a2 = *frame->ip++;
                    uint8_t a3 = *frame->ip++;
                    uint32_t alias_const = (uint32_t)a1 | ((uint32_t)a2 << 8) | ((uint32_t)a3 << 16);
                    alias_name = frame->closure->function->chunk.constants[alias_const].as.string->chars;
                }
                VSS_Value name_val = frame->closure->function->chunk.constants[name_const];
                const char *module_name = name_val.as.string->chars;
                const char *importer_path = frame->closure->function->source_path;

                char filepath[1024];
                char canonical_path[1024];
                if (!vss_resolve_module_path(module_name, importer_path,
                                             filepath, sizeof(filepath),
                                             canonical_path, sizeof(canonical_path))) {
                    raise_runtime_error("Grab module '%s' not found.", module_name);
                }

                char derived_bind[256];
                vss_derive_module_binding_name(module_name, derived_bind, sizeof(derived_bind));

                CachedModule *cached = get_cached_module(canonical_path);
                VSS_Value exports;

                if (cached) {
                    if (cached->is_loading) {
                        char cycle_chain[384];
                        format_cycle_chain(canonical_path, module_name, cycle_chain, sizeof(cycle_chain));
                        raise_runtime_error("Circular dependency detected: %s", cycle_chain);
                    }
                    exports = cached->exports;
                    vss_value_retain(exports);
                } else {
                    char *source = read_file_text(filepath);
                    if (!source) {
                        raise_runtime_error("Could not read module '%s'.", filepath);
                    }
                    vss_compile_lock();
                    VSS_Lexer mod_lexer;
                    vss_lexer_init(&mod_lexer, source);
                    VSS_Parser mod_parser;
                    vss_parser_init(&mod_parser, &mod_lexer);
                    VSS_Block mod_ast = vss_parse_program(&mod_parser);
                    free(source);

                    if (mod_parser.had_error) {
                        vss_block_free(mod_ast);
                        vss_compile_unlock();
                        raise_runtime_error("Syntax error in module '%s'.", module_name);
                    }

                    VSS_ObjFunction *mod_func = vss_compile_program_with_path(mod_ast, filepath);
                    vss_block_free(mod_ast);

                    VSS_Env *mod_env = vss_env_new(NULL);
                    vss_register_builtins(mod_env);
                    vss_compile_unlock();

                    exports = vss_value_new_map();
                    add_cached_module(canonical_path, exports, true);
                    push_loading_module(canonical_path, module_name);

                    last_vm_error_msg[0] = '\0';
                    bool run_success = vss_vm_run_module(mod_func, mod_env, exports);
                    vss_function_release(mod_func);

                    pop_loading_module();

                    if (!run_success) {
                        remove_cached_module(canonical_path);
                        vss_value_release(exports);
                        vss_env_release(mod_env);
                        if (last_vm_error_msg[0] != '\0') {
                            char propagated[512];
                            snprintf(propagated, sizeof(propagated), "%s", last_vm_error_msg);
                            last_vm_error_msg[0] = '\0';
                            raise_runtime_error("%s", propagated);
                        }
                        raise_runtime_error("Failed to initialize module '%s'.", module_name);
                    }

                    VSS_ValMap *m = exports.as.map;
                    for (size_t i = 0; i < mod_env->count; i++) {
                        if (strncmp(mod_env->items[i].name, "__", 2) == 0) continue;
                        m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                        m->entries[m->count].key = safe_strdup(mod_env->items[i].name);
                        m->entries[m->count].value = mod_env->items[i].value;
                        vss_value_retain(mod_env->items[i].value);
                        m->count++;
                    }

                    if (m->count == 1 &&
                        (strcmp(m->entries[0].key, module_name) == 0 ||
                         strcmp(m->entries[0].key, derived_bind) == 0)) {
                        VSS_Value inner = m->entries[0].value;
                        vss_value_retain(inner);
                        vss_value_release(exports);
                        exports = inner;
                    }

                    CachedModule *load_entry = get_cached_module(canonical_path);
                    if (load_entry) {
                        vss_value_release(load_entry->exports);
                        load_entry->exports = exports;
                        vss_value_retain(exports);
                        load_entry->is_loading = false;
                    }

                    vss_env_release(mod_env);
                }

                const char *bind_name = (alias_name && alias_name[0] != '\0') ? alias_name : derived_bind;
                vss_env_define(vm.globals, bind_name, exports);

                if ((!alias_name || alias_name[0] == '\0') && exports.type == VSS_VAL_MAP) {
                    VSS_ValMap *m = exports.as.map;
                    for (size_t i = 0; i < m->count; i++) {
                        vss_env_define(vm.globals, m->entries[i].key, m->entries[i].value);
                    }
                }

                vss_value_release(exports);
                break;
            }
            case VSS_OP_HI_HTMVSS:
                if (vss_explorer_is_active()) {
                    vss_explorer_append_output("<!DOCTYPE html>\n<html>\n<head>\n<script src=\"https://cdn.tailwindcss.com\"></script>\n</head>\n<body class=\"bg-slate-900 text-white font-sans flex flex-col items-center justify-center min-h-screen\">\n", false);
                } else {
                    printf("<!DOCTYPE html>\n<html>\n<head>\n<script src=\"https://cdn.tailwindcss.com\"></script>\n</head>\n<body class=\"bg-slate-900 text-white font-sans flex flex-col items-center justify-center min-h-screen\">\n");
                }
                break;
            case VSS_OP_BYE_HTMVSS:
                if (vss_explorer_is_active()) {
                    vss_explorer_append_output("</body>\n</html>\n", false);
                } else {
                    printf("</body>\n</html>\n");
                }
                break;
            case VSS_OP_GET_REAR: {
                VSS_Value off = pop();
                VSS_Value list = pop();
                if ((list.type != VSS_VAL_LIST && list.type != VSS_VAL_STRING && list.type != VSS_VAL_BUFFER) || off.type != VSS_VAL_NUMBER) {
                    vss_value_release(list); vss_value_release(off);
                    raise_runtime_error("rear access expects a list, string, or buffer and a numeric offset.");
                }
                if (!isfinite(off.as.number) || off.as.number < -9007199254740991.0 || off.as.number > 9007199254740991.0) {
                    vss_value_release(list); vss_value_release(off);
                    raise_runtime_error("rear offset must be a finite integer.");
                }
                long long offset = (long long)off.as.number;
                if (offset <= 0) {
                    vss_value_release(list); vss_value_release(off);
                    raise_runtime_error("rear offset must be at least 1 (got %lld).", offset);
                }
                if (list.type == VSS_VAL_LIST) {
                    VSS_ValList *l = list.as.list;
                    if ((size_t)offset > l->count) {
                        vss_value_release(list); vss_value_release(off);
                        raise_runtime_error("rear offset %lld exceeds list size %zu.", offset, l->count);
                    }
                    size_t index = l->count - (size_t)offset;
                    VSS_Value item = l->items[index];
                    vss_value_retain(item);
                    push(item);
                } else if (list.type == VSS_VAL_BUFFER) {
                    VSS_ValBuffer *b = list.as.buffer;
                    if (b->is_secret) {
                        vss_value_release(list); vss_value_release(off);
                        raise_runtime_error("Rear access is not permitted on SecretBuffer.");
                    }
                    if ((size_t)offset > b->size) {
                        vss_value_release(list); vss_value_release(off);
                        raise_runtime_error("rear offset %lld exceeds buffer size %zu.", offset, b->size);
                    }
                    size_t index = b->size - (size_t)offset;
                    push(vss_value_new_number((double)b->data[index]));
                } else {
                    VSS_ValString *s = list.as.string;
                    size_t len = s->chars ? strlen(s->chars) : 0;
                    if ((size_t)offset > len) {
                        vss_value_release(list); vss_value_release(off);
                        raise_runtime_error("rear offset %lld exceeds string length %zu.", offset, len);
                    }
                    size_t index = len - (size_t)offset;
                    char ch_buf[2] = { s->chars[index], '\0' };
                    push(vss_value_new_string(ch_buf));
                }
                vss_value_release(list); vss_value_release(off);
                break;
            }
            case VSS_OP_PORTION: {
                uint8_t mode = *frame->ip++; // 0: 'to' (exclusive), 1: 'through' (inclusive), 2: 'onward' (to end)
                VSS_Value stop_val = vss_value_new_empty();
                if (mode != 2) {
                    stop_val = pop();
                }
                VSS_Value start_val = pop();
                VSS_Value seq = pop();

                if ((seq.type != VSS_VAL_LIST && seq.type != VSS_VAL_STRING && seq.type != VSS_VAL_BUFFER) || start_val.type != VSS_VAL_NUMBER || (mode != 2 && stop_val.type != VSS_VAL_NUMBER)) {
                    vss_value_release(seq); vss_value_release(start_val); vss_value_release(stop_val);
                    raise_runtime_error("portion requires list/string/buffer and numeric start/stop indices.");
                }

                if (!isfinite(start_val.as.number) || start_val.as.number < -9007199254740991.0 || start_val.as.number > 9007199254740991.0 ||
                    (mode != 2 && (!isfinite(stop_val.as.number) || stop_val.as.number < -9007199254740991.0 || stop_val.as.number > 9007199254740991.0))) {
                    vss_value_release(seq); vss_value_release(start_val); vss_value_release(stop_val);
                    raise_runtime_error("portion indices must be finite integers.");
                }
                long long start_idx = (long long)start_val.as.number;
                long long stop_idx = (mode != 2) ? (long long)stop_val.as.number : 0;

                if (seq.type == VSS_VAL_LIST) {
                    VSS_ValList *l = seq.as.list;
                    size_t count = l->count;
                    long long eff_start = start_idx < 0 ? (long long)count + start_idx : start_idx;
                    if (eff_start < 0) eff_start = 0;
                    if ((size_t)eff_start > count) eff_start = (long long)count;

                    long long eff_stop = (long long)count;
                    if (mode != 2) {
                        eff_stop = stop_idx < 0 ? (long long)count + stop_idx : stop_idx;
                        if (mode == 1) eff_stop += 1; // inclusive 'through'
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
                    push(sub_list);
                } else if (seq.type == VSS_VAL_BUFFER) {
                    VSS_ValBuffer *b = seq.as.buffer;
                    if (b->is_secret) {
                        vss_value_release(seq); vss_value_release(start_val); vss_value_release(stop_val);
                        raise_runtime_error("Portion/slice is not permitted on SecretBuffer.");
                    }
                    size_t len = b->size;
                    long long eff_start = start_idx < 0 ? (long long)len + start_idx : start_idx;
                    if (eff_start < 0) eff_start = 0;
                    if ((size_t)eff_start > len) eff_start = (long long)len;

                    long long eff_stop = (long long)len;
                    if (mode != 2) {
                        eff_stop = stop_idx < 0 ? (long long)len + stop_idx : stop_idx;
                        if (mode == 1) eff_stop += 1; // inclusive 'through'
                        if (eff_stop < 0) eff_stop = 0;
                        if ((size_t)eff_stop > len) eff_stop = (long long)len;
                    }
                    if (eff_stop < eff_start) eff_stop = eff_start;

                    size_t sub_len = (size_t)(eff_stop - eff_start);
                    push(vss_value_new_buffer_from_data(b->data + eff_start, sub_len));
                } else {
                    VSS_ValString *s = seq.as.string;
                    size_t len = s->chars ? strlen(s->chars) : 0;
                    long long eff_start = start_idx < 0 ? (long long)len + start_idx : start_idx;
                    if (eff_start < 0) eff_start = 0;
                    if ((size_t)eff_start > len) eff_start = (long long)len;

                    long long eff_stop = (long long)len;
                    if (mode != 2) {
                        eff_stop = stop_idx < 0 ? (long long)len + stop_idx : stop_idx;
                        if (mode == 1) eff_stop += 1; // inclusive 'through'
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
                    push(vss_value_new_string(buf));
                    free(buf);
                }
                vss_value_release(seq); vss_value_release(start_val); vss_value_release(stop_val);
                break;
            }
            case VSS_OP_IS_LIST: {
                VSS_Value v = pop();
                bool ok = (v.type == VSS_VAL_LIST);
                vss_value_release(v);
                push(vss_value_new_bool(ok));
                break;
            }
            case VSS_OP_IS_MAP: {
                VSS_Value v = pop();
                bool ok = (v.type == VSS_VAL_MAP);
                vss_value_release(v);
                push(vss_value_new_bool(ok));
                break;
            }
            case VSS_OP_IS_TYPE:
            case VSS_OP_IS_TYPE_LONG: {
                uint32_t type_const;
                if (instruction == VSS_OP_IS_TYPE) {
                    type_const = *frame->ip++;
                } else {
                    uint8_t b1 = *frame->ip++;
                    uint8_t b2 = *frame->ip++;
                    uint8_t b3 = *frame->ip++;
                    type_const = b1 | (b2 << 8) | (b3 << 16);
                }
                VSS_Value type_val = frame->closure->function->chunk.constants[type_const];
                const char *tname = (type_val.type == VSS_VAL_STRING && type_val.as.string) ? type_val.as.string->chars : "";
                VSS_Value v = pop();
                bool ok = vss_value_matches_type(v, tname);
                vss_value_release(v);
                push(vss_value_new_bool(ok));
                break;
            }
            case VSS_OP_RANGE_CHECK: {
                uint8_t is_inc = *frame->ip++;
                VSS_Value stop_v = pop();
                VSS_Value start_v = pop();
                VSS_Value val = pop();
                bool ok = false;
                if (val.type == VSS_VAL_NUMBER && start_v.type == VSS_VAL_NUMBER && stop_v.type == VSS_VAL_NUMBER) {
                    double n = val.as.number;
                    double lo = start_v.as.number;
                    double hi = stop_v.as.number;
                    if (!isnan(n) && !isnan(lo) && !isnan(hi)) {
                        ok = (n >= lo) && (is_inc ? (n <= hi) : (n < hi));
                    }
                } else if (val.type == VSS_VAL_STRING && start_v.type == VSS_VAL_STRING && stop_v.type == VSS_VAL_STRING) {
                    const char *s = val.as.string->chars ? val.as.string->chars : "";
                    const char *lo = start_v.as.string->chars ? start_v.as.string->chars : "";
                    const char *hi = stop_v.as.string->chars ? stop_v.as.string->chars : "";
                    int c1 = strcmp(s, lo);
                    int c2 = strcmp(s, hi);
                    ok = (c1 >= 0) && (is_inc ? (c2 <= 0) : (c2 < 0));
                }
                vss_value_release(val);
                vss_value_release(start_v);
                vss_value_release(stop_v);
                push(vss_value_new_bool(ok));
                break;
            }
            case VSS_OP_ITER_NEXT: {
                uint8_t idx_slot = *frame->ip++;
                uint16_t exit_offset = (uint16_t)((frame->ip[0] << 8) | frame->ip[1]);
                frame->ip += 2;
                VSS_Value target = pop();
                if (target.type == VSS_VAL_LIST || target.type == VSS_VAL_STRING || target.type == VSS_VAL_BUFFER) {
                    VSS_Value idx_val = frame->slots[idx_slot];
                    size_t idx = (idx_val.type == VSS_VAL_NUMBER && idx_val.as.number >= 0.0)
                                 ? (size_t)idx_val.as.number
                                 : 0;
                    size_t len = 0;
                    if (target.type == VSS_VAL_LIST) {
                        len = target.as.list->count;
                    } else if (target.type == VSS_VAL_BUFFER) {
                        if (target.as.buffer->is_secret) {
                            vss_value_release(target);
                            raise_runtime_error("Iteration is not permitted on SecretBuffer.");
                        }
                        len = target.as.buffer->size;
                    } else {
                        len = target.as.string->chars ? strlen(target.as.string->chars) : 0;
                    }

                    if (idx < len) {
                        VSS_Value item = vss_value_new_empty();
                        if (target.type == VSS_VAL_LIST) {
                            item = target.as.list->items[idx];
                            vss_value_retain(item);
                        } else if (target.type == VSS_VAL_BUFFER) {
                            item = vss_value_new_number((double)target.as.buffer->data[idx]);
                        } else {
                            char ch_buf[2] = { target.as.string->chars[idx], '\0' };
                            item = vss_value_new_string(ch_buf);
                        }
                        vss_value_release(frame->slots[idx_slot]);
                        frame->slots[idx_slot] = vss_value_new_number((double)(idx + 1));
                        push(item);
                    } else {
                        frame->ip += exit_offset;
                    }
                    vss_value_release(target);
                } else if (target.type == VSS_VAL_MAP) {
                    VSS_Value idx_val = frame->slots[idx_slot];
                    size_t idx = (idx_val.type == VSS_VAL_NUMBER && idx_val.as.number >= 0.0)
                                 ? (size_t)idx_val.as.number : 0;
                    if (idx < target.as.map->count) {
                        VSS_Value key = vss_value_new_string(target.as.map->entries[idx].key);
                        vss_value_release(frame->slots[idx_slot]);
                        frame->slots[idx_slot] = vss_value_new_number((double)(idx + 1));
                        push(key);
                    } else {
                        frame->ip += exit_offset;
                    }
                    vss_value_release(target);
                } else if (vss_is_generator_instance(target)) {
                    bool has_item = false;
                    VSS_Value item = vss_value_new_empty();
                    char *gen_err = NULL;
                    bool ok = vss_generator_step_instance(target, &has_item, &item, &gen_err);
                    vss_value_release(target);
                    if (!ok) {
                        char err_copy[512];
                        snprintf(err_copy, sizeof(err_copy), "%s", gen_err ? gen_err : "Generator iteration error.");
                        free(gen_err);
                        raise_runtime_error("%s", err_copy);
                    }
                    if (has_item) {
                        push(item);
                    } else {
                        vss_value_release(item);
                        frame->ip += exit_offset;
                    }
                } else {
                    vss_value_release(target);
                    raise_runtime_error("Iteration expects a list, map, string, buffer, or Generator.");
                }
                break;
            }
            case VSS_OP_ITER_NEXT_PAIR: {
                uint8_t idx_slot = *frame->ip++;
                uint16_t exit_offset = (uint16_t)((frame->ip[0] << 8) | frame->ip[1]);
                frame->ip += 2;
                VSS_Value target = pop();
                VSS_Value idx_val = frame->slots[idx_slot];
                size_t idx = (idx_val.type == VSS_VAL_NUMBER && idx_val.as.number >= 0.0)
                             ? (size_t)idx_val.as.number : 0;
                if (target.type == VSS_VAL_MAP) {
                    if (idx < target.as.map->count) {
                        VSS_Value k = vss_value_new_string(target.as.map->entries[idx].key);
                        VSS_Value v = target.as.map->entries[idx].value;
                        vss_value_retain(v);
                        vss_value_release(frame->slots[idx_slot]);
                        frame->slots[idx_slot] = vss_value_new_number((double)(idx + 1));
                        push(k);
                        push(v);
                    } else {
                        frame->ip += exit_offset;
                    }
                    vss_value_release(target);
                } else if (target.type == VSS_VAL_LIST || target.type == VSS_VAL_STRING || target.type == VSS_VAL_BUFFER) {
                    size_t len = 0;
                    if (target.type == VSS_VAL_LIST) len = target.as.list->count;
                    else if (target.type == VSS_VAL_BUFFER) {
                        if (target.as.buffer->is_secret) {
                            vss_value_release(target);
                            raise_runtime_error("Iteration is not permitted on SecretBuffer.");
                        }
                        len = target.as.buffer->size;
                    } else {
                        len = target.as.string->chars ? strlen(target.as.string->chars) : 0;
                    }
                    if (idx < len) {
                        VSS_Value item = vss_value_new_empty();
                        if (target.type == VSS_VAL_LIST) {
                            item = target.as.list->items[idx];
                            vss_value_retain(item);
                        } else if (target.type == VSS_VAL_BUFFER) {
                            item = vss_value_new_number((double)target.as.buffer->data[idx]);
                        } else {
                            char ch_buf[2] = { target.as.string->chars[idx], '\0' };
                            item = vss_value_new_string(ch_buf);
                        }
                        vss_value_release(frame->slots[idx_slot]);
                        frame->slots[idx_slot] = vss_value_new_number((double)(idx + 1));
                        push(vss_value_new_number((double)idx));
                        push(item);
                    } else {
                        frame->ip += exit_offset;
                    }
                    vss_value_release(target);
                } else {
                    vss_value_release(target);
                    raise_runtime_error("Pair iteration expects a map, list, string, or buffer.");
                }
                break;
            }
            default:
                raise_runtime_error("Unknown VSS_VM instruction %d.", instruction);
        }
    }
#undef raise_runtime_error
#undef vm
}

bool vss_vm_run(VSS_ObjFunction *func, VSS_Env *global_env) {
    return vm_run_internal(func, global_env, vss_value_new_empty());
}

bool vss_vm_run_module(VSS_ObjFunction *func, VSS_Env *global_env, VSS_Value module_ns) {
    return vm_run_internal(func, global_env, module_ns);
}

VSS_Value vss_vm_invoke_value(VSS_Value callee, size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (callee.type == VSS_VAL_NATIVE) {
        VSS_VM *caller_vm = current_vm_instance;
        VSS_Value ret = callee.as.native(arg_count, args, out_error, out_error_msg);
        current_vm_instance = caller_vm;
        return ret;
    }
    if (callee.type == VSS_VAL_BOUND_NATIVE) {
        VSS_ObjBoundNative *bn = callee.as.bound_native;
        VSS_Value stack_buf[32];
        VSS_Value *full_args = (arg_count + 1 <= 32)
            ? stack_buf
            : (VSS_Value *)malloc(sizeof(VSS_Value) * (arg_count + 1));
        full_args[0] = bn->receiver;
        for (size_t i = 0; i < arg_count; i++) {
            full_args[i + 1] = args[i];
        }
        VSS_VM *caller_vm = current_vm_instance;
        VSS_Value ret = bn->method(arg_count + 1, full_args, out_error, out_error_msg);
        current_vm_instance = caller_vm;
        if (full_args != stack_buf) free(full_args);
        return ret;
    }
    if (callee.type == VSS_VAL_CLASS) {
        VSS_Value inst = vss_value_new_instance(callee.as.klass);
        VSS_ObjClass *curr = callee.as.klass;
        VSS_Value create_val = vss_value_new_empty();
        bool found = false;
        while (curr) {
            for (size_t i = 0; i < curr->methods->count; i++) {
                if (strcmp(curr->methods->entries[i].key, "create") == 0) {
                    create_val = curr->methods->entries[i].value;
                    found = true;
                    break;
                }
            }
            if (found) break;
            curr = curr->parent;
        }
        if (!found) {
            if (arg_count != 0) {
                vss_value_release(inst);
                char msg_buf[160];
                snprintf(msg_buf, sizeof(msg_buf), "Constructor 'create' not found on class '%s'.",
                         callee.as.klass->name ? callee.as.klass->name : "");
                *out_error = true;
                *out_error_msg = safe_strdup(msg_buf);
                return vss_value_new_empty();
            }
            return inst;
        }
        VSS_ObjClosure *bound = NULL;
        if (create_val.type == VSS_VAL_CLOSURE) {
            bound = vss_closure_new(create_val.as.closure->function);
            for (int i = 0; i < bound->upvalue_count; i++) {
                bound->upvalues[i] = create_val.as.closure->upvalues[i];
                if (bound->upvalues[i]) vss_upvalue_retain(bound->upvalues[i]);
            }
        } else if (create_val.type == VSS_VAL_FUNCTION) {
            bound = vss_closure_new(create_val.as.function);
        } else {
            return inst;
        }
        bound->receiver = inst;
        vss_value_retain(inst);
        VSS_Value bound_val = vss_value_new_closure(bound);
        VSS_Value res = vss_vm_invoke_value(bound_val, arg_count, args, out_error, out_error_msg);
        vss_value_release(bound_val);
        vss_value_release(inst);
        return res;
    }
    if (callee.type != VSS_VAL_CLOSURE) {
        *out_error = true;
        *out_error_msg = safe_strdup("Callback value is not callable.");
        return vss_value_new_empty();
    }

    VSS_ObjClosure *cl = callee.as.closure;
    VSS_ObjFunction *fn = cl->function;
    if (fn->param_count + 1 >= VSS_STACK_MAX || arg_count + 1 >= VSS_STACK_MAX) {
        *out_error = true;
        *out_error_msg = safe_strdup("Stack overflow preparing callback arguments.");
        return vss_value_new_empty();
    }
    if (arg_count < fn->min_param_count) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Expected at least %zu arguments but got %zu.", fn->min_param_count, arg_count);
        *out_error = true;
        *out_error_msg = safe_strdup(buf);
        return vss_value_new_empty();
    }
    if (!fn->has_gather && arg_count > fn->param_count) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Expected at most %zu arguments but got %zu.", fn->param_count, arg_count);
        *out_error = true;
        *out_error_msg = safe_strdup(buf);
        return vss_value_new_empty();
    }

    VSS_VM *caller_vm = current_vm_instance;
    VSS_VM *prev_yield_target = vss_yield_target;
    VSS_VM *sub = (VSS_VM *)malloc(sizeof(VSS_VM));
    if (!sub) {
        *out_error = true;
        *out_error_msg = safe_strdup("Out of memory allocating VM call frame.");
        return vss_value_new_empty();
    }
    vss_vm_init(sub, caller_vm ? caller_vm->globals : NULL);
    sub->suppress_error_print = true;

    vss_value_retain(callee);
    *sub->stack_top++ = callee;

    if (fn->has_gather) {
        size_t fixed_count = fn->param_count - 1;
        for (size_t i = 0; i < fixed_count; i++) {
            VSS_Value v = (i < arg_count) ? args[i] : vss_value_new_empty();
            vss_value_retain(v);
            *sub->stack_top++ = v;
        }
        VSS_Value gather_val = vss_value_new_list();
        for (size_t i = fixed_count; i < arg_count; i++) {
            vss_value_retain(args[i]);
            vss_val_list_append(gather_val.as.list, args[i]);
        }
        *sub->stack_top++ = gather_val;
    } else {
        for (size_t i = 0; i < arg_count; i++) {
            vss_value_retain(args[i]);
            *sub->stack_top++ = args[i];
        }
        for (size_t i = arg_count; i < fn->param_count; i++) {
            *sub->stack_top++ = vss_value_new_empty();
        }
    }

    VSS_CallFrame *f = &sub->frames[sub->frame_count++];
    f->closure = cl;
    f->ip = fn->chunk.code;
    f->slots = sub->stack;
    f->prof_start_ms = vss_vm_profile_enabled ? vss_time_ms() : 0.0;

    vss_resume_vm = sub;
    vss_yield_target = sub;
    bool ok = vss_vm_run(NULL, NULL);
    vss_yield_target = prev_yield_target;

    if (!ok) {
        *out_error = true;
        *out_error_msg = safe_strdup(sub->last_error ? sub->last_error : "Callback runtime error");
        vss_vm_free(sub);
        free(sub);
        current_vm_instance = caller_vm;
        return vss_value_new_empty();
    }
    if (sub->yielded) {
        *out_error = true;
        *out_error_msg = safe_strdup("Cannot yield from callback inside collection method.");
        vss_vm_free(sub);
        free(sub);
        current_vm_instance = caller_vm;
        return vss_value_new_empty();
    }

    VSS_Value ret = *(--sub->stack_top);
    vss_vm_free(sub);
    free(sub);
    current_vm_instance = caller_vm;
    return ret;
}
