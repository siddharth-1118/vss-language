#include "systems/mir.h"

#include <stdlib.h>
#include <string.h>

static char *mir_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *d = (char *)malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static void mir_place_free(VSS_MirPlace *p) {
    if (!p) return;
    for (size_t i = 0; i < p->proj_count; i++) {
        if (p->projections[i].kind == VSS_MIR_PROJ_FIELD) {
            free(p->projections[i].as.field.name);
        }
    }
    free(p->projections);
    p->projections = NULL;
    p->proj_count = 0;
}

static void mir_operand_free(VSS_MirOperand *op) {
    if (!op) return;
    if (op->kind == VSS_MIR_OP_COPY || op->kind == VSS_MIR_OP_MOVE) {
        mir_place_free(&op->as.place);
    } else if (op->kind == VSS_MIR_OP_CONST && op->as.constant.kind == VSS_MIR_CONST_TEXT) {
        free(op->as.constant.val.text);
        op->as.constant.val.text = NULL;
    }
}

static void mir_rvalue_free(VSS_MirRvalue *rv) {
    if (!rv) return;
    switch (rv->kind) {
        case VSS_MIR_RVAL_USE:
            mir_operand_free(&rv->as.use);
            break;
        case VSS_MIR_RVAL_BINARY:
            mir_operand_free(&rv->as.binary.left);
            mir_operand_free(&rv->as.binary.right);
            break;
        case VSS_MIR_RVAL_UNARY:
            mir_operand_free(&rv->as.unary.operand);
            break;
        case VSS_MIR_RVAL_CAST:
            mir_operand_free(&rv->as.cast.operand);
            break;
        case VSS_MIR_RVAL_ARRAY:
        case VSS_MIR_RVAL_TUPLE:
            for (size_t i = 0; i < rv->as.aggregate.count; i++) {
                mir_operand_free(&rv->as.aggregate.elems[i]);
            }
            free(rv->as.aggregate.elems);
            break;
        case VSS_MIR_RVAL_STRUCT_INIT:
            for (size_t i = 0; i < rv->as.struct_init.count; i++) {
                mir_operand_free(&rv->as.struct_init.fields[i]);
            }
            free(rv->as.struct_init.fields);
            break;
        case VSS_MIR_RVAL_OPTION_SOME:
            mir_operand_free(&rv->as.option_some.inner);
            break;
        case VSS_MIR_RVAL_REF:
            mir_place_free(&rv->as.ref.place);
            break;
    }
}

static void mir_stmt_free(VSS_MirStmt *s) {
    if (!s) return;
    if (s->kind == VSS_MIR_STMT_ASSIGN) {
        mir_place_free(&s->as.assign.dest);
        mir_rvalue_free(&s->as.assign.rvalue);
    } else if (s->kind == VSS_MIR_STMT_DROP) {
        mir_place_free(&s->as.drop.place);
    }
}

static void mir_terminator_free(VSS_MirTerminator *t) {
    if (!t) return;
    switch (t->kind) {
        case VSS_MIR_TERM_SWITCH_BOOL:
            mir_operand_free(&t->as.switch_bool.cond);
            break;
        case VSS_MIR_TERM_CALL:
            free(t->as.call.callee);
            for (size_t i = 0; i < t->as.call.arg_count; i++) {
                mir_operand_free(&t->as.call.args[i]);
            }
            free(t->as.call.args);
            if (t->as.call.has_dest) mir_place_free(&t->as.call.dest);
            break;
        case VSS_MIR_TERM_RETURN:
            if (t->as.ret.has_value) mir_operand_free(&t->as.ret.value);
            break;
        default:
            break;
    }
}

void vss_mir_program_init(VSS_MirProgram *prog) {
    memset(prog, 0, sizeof(*prog));
}

void vss_mir_program_free(VSS_MirProgram *prog) {
    if (!prog) return;
    for (size_t i = 0; i < prog->func_count; i++) {
        vss_mir_function_free(prog->functions[i]);
    }
    free(prog->functions);
    memset(prog, 0, sizeof(*prog));
}

VSS_MirFunction *vss_mir_function_new(const char *name, VSS_SysType *return_type, int line, int col) {
    VSS_MirFunction *fn = (VSS_MirFunction *)calloc(1, sizeof(VSS_MirFunction));
    if (!fn) return NULL;
    fn->name = mir_strdup(name ? name : "<anon>");
    fn->return_type = return_type;
    fn->entry_bb = 0;
    fn->return_local = VSS_MIR_INVALID_LOCAL;
    fn->line = line;
    fn->col = col;
    return fn;
}

