#include "systems/borrow.h"

#include "systems/borrow_diag.h"
#include "systems/mir_cfg.h"
#include "systems/ownership.h"

#include <stdlib.h>
#include <string.h>

/* ---- Dynamic Bitset Helpers ---- */

static size_t words_for_bits(size_t nbits) {
    return nbits == 0 ? 1 : (nbits + 63u) / 64u;
}

static void bs_zero(uint64_t *w, size_t nwords) {
    memset(w, 0, nwords * sizeof(uint64_t));
}

static void bs_copy(uint64_t *dst, const uint64_t *src, size_t nwords) {
    memcpy(dst, src, nwords * sizeof(uint64_t));
}

static void bs_or(uint64_t *dst, const uint64_t *src, size_t nwords) {
    for (size_t i = 0; i < nwords; i++) dst[i] |= src[i];
}

static bool bs_eq(const uint64_t *a, const uint64_t *b, size_t nwords) {
    return memcmp(a, b, nwords * sizeof(uint64_t)) == 0;
}

static void bs_set(uint64_t *w, size_t bit) {
    w[bit / 64u] |= (1ULL << (bit % 64u));
}

static void bs_clear(uint64_t *w, size_t bit) {
    w[bit / 64u] &= ~(1ULL << (bit % 64u));
}

static bool bs_test(const uint64_t *w, size_t bit) {
    return (w[bit / 64u] & (1ULL << (bit % 64u))) != 0;
}

static bool bs_any(const uint64_t *w, size_t nwords) {
    for (size_t i = 0; i < nwords; i++) {
        if (w[i] != 0) return true;
    }
    return false;
}

/* ---- Borrow & Liveness State ---- */

typedef struct {
    size_t loan_words;
    size_t local_words;
    size_t nl;
    uint64_t *active_loans; /* loan_words */
    uint64_t *loan_prov;    /* nl * loan_words */
    uint64_t *param_prov;   /* nl * local_words */
    VSS_OwnershipState *own;
} BorrowState;

typedef struct {
    size_t nb;
    size_t nl;
    size_t local_words;
    uint64_t *live_in;         /* nb * local_words */
    uint64_t *live_out;        /* nb * local_words */
    uint64_t **stmt_live_after;/* nb pointers, each stmt_count * local_words */
    uint64_t *term_live_after; /* nb * local_words */
} NllLiveness;

bool vss_borrow_places_conflict(const VSS_MirPlace *a, const VSS_MirPlace *b) {
    if (!a || !b) return false;
    if (a->local != b->local) return false;

    size_t min_proj = a->proj_count < b->proj_count ? a->proj_count : b->proj_count;
    for (size_t i = 0; i < min_proj; i++) {
        const VSS_MirProjection *pa = &a->projections[i];
        const VSS_MirProjection *pb = &b->projections[i];
        if (pa->kind == VSS_MIR_PROJ_FIELD && pb->kind == VSS_MIR_PROJ_FIELD) {
            if (strcmp(pa->as.field.name, pb->as.field.name) != 0) {
                return false; /* Disjoint struct fields */
            }
        } else if (pa->kind == VSS_MIR_PROJ_INDEX && pb->kind == VSS_MIR_PROJ_INDEX) {
            /* Conservatively treat dynamic array indices on the same base as potentially aliasing. */
            return true;
        } else if (pa->kind != pb->kind) {
            return true;
        }
    }
    return true; /* Prefix or identical place */
}

static bool has_deref_proj(const VSS_MirPlace *p) {
    for (size_t i = 0; i < p->proj_count; i++) {
        if (p->projections[i].kind == VSS_MIR_PROJ_DEREF) return true;
    }
    return false;
}

static bool places_exact_equal(const VSS_MirPlace *a, const VSS_MirPlace *b) {
    if (a->local != b->local || a->proj_count != b->proj_count) return false;
    for (size_t i = 0; i < a->proj_count; i++) {
        if (a->projections[i].kind != b->projections[i].kind) return false;
        if (a->projections[i].kind == VSS_MIR_PROJ_FIELD) {
            const char *fa = a->projections[i].as.field.name ? a->projections[i].as.field.name : "";
            const char *fb = b->projections[i].as.field.name ? b->projections[i].as.field.name : "";
            if (strcmp(fa, fb) != 0) return false;
        } else if (a->projections[i].kind == VSS_MIR_PROJ_INDEX) {
            if (a->projections[i].as.index_local != b->projections[i].as.index_local) return false;
        }
    }
    return true;
}

static int find_loan_index(const VSS_Loan *loans, size_t loan_count, VSS_MirLocalId origin_local, const VSS_MirPlace *place, bool is_mut, int line) {
    for (size_t i = 0; i < loan_count; i++) {
        if (loans[i].origin_local == origin_local &&
            loans[i].is_mut == is_mut &&
            loans[i].line == line &&
            places_exact_equal(&loans[i].borrowed_place, place)) {
            return (int)i;
        }
    }
    return -1;
}

/* ---- Outlives Constraint Solver ---- */

static bool region_outlives_pairs(const uint32_t *lhs,
                                  const uint32_t *rhs,
                                  size_t count,
                                  uint32_t r_sub,
                                  uint32_t r_sup) {
    if (r_sub == r_sup) return true;
    if (r_sub == VSS_REGION_STATIC) return true;
    if (r_sup == VSS_REGION_ANONYMOUS) return true;
    if (r_sub == VSS_REGION_ANONYMOUS) return false;
    if (count == 0 || !lhs || !rhs) return false;

    /* Transitive reachability over outlives edges (lhs[i] : rhs[i]). */
    size_t stack_cap = 64, vis_cap = 64;
    uint32_t *stack = malloc(stack_cap * sizeof(uint32_t));
    uint32_t *visited = malloc(vis_cap * sizeof(uint32_t));
    if (!stack || !visited) {
        free(stack);
        free(visited);
        return false;
    }
    size_t sp = 0, vc = 0;
    stack[sp++] = r_sub;
    visited[vc++] = r_sub;

    bool found = false;
    while (sp > 0) {
        uint32_t cur = stack[--sp];
        for (size_t i = 0; i < count; i++) {
            if (lhs[i] == cur) {
                uint32_t next = rhs[i];
                if (next == r_sup) {
                    found = true;
                    break;
                }
                bool seen = false;
                for (size_t k = 0; k < vc; k++) {
                    if (visited[k] == next) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    if (vc >= vis_cap) {
                        vis_cap *= 2;
                        uint32_t *nv = realloc(visited, vis_cap * sizeof(uint32_t));
                        if (!nv) { found = false; sp = 0; break; }
                        visited = nv;
                    }
                    if (sp >= stack_cap) {
                        stack_cap *= 2;
                        uint32_t *ns = realloc(stack, stack_cap * sizeof(uint32_t));
                        if (!ns) { found = false; sp = 0; break; }
                        stack = ns;
                    }
                    visited[vc++] = next;
                    stack[sp++] = next;
                }
            }
        }
        if (found) break;
    }
    free(stack);
    free(visited);
    return found;
}

