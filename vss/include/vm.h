#ifndef VSS_VM_H
#define VSS_VM_H

#include <setjmp.h>
#include "common.h"
#include "value.h"
#include "object.h"
#include "env.h"

#define VSS_STACK_MAX 1024
#define VSS_FRAMES_MAX 256
#define VSS_TRAPS_MAX 128

typedef struct {
    VSS_ObjClosure *closure;
    uint8_t *ip;
    VSS_Value *slots;
    double prof_start_ms;
} VSS_CallFrame;

typedef enum {
    VSS_TRAP_RESCUE,
    VSS_TRAP_FINALLY
} VSS_TrapKind;

typedef struct {
    int depth;
    int frame_index;
    uint8_t *handler_ip;
    const char *error_type;
    VSS_TrapKind kind;
} VSS_TrapFrame;

typedef struct VSS_VM {
    VSS_CallFrame frames[VSS_FRAMES_MAX];
    int frame_count;
    
    VSS_Value stack[VSS_STACK_MAX];
    VSS_Value *stack_top;
    
    VSS_TrapFrame traps[VSS_TRAPS_MAX];
    int trap_count;
    int last_error_line;
    
    VSS_Upvalue *open_upvalues;
    VSS_Env *globals;
    VSS_Value module_ns;
    jmp_buf jump_buffer;
    bool has_jump_buffer;
    bool yielded;
    bool suppress_error_print;
    char *last_error;
    struct VSS_VM *prev_vm_instance;
} VSS_VM;

void vss_vm_init(VSS_VM *vm, VSS_Env *global_env);
void vss_vm_free(VSS_VM *vm);
bool vss_vm_run(VSS_ObjFunction *func, VSS_Env *global_env);
bool vss_vm_run_module(VSS_ObjFunction *func, VSS_Env *global_env, VSS_Value module_ns);
VSS_Value vss_vm_invoke_value(VSS_Value callee, size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg);
void vss_vm_clear_module_cache(void);

/* Generator / coroutine lifecycle & iteration helpers (implemented in builtins.c) */
bool vss_is_generator_instance(VSS_Value v);
bool vss_generator_step_instance(VSS_Value gen_instance, bool *out_has_value, VSS_Value *out_value, char **out_err_msg);
bool vss_generator_is_done_instance(VSS_Value gen_instance);
void vss_generator_close_instance(VSS_Value gen_instance);
void vss_generator_cleanup_thread(void);

extern bool vss_vm_profile_enabled;
void vss_vm_profile_reset(void);
void vss_vm_profile_print(void);

#endif
