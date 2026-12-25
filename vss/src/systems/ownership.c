#include "systems/ownership.h"

#include <stdlib.h>
#include <string.h>

VSS_OwnershipState vss_ownership_join(VSS_OwnershipState a, VSS_OwnershipState b) {
    if (a == b) return a;
    if (a == VSS_OWN_MAYBE_MOVED || b == VSS_OWN_MAYBE_MOVED) return VSS_OWN_MAYBE_MOVED;
    if ((a == VSS_OWN_INIT && b == VSS_OWN_MOVED) || (a == VSS_OWN_MOVED && b == VSS_OWN_INIT)) {
        return VSS_OWN_MAYBE_MOVED;
    }
    if ((a == VSS_OWN_INIT && b == VSS_OWN_UNINIT) || (a == VSS_OWN_UNINIT && b == VSS_OWN_INIT)) {
        return VSS_OWN_MAYBE_MOVED;
    }
    if ((a == VSS_OWN_INIT && b == VSS_OWN_DROPPED) || (a == VSS_OWN_DROPPED && b == VSS_OWN_INIT)) {
        return VSS_OWN_MAYBE_MOVED;
    }
    if ((a == VSS_OWN_MOVED && b == VSS_OWN_DROPPED) || (a == VSS_OWN_DROPPED && b == VSS_OWN_MOVED)) {
        return VSS_OWN_MOVED;
    }
    return VSS_OWN_MAYBE_MOVED;
}

static void check_operand(const VSS_MirFunction *fn,
                          const VSS_MirOperand *op,
                          VSS_OwnershipState *states,
                          VSS_TypeDiagList *diags,
                          int line,
                          int col,
                          bool emit_diags) {
    if (!op) return;
    if (op->kind == VSS_MIR_OP_CONST) return;

    VSS_MirLocalId lid = op->as.place.local;
    if (lid >= fn->local_count) return;
    const VSS_MirLocal *loc = &fn->locals[lid];
    VSS_OwnershipState st = states[lid];

    if (st == VSS_OWN_MOVED) {
        if (emit_diags) {
            vss_type_diag_emit(diags, "E0301", line, col, NULL, NULL,
                               "Use of moved value '%s'.", loc->name);
        }
        return;
    }
    if (st == VSS_OWN_MAYBE_MOVED) {
        if (emit_diags) {
            vss_type_diag_emit(diags, "E0301", line, col, NULL, NULL,
                               "Use of possibly moved value '%s'.", loc->name);
        }
        return;
    }
    if (st == VSS_OWN_UNINIT || st == VSS_OWN_DROPPED) {
        if (emit_diags) {
            vss_type_diag_emit(diags, "E0302", line, col, NULL, NULL,
                               "Use of uninitialized or dropped value '%s'.", loc->name);
        }
        return;
    }

    if (op->kind == VSS_MIR_OP_COPY) {
        if (op->as.place.proj_count == 0 && !vss_sys_type_is_copy(loc->type)) {
            if (emit_diags) {
                char tbuf[128];
                vss_sys_type_to_string(loc->type, tbuf, sizeof(tbuf));
                vss_type_diag_emit(diags, "E0303", line, col, "Copy", tbuf,
                                   "Cannot copy non-Copy value '%s' of type '%s'.", loc->name, tbuf);
            }
        }
    } else if (op->kind == VSS_MIR_OP_MOVE) {
        /* Whole-local move invalidates ownership. */
        if (op->as.place.proj_count == 0) {
            states[lid] = VSS_OWN_MOVED;
        } else if (loc->type && loc->type->kind != VSS_SYS_TYPE_REF) {
            /* Partial moves out of owned aggregates are not supported by the ownership model. */
            if (emit_diags) {
                vss_type_diag_emit(diags, "E0304", line, col, NULL, NULL,
                                   "Cannot move non-Copy value out of projected place '%s' (partial moves are unsupported).",
                                   loc->name ? loc->name : "_");
            }
        }
    }
}