static bool mir_region_outlives(const VSS_MirFunction *fn, uint32_t r_sub, uint32_t r_sup) {
    return region_outlives_pairs(fn->outlives_lhs, fn->outlives_rhs, fn->outlives_count, r_sub, r_sup);
}

static bool fntype_region_outlives(const VSS_SysType *fn_t, uint32_t r_sub, uint32_t r_sup) {
    if (!fn_t || fn_t->kind != VSS_SYS_TYPE_FN) return r_sub == r_sup;
    return region_outlives_pairs(fn_t->as.fn.outlives_lhs, fn_t->as.fn.outlives_rhs,
                                 fn_t->as.fn.outlives_count, r_sub, r_sup);
}

static const char *find_region_name(const VSS_MirFunction *fn, uint32_t region_id) {
    if (region_id == VSS_REGION_STATIC) return "'static";
    if (region_id == VSS_REGION_ANONYMOUS) return "'_";
    for (size_t i = 0; i < fn->local_count; i++) {
        const VSS_SysType *t = fn->locals[i].type;
        if (t && t->kind == VSS_SYS_TYPE_REF && t->as.ref.region_id == region_id && t->as.ref.region_name) {
            return t->as.ref.region_name;
        }
    }
    const VSS_SysType *rt = fn->return_type;
    if (rt && rt->kind == VSS_SYS_TYPE_REF && rt->as.ref.region_id == region_id && rt->as.ref.region_name) {
        return rt->as.ref.region_name;
    }
    return "'_";
}

/* ---- NLL Backward Liveness Analysis ---- */

static void mark_place_used(uint64_t *live, const VSS_MirPlace *p, size_t nl) {
    if (!p || p->local >= nl) return;
    bs_set(live, p->local);
    for (size_t i = 0; i < p->proj_count; i++) {
        if (p->projections[i].kind == VSS_MIR_PROJ_INDEX && p->projections[i].as.index_local < nl) {
            bs_set(live, p->projections[i].as.index_local);
        }
    }
}

static void mark_operand_used(uint64_t *live, const VSS_MirOperand *op, size_t nl) {
    if (!op || op->kind == VSS_MIR_OP_CONST) return;
    mark_place_used(live, &op->as.place, nl);
}

static void mark_rvalue_used(uint64_t *live, const VSS_MirRvalue *rv, size_t nl) {
    if (!rv) return;
    switch (rv->kind) {
        case VSS_MIR_RVAL_USE:
            mark_operand_used(live, &rv->as.use, nl);
            break;
        case VSS_MIR_RVAL_BINARY:
            mark_operand_used(live, &rv->as.binary.left, nl);
            mark_operand_used(live, &rv->as.binary.right, nl);
            break;
        case VSS_MIR_RVAL_UNARY:
            mark_operand_used(live, &rv->as.unary.operand, nl);
            break;
        case VSS_MIR_RVAL_CAST:
            mark_operand_used(live, &rv->as.cast.operand, nl);
            break;
        case VSS_MIR_RVAL_ARRAY:
        case VSS_MIR_RVAL_TUPLE:
            for (size_t i = 0; i < rv->as.aggregate.count; i++) {
                mark_operand_used(live, &rv->as.aggregate.elems[i], nl);
            }
            break;
        case VSS_MIR_RVAL_STRUCT_INIT:
            for (size_t i = 0; i < rv->as.struct_init.count; i++) {
                mark_operand_used(live, &rv->as.struct_init.fields[i], nl);
            }
            break;
        case VSS_MIR_RVAL_OPTION_SOME:
            mark_operand_used(live, &rv->as.option_some.inner, nl);
            break;
        case VSS_MIR_RVAL_REF:
            mark_place_used(live, &rv->as.ref.place, nl);
            break;
    }
}

static void liveness_transfer_block(const VSS_MirFunction *fn,
                                    VSS_MirBlockId bb_id,
                                    NllLiveness *lv,
                                    uint64_t *work,
                                    bool record_points) {
    const VSS_MirBasicBlock *bb = &fn->blocks[bb_id];
    size_t lw = lv->local_words;
    size_t nl = lv->nl;

    bs_copy(work, &lv->live_out[bb_id * lw], lw);
    if (record_points) {
        bs_copy(&lv->term_live_after[bb_id * lw], work, lw);
    }

    const VSS_MirTerminator *t = &bb->terminator;
    switch (t->kind) {
        case VSS_MIR_TERM_SWITCH_BOOL:
            mark_operand_used(work, &t->as.switch_bool.cond, nl);
            break;
        case VSS_MIR_TERM_CALL:
            if (t->as.call.has_dest && t->as.call.dest.local < nl) {
                if (t->as.call.dest.proj_count == 0) {
                    bs_clear(work, t->as.call.dest.local);
                } else {
                    mark_place_used(work, &t->as.call.dest, nl);
                }
            }
            for (size_t i = 0; i < t->as.call.arg_count; i++) {
                mark_operand_used(work, &t->as.call.args[i], nl);
            }
            break;
        case VSS_MIR_TERM_RETURN:
            if (t->as.ret.has_value) {
                mark_operand_used(work, &t->as.ret.value, nl);
            }
            break;
        default:
            break;
    }

    for (size_t idx = bb->stmt_count; idx > 0; idx--) {
        size_t i = idx - 1;
        if (record_points && lv->stmt_live_after[bb_id]) {
            bs_copy(&lv->stmt_live_after[bb_id][i * lw], work, lw);
        }
        const VSS_MirStmt *s = &bb->stmts[i];
        switch (s->kind) {
            case VSS_MIR_STMT_STORAGE_LIVE:
            case VSS_MIR_STMT_STORAGE_DEAD:
                if (s->as.storage.local < nl) {
                    bs_clear(work, s->as.storage.local);
                }
                break;
            case VSS_MIR_STMT_DROP:
                /* Drop-Check Soundness: non-trivial Drop on a type containing references reads its borrowed fields. */
                if (s->as.drop.place.local < nl &&
                    vss_sys_type_requires_dropck(fn->locals[s->as.drop.place.local].type)) {
                    bs_set(work, s->as.drop.place.local);
                }
                break;
            case VSS_MIR_STMT_ASSIGN:
                if (s->as.assign.dest.local < nl) {
                    if (s->as.assign.dest.proj_count == 0) {
                        bs_clear(work, s->as.assign.dest.local);
                    } else {
                        mark_place_used(work, &s->as.assign.dest, nl);
                    }
                }
                mark_rvalue_used(work, &s->as.assign.rvalue, nl);
                break;
            case VSS_MIR_STMT_NOP:
                break;
        }
    }
}

