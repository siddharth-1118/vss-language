#ifndef VSS_SYSTEMS_CRANELIFT_BRIDGE_H
#define VSS_SYSTEMS_CRANELIFT_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Stable C ABI between the C11 VSS compiler and the Rust Cranelift bridge.
 * No Rust-internal types or unstable layouts cross this boundary.
 * Ownership rules:
 *  - Caller (C) owns all input descriptor arrays and strings for the duration
 *    of each call.
 *  - Callee (Rust) owns VssClContext*, freed via vss_cl_context_destroy().
 *  - Error strings returned via out_err are allocated by Rust and must be
 *    freed via vss_cl_free_string().
 */

typedef struct VssClContext VssClContext;

typedef enum {
    VSS_CL_TYPE_UNIT = 0,
    VSS_CL_TYPE_BOOL = 1,
    VSS_CL_TYPE_I8 = 2,
    VSS_CL_TYPE_I16 = 3,
    VSS_CL_TYPE_I32 = 4,
    VSS_CL_TYPE_I64 = 5,
    VSS_CL_TYPE_U8 = 6,
    VSS_CL_TYPE_U16 = 7,
    VSS_CL_TYPE_U32 = 8,
    VSS_CL_TYPE_U64 = 9,
    VSS_CL_TYPE_F32 = 10,
    VSS_CL_TYPE_F64 = 11,
    VSS_CL_TYPE_PTR = 12
} VssClType;

typedef enum {
    VSS_CL_OP_CONST_UNIT = 0,
    VSS_CL_OP_CONST_BOOL = 1,
    VSS_CL_OP_CONST_INT = 2,
    VSS_CL_OP_CONST_FLOAT = 3,
    VSS_CL_OP_COPY_LOCAL = 4,
    VSS_CL_OP_MOVE_LOCAL = 5,
    VSS_CL_OP_LOCAL_ADDR = 6,
    VSS_CL_OP_DATA_ADDR = 7,
    VSS_CL_OP_FUNC_ADDR = 8
} VssClOperandKind;

typedef struct {
    uint32_t kind;   /* VssClOperandKind */
    uint32_t ty;     /* VssClType */
    uint32_t local;  /* local id when COPY_LOCAL / MOVE_LOCAL / LOCAL_ADDR */
    uint8_t bool_val;
    int64_t int_val;
    double float_val;
    const char *data_sym; /* symbol name for DATA_ADDR */
} VssClOperand;

typedef enum {
    VSS_CL_BIN_ADD = 0,
    VSS_CL_BIN_SUB = 1,
    VSS_CL_BIN_MUL = 2,
    VSS_CL_BIN_DIV = 3,
    VSS_CL_BIN_REM = 4,
    VSS_CL_BIN_EQ = 5,
    VSS_CL_BIN_NE = 6,
    VSS_CL_BIN_LT = 7,
    VSS_CL_BIN_LE = 8,
    VSS_CL_BIN_GT = 9,
    VSS_CL_BIN_GE = 10,
    VSS_CL_BIN_AND = 11,
    VSS_CL_BIN_OR = 12
} VssClBinOp;

typedef enum {
    VSS_CL_UN_NEG = 0,
    VSS_CL_UN_NOT = 1
} VssClUnOp;

typedef enum {
    VSS_CL_RVAL_USE = 0,
    VSS_CL_RVAL_BINARY = 1,
    VSS_CL_RVAL_UNARY = 2,
    VSS_CL_RVAL_CAST = 3,
    VSS_CL_RVAL_STACK_ADDR = 4,
    VSS_CL_RVAL_MEM_LOAD = 5,
    VSS_CL_RVAL_INDEX_ADDR = 6,
    VSS_CL_RVAL_ADDR_OFFSET = 7
} VssClRvalueKind;