static void check_rvalue(const VSS_MirFunction *fn,
                         const VSS_MirRvalue *rv,
                         VSS_OwnershipState *states,
                         VSS_TypeDiagList *diags,
                         int line,
                         int col,
                         bool emit_diags) {
    if (!rv) return;
    switch (rv->kind) {
        case VSS_MIR_RVAL_USE:
            check_operand(fn, &rv->as.use, states, diags, line, col, emit_diags);
            break;
        case VSS_MIR_RVAL_BINARY:
            check_operand(fn, &rv->as.binary.left, states, diags, line, col, emit_diags);
            check_operand(fn, &rv->as.binary.right, states, diags, line, col, emit_diags);
            break;
        case VSS_MIR_RVAL_UNARY:
            check_operand(fn, &rv->as.unary.operand, states, diags, line, col, emit_diags);
            break;
        case VSS_MIR_RVAL_CAST:
            check_operand(fn, &rv->as.cast.operand, states, diags, line, col, emit_diags);
            break;
        case VSS_MIR_RVAL_ARRAY:
        case VSS_MIR_RVAL_TUPLE:
            for (size_t i = 0; i < rv->as.aggregate.count; i++) {
                check_operand(fn, &rv->as.aggregate.elems[i], states, diags, line, col, emit_diags);
            }
            break;
        case VSS_MIR_RVAL_STRUCT_INIT:
            for (size_t i = 0; i < rv->as.struct_init.count; i++) {
                check_operand(fn, &rv->as.struct_init.fields[i], states, diags, line, col, emit_diags);
            }
            break;
        case VSS_MIR_RVAL_OPTION_SOME:
            check_operand(fn, &rv->as.option_some.inner, states, diags, line, col, emit_diags);
            break;
        case VSS_MIR_RVAL_REF:
            break;
    }
}

static void transfer_block(const VSS_MirFunction *fn,
                           const VSS_MirBasicBlock *bb,
                           VSS_OwnershipState *states,
                           VSS_TypeDiagList *diags,
                           bool emit_diags) {
    for (size_t i = 0; i < bb->stmt_count; i++) {
        const VSS_MirStmt *st = &bb->stmts[i];
        switch (st->kind) {
            case VSS_MIR_STMT_STORAGE_LIVE:
                if (st->as.storage.local < fn->local_count) {
                    states[st->as.storage.local] = VSS_OWN_UNINIT;
                }
                break;
            case VSS_MIR_STMT_STORAGE_DEAD:
                if (st->as.storage.local < fn->local_count) {
                    states[st->as.storage.local] = VSS_OWN_UNINIT;
                }
                break;
            case VSS_MIR_STMT_DROP: {
                VSS_MirLocalId lid = st->as.drop.place.local;
                if (lid < fn->local_count && st->as.drop.place.proj_count == 0) {
                    /* Moved or already-dropped values are NOT destroyed a second time. */
                    if (states[lid] == VSS_OWN_INIT || states[lid] == VSS_OWN_MAYBE_MOVED) {
                        states[lid] = VSS_OWN_DROPPED;
                    }
                }
                break;
            }
            case VSS_MIR_STMT_ASSIGN: {
                check_rvalue(fn, &st->as.assign.rvalue, states, diags, st->line, st->col, emit_diags);
                VSS_MirLocalId dst = st->as.assign.dest.local;
                if (dst < fn->local_count) {
                    if (st->as.assign.dest.proj_count > 0) {
                        VSS_OwnershipState ds = states[dst];
                        const VSS_MirLocal *dloc = &fn->locals[dst];
                        if (ds == VSS_OWN_MOVED) {
                            if (emit_diags) {
                                vss_type_diag_emit(diags, "E0301", st->line, st->col, NULL, NULL,
                                                   "Use of moved value '%s'.", dloc->name);
                            }
                        } else if (ds == VSS_OWN_MAYBE_MOVED) {
                            if (emit_diags) {
                                vss_type_diag_emit(diags, "E0301", st->line, st->col, NULL, NULL,
                                                   "Use of possibly moved value '%s'.", dloc->name);
                            }
                        } else if (ds == VSS_OWN_UNINIT || ds == VSS_OWN_DROPPED) {
                            if (emit_diags) {
                                vss_type_diag_emit(diags, "E0302", st->line, st->col, NULL, NULL,
                                                   "Use of uninitialized or dropped value '%s'.", dloc->name);
                            }
                        }
                    } else {
                        states[dst] = VSS_OWN_INIT;
                    }
                }
                break;
            }
            case VSS_MIR_STMT_NOP:
                break;
        }
    }

    const VSS_MirTerminator *t = &bb->terminator;
    switch (t->kind) {
        case VSS_MIR_TERM_SWITCH_BOOL:
            check_operand(fn, &t->as.switch_bool.cond, states, diags, t->line, t->col, emit_diags);
            break;
        case VSS_MIR_TERM_CALL:
            for (size_t i = 0; i < t->as.call.arg_count; i++) {
                check_operand(fn, &t->as.call.args[i], states, diags, t->line, t->col, emit_diags);
            }
            if (t->as.call.has_dest && t->as.call.dest.local < fn->local_count) {
                states[t->as.call.dest.local] = VSS_OWN_INIT;
            }
            break;
        case VSS_MIR_TERM_RETURN:
            if (t->as.ret.has_value) {
                check_operand(fn, &t->as.ret.value, states, diags, t->line, t->col, emit_diags);
            }
            break;
        default:
            break;
    }
}