static void compute_nll_liveness(const VSS_MirFunction *fn, const VSS_MirCfg *cfg, NllLiveness *lv) {
    memset(lv, 0, sizeof(*lv));
    lv->nb = fn->block_count;
    lv->nl = fn->local_count;
    lv->local_words = words_for_bits(lv->nl);
    size_t lw = lv->local_words;

    lv->live_in = (uint64_t *)calloc(lv->nb * lw, sizeof(uint64_t));
    lv->live_out = (uint64_t *)calloc(lv->nb * lw, sizeof(uint64_t));
    lv->stmt_live_after = (uint64_t **)calloc(lv->nb, sizeof(uint64_t *));
    lv->term_live_after = (uint64_t *)calloc(lv->nb * lw, sizeof(uint64_t));

    for (size_t b = 0; b < lv->nb; b++) {
        if (fn->blocks[b].stmt_count > 0) {
            lv->stmt_live_after[b] = (uint64_t *)calloc(fn->blocks[b].stmt_count * lw, sizeof(uint64_t));
        }
    }

    uint64_t *work = (uint64_t *)calloc(lw, sizeof(uint64_t));
    bool changed = true;
    size_t max_iters = lv->nb * 4 + 8;
    size_t iter = 0;

    while (changed && iter < max_iters) {
        changed = false;
        iter++;
        for (size_t r = cfg->rpo_count; r > 0; r--) {
            VSS_MirBlockId bb = cfg->rpo_order[r - 1];
            uint64_t *out_ptr = &lv->live_out[bb * lw];
            bs_zero(out_ptr, lw);
            for (size_t s = 0; s < cfg->succs[bb].count; s++) {
                VSS_MirBlockId succ = cfg->succs[bb].items[s];
                bs_or(out_ptr, &lv->live_in[succ * lw], lw);
            }
            liveness_transfer_block(fn, bb, lv, work, false);
            if (!bs_eq(&lv->live_in[bb * lw], work, lw)) {
                bs_copy(&lv->live_in[bb * lw], work, lw);
                changed = true;
            }
        }
    }

    for (size_t r = 0; r < cfg->rpo_count; r++) {
        VSS_MirBlockId bb = cfg->rpo_order[r];
        liveness_transfer_block(fn, bb, lv, work, true);
    }

    free(work);
}

static void free_nll_liveness(NllLiveness *lv) {
    free(lv->live_in);
    free(lv->live_out);
    if (lv->stmt_live_after) {
        for (size_t b = 0; b < lv->nb; b++) {
            free(lv->stmt_live_after[b]);
        }
        free(lv->stmt_live_after);
    }
    free(lv->term_live_after);
    memset(lv, 0, sizeof(*lv));
}

/* ---- Loan Expiration & Recompute ---- */

static void recompute_active_loans(BorrowState *st) {
    bs_zero(st->active_loans, st->loan_words);
    for (size_t l = 0; l < st->nl; l++) {
        bs_or(st->active_loans, &st->loan_prov[l * st->loan_words], st->loan_words);
    }
}

static void expire_local(BorrowState *st, VSS_MirLocalId dead_local) {
    if (dead_local >= st->nl) return;
    bs_zero(&st->loan_prov[dead_local * st->loan_words], st->loan_words);
    bs_zero(&st->param_prov[dead_local * st->local_words], st->local_words);
    recompute_active_loans(st);
}

static void expire_nll_dead_locals(BorrowState *st, const uint64_t *live_mask) {
    bool any_expired = false;
    for (size_t l = 0; l < st->nl; l++) {
        if (!bs_test(live_mask, l)) {
            if (bs_any(&st->loan_prov[l * st->loan_words], st->loan_words) ||
                bs_any(&st->param_prov[l * st->local_words], st->local_words)) {
                bs_zero(&st->loan_prov[l * st->loan_words], st->loan_words);
                bs_zero(&st->param_prov[l * st->local_words], st->local_words);
                any_expired = true;
            }
        }
    }
    if (any_expired) {
        recompute_active_loans(st);
    }
}

/* ---- Conflict & Provenance Checking ---- */

