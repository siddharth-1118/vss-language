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

static bool run_m8_pipeline(const char *src, VSS_SysTypeChecker *tc, VSS_MirProgram *prog) {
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

static void expect_fail_code(const char *src, const char *code) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    bool ok = run_m8_pipeline(src, &tc, &prog);
    if (ok) {
        fprintf(stderr, "Expected failure (%s) but pipeline succeeded for:\n%s\n", code, src);
    }
    assert(!ok);
    if (!vss_type_diag_has_code(&tc.diags, code)) {
        vss_type_diag_print_all(&tc.diags);
        fprintf(stderr, "Expected diagnostic %s not found.\n", code);
        assert(false);
    }
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
}

static void expect_pass(const char *src) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    bool ok = run_m8_pipeline(src, &tc, &prog);
    if (!ok) {
        vss_type_diag_print_all(&tc.diags);
        assert(false);
    }
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
}

static void test_m8_ownership_and_drop_safety(void) {
    /* 1. Use after move */
    expect_fail_code(
        "profile systems\n"
        "make a: Text = \"hi\"\n"
        "make b: Text = a\n"
        "say a\n",
        "E0301");

    /* 2. Use after drop (direct MIR) & 3. Double-drop idempotency */
    {
        VSS_TypeArena arena;
        vss_type_arena_init(&arena);
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, "");
        VSS_MirFunction *fn = vss_mir_function_new("use_after_drop", arena.t_unit, 1, 1);
        VSS_MirLocalId x = vss_mir_add_local(fn, "x", arena.t_text, true, true, false, 0, 1, 1);
        VSS_MirLocalId y = vss_mir_add_local(fn, "y", arena.t_text, true, false, false, 0, 2, 1);
        VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);

        VSS_MirStmt d1; memset(&d1, 0, sizeof(d1));
        d1.kind = VSS_MIR_STMT_DROP; d1.line = 2; d1.col = 1;
        d1.as.drop.place = vss_mir_place_local(x);
        vss_mir_block_append_stmt(&fn->blocks[bb], d1);

        /* Second drop on already-dropped value is idempotent (no error, no double-drop) */
        vss_mir_block_append_stmt(&fn->blocks[bb], d1);

        /* Use after drop -> E0302 */
        VSS_MirStmt u; memset(&u, 0, sizeof(u));
        u.kind = VSS_MIR_STMT_ASSIGN; u.line = 3; u.col = 1;
        u.as.assign.dest = vss_mir_place_local(y);
        u.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
        u.as.assign.rvalue.as.use = vss_mir_op_copy_or_move(vss_mir_place_local(x), arena.t_text);
        vss_mir_block_append_stmt(&fn->blocks[bb], u);

        VSS_MirTerminator rt; memset(&rt, 0, sizeof(rt));
        rt.kind = VSS_MIR_TERM_RETURN;
        vss_mir_block_set_terminator(&fn->blocks[bb], rt);

        assert(!vss_ownership_analyze_function(fn, &diags));
        assert(vss_type_diag_has_code(&diags, "E0302"));
        vss_mir_function_free(fn);
        vss_type_diag_free(&diags);
        vss_type_arena_free(&arena);
    }

    /* 4. Uninitialized local read (direct MIR) -> E0302 */
    {
        VSS_TypeArena arena;
        vss_type_arena_init(&arena);
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, "");
        VSS_MirFunction *fn = vss_mir_function_new("uninit_read", arena.t_unit, 1, 1);
        VSS_MirLocalId x = vss_mir_add_local(fn, "x", arena.t_i64, true, false, false, 0, 1, 1);
        VSS_MirLocalId y = vss_mir_add_local(fn, "y", arena.t_i64, true, false, false, 0, 2, 1);
        VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);

        VSS_MirStmt s; memset(&s, 0, sizeof(s));
        s.kind = VSS_MIR_STMT_ASSIGN; s.line = 2; s.col = 1;
        s.as.assign.dest = vss_mir_place_local(y);
        s.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
        s.as.assign.rvalue.as.use = vss_mir_op_copy_or_move(vss_mir_place_local(x), arena.t_i64);
        vss_mir_block_append_stmt(&fn->blocks[bb], s);

        VSS_MirTerminator rt; memset(&rt, 0, sizeof(rt));
        rt.kind = VSS_MIR_TERM_RETURN;
        vss_mir_block_set_terminator(&fn->blocks[bb], rt);

        assert(!vss_ownership_analyze_function(fn, &diags));
        assert(vss_type_diag_has_code(&diags, "E0302"));
        vss_mir_function_free(fn);
        vss_type_diag_free(&diags);
        vss_type_arena_free(&arena);
    }

    /* 5. Branch-dependent & loop-dependent ownership */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"data\"\n"
        "when yes\n"
        "    make t: Text = s\n"
        "finish\n"
        "say s\n",
        "E0301");

    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"data\"\n"
        "make i: i64 = 0\n"
        "during i below 3\n"
        "    make t: Text = s\n"
        "    i = i + 1\n"
        "finish\n",
        "E0301");

    printf("[PASS] M8 Ownership & Drop Safety: use-after-move, use-after-drop, double-drop, uninit, branch/loop\n");
}

