#ifndef VSS_SYSTEMS_MIR_H
#define VSS_SYSTEMS_MIR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "systems/type.h"
#include "token.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t VSS_MirLocalId;
typedef uint32_t VSS_MirBlockId;

#define VSS_MIR_INVALID_LOCAL ((VSS_MirLocalId)UINT32_MAX)
#define VSS_MIR_INVALID_BLOCK ((VSS_MirBlockId)UINT32_MAX)

typedef struct {
    VSS_MirLocalId id;
    char *name;
    VSS_SysType *type;
    bool is_mutable;
    bool is_param;
    bool is_temp;
    uint32_t scope_depth;
    int decl_line;
    int decl_col;
} VSS_MirLocal;

typedef enum {
    VSS_MIR_PROJ_FIELD,
    VSS_MIR_PROJ_INDEX,
    VSS_MIR_PROJ_DEREF
} VSS_MirProjKind;

typedef struct {
    VSS_MirProjKind kind;
    union {
        struct {
            char *name;
            size_t index;
        } field;
        VSS_MirLocalId index_local;
    } as;
} VSS_MirProjection;

typedef struct {
    VSS_MirLocalId local;
    VSS_MirProjection *projections;
    size_t proj_count;
} VSS_MirPlace;

typedef enum {
    VSS_MIR_CONST_UNIT,
    VSS_MIR_CONST_BOOL,
    VSS_MIR_CONST_INT,
    VSS_MIR_CONST_FLOAT,
    VSS_MIR_CONST_TEXT
} VSS_MirConstKind;

typedef struct {
    VSS_MirConstKind kind;
    VSS_SysType *type;
    union {
        bool boolean;
        int64_t i64;
        double f64;
        char *text;
    } val;
} VSS_MirConstant;

typedef enum {
    VSS_MIR_OP_COPY,
    VSS_MIR_OP_MOVE,
    VSS_MIR_OP_CONST
} VSS_MirOperandKind;

typedef struct {
    VSS_MirOperandKind kind;
    union {
        VSS_MirPlace place;
        VSS_MirConstant constant;
    } as;
} VSS_MirOperand;

typedef enum {
    VSS_MIR_RVAL_USE,
    VSS_MIR_RVAL_BINARY,
    VSS_MIR_RVAL_UNARY,
    VSS_MIR_RVAL_CAST,
    VSS_MIR_RVAL_ARRAY,
    VSS_MIR_RVAL_TUPLE,
    VSS_MIR_RVAL_STRUCT_INIT,
    VSS_MIR_RVAL_OPTION_SOME,
    VSS_MIR_RVAL_REF
} VSS_MirRvalueKind;

typedef struct {
    VSS_MirRvalueKind kind;
    union {
        VSS_MirOperand use;
        struct {
            VSS_TokenType op;
            VSS_MirOperand left;
            VSS_MirOperand right;
        } binary;
        struct {
            VSS_TokenType op;
            VSS_MirOperand operand;
        } unary;
        struct {
            VSS_MirOperand operand;
            VSS_SysType *target_type;
        } cast;
        struct {
            VSS_MirOperand *elems;
            size_t count;
        } aggregate;
        struct {
            VSS_SysType *shape_type;
            VSS_MirOperand *fields;
            size_t count;
        } struct_init;
        struct {
            VSS_MirOperand inner;
        } option_some;
        struct {
            bool is_mut;
            VSS_MirPlace place;
        } ref;
    } as;
} VSS_MirRvalue;

typedef enum {
    VSS_MIR_STMT_ASSIGN,
    VSS_MIR_STMT_STORAGE_LIVE,
    VSS_MIR_STMT_STORAGE_DEAD,
    VSS_MIR_STMT_DROP,
    VSS_MIR_STMT_NOP
} VSS_MirStmtKind;

typedef struct {
    VSS_MirStmtKind kind;
    int line;
    int col;
    union {
        struct {
            VSS_MirPlace dest;
            VSS_MirRvalue rvalue;
        } assign;
        struct {
            VSS_MirLocalId local;
        } storage;
        struct {
            VSS_MirPlace place;
        } drop;
    } as;
} VSS_MirStmt;