static void check_place_conflict(const VSS_MirFunction *fn,
                                 const VSS_Loan *loans,
                                 size_t loan_count,
                                 const BorrowState *st,
                                 const VSS_MirPlace *place,
                                 bool is_write_or_move,
                                 const char *op_desc,
                                 VSS_TypeDiagList *diags,
                                 int line,
                                 int col,
                                 bool emit_diags) {
    if (!place || place->local >= fn->local_count) return;
    if (has_deref_proj(place)) {
        /* 0. Verify the reference local itself is initialized and not moved/dropped. */
        VSS_OwnershipState ref_own = st->own[place->local];
        if (ref_own != VSS_OWN_INIT) {
            if (emit_diags) {
                const char *code = (ref_own == VSS_OWN_UNINIT || ref_own == VSS_OWN_DROPPED) ? "E0302" : "E0301";
                const char *msg = (ref_own == VSS_OWN_MOVED)
                                      ? "Use of moved reference '%s'."
                                      : (ref_own == VSS_OWN_MAYBE_MOVED
                                             ? "Use of possibly moved reference '%s'."
                                             : "Use of uninitialized or dropped reference '%s'.");
                vss_type_diag_emit(diags, code, line, col, NULL, NULL, msg, fn->locals[place->local].name);
            }
            return;
        }
        /* 1. Verify deref write is not through an immutable view reference. */
        if (is_write_or_move) {
            const uint64_t *pmask = &st->loan_prov[place->local * st->loan_words];
            for (size_t i = 0; i < loan_count; i++) {
                if (bs_test(pmask, i) && !loans[i].is_mut) {
                    if (emit_diags) {
                        vss_type_diag_emit(diags, "E0312", line, col, "edit", "view",
                                           "Cannot mutate through immutable 'view' reference '%s'.",
                                           fn->locals[place->local].name);
                    }
                    return;
                }
            }
            const VSS_SysType *lt = fn->locals[place->local].type;
            if (lt && lt->kind == VSS_SYS_TYPE_REF && !lt->as.ref.is_mut) {
                if (emit_diags) {
                    vss_type_diag_emit(diags, "E0312", line, col, "edit", "view",
                                       "Cannot mutate through immutable 'view' reference '%s'.",
                                       fn->locals[place->local].name);
                }
                return;
            }
        }
        /* 2. Check reborrow loans active on this deref place (*r1). */
        for (size_t i = 0; i < loan_count; i++) {
            if (!bs_test(st->active_loans, i)) continue;
            const VSS_Loan *ln = &loans[i];
            if (!has_deref_proj(&ln->borrowed_place)) continue;
            if (!vss_borrow_places_conflict(place, &ln->borrowed_place)) continue;
            if (ln->is_mut || is_write_or_move) {
                if (emit_diags) {
                    vss_borrow_diag_conflict(diags, fn, "E0314", line, col, place, op_desc,
                                             ln->is_mut, ln->line, ln->col,
                                             "End the reborrow before accessing or mutating through this reference.");
                }
                return;
            }
        }
        return;
    }

    for (size_t i = 0; i < loan_count; i++) {
        if (!bs_test(st->active_loans, i)) continue;
        const VSS_Loan *ln = &loans[i];
        if (!vss_borrow_places_conflict(place, &ln->borrowed_place)) continue;

        /* Reading directly conflicts with active `edit` loan; writing/moving conflicts with any active loan. */
        if (ln->is_mut || is_write_or_move) {
            if (emit_diags) {
                vss_borrow_diag_conflict(diags, fn, "E0314", line, col, place, op_desc,
                                         ln->is_mut, ln->line, ln->col,
                                         "End the borrow before accessing or mutating the owner.");
            }
            return;
        }
    }
}

static void check_operand_borrow(const VSS_MirFunction *fn,
                                 const VSS_Loan *loans,
                                 size_t loan_count,
                                 BorrowState *st,
                                 const VSS_MirOperand *op,
                                 VSS_TypeDiagList *diags,
                                 int line,
                                 int col,
                                 bool emit_diags) {
    if (!op || op->kind == VSS_MIR_OP_CONST) return;
    const VSS_MirPlace *p = &op->as.place;
    if (p->local >= fn->local_count) return;

    if (op->kind == VSS_MIR_OP_MOVE) {
        if (has_deref_proj(p)) {
            const VSS_SysType *lt = fn->locals[p->local].type;
            if (lt && lt->kind == VSS_SYS_TYPE_REF && lt->as.ref.is_mut) {
                if (st->own[p->local] != VSS_OWN_INIT) {
                    check_place_conflict(fn, loans, loan_count, st, p, true, "Cannot move", diags, line, col, emit_diags);
                    return;
                }
                if (emit_diags) {
                    vss_type_diag_emit(diags, "E0316", line, col, NULL, NULL,
                                       "Cannot move out of 'edit' reference '%s' (would leave borrowed owner uninitialized).",
                                       fn->locals[p->local].name);
                }
                return;
            }
        }
        check_place_conflict(fn, loans, loan_count, st, p, true, "Cannot move", diags, line, col, emit_diags);
        if (!has_deref_proj(p) && p->proj_count == 0) {
            st->own[p->local] = VSS_OWN_MOVED;
        }
    } else {
        check_place_conflict(fn, loans, loan_count, st, p, false, "Cannot read", diags, line, col, emit_diags);
    }
}

static void check_scope_escape_for_dst(const VSS_MirFunction *fn,
                                       const VSS_Loan *loans,
                                       size_t loan_count,
                                       const BorrowState *st,
                                       VSS_MirLocalId dst_local,
                                       VSS_TypeDiagList *diags,
                                       int line,
                                       int col,
                                       bool emit_diags) {
    if (dst_local >= fn->local_count) return;
    const uint64_t *lprov = &st->loan_prov[dst_local * st->loan_words];
    for (size_t l = 0; l < loan_count; l++) {
        if (bs_test(lprov, l) && fn->locals[dst_local].scope_depth < loans[l].owner_scope_depth) {
            if (emit_diags) {
                char pbuf[128];
                vss_borrow_format_place(fn, &loans[l].borrowed_place, pbuf, sizeof(pbuf));
                vss_type_diag_emit(diags, "E0320", line, col, NULL, NULL,
                                   "Borrowed value '%s' does not live long enough for '%s'.",
                                   pbuf, fn->locals[dst_local].name);
            }
        }
    }
}

static void accumulate_operand_prov(const VSS_MirFunction *fn,
                                    const BorrowState *st,
                                    const VSS_MirOperand *op,
                                    uint64_t *dst_loans,
                                    uint64_t *dst_params) {
    if (!op || (op->kind != VSS_MIR_OP_COPY && op->kind != VSS_MIR_OP_MOVE)) return;
    VSS_MirLocalId sl = op->as.place.local;
    if (sl >= fn->local_count) return;
    bs_or(dst_loans, &st->loan_prov[sl * st->loan_words], st->loan_words);
    bs_or(dst_params, &st->param_prov[sl * st->local_words], st->local_words);
}