static void test_m8_reference_and_move_out_safety(void) {
    /* Moving non-Copy Text out of an edit reference -> E0316 */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: edit Text = edit s\n"
        "make t: Text = *r\n",
        "E0316");

    /* Moving non-Copy Text out of a view reference -> E0312 */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: view Text = view s\n"
        "make t: Text = *r\n",
        "E0312");

    /* Reading non-Copy Text through view or edit via say *r -> VALID */
    expect_pass(
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: edit Text = edit s\n"
        "say *r\n"
        "say *r\n");

    /* Writing through moved edit ref -> E0301 */
    expect_fail_code(
        "profile systems\n"
        "make x: i64 = 1\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = r1\n"
        "*r1 = 2\n"
        "*r2 = 3\n",
        "E0301");

    /* Reference alias propagation -> E0314 */
    expect_fail_code(
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: view i64 = view x\n"
        "make r2: view i64 = r1\n"
        "x = 20\n"
        "say *r2\n",
        "E0314");

    /* Local reference return & scope escape -> E0320 */
    expect_fail_code(
        "profile systems\n"
        "task leak() -> view i64\n"
        "    make x: i64 = 1\n"
        "    send view x\n"
        "finish\n",
        "E0320");

    printf("[PASS] M8 Reference Safety: E0316 move-out of edit ref, E0312 view, E0301, E0314, E0320\n");
}

static void test_m8_bounds_type_and_pipeline_safety(void) {
    /* Static constant out-of-bounds positive index -> E0215 */
    expect_fail_code(
        "profile systems\n"
        "make arr: [i64; 3] = [10, 20, 30]\n"
        "make v: i64 = arr item 3\n",
        "E0215");

    /* Static constant negative index -> E0215 */
    expect_fail_code(
        "profile systems\n"
        "make arr: [i64; 3] = [10, 20, 30]\n"
        "make v: i64 = arr item -1\n",
        "E0215");

    /* Static huge integer constant index -> E0215 */
    expect_fail_code(
        "profile systems\n"
        "make arr: [i64; 3] = [10, 20, 30]\n"
        "make v: i64 = arr item 9999999\n",
        "E0215");

    /* Valid in-bounds constant index -> PASS */
    expect_pass(
        "profile systems\n"
        "make arr: [i64; 3] = [10, 20, 30]\n"
        "make v: i64 = arr item 2\n"
        "say v\n");

    /* Invalid casts (ref to int, Text to int) -> E0204 */
    expect_fail_code(
        "profile systems\n"
        "make x: i64 = 1\n"
        "make r: view i64 = view x\n"
        "make n: i64 = r as i64\n",
        "E0204");

    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"123\"\n"
        "make n: i64 = s as i64\n",
        "E0204");

    /* Missing struct field in literal (partial init) -> E0210 */
    expect_fail_code(
        "profile systems\n"
        "shape Pair\n"
        "    field a: i64\n"
        "    field b: i64\n"
        "finish\n"
        "make p: Pair = Pair { a: 1 }\n",
        "E0210");

    /* Invalid field projection -> E0212 */
    expect_fail_code(
        "profile systems\n"
        "shape Pair\n"
        "    field a: i64\n"
        "finish\n"
        "make p: Pair = Pair { a: 1 }\n"
        "say p.missing\n",
        "E0212");

    /* Invalid MIR CFG caught by vss_mir_cfg_validate inside vss_borrow_check_function -> E0400 */
    {
        VSS_TypeArena arena;
        vss_type_arena_init(&arena);
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, "");
        VSS_MirFunction *fn = vss_mir_function_new("bad_cfg", arena.t_unit, 1, 1);
        vss_mir_add_local(fn, "x", arena.t_i64, false, false, false, 0, 1, 1);
        VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);
        /* Deliberately leave terminator as VSS_MIR_TERM_NONE */
        (void)bb;
        assert(!vss_borrow_check_function(fn, &diags));
        assert(vss_type_diag_has_code(&diags, "E0400"));
        vss_mir_function_free(fn);
        vss_type_diag_free(&diags);
        vss_type_arena_free(&arena);
    }

    printf("[PASS] M8 Bounds, Type & Pipeline Safety: E0215 OOB/neg, E0204 casts, E0210/E0212, E0400 CFG\n");
}