void vss_mir_function_free(VSS_MirFunction *fn) {
    if (!fn) return;
    free(fn->name);
    for (size_t i = 0; i < fn->local_count; i++) {
        free(fn->locals[i].name);
    }
    free(fn->locals);
    for (size_t i = 0; i < fn->block_count; i++) {
        VSS_MirBasicBlock *bb = &fn->blocks[i];
        for (size_t j = 0; j < bb->stmt_count; j++) {
            mir_stmt_free(&bb->stmts[j]);
        }
        free(bb->stmts);
        mir_terminator_free(&bb->terminator);
    }
    free(fn->blocks);
    free(fn->outlives_lhs);
    free(fn->outlives_rhs);
    free(fn);
}

void vss_mir_program_add_function(VSS_MirProgram *prog, VSS_MirFunction *fn) {
    if (!prog || !fn) return;
    if (prog->func_count >= prog->func_capacity) {
        size_t cap = prog->func_capacity == 0 ? 8 : prog->func_capacity * 2;
        VSS_MirFunction **arr = (VSS_MirFunction **)realloc(prog->functions, cap * sizeof(VSS_MirFunction *));
        if (!arr) return;
        prog->functions = arr;
        prog->func_capacity = cap;
    }
    prog->functions[prog->func_count++] = fn;
}

VSS_MirLocalId vss_mir_add_local(VSS_MirFunction *fn,
                                 const char *name,
                                 VSS_SysType *type,
                                 bool is_mutable,
                                 bool is_param,
                                 bool is_temp,
                                 uint32_t scope_depth,
                                 int line,
                                 int col) {
    if (!fn) return VSS_MIR_INVALID_LOCAL;
    if (fn->local_count >= fn->local_capacity) {
        size_t cap = fn->local_capacity == 0 ? 16 : fn->local_capacity * 2;
        VSS_MirLocal *arr = (VSS_MirLocal *)realloc(fn->locals, cap * sizeof(VSS_MirLocal));
        if (!arr) return VSS_MIR_INVALID_LOCAL;
        fn->locals = arr;
        fn->local_capacity = cap;
    }
    VSS_MirLocalId id = (VSS_MirLocalId)fn->local_count++;
    VSS_MirLocal *loc = &fn->locals[id];
    memset(loc, 0, sizeof(*loc));
    loc->id = id;
    loc->name = mir_strdup(name ? name : "_tmp");
    loc->type = type;
    loc->is_mutable = is_mutable;
    loc->is_param = is_param;
    loc->is_temp = is_temp;
    loc->scope_depth = scope_depth;
    loc->decl_line = line;
    loc->decl_col = col;
    return id;
}

VSS_MirBlockId vss_mir_add_block(VSS_MirFunction *fn, int line, int col) {
    if (!fn) return VSS_MIR_INVALID_BLOCK;
    if (fn->block_count >= fn->block_capacity) {
        size_t cap = fn->block_capacity == 0 ? 8 : fn->block_capacity * 2;
        VSS_MirBasicBlock *arr = (VSS_MirBasicBlock *)realloc(fn->blocks, cap * sizeof(VSS_MirBasicBlock));
        if (!arr) return VSS_MIR_INVALID_BLOCK;
        fn->blocks = arr;
        fn->block_capacity = cap;
    }
    VSS_MirBlockId id = (VSS_MirBlockId)fn->block_count++;
    VSS_MirBasicBlock *bb = &fn->blocks[id];
    memset(bb, 0, sizeof(*bb));
    bb->id = id;
    bb->terminator.kind = VSS_MIR_TERM_NONE;
    bb->line = line;
    bb->col = col;
    return id;
}

void vss_mir_block_append_stmt(VSS_MirBasicBlock *bb, VSS_MirStmt stmt) {
    if (!bb) return;
    if (bb->stmt_count >= bb->stmt_capacity) {
        size_t cap = bb->stmt_capacity == 0 ? 8 : bb->stmt_capacity * 2;
        VSS_MirStmt *arr = (VSS_MirStmt *)realloc(bb->stmts, cap * sizeof(VSS_MirStmt));
        if (!arr) return;
        bb->stmts = arr;
        bb->stmt_capacity = cap;
    }
    bb->stmts[bb->stmt_count++] = stmt;
}

void vss_mir_block_set_terminator(VSS_MirBasicBlock *bb, VSS_MirTerminator term) {
    if (!bb) return;
    mir_terminator_free(&bb->terminator);
    bb->terminator = term;
}