typedef struct {
    uint32_t kind;        /* VssClRvalueKind */
    uint32_t op;          /* VssClBinOp / VssClUnOp */
    uint32_t target_ty;   /* VssClType for CAST / MEM_LOAD */
    uint32_t addr_local;  /* local id for STACK_ADDR */
    uint64_t aux_u64;     /* byte offset / stride / size */
    uint64_t aux_u64_2;   /* array length / secondary offset */
    VssClOperand lhs;     /* also operand for USE / UNARY / CAST / MEM_LOAD / ADDR */
    VssClOperand rhs;     /* for BINARY / INDEX_ADDR (index) */
} VssClRvalue;

typedef enum {
    VSS_CL_STMT_ASSIGN = 0,
    VSS_CL_STMT_NOP = 1,
    VSS_CL_STMT_DEREF_STORE = 2,
    VSS_CL_STMT_DEREF_LOAD = 3,
    VSS_CL_STMT_MEM_STORE = 4,
    VSS_CL_STMT_MEM_COPY = 5,
    VSS_CL_STMT_MEM_ZERO = 6
} VssClStmtKind;

typedef struct {
    uint32_t kind;       /* VssClStmtKind */
    uint32_t dest_local; /* destination local (or pointer local for DEREF_STORE) */
    int32_t line;
    int32_t col;
    VssClRvalue rvalue;
} VssClStmt;

typedef enum {
    VSS_CL_TERM_GOTO = 0,
    VSS_CL_TERM_SWITCH_BOOL = 1,
    VSS_CL_TERM_CALL = 2,
    VSS_CL_TERM_RETURN = 3,
    VSS_CL_TERM_UNREACHABLE = 4
} VssClTermKind;

typedef struct {
    uint32_t kind;         /* VssClTermKind */
    uint32_t target_bb;    /* GOTO / CALL next_bb / SWITCH true_bb */
    uint32_t false_bb;     /* SWITCH false_bb */
    uint32_t dest_local;   /* CALL dest_local */
    uint8_t has_dest;      /* CALL has_dest / RETURN has_value */
    int32_t line;
    int32_t col;
    const char *callee;    /* CALL callee symbol */
    const VssClOperand *args;
    size_t arg_count;
    VssClOperand cond_or_ret; /* SWITCH cond or RETURN value */
} VssClTerm;

typedef struct {
    uint32_t id;
    const VssClStmt *stmts;
    size_t stmt_count;
    VssClTerm term;
} VssClBlock;

typedef struct {
    uint32_t id;
    uint32_t ty;          /* VssClType */
    uint8_t is_param;
    uint8_t needs_stack_slot;
    uint32_t size;        /* explicit stack slot byte size (0 = scalar default) */
    uint32_t align;       /* explicit stack slot alignment (0 = scalar default) */
} VssClLocal;

typedef struct {
    const char *name;
    uint32_t return_ty;   /* VssClType */
    const VssClLocal *locals;
    size_t local_count;
    const VssClBlock *blocks;
    size_t block_count;
    uint32_t entry_bb;
} VssClFunction;

typedef struct {
    const char *name;
    const uint32_t *param_tys;
    size_t param_count;
    uint32_t return_ty;
    uint8_t is_external;
} VssClFuncDecl;

typedef struct {
    const char *name;
    size_t size;
    size_t align;
    uint8_t is_mut;
    const uint8_t *init_data; /* optional static rodata bytes */
    size_t init_len;
} VssClGlobalDecl;

const char *vss_cl_version(void);
uint8_t vss_cl_is_target_supported(const char *target_triple);

VssClContext *vss_cl_context_create(const char *target_triple,
                                    const char *module_name,
                                    uint8_t is_pic,
                                    char **out_err);
void vss_cl_context_destroy(VssClContext *ctx);

uint8_t vss_cl_declare_global(VssClContext *ctx,
                              const VssClGlobalDecl *decl,
                              char **out_err);

uint8_t vss_cl_declare_function(VssClContext *ctx,
                                const VssClFuncDecl *decl,
                                char **out_err);

uint8_t vss_cl_compile_function(VssClContext *ctx,
                                const VssClFunction *fn,
                                char **out_err);

uint8_t vss_cl_emit_object(VssClContext *ctx,
                           const char *output_path,
                           char **out_err);

void vss_cl_free_string(char *s);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_CRANELIFT_BRIDGE_H */