static void transfer_borrow_block(const VSS_MirFunction *fn,
                                  VSS_MirBlockId bb_id,
                                  const NllLiveness *lv,
                                  const VSS_Loan *loans,
                                  size_t loan_count,
                                  size_t ref_param_count,
                                  BorrowState *st,
                                  VSS_TypeDiagList *diags,
                                  bool emit_diags) {
    const VSS_MirBasicBlock *bb = &fn->blocks[bb_id];
    size_t lw = st->loan_words;
    size_t pw = st->local_words;

    /* NLL entry kill: expire any provenance for locals dead upon entering this block. */
    expire_nll_dead_locals(st, &lv->live_in[bb_id * pw]);

    for (size_t i = 0; i < bb->stmt_count; i++) {
        const VSS_MirStmt *s = &bb->stmts[i];
        switch (s->kind) {
            case VSS_MIR_STMT_STORAGE_LIVE:
                if (s->as.storage.local < fn->local_count) {
                    st->own[s->as.storage.local] = VSS_OWN_UNINIT;
                    expire_local(st, s->as.storage.local);
                }
                break;
            case VSS_MIR_STMT_STORAGE_DEAD:
                if (s->as.storage.local < fn->local_count) {
                    expire_local(st, s->as.storage.local);
                    st->own[s->as.storage.local] = VSS_OWN_UNINIT;
                }
                break;
            case VSS_MIR_STMT_DROP: {
                VSS_MirLocalId lid = s->as.drop.place.local;
                if (lid < fn->local_count) {
                    if (st->own[lid] == VSS_OWN_INIT || st->own[lid] == VSS_OWN_MAYBE_MOVED) {
                        for (size_t l = 0; l < loan_count; l++) {
                            if (!bs_test(st->active_loans, l)) continue;
                            if (vss_borrow_places_conflict(&s->as.drop.place, &loans[l].borrowed_place)) {
                                if (emit_diags) {
                                    vss_borrow_diag_conflict(diags, fn, "E0315", s->line, s->col,
                                                             &s->as.drop.place, "Cannot drop",
                                                             loans[l].is_mut, loans[l].line, loans[l].col,
                                                             "Ensure reference expires before owner is dropped.");
                                }
                                break;
                            }
                        }
                        if (s->as.drop.place.proj_count == 0) {
                            st->own[lid] = VSS_OWN_DROPPED;
                        }
                    }
                }
                break;
            }
            case VSS_MIR_STMT_ASSIGN: {
                const VSS_MirPlace *dst = &s->as.assign.dest;
                const VSS_MirRvalue *rv = &s->as.assign.rvalue;

                if (rv->kind == VSS_MIR_RVAL_REF) {
                    const VSS_MirPlace *bp = &rv->as.ref.place;
                    bool is_mut = rv->as.ref.is_mut;
                    if (bp->local < fn->local_count) {
                        /* 1. Ownership check: cannot borrow uninit/moved/maybe-moved/dropped value */
                        VSS_OwnershipState os = st->own[bp->local];
                        if (os != VSS_OWN_INIT) {
                            if (emit_diags) {
                                char pbuf[128];
                                vss_borrow_format_place(fn, bp, pbuf, sizeof(pbuf));
                                vss_type_diag_emit(diags, "E0313", s->line, s->col, NULL, NULL,
                                                   "Cannot borrow '%s' because it is uninitialized, moved, or dropped.",
                                                   pbuf);
                            }
                        } else if (is_mut && has_deref_proj(bp)) {
                            const VSS_SysType *bt = fn->locals[bp->local].type;
                            if (bt && bt->kind == VSS_SYS_TYPE_REF && !bt->as.ref.is_mut) {
                                if (emit_diags) {
                                    vss_type_diag_emit(diags, "E0310", s->line, s->col, NULL, NULL,
                                                       "Cannot take 'edit' borrow behind immutable 'view' reference '%s'.",
                                                       fn->locals[bp->local].name);
                                }
                            }
                        }
                        if (os == VSS_OWN_INIT) {
                            /* 2. Check conflicting active loans on bp */
                            for (size_t l = 0; l < loan_count; l++) {
                                if (!bs_test(st->active_loans, l)) continue;
                                if (!vss_borrow_places_conflict(bp, &loans[l].borrowed_place)) continue;
                                if (is_mut || loans[l].is_mut) {
                                    if (emit_diags) {
                                        vss_borrow_diag_conflict(diags, fn, "E0311", s->line, s->col, bp,
                                                                 is_mut ? "Cannot borrow 'edit'" : "Cannot borrow 'view'",
                                                                 loans[l].is_mut, loans[l].line, loans[l].col,
                                                                 "Use non-overlapping scopes or disjoint fields.");
                                    }
                                    break;
                                }
                            }
                        }
                        /* 3. Record loan active & provenance (including transitive reborrow provenance) */
                        int lid = find_loan_index(loans, loan_count, dst->local, bp, is_mut, s->line);
                        if (lid >= 0 && (size_t)lid < loan_count) {
                            bs_set(st->active_loans, (size_t)lid);
                            if (dst->local < fn->local_count) {
                                if (dst->proj_count == 0) {
                                    bs_zero(&st->loan_prov[dst->local * lw], lw);
                                    bs_zero(&st->param_prov[dst->local * pw], pw);
                                }
                                bs_set(&st->loan_prov[dst->local * lw], (size_t)lid);
                                if (has_deref_proj(bp)) {
                                    bs_or(&st->loan_prov[dst->local * lw], &st->loan_prov[bp->local * lw], lw);
                                    bs_or(&st->param_prov[dst->local * pw], &st->param_prov[bp->local * pw], pw);
                                    bs_or(st->active_loans, &st->loan_prov[dst->local * lw], lw);
                                }
                                if (dst->proj_count > 0) {
                                    check_scope_escape_for_dst(fn, loans, loan_count, st, dst->local, diags, s->line, s->col, emit_diags);
                                }
                            }
                        }
                    }
                } else {
                    /* Evaluate RHS operands */
                    switch (rv->kind) {
                        case VSS_MIR_RVAL_USE:
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.use, diags, s->line, s->col, emit_diags);
                            break;
                        case VSS_MIR_RVAL_BINARY:
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.binary.left, diags, s->line, s->col, emit_diags);
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.binary.right, diags, s->line, s->col, emit_diags);
                            break;
                        case VSS_MIR_RVAL_UNARY:
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.unary.operand, diags, s->line, s->col, emit_diags);
                            break;
                        case VSS_MIR_RVAL_CAST:
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.cast.operand, diags, s->line, s->col, emit_diags);
                            break;
                        case VSS_MIR_RVAL_ARRAY:
                        case VSS_MIR_RVAL_TUPLE:
                            for (size_t k = 0; k < rv->as.aggregate.count; k++) {
                                check_operand_borrow(fn, loans, loan_count, st, &rv->as.aggregate.elems[k], diags, s->line, s->col, emit_diags);
                            }
                            break;
                        case VSS_MIR_RVAL_STRUCT_INIT:
                            for (size_t k = 0; k < rv->as.struct_init.count; k++) {
                                check_operand_borrow(fn, loans, loan_count, st, &rv->as.struct_init.fields[k], diags, s->line, s->col, emit_diags);
                            }
                            break;
                        case VSS_MIR_RVAL_OPTION_SOME:
                            check_operand_borrow(fn, loans, loan_count, st, &rv->as.option_some.inner, diags, s->line, s->col, emit_diags);
                            break;
                        default:
                            break;
                    }

                    /* Check write conflict on dst (if writing to an existing initialized variable or deref) */
                    if (dst->local < fn->local_count) {
                        if (has_deref_proj(dst) || st->own[dst->local] == VSS_OWN_INIT) {
                            check_place_conflict(fn, loans, loan_count, st, dst, true, "Cannot assign to", diags, s->line, s->col, emit_diags);
                        }
                        if (dst->proj_count == 0) {
                            st->own[dst->local] = VSS_OWN_INIT;
                        }
                        /* Propagate reference provenance across USE, STRUCT_INIT, TUPLE, ARRAY, OPTION_SOME */
                        {
                            uint64_t *dl = &st->loan_prov[dst->local * lw];
                            uint64_t *dp = &st->param_prov[dst->local * pw];
                            /* Copy from source before updating in case dst == src */
                            uint64_t *tmp_l = (uint64_t *)calloc(lw, sizeof(uint64_t));
                            uint64_t *tmp_p = (uint64_t *)calloc(pw, sizeof(uint64_t));

                            if (rv->kind == VSS_MIR_RVAL_USE) {
                                accumulate_operand_prov(fn, st, &rv->as.use, tmp_l, tmp_p);
                            } else if (rv->kind == VSS_MIR_RVAL_STRUCT_INIT) {
                                for (size_t k = 0; k < rv->as.struct_init.count; k++) {
                                    accumulate_operand_prov(fn, st, &rv->as.struct_init.fields[k], tmp_l, tmp_p);
                                }
                            } else if (rv->kind == VSS_MIR_RVAL_ARRAY || rv->kind == VSS_MIR_RVAL_TUPLE) {
                                for (size_t k = 0; k < rv->as.aggregate.count; k++) {
                                    accumulate_operand_prov(fn, st, &rv->as.aggregate.elems[k], tmp_l, tmp_p);
                                }
                            } else if (rv->kind == VSS_MIR_RVAL_OPTION_SOME) {
                                accumulate_operand_prov(fn, st, &rv->as.option_some.inner, tmp_l, tmp_p);
                            }

                            if (dst->proj_count == 0) {
                                bs_copy(dl, tmp_l, lw);
                                bs_copy(dp, tmp_p, pw);
                            } else {
                                bs_or(dl, tmp_l, lw);
                                bs_or(dp, tmp_p, pw);
                            }
                            free(tmp_l);
                            free(tmp_p);

                            check_scope_escape_for_dst(fn, loans, loan_count, st, dst->local, diags, s->line, s->col, emit_diags);
                        }
                    }
                }
                break;
            }
            case VSS_MIR_STMT_NOP:
                break;
        }

        /* NLL post-statement kill: expire any locals not live after statement i. */
        if (lv->stmt_live_after[bb_id]) {
            expire_nll_dead_locals(st, &lv->stmt_live_after[bb_id][i * pw]);
        }
    }

    const VSS_MirTerminator *t = &bb->terminator;
    switch (t->kind) {
        case VSS_MIR_TERM_SWITCH_BOOL:
            check_operand_borrow(fn, loans, loan_count, st, &t->as.switch_bool.cond, diags, t->line, t->col, emit_diags);
            break;
        case VSS_MIR_TERM_CALL: {
            uint64_t *passed_loans = (uint64_t *)calloc(lw, sizeof(uint64_t));
            uint64_t *passed_params = (uint64_t *)calloc(pw, sizeof(uint64_t));

            const VSS_SysType *callee_t = t->as.call.callee_type;
            uint32_t ret_reg = (callee_t && callee_t->kind == VSS_SYS_TYPE_FN)
                                   ? vss_sys_type_primary_region(callee_t->as.fn.ret)
                                   : VSS_REGION_ANONYMOUS;

            for (size_t i = 0; i < t->as.call.arg_count; i++) {
                check_operand_borrow(fn, loans, loan_count, st, &t->as.call.args[i], diags, t->line, t->col, emit_diags);
                if (t->as.call.args[i].kind == VSS_MIR_OP_COPY || t->as.call.args[i].kind == VSS_MIR_OP_MOVE) {
                    VSS_MirLocalId al = t->as.call.args[i].as.place.local;
                    if (al < fn->local_count) {
                        bool flows_to_ret = true;
                        if (callee_t && callee_t->kind == VSS_SYS_TYPE_FN) {
                            if (ret_reg == VSS_REGION_STATIC) {
                                flows_to_ret = false;
                            } else if (ret_reg >= VSS_REGION_PARAM_BASE && i < callee_t->as.fn.param_count) {
                                const VSS_SysType *pt = callee_t->as.fn.params[i];
                                if (!vss_sys_type_contains_ref(pt)) {
                                    flows_to_ret = false;
                                } else {
                                    uint32_t preg = vss_sys_type_primary_region(pt);
                                    flows_to_ret = fntype_region_outlives(callee_t, preg, ret_reg);
                                }
                            }
                        }
                        if (flows_to_ret) {
                            bs_or(passed_loans, &st->loan_prov[al * lw], lw);
                            bs_or(passed_params, &st->param_prov[al * pw], pw);
                        }
                    }
                }
            }
            /* Expire temporary borrow arguments created solely for this call. */
            for (size_t i = 0; i < t->as.call.arg_count; i++) {
                if (t->as.call.args[i].kind == VSS_MIR_OP_COPY || t->as.call.args[i].kind == VSS_MIR_OP_MOVE) {
                    VSS_MirLocalId al = t->as.call.args[i].as.place.local;
                    if (al < fn->local_count && fn->locals[al].is_temp) {
                        expire_local(st, al);
                    }
                }
            }
            if (t->as.call.has_dest && t->as.call.dest.local < fn->local_count) {
                VSS_MirLocalId dl = t->as.call.dest.local;
                st->own[dl] = VSS_OWN_INIT;
                if (vss_sys_type_contains_ref(fn->locals[dl].type)) {
                    bs_copy(&st->loan_prov[dl * lw], passed_loans, lw);
                    bs_copy(&st->param_prov[dl * pw], passed_params, pw);
                    bs_or(st->active_loans, passed_loans, lw);
                    check_scope_escape_for_dst(fn, loans, loan_count, st, dl, diags, t->line, t->col, emit_diags);
                } else {
                    bs_zero(&st->loan_prov[dl * lw], lw);
                    bs_zero(&st->param_prov[dl * pw], pw);
                }
            }
            free(passed_loans);
            free(passed_params);
            break;
        }
        case VSS_MIR_TERM_RETURN:
            if (t->as.ret.has_value && vss_sys_type_contains_ref(fn->return_type)) {
                if (t->as.ret.value.kind == VSS_MIR_OP_COPY || t->as.ret.value.kind == VSS_MIR_OP_MOVE) {
                    VSS_MirLocalId rl = t->as.ret.value.as.place.local;
                    if (rl < fn->local_count) {
                        const uint64_t *lmask = &st->loan_prov[rl * lw];
                        const uint64_t *pmask = &st->param_prov[rl * pw];
                        if (bs_any(lmask, lw)) {
                            if (emit_diags) {
                                vss_type_diag_emit(diags, "E0320", t->line, t->col, NULL, NULL,
                                                   "Cannot return reference to local variable.");
                            }
                        } else if (bs_any(pmask, pw)) {
                            uint32_t ret_reg = vss_sys_type_primary_region(fn->return_type);
                            if (ret_reg == VSS_REGION_ANONYMOUS) {
                                if (ref_param_count > 1) {
                                    if (emit_diags) {
                                        vss_type_diag_emit(diags, "E0321", t->line, t->col, NULL, NULL,
                                                           "Ambiguous returned reference lifetime with %zu reference parameters.",
                                                           ref_param_count);
                                    }
                                }
                            } else {
                                for (size_t p = 0; p < fn->local_count; p++) {
                                    if (!bs_test(pmask, p)) continue;
                                    uint32_t p_reg = vss_sys_type_primary_region(fn->locals[p].type);
                                    if (!mir_region_outlives(fn, p_reg, ret_reg)) {
                                        if (emit_diags) {
                                            vss_type_diag_emit(diags, "E0323", t->line, t->col,
                                                               find_region_name(fn, ret_reg),
                                                               find_region_name(fn, p_reg),
                                                               "Returned reference borrows from parameter '%s' (%s), which does not outlive %s.",
                                                               fn->locals[p].name,
                                                               find_region_name(fn, p_reg),
                                                               find_region_name(fn, ret_reg));
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            break;
        default:
            break;
    }

    expire_nll_dead_locals(st, &lv->term_live_after[bb_id * pw]);
}

bool vss_borrow_check_function(const VSS_MirFunction *fn, VSS_TypeDiagList *diags) {
    if (!fn || fn->block_count == 0 || fn->local_count == 0) return true;

    /* 1. Count and collect all borrow creation sites (loans) dynamically (no 64-loan cap). */
    size_t loan_count = 0;
    for (size_t b = 0; b < fn->block_count; b++) {
        const VSS_MirBasicBlock *bb = &fn->blocks[b];
        for (size_t s = 0; s < bb->stmt_count; s++) {
            const VSS_MirStmt *st = &bb->stmts[s];
            if (st->kind == VSS_MIR_STMT_ASSIGN && st->as.assign.rvalue.kind == VSS_MIR_RVAL_REF) {
                loan_count++;
            }
        }
    }

    VSS_Loan *loans = loan_count > 0 ? (VSS_Loan *)calloc(loan_count, sizeof(VSS_Loan)) : NULL;
    size_t li = 0;
    for (size_t b = 0; b < fn->block_count; b++) {
        const VSS_MirBasicBlock *bb = &fn->blocks[b];
        for (size_t s = 0; s < bb->stmt_count; s++) {
            const VSS_MirStmt *st = &bb->stmts[s];
            if (st->kind == VSS_MIR_STMT_ASSIGN && st->as.assign.rvalue.kind == VSS_MIR_RVAL_REF) {
                VSS_Loan *ln = &loans[li];
                ln->id = (uint32_t)li;
                ln->is_mut = st->as.assign.rvalue.as.ref.is_mut;
                ln->borrowed_place = st->as.assign.rvalue.as.ref.place;
                ln->origin_local = st->as.assign.dest.local;
                ln->owner_scope_depth = (ln->borrowed_place.local < fn->local_count)
                                            ? fn->locals[ln->borrowed_place.local].scope_depth
                                            : 0;
                ln->line = st->line;
                ln->col = st->col;
                li++;
            }
        }
    }

    size_t ref_param_count = 0;
    for (size_t l = 0; l < fn->local_count; l++) {
        if (fn->locals[l].is_param && vss_sys_type_contains_ref(fn->locals[l].type)) {
            ref_param_count++;
        }
    }

    VSS_MirCfg cfg;
    vss_mir_cfg_build(&cfg, fn);
    if (!vss_mir_cfg_validate(fn, &cfg)) {
        vss_type_diag_emit(diags, "E0400", fn->line, fn->col, NULL, NULL,
                           "Invalid MIR control-flow graph in function '%s'.", fn->name);
        vss_mir_cfg_free(&cfg);
        free(loans);
        return false;
    }

    NllLiveness lv;
    compute_nll_liveness(fn, &cfg, &lv);

    size_t nb = fn->block_count;
    size_t nl = fn->local_count;
    size_t lw = words_for_bits(loan_count);
    size_t pw = words_for_bits(nl);

    uint64_t *in_loans = (uint64_t *)calloc(nb * lw, sizeof(uint64_t));
    uint64_t *out_loans = (uint64_t *)calloc(nb * lw, sizeof(uint64_t));
    uint64_t *in_lprov = (uint64_t *)calloc(nb * nl * lw, sizeof(uint64_t));
    uint64_t *out_lprov = (uint64_t *)calloc(nb * nl * lw, sizeof(uint64_t));
    uint64_t *in_pprov = (uint64_t *)calloc(nb * nl * pw, sizeof(uint64_t));
    uint64_t *out_pprov = (uint64_t *)calloc(nb * nl * pw, sizeof(uint64_t));
    VSS_OwnershipState *in_own = (VSS_OwnershipState *)calloc(nb * nl, sizeof(VSS_OwnershipState));
    VSS_OwnershipState *out_own = (VSS_OwnershipState *)calloc(nb * nl, sizeof(VSS_OwnershipState));
    bool *has_out = (bool *)calloc(nb, sizeof(bool));

    for (size_t l = 0; l < nl; l++) {
        in_own[fn->entry_bb * nl + l] = fn->locals[l].is_param ? VSS_OWN_INIT : VSS_OWN_UNINIT;
        if (fn->locals[l].is_param && vss_sys_type_contains_ref(fn->locals[l].type)) {
            bs_set(&in_pprov[(fn->entry_bb * nl + l) * pw], l);
        }
    }

    BorrowState work;
    work.loan_words = lw;
    work.local_words = pw;
    work.nl = nl;
    work.active_loans = (uint64_t *)calloc(lw, sizeof(uint64_t));
    work.loan_prov = (uint64_t *)calloc(nl * lw, sizeof(uint64_t));
    work.param_prov = (uint64_t *)calloc(nl * pw, sizeof(uint64_t));
    work.own = (VSS_OwnershipState *)calloc(nl, sizeof(VSS_OwnershipState));

    /* Phase 1: Fixed-point iteration */
    bool changed = true;
    size_t max_iters = nb * 4 + 8;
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
                        bs_copy(&in_loans[bb * lw], &out_loans[pred * lw], lw);
                        memcpy(&in_lprov[bb * nl * lw], &out_lprov[pred * nl * lw], nl * lw * sizeof(uint64_t));
                        memcpy(&in_pprov[bb * nl * pw], &out_pprov[pred * nl * pw], nl * pw * sizeof(uint64_t));
                        memcpy(&in_own[bb * nl], &out_own[pred * nl], nl * sizeof(VSS_OwnershipState));
                        first = false;
                    } else {
                        bs_or(&in_loans[bb * lw], &out_loans[pred * lw], lw);
                        bs_or(&in_lprov[bb * nl * lw], &out_lprov[pred * nl * lw], nl * lw);
                        bs_or(&in_pprov[bb * nl * pw], &out_pprov[pred * nl * pw], nl * pw);
                        for (size_t l = 0; l < nl; l++) {
                            in_own[bb * nl + l] = vss_ownership_join(in_own[bb * nl + l], out_own[pred * nl + l]);
                        }
                    }
                }
            }

            bs_copy(work.active_loans, &in_loans[bb * lw], lw);
            memcpy(work.loan_prov, &in_lprov[bb * nl * lw], nl * lw * sizeof(uint64_t));
            memcpy(work.param_prov, &in_pprov[bb * nl * pw], nl * pw * sizeof(uint64_t));
            memcpy(work.own, &in_own[bb * nl], nl * sizeof(VSS_OwnershipState));
            transfer_borrow_block(fn, bb, &lv, loans, loan_count, ref_param_count, &work, diags, false);

            if (!has_out[bb] ||
                !bs_eq(&out_loans[bb * lw], work.active_loans, lw) ||
                !bs_eq(&out_lprov[bb * nl * lw], work.loan_prov, nl * lw) ||
                !bs_eq(&out_pprov[bb * nl * pw], work.param_prov, nl * pw) ||
                memcmp(&out_own[bb * nl], work.own, nl * sizeof(VSS_OwnershipState)) != 0) {
                bs_copy(&out_loans[bb * lw], work.active_loans, lw);
                memcpy(&out_lprov[bb * nl * lw], work.loan_prov, nl * lw * sizeof(uint64_t));
                memcpy(&out_pprov[bb * nl * pw], work.param_prov, nl * pw * sizeof(uint64_t));
                memcpy(&out_own[bb * nl], work.own, nl * sizeof(VSS_OwnershipState));
                has_out[bb] = true;
                changed = true;
            }
        }
    }

    /* Phase 2: Emit diagnostics */
    size_t prev_errs = diags ? diags->count : 0;
    for (size_t r = 0; r < cfg.rpo_count; r++) {
        VSS_MirBlockId bb = cfg.rpo_order[r];
        bs_copy(work.active_loans, &in_loans[bb * lw], lw);
        memcpy(work.loan_prov, &in_lprov[bb * nl * lw], nl * lw * sizeof(uint64_t));
        memcpy(work.param_prov, &in_pprov[bb * nl * pw], nl * pw * sizeof(uint64_t));
        memcpy(work.own, &in_own[bb * nl], nl * sizeof(VSS_OwnershipState));
        transfer_borrow_block(fn, bb, &lv, loans, loan_count, ref_param_count, &work, diags, true);
    }
    bool ok = !diags || (diags->count == prev_errs);

    free(work.own);
    free(work.param_prov);
    free(work.loan_prov);
    free(work.active_loans);
    free(has_out);
    free(out_own);
    free(in_own);
    free(out_pprov);
    free(in_pprov);
    free(out_lprov);
    free(in_lprov);
    free(out_loans);
    free(in_loans);
    free_nll_liveness(&lv);
    vss_mir_cfg_free(&cfg);
    free(loans);
    return ok;
}

bool vss_borrow_check_program(const VSS_MirProgram *prog, VSS_TypeDiagList *diags) {
    if (!prog) return true;
    bool ok = true;
    for (size_t i = 0; i < prog->func_count; i++) {
        if (!vss_borrow_check_function(prog->functions[i], diags)) {
            ok = false;
        }
    }
    return ok;
}