VSS_MirPlace vss_mir_place_local(VSS_MirLocalId local) {
    VSS_MirPlace p;
    p.local = local;
    p.projections = NULL;
    p.proj_count = 0;
    return p;
}

VSS_MirPlace vss_mir_place_clone(const VSS_MirPlace *p) {
    VSS_MirPlace out;
    out.local = p->local;
    out.proj_count = p->proj_count;
    out.projections = NULL;
    if (p->proj_count > 0 && p->projections) {
        out.projections = (VSS_MirProjection *)malloc(p->proj_count * sizeof(VSS_MirProjection));
        for (size_t i = 0; i < p->proj_count; i++) {
            out.projections[i] = p->projections[i];
            if (p->projections[i].kind == VSS_MIR_PROJ_FIELD) {
                out.projections[i].as.field.name = mir_strdup(p->projections[i].as.field.name);
            }
        }
    }
    return out;
}

void vss_mir_place_add_field(VSS_MirPlace *p, const char *name, size_t index) {
    VSS_MirProjection *arr = (VSS_MirProjection *)realloc(p->projections, (p->proj_count + 1) * sizeof(VSS_MirProjection));
    if (!arr) return;
    p->projections = arr;
    VSS_MirProjection *pr = &p->projections[p->proj_count++];
    pr->kind = VSS_MIR_PROJ_FIELD;
    pr->as.field.name = mir_strdup(name);
    pr->as.field.index = index;
}

void vss_mir_place_add_index(VSS_MirPlace *p, VSS_MirLocalId index_local) {
    VSS_MirProjection *arr = (VSS_MirProjection *)realloc(p->projections, (p->proj_count + 1) * sizeof(VSS_MirProjection));
    if (!arr) return;
    p->projections = arr;
    VSS_MirProjection *pr = &p->projections[p->proj_count++];
    pr->kind = VSS_MIR_PROJ_INDEX;
    pr->as.index_local = index_local;
}

void vss_mir_place_add_deref(VSS_MirPlace *p) {
    VSS_MirProjection *arr = (VSS_MirProjection *)realloc(p->projections, (p->proj_count + 1) * sizeof(VSS_MirProjection));
    if (!arr) return;
    p->projections = arr;
    VSS_MirProjection *pr = &p->projections[p->proj_count++];
    pr->kind = VSS_MIR_PROJ_DEREF;
}

VSS_MirOperand vss_mir_op_copy_or_move(VSS_MirPlace place, const VSS_SysType *type) {
    VSS_MirOperand op;
    op.kind = vss_sys_type_is_copy(type) ? VSS_MIR_OP_COPY : VSS_MIR_OP_MOVE;
    op.as.place = place;
    return op;
}

VSS_MirOperand vss_mir_op_const_unit(VSS_TypeArena *arena) {
    VSS_MirOperand op;
    op.kind = VSS_MIR_OP_CONST;
    op.as.constant.kind = VSS_MIR_CONST_UNIT;
    op.as.constant.type = arena ? arena->t_unit : NULL;
    return op;
}

VSS_MirOperand vss_mir_op_const_bool(VSS_TypeArena *arena, bool b) {
    VSS_MirOperand op;
    op.kind = VSS_MIR_OP_CONST;
    op.as.constant.kind = VSS_MIR_CONST_BOOL;
    op.as.constant.type = arena ? arena->t_bool : NULL;
    op.as.constant.val.boolean = b;
    return op;
}

VSS_MirOperand vss_mir_op_const_int(VSS_SysType *type, int64_t v) {
    VSS_MirOperand op;
    op.kind = VSS_MIR_OP_CONST;
    op.as.constant.kind = VSS_MIR_CONST_INT;
    op.as.constant.type = type;
    op.as.constant.val.i64 = v;
    return op;
}

VSS_MirOperand vss_mir_op_const_float(VSS_SysType *type, double v) {
    VSS_MirOperand op;
    op.kind = VSS_MIR_OP_CONST;
    op.as.constant.kind = VSS_MIR_CONST_FLOAT;
    op.as.constant.type = type;
    op.as.constant.val.f64 = v;
    return op;
}

VSS_MirOperand vss_mir_op_const_text(VSS_TypeArena *arena, const char *s) {
    VSS_MirOperand op;
    op.kind = VSS_MIR_OP_CONST;
    op.as.constant.kind = VSS_MIR_CONST_TEXT;
    op.as.constant.type = arena ? arena->t_text : NULL;
    op.as.constant.val.text = mir_strdup(s ? s : "");
    return op;
}
