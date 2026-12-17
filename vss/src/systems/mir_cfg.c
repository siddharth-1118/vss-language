#include "systems/mir_cfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void blist_push(VSS_MirBlockList *bl, VSS_MirBlockId id) {
    for (size_t i = 0; i < bl->count; i++) {
        if (bl->items[i] == id) return;
    }
    if (bl->count >= bl->capacity) {
        size_t cap = bl->capacity == 0 ? 4 : bl->capacity * 2;
        VSS_MirBlockId *arr = (VSS_MirBlockId *)realloc(bl->items, cap * sizeof(VSS_MirBlockId));
        if (!arr) return;
        bl->items = arr;
        bl->capacity = cap;
    }
    bl->items[bl->count++] = id;
}

static void dfs_postorder(const VSS_MirCfg *cfg,
                          VSS_MirBlockId bb,
                          bool *visited,
                          VSS_MirBlockId *post,
                          size_t *post_count) {
    if (bb >= cfg->block_count || visited[bb]) return;
    visited[bb] = true;
    for (size_t i = 0; i < cfg->succs[bb].count; i++) {
        dfs_postorder(cfg, cfg->succs[bb].items[i], visited, post, post_count);
    }
    post[(*post_count)++] = bb;
}

void vss_mir_cfg_build(VSS_MirCfg *cfg, const VSS_MirFunction *fn) {
    memset(cfg, 0, sizeof(*cfg));
    if (!fn || fn->block_count == 0) return;

    size_t n = fn->block_count;
    cfg->block_count = n;
    cfg->preds = (VSS_MirBlockList *)calloc(n, sizeof(VSS_MirBlockList));
    cfg->succs = (VSS_MirBlockList *)calloc(n, sizeof(VSS_MirBlockList));
    cfg->reachable = (bool *)calloc(n, sizeof(bool));
    cfg->rpo_order = (VSS_MirBlockId *)calloc(n, sizeof(VSS_MirBlockId));

    for (size_t i = 0; i < n; i++) {
        const VSS_MirTerminator *t = &fn->blocks[i].terminator;
        switch (t->kind) {
            case VSS_MIR_TERM_GOTO:
                if (t->as.goto_term.target < n) {
                    blist_push(&cfg->succs[i], t->as.goto_term.target);
                    blist_push(&cfg->preds[t->as.goto_term.target], (VSS_MirBlockId)i);
                }
                break;
            case VSS_MIR_TERM_SWITCH_BOOL:
                if (t->as.switch_bool.true_bb < n) {
                    blist_push(&cfg->succs[i], t->as.switch_bool.true_bb);
                    blist_push(&cfg->preds[t->as.switch_bool.true_bb], (VSS_MirBlockId)i);
                }
                if (t->as.switch_bool.false_bb < n) {
                    blist_push(&cfg->succs[i], t->as.switch_bool.false_bb);
                    blist_push(&cfg->preds[t->as.switch_bool.false_bb], (VSS_MirBlockId)i);
                }
                break;
            case VSS_MIR_TERM_CALL:
                if (t->as.call.next_bb < n) {
                    blist_push(&cfg->succs[i], t->as.call.next_bb);
                    blist_push(&cfg->preds[t->as.call.next_bb], (VSS_MirBlockId)i);
                }
                break;
            default:
                break;
        }
    }

    VSS_MirBlockId *post = (VSS_MirBlockId *)calloc(n, sizeof(VSS_MirBlockId));
    size_t post_count = 0;
    dfs_postorder(cfg, fn->entry_bb, cfg->reachable, post, &post_count);

    cfg->rpo_count = post_count;
    for (size_t i = 0; i < post_count; i++) {
        cfg->rpo_order[i] = post[post_count - 1 - i];
    }
    free(post);
}

void vss_mir_cfg_free(VSS_MirCfg *cfg) {
    if (!cfg) return;
    for (size_t i = 0; i < cfg->block_count; i++) {
        free(cfg->preds[i].items);
        free(cfg->succs[i].items);
    }
    free(cfg->preds);
    free(cfg->succs);
    free(cfg->reachable);
    free(cfg->rpo_order);
    memset(cfg, 0, sizeof(*cfg));
}

bool vss_mir_cfg_validate(const VSS_MirFunction *fn, const VSS_MirCfg *cfg) {
    if (!fn || !cfg || fn->block_count == 0) return false;
    if (fn->entry_bb >= fn->block_count) return false;
    for (size_t i = 0; i < fn->block_count; i++) {
        if (!cfg->reachable[i]) continue;
        const VSS_MirTerminator *t = &fn->blocks[i].terminator;
        switch (t->kind) {
            case VSS_MIR_TERM_NONE:
                return false;
            case VSS_MIR_TERM_GOTO:
                if (t->as.goto_term.target >= fn->block_count) return false;
                break;
            case VSS_MIR_TERM_SWITCH_BOOL:
                if (t->as.switch_bool.true_bb >= fn->block_count ||
                    t->as.switch_bool.false_bb >= fn->block_count) return false;
                break;
            case VSS_MIR_TERM_CALL:
                if (t->as.call.next_bb >= fn->block_count) return false;
                break;
            case VSS_MIR_TERM_RETURN:
            case VSS_MIR_TERM_UNREACHABLE:
                break;
        }
    }
    return true;
}