bool vss_ownership_analyze_function(const VSS_MirFunction *fn, VSS_TypeDiagList *diags) {
    if (!fn || fn->block_count == 0) return true;
    size_t nblocks = fn->block_count;
    size_t nlocals = fn->local_count;
    if (nlocals == 0) return true;

    VSS_MirCfg cfg;
    vss_mir_cfg_build(&cfg, fn);

    VSS_OwnershipState *in_states = (VSS_OwnershipState *)calloc(nblocks * nlocals, sizeof(VSS_OwnershipState));
    VSS_OwnershipState *out_states = (VSS_OwnershipState *)calloc(nblocks * nlocals, sizeof(VSS_OwnershipState));
    bool *has_out = (bool *)calloc(nblocks, sizeof(bool));
    VSS_OwnershipState *work = (VSS_OwnershipState *)calloc(nlocals, sizeof(VSS_OwnershipState));

    /* Entry block initial state: parameters are Initialized, others Uninitialized. */
    for (size_t l = 0; l < nlocals; l++) {
        in_states[fn->entry_bb * nlocals + l] = fn->locals[l].is_param ? VSS_OWN_INIT : VSS_OWN_UNINIT;
    }

    /* Phase 1: Fixed-point dataflow iteration in RPO order. */
    bool changed = true;
    size_t max_iters = nblocks * 4 + 8;
    size_t iter = 0;
    while (changed && iter < max_iters) {
        changed = false;
        iter++;
        for (size_t r = 0; r < cfg.rpo_count; r++) {
            VSS_MirBlockId bb = cfg.rpo_order[r];
            if (bb != fn->entry_bb) {
                bool first = true;
                for (size_t p = 0; p < cfg.preds[bb].count; p++) {
                    VSS_MirBlockId pred = cfg.preds[bb].items[p];
                    if (!cfg.reachable[pred] || !has_out[pred]) continue;
                    if (first) {
                        memcpy(&in_states[bb * nlocals], &out_states[pred * nlocals], nlocals * sizeof(VSS_OwnershipState));
                        first = false;
                    } else {
                        for (size_t l = 0; l < nlocals; l++) {
                            in_states[bb * nlocals + l] = vss_ownership_join(
                                in_states[bb * nlocals + l],
                                out_states[pred * nlocals + l]);
                        }
                    }
                }
            }

            memcpy(work, &in_states[bb * nlocals], nlocals * sizeof(VSS_OwnershipState));
            transfer_block(fn, &fn->blocks[bb], work, diags, false);

            if (!has_out[bb] || memcmp(&out_states[bb * nlocals], work, nlocals * sizeof(VSS_OwnershipState)) != 0) {
                memcpy(&out_states[bb * nlocals], work, nlocals * sizeof(VSS_OwnershipState));
                has_out[bb] = true;
                changed = true;
            }
        }
    }

    /* Phase 2: Emit deterministic diagnostics using converged in_states. */
    size_t prev_errs = diags ? diags->count : 0;
    for (size_t r = 0; r < cfg.rpo_count; r++) {
        VSS_MirBlockId bb = cfg.rpo_order[r];
        memcpy(work, &in_states[bb * nlocals], nlocals * sizeof(VSS_OwnershipState));
        transfer_block(fn, &fn->blocks[bb], work, diags, true);
    }
    bool ok = !diags || (diags->count == prev_errs);

    free(work);
    free(has_out);
    free(out_states);
    free(in_states);
    vss_mir_cfg_free(&cfg);
    return ok;
}

bool vss_ownership_analyze_program(const VSS_MirProgram *prog, VSS_TypeDiagList *diags) {
    if (!prog) return true;
    bool ok = true;
    for (size_t i = 0; i < prog->func_count; i++) {
        if (!vss_ownership_analyze_function(prog->functions[i], diags)) {
            ok = false;
        }
    }
    return ok;
}