static void test_m8_phase7_and_adversarial_edge_cases(void) {
    /* 1. Mutating through valid edit ref & reading Copy through view/edit -> PASS */
    expect_pass(
        "profile systems\n"
        "make s: Text = \"hello\"\n"
        "make r: edit Text = edit s\n"
        "*r = \"world\"\n"
        "say *r\n");

    /* 2. Moving owned value & reinitialization after permitted move -> PASS */
    expect_pass(
        "profile systems\n"
        "make s: Text = \"first\"\n"
        "make t: Text = s\n"
        "s = \"second\"\n"
        "say t\n"
        "say s\n");

    /* 3. Moving non-Copy field from borrowed edit object (r.label and (*r).label) -> E0316 */
    expect_fail_code(
        "profile systems\n"
        "shape Box\n"
        "    field label: Text\n"
        "finish\n"
        "make b: Box = Box { label: \"hi\" }\n"
        "make r: edit Box = edit b\n"
        "make t: Text = r.label\n",
        "E0316");

    expect_fail_code(
        "profile systems\n"
        "shape Box\n"
        "    field label: Text\n"
        "finish\n"
        "make b: Box = Box { label: \"hi\" }\n"
        "make r: edit Box = edit b\n"
        "make t: Text = (*r).label\n",
        "E0316");

    /* 4. Moving non-Copy field from borrowed view object -> E0312 */
    expect_fail_code(
        "profile systems\n"
        "shape Box\n"
        "    field label: Text\n"
        "finish\n"
        "make b: Box = Box { label: \"hi\" }\n"
        "make r: view Box = view b\n"
        "make t: Text = r.label\n",
        "E0312");

    /* 5. Nested reference dereference move-out -> E0316 */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"nested\"\n"
        "make r: edit Text = edit s\n"
        "make rr: edit edit Text = edit r\n"
        "make t: Text = **rr\n",
        "E0316");

    /* 6. Invalid ownership transfer through function call (double move) -> E0301 */
    expect_fail_code(
        "profile systems\n"
        "task consume(v: Text)\n"
        "    say v\n"
        "finish\n"
        "make s: Text = \"once\"\n"
        "consume(s)\n"
        "consume(s)\n",
        "E0301");

    /* 7. Move while borrowed -> E0314 */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"pinned\"\n"
        "make r: view Text = view s\n"
        "make t: Text = s\n"
        "say *r\n",
        "E0314");

    /* 8. Mutable aliasing -> E0311 */
    expect_fail_code(
        "profile systems\n"
        "make x: i64 = 10\n"
        "make r1: edit i64 = edit x\n"
        "make r2: edit i64 = edit x\n"
        "*r1 = 20\n"
        "*r2 = 30\n",
        "E0311");

    /* 9. Nested scopes, early return, loop leave/skip cleanup -> PASS */
    expect_pass(
        "profile systems\n"
        "task check_loop(flag: Bool) -> i64\n"
        "    make i: i64 = 0\n"
        "    during i below 5\n"
        "        make msg: Text = \"iter\"\n"
        "        i = i + 1\n"
        "        when i same_as 2\n"
        "            skip\n"
        "        finish\n"
        "        when flag and i same_as 4\n"
        "            leave\n"
        "        finish\n"
        "        say msg\n"
        "    finish\n"
        "    when flag\n"
        "        send 1\n"
        "    finish\n"
        "    send 0\n"
        "finish\n");

    /* 10. Loop leave after move followed by use outside loop -> E0301 */
    expect_fail_code(
        "profile systems\n"
        "make s: Text = \"loop_own\"\n"
        "make i: i64 = 0\n"
        "during i below 3\n"
        "    make moved: Text = s\n"
        "    say moved\n"
        "    leave\n"
        "finish\n"
        "say s\n",
        "E0301");

    printf("[PASS] M8 Phase 7 & Adversarial Edge Cases: edit field move, nested deref, call double-move, aliasing, loop leave/skip\n");
}

int main(void) {
    test_m8_ownership_and_drop_safety();
    test_m8_reference_and_move_out_safety();
    test_m8_bounds_type_and_pipeline_safety();
    test_m8_phase7_and_adversarial_edge_cases();
    printf("\nAll M8 Memory Safety Verification tests PASSED.\n");
    return 0;
}