static void dump_place(const VSS_MirPlace *p) {
    printf("_%u", p->local);
    for (size_t i = 0; i < p->proj_count; i++) {
        if (p->projections[i].kind == VSS_MIR_PROJ_FIELD) {
            printf(".%s", p->projections[i].as.field.name);
        } else if (p->projections[i].kind == VSS_MIR_PROJ_INDEX) {
            printf("[_%u]", p->projections[i].as.index_local);
        } else {
            printf(".*");
        }
    }
}

static void dump_operand(const VSS_MirOperand *op) {
    if (op->kind == VSS_MIR_OP_COPY) {
        printf("copy ");
        dump_place(&op->as.place);
    } else if (op->kind == VSS_MIR_OP_MOVE) {
        printf("move ");
        dump_place(&op->as.place);
    } else {
        switch (op->as.constant.kind) {
            case VSS_MIR_CONST_UNIT:  printf("const ()"); break;
            case VSS_MIR_CONST_BOOL:  printf("const %s", op->as.constant.val.boolean ? "yes" : "no"); break;
            case VSS_MIR_CONST_INT:   printf("const %lld", (long long)op->as.constant.val.i64); break;
            case VSS_MIR_CONST_FLOAT: printf("const %g", op->as.constant.val.f64); break;
            case VSS_MIR_CONST_TEXT:  printf("const \"%s\"", op->as.constant.val.text ? op->as.constant.val.text : ""); break;
        }
    }
}

void vss_mir_dump_function(const VSS_MirFunction *fn) {
    if (!fn) return;
    char tbuf[128];
    vss_sys_type_to_string(fn->return_type, tbuf, sizeof(tbuf));
    printf("mir task %s -> %s {\n", fn->name, tbuf);
    for (size_t i = 0; i < fn->local_count; i++) {
        const VSS_MirLocal *l = &fn->locals[i];
        vss_sys_type_to_string(l->type, tbuf, sizeof(tbuf));
        printf("  %s _%u: %s (%s)\n",
               l->is_mutable ? "make" : "keep",
               l->id,
               tbuf,
               l->name);
    }
    for (size_t b = 0; b < fn->block_count; b++) {
        const VSS_MirBasicBlock *bb = &fn->blocks[b];
        printf("  bb%u:\n", bb->id);
        for (size_t s = 0; s < bb->stmt_count; s++) {
            const VSS_MirStmt *st = &bb->stmts[s];
            printf("    ");
            if (st->kind == VSS_MIR_STMT_STORAGE_LIVE) {
                printf("StorageLive(_%u)\n", st->as.storage.local);
            } else if (st->kind == VSS_MIR_STMT_STORAGE_DEAD) {
                printf("StorageDead(_%u)\n", st->as.storage.local);
            } else if (st->kind == VSS_MIR_STMT_DROP) {
                printf("drop(");
                dump_place(&st->as.drop.place);
                printf(")\n");
            } else if (st->kind == VSS_MIR_STMT_ASSIGN) {
                dump_place(&st->as.assign.dest);
                printf(" = ");
                const VSS_MirRvalue *rv = &st->as.assign.rvalue;
                if (rv->kind == VSS_MIR_RVAL_USE) {
                    dump_operand(&rv->as.use);
                } else if (rv->kind == VSS_MIR_RVAL_BINARY) {
                    dump_operand(&rv->as.binary.left);
                    printf(" <op:%d> ", (int)rv->as.binary.op);
                    dump_operand(&rv->as.binary.right);
                } else if (rv->kind == VSS_MIR_RVAL_UNARY) {
                    printf("<un:%d> ", (int)rv->as.unary.op);
                    dump_operand(&rv->as.unary.operand);
                } else if (rv->kind == VSS_MIR_RVAL_CAST) {
                    dump_operand(&rv->as.cast.operand);
                    vss_sys_type_to_string(rv->as.cast.target_type, tbuf, sizeof(tbuf));
                    printf(" as %s", tbuf);
                } else if (rv->kind == VSS_MIR_RVAL_OPTION_SOME) {
                    printf("Some(");
                    dump_operand(&rv->as.option_some.inner);
                    printf(")");
                } else if (rv->kind == VSS_MIR_RVAL_REF) {
                    printf("%s ", rv->as.ref.is_mut ? "edit" : "view");
                    dump_place(&rv->as.ref.place);
                } else {
                    printf("<aggregate>");
                }
                printf("\n");
            } else {
                printf("nop\n");
            }
        }
        printf("    -> ");
        const VSS_MirTerminator *t = &bb->terminator;
        switch (t->kind) {
            case VSS_MIR_TERM_GOTO:
                printf("goto bb%u\n", t->as.goto_term.target);
                break;
            case VSS_MIR_TERM_SWITCH_BOOL:
                printf("switchBool(");
                dump_operand(&t->as.switch_bool.cond);
                printf(") [yes: bb%u, no: bb%u]\n", t->as.switch_bool.true_bb, t->as.switch_bool.false_bb);
                break;
            case VSS_MIR_TERM_CALL:
                if (t->as.call.has_dest) {
                    dump_place(&t->as.call.dest);
                    printf(" = ");
                }
                printf("%s(...) -> bb%u\n", t->as.call.callee, t->as.call.next_bb);
                break;
            case VSS_MIR_TERM_RETURN:
                printf("return\n");
                break;
            case VSS_MIR_TERM_UNREACHABLE:
                printf("unreachable\n");
                break;
            default:
                printf("<none>\n");
                break;
        }
    }
    printf("}\n");
}