typedef enum {
    VSS_MIR_TERM_NONE = 0,
    VSS_MIR_TERM_GOTO,
    VSS_MIR_TERM_SWITCH_BOOL,
    VSS_MIR_TERM_CALL,
    VSS_MIR_TERM_RETURN,
    VSS_MIR_TERM_UNREACHABLE
} VSS_MirTerminatorKind;

typedef struct {
    VSS_MirTerminatorKind kind;
    int line;
    int col;
    union {
        struct {
            VSS_MirBlockId target;
        } goto_term;
        struct {
            VSS_MirOperand cond;
            VSS_MirBlockId true_bb;
            VSS_MirBlockId false_bb;
        } switch_bool;
        struct {
            char *callee;
            VSS_SysType *callee_type;
            VSS_MirOperand *args;
            size_t arg_count;
            VSS_MirPlace dest;
            bool has_dest;
            VSS_MirBlockId next_bb;
        } call;
        struct {
            bool has_value;
            VSS_MirOperand value;
        } ret;
    } as;
} VSS_MirTerminator;

typedef struct {
    VSS_MirBlockId id;
    VSS_MirStmt *stmts;
    size_t stmt_count;
    size_t stmt_capacity;
    VSS_MirTerminator terminator;
    int line;
    int col;
} VSS_MirBasicBlock;

typedef struct {
    char *name;
    VSS_SysType *return_type;
    VSS_MirLocal *locals;
    size_t local_count;
    size_t local_capacity;
    VSS_MirBasicBlock *blocks;
    size_t block_count;
    size_t block_capacity;
    VSS_MirBlockId entry_bb;
    VSS_MirLocalId return_local;
    uint32_t *outlives_lhs;
    uint32_t *outlives_rhs;
    size_t outlives_count;
    int line;
    int col;
} VSS_MirFunction;

typedef struct {
    VSS_MirFunction **functions;
    size_t func_count;
    size_t func_capacity;
} VSS_MirProgram;

void vss_mir_program_init(VSS_MirProgram *prog);
void vss_mir_program_free(VSS_MirProgram *prog);

VSS_MirFunction *vss_mir_function_new(const char *name, VSS_SysType *return_type, int line, int col);
void vss_mir_function_free(VSS_MirFunction *fn);
void vss_mir_program_add_function(VSS_MirProgram *prog, VSS_MirFunction *fn);

VSS_MirLocalId vss_mir_add_local(VSS_MirFunction *fn,
                                 const char *name,
                                 VSS_SysType *type,
                                 bool is_mutable,
                                 bool is_param,
                                 bool is_temp,
                                 uint32_t scope_depth,
                                 int line,
                                 int col);

VSS_MirBlockId vss_mir_add_block(VSS_MirFunction *fn, int line, int col);
void vss_mir_block_append_stmt(VSS_MirBasicBlock *bb, VSS_MirStmt stmt);
void vss_mir_block_set_terminator(VSS_MirBasicBlock *bb, VSS_MirTerminator term);

VSS_MirPlace vss_mir_place_local(VSS_MirLocalId local);
VSS_MirPlace vss_mir_place_clone(const VSS_MirPlace *p);
void vss_mir_place_add_field(VSS_MirPlace *p, const char *name, size_t index);
void vss_mir_place_add_index(VSS_MirPlace *p, VSS_MirLocalId index_local);
void vss_mir_place_add_deref(VSS_MirPlace *p);

VSS_MirOperand vss_mir_op_copy_or_move(VSS_MirPlace place, const VSS_SysType *type);
VSS_MirOperand vss_mir_op_const_unit(VSS_TypeArena *arena);
VSS_MirOperand vss_mir_op_const_bool(VSS_TypeArena *arena, bool b);
VSS_MirOperand vss_mir_op_const_int(VSS_SysType *type, int64_t v);
VSS_MirOperand vss_mir_op_const_float(VSS_SysType *type, double v);
VSS_MirOperand vss_mir_op_const_text(VSS_TypeArena *arena, const char *s);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_MIR_H */
