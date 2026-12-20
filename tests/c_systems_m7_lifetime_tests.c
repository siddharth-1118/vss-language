#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/borrow.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/mir_cfg.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool run_m7_pipeline(const char *src, VSS_SysTypeChecker *tc, VSS_MirProgram *prog) {
    vss_sys_checker_init(tc, src);
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);

    bool ok = vss_sys_check_program(tc, ast);
    if (ok) {
        ok = vss_mir_lower_program(tc, ast, prog);
        if (ok) ok = vss_ownership_analyze_program(prog, &tc->diags);
        if (ok) ok = vss_borrow_check_program(prog, &tc->diags);
    } else {
        vss_mir_program_init(prog);
    }
    vss_block_free(ast);
    return ok;
}

static void test_nll_early_expiration_and_cfg(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* 1. Same-block NLL: mutate x immediately after last use of r */
    const char *same_block_nll =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r: view i64 = view x\n"
        "make y: i64 = *r\n"
        "x = y + 5\n";
    bool ok1 = run_m7_pipeline(same_block_nll, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 2. Multiple view borrows expire after last use, allowing edit x (LANGUAGE_SPEC example) */
    const char *spec_nll =
        "profile systems\n"
        "make n: i32 = 10\n"
        "keep r1: view i32 = view n\n"
        "keep r2: view i32 = view n\n"
        "say *r1 + *r2\n"
        "make w: edit i32 = edit n\n"
        "*w = 20\n";
    bool ok2 = run_m7_pipeline(spec_nll, &tc, &prog);
    if (!ok2) vss_type_diag_print_all(&tc.diags);
    assert(ok2);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 3. Branch-sensitive NLL: r used only in true branch, x mutated in both */
    const char *branch_nll_ok =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make flag: Bool = yes\n"
        "make r: view i64 = view x\n"
        "when flag\n"
        "    say *r\n"
        "    x = 20\n"
        "otherwise\n"
        "    x = 30\n"
        "finish\n";
    bool ok3 = run_m7_pipeline(branch_nll_ok, &tc, &prog);
    if (!ok3) vss_type_diag_print_all(&tc.diags);
    assert(ok3);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 4. Branch-sensitive conflict: r used after `finish`, so `otherwise` mutation conflicts -> E0314 */
    const char *branch_nll_bad =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make flag: Bool = yes\n"
        "make r: view i64 = view x\n"
        "when flag\n"
        "    say 1\n"
        "otherwise\n"
        "    x = 30\n"
        "finish\n"
        "say *r\n";
    assert(!run_m7_pipeline(branch_nll_bad, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 5. Loop-local NLL: borrow created and last-used inside loop before mutation -> VALID */
    const char *loop_nll_ok =
        "profile systems\n"
        "make x: i64 = 0\n"
        "during x below 3\n"
        "    make r: view i64 = view x\n"
        "    say *r\n"
        "    x = x + 1\n"
        "finish\n";
    bool ok5 = run_m7_pipeline(loop_nll_ok, &tc, &prog);
    if (!ok5) vss_type_diag_print_all(&tc.diags);
    assert(ok5);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 6. Loop back-edge liveness: outer borrow used inside loop keeps loan active across mutation -> E0314 */
    const char *loop_nll_bad =
        "profile systems\n"
        "make x: i64 = 0\n"
        "make r: view i64 = view x\n"
        "during x below 3\n"
        "    say *r\n"
        "    x = x + 1\n"
        "finish\n";
    assert(!run_m7_pipeline(loop_nll_bad, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 7. Direct MIR early DROP(x) after last use of r (before STORAGE_DEAD(r)) -> VALID */
    VSS_TypeArena arena;
    vss_type_arena_init(&arena);
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, "");
    VSS_MirFunction *fn = vss_mir_function_new("nll_early_drop", arena.t_unit, 1, 1);
    VSS_MirLocalId x = vss_mir_add_local(fn, "x", arena.t_text, true, true, false, 0, 1, 1);
    VSS_MirLocalId r = vss_mir_add_local(fn, "r", vss_sys_type_ref(&arena, arena.t_text, false), false, false, false, 0, 2, 1);
    VSS_MirLocalId u = vss_mir_add_local(fn, "u", vss_sys_type_ref(&arena, arena.t_text, false), false, false, true, 0, 3, 1);
    VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);
    VSS_MirStmt s1; memset(&s1, 0, sizeof(s1));
    s1.kind = VSS_MIR_STMT_ASSIGN; s1.line = 2; s1.col = 1;
    s1.as.assign.dest = vss_mir_place_local(r);
    s1.as.assign.rvalue.kind = VSS_MIR_RVAL_REF;
    s1.as.assign.rvalue.as.ref.is_mut = false;
    s1.as.assign.rvalue.as.ref.place = vss_mir_place_local(x);
    vss_mir_block_append_stmt(&fn->blocks[bb], s1);
    VSS_MirStmt s2; memset(&s2, 0, sizeof(s2));
    s2.kind = VSS_MIR_STMT_ASSIGN; s2.line = 3; s2.col = 1;
    s2.as.assign.dest = vss_mir_place_local(u);
    s2.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
    s2.as.assign.rvalue.as.use.kind = VSS_MIR_OP_COPY;
    s2.as.assign.rvalue.as.use.as.place = vss_mir_place_local(r);
    vss_mir_block_append_stmt(&fn->blocks[bb], s2);
    VSS_MirStmt s3; memset(&s3, 0, sizeof(s3));
    s3.kind = VSS_MIR_STMT_DROP; s3.line = 4; s3.col = 1;
    s3.as.drop.place = vss_mir_place_local(x);
    vss_mir_block_append_stmt(&fn->blocks[bb], s3);
    VSS_MirStmt s4; memset(&s4, 0, sizeof(s4));
    s4.kind = VSS_MIR_STMT_STORAGE_DEAD; s4.line = 5; s4.col = 1;
    s4.as.storage.local = r;
    vss_mir_block_append_stmt(&fn->blocks[bb], s4);
    VSS_MirTerminator rt; memset(&rt, 0, sizeof(rt));
    rt.kind = VSS_MIR_TERM_RETURN;
    vss_mir_block_set_terminator(&fn->blocks[bb], rt);
    assert(vss_borrow_check_function(fn, &diags));
    vss_mir_function_free(fn);
    vss_type_diag_free(&diags);
    vss_type_arena_free(&arena);

    printf("[PASS] M7 NLL: same-block, spec multi-view, branch/loop sensitivity, early drop\n");
}

static void test_explicit_lifetimes_and_outlives(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* 1. Explicit 'a/'b disambiguates multi-param return AND frees unrelated arg y at call site */
    const char *pick_first_ok =
        "profile systems\n"
        "task pick_first['a, 'b](a: view 'a i64, b: view 'b i64) -> view 'a i64\n"
        "    send a\n"
        "finish\n"
        "make x: i64 = 10\n"
        "make y: i64 = 20\n"
        "make res: view i64 = pick_first(view x, view y)\n"
        "y = 99\n"
        "say *res\n";
    bool ok1 = run_m7_pipeline(pick_first_ok, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 2. Mutating x while res (bound to 'a -> x) is still live -> E0314 */
    const char *pick_first_conflict =
        "profile systems\n"
        "task pick_first['a, 'b](a: view 'a i64, b: view 'b i64) -> view 'a i64\n"
        "    send a\n"
        "finish\n"
        "make x: i64 = 10\n"
        "make y: i64 = 20\n"
        "make res: view i64 = pick_first(view x, view y)\n"
        "x = 99\n"
        "say *res\n";
    assert(!run_m7_pipeline(pick_first_conflict, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 3. Returning 'b where 'a is expected without `where 'b: 'a` -> E0323 */
    const char *bad_outlives =
        "profile systems\n"
        "task bad_pick['a, 'b](a: view 'a i64, b: view 'b i64) -> view 'a i64\n"
        "    send b\n"
        "finish\n";
    assert(!run_m7_pipeline(bad_outlives, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0323"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 4. Returning 'b where 'b: 'a IS declared -> VALID */
    const char *good_outlives =
        "profile systems\n"
        "task good_pick['a, 'b](a: view 'a i64, b: view 'b i64) -> view 'a i64 where 'b: 'a\n"
        "    send b\n"
        "finish\n";
    bool ok4 = run_m7_pipeline(good_outlives, &tc, &prog);
    if (!ok4) vss_type_diag_print_all(&tc.diags);
    assert(ok4);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 5. Undeclared lifetime 'z -> E0322 */
    const char *undecl_lt =
        "profile systems\n"
        "task bad_lt['a](x: view 'z i64) -> Empty\n"
        "    say *x\n"
        "finish\n";
    assert(!run_m7_pipeline(undecl_lt, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0322"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 6. 'static outlives any 'a -> VALID */
    const char *static_outlives =
        "profile systems\n"
        "task ret_static['a](s: view 'static i64, a: view 'a i64) -> view 'a i64\n"
        "    send s\n"
        "finish\n";
    bool ok6 = run_m7_pipeline(static_outlives, &tc, &prog);
    if (!ok6) vss_type_diag_print_all(&tc.diags);
    assert(ok6);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 7. Returning local borrow from 'static task -> E0320 */
    const char *bad_static_ret =
        "profile systems\n"
        "task leak_static() -> view 'static i64\n"
        "    make local_v: i64 = 7\n"
        "    send view local_v\n"
        "finish\n";
    assert(!run_m7_pipeline(bad_static_ret, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0320"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M7 Explicit lifetimes: 'a/'b call precision, where 'b: 'a (E0323), E0322, 'static\n");
}

static void test_dropck_and_struct_lifetimes(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* 1. Shape Wrapper['a] without custom Drop: NLL releases borrow after last use -> VALID */
    const char *wrapper_nll =
        "profile systems\n"
        "shape Wrapper['a]\n"
        "    field r: view 'a i64\n"
        "finish\n"
        "make x: i64 = 10\n"
        "make w: Wrapper = Wrapper { r: view x }\n"
        "say *w.r\n"
        "x = 20\n";
    bool ok1 = run_m7_pipeline(wrapper_nll, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 2. Shape Guard['a] WITH custom `task drop(mine: edit Self)`: dropck keeps borrow live -> E0314 */
    const char *guard_dropck =
        "profile systems\n"
        "shape Guard['a]\n"
        "    field r: view 'a i64\n"
        "    task drop(mine: edit Self)\n"
        "        say *mine.r\n"
        "    finish\n"
        "finish\n"
        "make x: i64 = 10\n"
        "make g: Guard = Guard { r: view x }\n"
        "x = 20\n";
    assert(!run_m7_pipeline(guard_dropck, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 3. Scope escape through shape Wrapper -> E0320 */
    const char *wrapper_escape =
        "profile systems\n"
        "shape Wrapper['a]\n"
        "    field r: view 'a i64\n"
        "finish\n"
        "make outer: i64 = 1\n"
        "make w: Wrapper = Wrapper { r: view outer }\n"
        "when yes\n"
        "    make inner: i64 = 99\n"
        "    w = Wrapper { r: view inner }\n"
        "finish\n";
    assert(!run_m7_pipeline(wrapper_escape, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0320"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 4. Function returning shape with lifetime parameter -> VALID */
    const char *wrapper_fn =
        "profile systems\n"
        "shape Wrapper['a]\n"
        "    field r: view 'a i64\n"
        "finish\n"
        "task wrap['a](v: view 'a i64) -> Wrapper['a]\n"
        "    send Wrapper { r: v }\n"
        "finish\n"
        "make x: i64 = 42\n"
        "make w: Wrapper = wrap(view x)\n"
        "say *w.r\n";
    bool ok4 = run_m7_pipeline(wrapper_fn, &tc, &prog);
    if (!ok4) vss_type_diag_print_all(&tc.diags);
    assert(ok4);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M7 Drop-check & shape['a]: trivial Wrapper NLL, Guard Drop E0314, escape E0320\n");
}

static void test_reborrowing_and_large_loan_bitset(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* 1. Reborrow edit -> view expires via NLL, allowing parent edit to resume -> VALID */
    const char *reborrow_ok =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: view i64 = view *r1\n"
        "say *r2\n"
        "*r1 = 25\n";
    bool ok1 = run_m7_pipeline(reborrow_ok, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 2. Parent mutation while reborrow r2 is still live -> E0314 */
    const char *reborrow_parent_mut =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: view i64 = view *r1\n"
        "*r1 = 25\n"
        "say *r2\n";
    assert(!run_m7_pipeline(reborrow_parent_mut, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 3. Owner mutation while transitive reborrow r2 is live (even though r1 is dead) -> E0314 */
    const char *reborrow_owner_mut =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: view i64 = view *r1\n"
        "x = 99\n"
        "say *r2\n";
    assert(!run_m7_pipeline(reborrow_owner_mut, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 4. Cannot take edit reborrow behind immutable view ref -> E0310 */
    const char *reborrow_bad_mut =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: view i64 = view x\n"
        "make r2: edit i64 = edit *r1\n"
        "*r2 = 5\n";
    assert(!run_m7_pipeline(reborrow_bad_mut, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0310"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 5. Dynamic bitset > 64 loans: 80 simultaneous borrows in one function */
    size_t cap = 8192;
    char *big = (char *)malloc(cap);
    size_t pos = 0;
    pos += (size_t)snprintf(big + pos, cap - pos, "profile systems\nmake x: i64 = 1\n");
    for (int i = 0; i < 80; i++) {
        pos += (size_t)snprintf(big + pos, cap - pos, "make b%d: view i64 = view x\n", i);
    }
    pos += (size_t)snprintf(big + pos, cap - pos, "x = 2\nsay *b79\n");
    assert(!run_m7_pipeline(big, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Valid after b0 and b79 are last-used before mutation */
    pos = 0;
    pos += (size_t)snprintf(big + pos, cap - pos, "profile systems\nmake x: i64 = 1\n");
    for (int i = 0; i < 80; i++) {
        pos += (size_t)snprintf(big + pos, cap - pos, "make b%d: view i64 = view x\n", i);
    }
    pos += (size_t)snprintf(big + pos, cap - pos, "say *b0 + *b79\nx = 2\n");
    bool ok5 = run_m7_pipeline(big, &tc, &prog);
    if (!ok5) vss_type_diag_print_all(&tc.diags);
    assert(ok5);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    free(big);

    printf("[PASS] M7 Reborrowing & >64 dynamic loan bitset: transitive provenance, E0310/E0314, 80-loan test\n");
}

static bool mir_fn_has_drop_before_goto_target(const VSS_MirFunction *fn, VSS_MirBlockId target_bb) {
    for (size_t b = 0; b < fn->block_count; b++) {
        const VSS_MirBasicBlock *bb = &fn->blocks[b];
        if (bb->terminator.kind == VSS_MIR_TERM_GOTO && bb->terminator.as.goto_term.target == target_bb) {
            for (size_t s = 0; s < bb->stmt_count; s++) {
                if (bb->stmts[s].kind == VSS_MIR_STMT_DROP) return true;
            }
        }
    }
    return false;
}

static void test_m7_1_soundness_remediation(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* 1. Phase 2: Move edit ref r1 -> r2, write *r1 -> E0301 */
    const char *moved_edit_write =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = r1\n"
        "*r1 = 20\n"
        "*r2 = 30\n";
    assert(!run_m7_pipeline(moved_edit_write, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 2. Move edit ref r1 -> r2, write *r2 -> VALID */
    const char *moved_edit_dst_ok =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = r1\n"
        "*r2 = 30\n";
    bool ok2 = run_m7_pipeline(moved_edit_dst_ok, &tc, &prog);
    if (!ok2) vss_type_diag_print_all(&tc.diags);
    assert(ok2);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 3. Multi-hop move r1 -> r2 -> r3, write *r2 -> E0301; write *r3 -> VALID */
    const char *multi_hop_bad =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = r1\n"
        "make r3: edit i64 = r2\n"
        "*r2 = 15\n"
        "*r3 = 40\n";
    assert(!run_m7_pipeline(multi_hop_bad, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 4. Branch-dependent move (maybe-moved) then *r1 = 20 -> E0301 */
    const char *maybe_moved_write =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make flag: Bool = yes\n"
        "make r1: edit i64 = edit x\n"
        "when flag\n"
        "    make r2: edit i64 = r1\n"
        "    *r2 = 25\n"
        "finish\n"
        "*r1 = 20\n";
    assert(!run_m7_pipeline(maybe_moved_write, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 5. Reassignment to moved reference r1 = edit y; *r1 = 50 -> VALID */
    const char *reinit_moved_ref =
        "profile systems\n"
        "make x: i64 = 10\n"
        "make y: i64 = 20\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = r1\n"
        "r1 = edit y\n"
        "*r1 = 50\n"
        "*r2 = 60\n";
    bool ok5 = run_m7_pipeline(reinit_moved_ref, &tc, &prog);
    if (!ok5) vss_type_diag_print_all(&tc.diags);
    assert(ok5);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 6. Phase 3: Direct MIR field-projected ref assignment (holder.r1 = view x; holder.r2 = view y; x = 2) -> E0314 */
    {
        VSS_TypeArena arena;
        vss_type_arena_init(&arena);
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, "");
        VSS_MirFunction *fn = vss_mir_function_new("proj_prov_test", arena.t_unit, 1, 1);
        VSS_MirLocalId x = vss_mir_add_local(fn, "x", arena.t_i64, true, true, false, 0, 1, 1);
        VSS_MirLocalId y = vss_mir_add_local(fn, "y", arena.t_i64, true, true, false, 0, 1, 1);
        VSS_MirLocalId h = vss_mir_add_local(fn, "h", arena.t_i64, true, true, false, 0, 2, 1);
        VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);

        VSS_MirStmt s1; memset(&s1, 0, sizeof(s1));
        s1.kind = VSS_MIR_STMT_ASSIGN; s1.line = 2; s1.col = 1;
        s1.as.assign.dest = vss_mir_place_local(h);
        vss_mir_place_add_field(&s1.as.assign.dest, "r1", 0);
        s1.as.assign.rvalue.kind = VSS_MIR_RVAL_REF;
        s1.as.assign.rvalue.as.ref.is_mut = false;
        s1.as.assign.rvalue.as.ref.place = vss_mir_place_local(x);
        vss_mir_block_append_stmt(&fn->blocks[bb], s1);

        VSS_MirStmt s2; memset(&s2, 0, sizeof(s2));
        s2.kind = VSS_MIR_STMT_ASSIGN; s2.line = 3; s2.col = 1;
        s2.as.assign.dest = vss_mir_place_local(h);
        vss_mir_place_add_field(&s2.as.assign.dest, "r2", 1);
        s2.as.assign.rvalue.kind = VSS_MIR_RVAL_REF;
        s2.as.assign.rvalue.as.ref.is_mut = false;
        s2.as.assign.rvalue.as.ref.place = vss_mir_place_local(y);
        vss_mir_block_append_stmt(&fn->blocks[bb], s2);

        VSS_MirStmt s3; memset(&s3, 0, sizeof(s3));
        s3.kind = VSS_MIR_STMT_ASSIGN; s3.line = 4; s3.col = 1;
        s3.as.assign.dest = vss_mir_place_local(x);
        s3.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
        s3.as.assign.rvalue.as.use = vss_mir_op_const_int(arena.t_i64, 99);
        vss_mir_block_append_stmt(&fn->blocks[bb], s3);

        VSS_MirStmt s4; memset(&s4, 0, sizeof(s4));
        s4.kind = VSS_MIR_STMT_ASSIGN; s4.line = 5; s4.col = 1;
        s4.as.assign.dest = vss_mir_place_local(y);
        s4.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
        s4.as.assign.rvalue.as.use = vss_mir_op_copy_or_move(vss_mir_place_local(h), arena.t_i64);
        vss_mir_block_append_stmt(&fn->blocks[bb], s4);

        VSS_MirTerminator rt; memset(&rt, 0, sizeof(rt));
        rt.kind = VSS_MIR_TERM_RETURN;
        vss_mir_block_set_terminator(&fn->blocks[bb], rt);

        assert(!vss_borrow_check_function(fn, &diags));
        assert(vss_type_diag_has_code(&diags, "E0314"));
        vss_mir_function_free(fn);
        vss_type_diag_free(&diags);
        vss_type_arena_free(&arena);
    }

    /* 7. Phase 4: leave & skip emit scope drops in MIR */
    const char *leave_skip_drops =
        "profile systems\n"
        "make i: i64 = 0\n"
        "during i below 4\n"
        "    make s1: Text = \"a\"\n"
        "    when i same_as 1\n"
        "        make s2: Text = \"b\"\n"
        "        i = i + 1\n"
        "        skip\n"
        "    finish\n"
        "    when i same_as 2\n"
        "        leave\n"
        "    finish\n"
        "    i = i + 1\n"
        "finish\n";
    bool ok7 = run_m7_pipeline(leave_skip_drops, &tc, &prog);
    if (!ok7) vss_type_diag_print_all(&tc.diags);
    assert(ok7);
    assert(prog.func_count >= 1);
    assert(mir_fn_has_drop_before_goto_target(prog.functions[0], 1)); /* skip -> header bb1 */
    assert(mir_fn_has_drop_before_goto_target(prog.functions[0], 3)); /* leave -> exit bb3 */
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* 8. Phase 5: view Text read via say *r -> VALID; multiple reads -> VALID; mut while borrowed -> E0314 */
    const char *view_text_ok =
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: view Text = view s\n"
        "say *r\n"
        "say *r\n";
    bool ok8 = run_m7_pipeline(view_text_ok, &tc, &prog);
    if (!ok8) vss_type_diag_print_all(&tc.diags);
    assert(ok8);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    const char *view_text_move_bad =
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: view Text = view s\n"
        "make t: Text = *r\n";
    assert(!run_m7_pipeline(view_text_move_bad, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0312"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M7.1 Soundness remediation: moved edit ref, proj provenance, leave/skip drops, view Text reads\n");
}

int main(void) {
    test_nll_early_expiration_and_cfg();
    test_explicit_lifetimes_and_outlives();
    test_dropck_and_struct_lifetimes();
    test_reborrowing_and_large_loan_bitset();
    test_m7_1_soundness_remediation();
    printf("\nAll M7 Lifetime Analysis, NLL, Explicit 'a, Drop-Check & M7.1 Remediation tests PASSED.\n");
    return 0;
}
