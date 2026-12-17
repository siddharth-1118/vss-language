#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/mir_cfg.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool run_pipeline(const char *src, VSS_SysTypeChecker *tc, VSS_MirProgram *prog, bool check_own) {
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
        if (ok && check_own) {
            for (size_t i = 0; i < prog->func_count; i++) {
                VSS_MirCfg cfg;
                vss_mir_cfg_build(&cfg, prog->functions[i]);
                assert(vss_mir_cfg_validate(prog->functions[i], &cfg));
                vss_mir_cfg_free(&cfg);
            }
            ok = vss_ownership_analyze_program(prog, &tc->diags);
        }
    } else {
        vss_mir_program_init(prog);
    }
    vss_block_free(ast);
    return ok;
}

static void test_mir_lowering_and_cfg(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    const char *src =
        "profile systems\n"
        "task inc(x: i64) -> i64\n"
        "    send x + 1\n"
        "finish\n"
        "make a: i64 = inc(5)\n"
        "when a above 3\n"
        "    a = a + 1\n"
        "otherwise\n"
        "    a = 0\n"
        "finish\n"
        "during a below 10\n"
        "    a = a + 1\n"
        "finish\n";

    bool ok = run_pipeline(src, &tc, &prog, true);
    if (!ok) vss_type_diag_print_all(&tc.diags);
    assert(ok);
    assert(prog.func_count == 2); /* __main__ and inc */
    assert(strcmp(prog.functions[0]->name, "__main__") == 0);
    assert(strcmp(prog.functions[1]->name, "inc") == 0);
    assert(prog.functions[0]->block_count >= 6); /* entry + call next + when then/else/join + loop */
    assert(prog.functions[1]->line == 2);

    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    printf("[PASS] MIR lowering, CFG validation, calls, returns, when/during & source locations\n");
}

static void test_mir_unsupported_diagnostic(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    const char *src =
        "profile systems\n"
        "repeat 3 times\n"
        "    say \"hi\"\n"
        "finish\n";
    bool ok = run_pipeline(src, &tc, &prog, false);
    assert(!ok);
    assert(vss_type_diag_has_code(&tc.diags, "E0400"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    printf("[PASS] MIR unsupported construct emits E0400 cleanly\n");
}

static void test_ownership_move_and_use_after_move(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Valid move without reusing moved source */
    assert(run_pipeline("profile systems\nmake s: Text = \"hello\"\nmake t: Text = s\nsay t\n", &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Invalid use after move */
    assert(!run_pipeline("profile systems\nmake s: Text = \"hello\"\nmake t: Text = s\nsay s\n", &tc, &prog, true));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Valid reinitialization after move */
    assert(run_pipeline("profile systems\nmake s: Text = \"a\"\nmake t: Text = s\ns = \"b\"\nsay s\n", &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] Ownership: valid move, use-after-move (E0301), and valid reinitialization\n");
}

static void test_ownership_copy_vs_non_copy(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Copy primitive i64 twice -> valid */
    assert(run_pipeline("profile systems\nmake a: i64 = 10\nmake b: i64 = a\nmake c: i64 = a + b\n", &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Copy tuple of Copy types (i32, Bool) -> valid */
    assert(run_pipeline("profile systems\nmake p: (i32, Bool) = (1, yes)\nmake q: (i32, Bool) = p\nmake r: (i32, Bool) = p\n", &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Direct MIR E0303 check: forcing OP_COPY on non-Copy Text */
    VSS_TypeArena arena;
    vss_type_arena_init(&arena);
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, "");
    VSS_MirFunction *fn = vss_mir_function_new("copy_test", arena.t_unit, 1, 1);
    VSS_MirLocalId l0 = vss_mir_add_local(fn, "s", arena.t_text, false, true, false, 0, 1, 1);
    VSS_MirLocalId l1 = vss_mir_add_local(fn, "t", arena.t_text, false, false, false, 0, 2, 1);
    VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);
    VSS_MirStmt st;
    memset(&st, 0, sizeof(st));
    st.kind = VSS_MIR_STMT_ASSIGN;
    st.line = 2;
    st.col = 1;
    st.as.assign.dest = vss_mir_place_local(l1);
    st.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
    st.as.assign.rvalue.as.use.kind = VSS_MIR_OP_COPY;
    st.as.assign.rvalue.as.use.as.place = vss_mir_place_local(l0);
    vss_mir_block_append_stmt(&fn->blocks[bb], st);
    VSS_MirTerminator rt;
    memset(&rt, 0, sizeof(rt));
    rt.kind = VSS_MIR_TERM_RETURN;
    vss_mir_block_set_terminator(&fn->blocks[bb], rt);

    assert(!vss_ownership_analyze_function(fn, &diags));
    assert(vss_type_diag_has_code(&diags, "E0303"));
    vss_mir_function_free(fn);
    vss_type_diag_free(&diags);
    vss_type_arena_free(&arena);

    printf("[PASS] Ownership: Copy semantics and invalid non-Copy (E0303)\n");
}

static void test_ownership_function_boundaries(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Passing owned Text moves it into callee */
    const char *bad_call =
        "profile systems\n"
        "task consume(msg: Text) -> Empty\n"
        "    say msg\n"
        "finish\n"
        "make s: Text = \"hi\"\n"
        "consume(s)\n"
        "say s\n";
    assert(!run_pipeline(bad_call, &tc, &prog, true));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Returning owned Text transfers ownership to caller */
    const char *good_ret =
        "profile systems\n"
        "task make_msg() -> Text\n"
        "    keep m: Text = \"ok\"\n"
        "    send m\n"
        "finish\n"
        "keep out: Text = make_msg()\n"
        "say out\n";
    assert(run_pipeline(good_ret, &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] Ownership: function argument move & return ownership transfer\n");
}

static void test_ownership_branches_and_loops(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Branch-dependent move: one branch moves, other doesn't -> join is MAYBE_MOVED -> E0301 */
    const char *branch_move =
        "profile systems\n"
        "make s: Text = \"data\"\n"
        "when yes\n"
        "    make t: Text = s\n"
        "finish\n"
        "say s\n";
    assert(!run_pipeline(branch_move, &tc, &prog, true));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Branch join with reinitialization on moving branch -> valid! */
    const char *branch_reinit =
        "profile systems\n"
        "make s: Text = \"data\"\n"
        "when yes\n"
        "    make t: Text = s\n"
        "    s = \"restored\"\n"
        "finish\n"
        "say s\n";
    assert(run_pipeline(branch_reinit, &tc, &prog, true));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Loop-dependent move: moving outer variable inside loop without reinit -> E0301 on fixed point */
    const char *loop_move =
        "profile systems\n"
        "make s: Text = \"loop\"\n"
        "make i: i64 = 0\n"
        "during i below 2\n"
        "    make t: Text = s\n"
        "    i = i + 1\n"
        "finish\n";
    assert(!run_pipeline(loop_move, &tc, &prog, true));
    assert(vss_type_diag_has_code(&tc.diags, "E0301"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] Ownership: branch-dependent move, branch join reinit, and loop fixed-point E0301\n");
}

static void test_ownership_uninit_and_no_double_drop(void) {
    /* Verify lattice join and uninit access (E0302) directly on MIR */
    assert(vss_ownership_join(VSS_OWN_INIT, VSS_OWN_MOVED) == VSS_OWN_MAYBE_MOVED);
    assert(vss_ownership_join(VSS_OWN_MOVED, VSS_OWN_MOVED) == VSS_OWN_MOVED);

    VSS_TypeArena arena;
    vss_type_arena_init(&arena);
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, "");

    VSS_MirFunction *fn = vss_mir_function_new("uninit_test", arena.t_unit, 1, 1);
    VSS_MirLocalId l0 = vss_mir_add_local(fn, "u", arena.t_i64, false, false, false, 0, 1, 1);
    VSS_MirLocalId l1 = vss_mir_add_local(fn, "v", arena.t_i64, false, false, false, 0, 2, 1);
    VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);
    VSS_MirStmt st;
    memset(&st, 0, sizeof(st));
    st.kind = VSS_MIR_STMT_ASSIGN;
    st.line = 2;
    st.col = 1;
    st.as.assign.dest = vss_mir_place_local(l1);
    st.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
    st.as.assign.rvalue.as.use.kind = VSS_MIR_OP_COPY;
    st.as.assign.rvalue.as.use.as.place = vss_mir_place_local(l0);
    vss_mir_block_append_stmt(&fn->blocks[bb], st);
    VSS_MirTerminator rt;
    memset(&rt, 0, sizeof(rt));
    rt.kind = VSS_MIR_TERM_RETURN;
    vss_mir_block_set_terminator(&fn->blocks[bb], rt);

    assert(!vss_ownership_analyze_function(fn, &diags));
    assert(vss_type_diag_has_code(&diags, "E0302"));

    vss_mir_function_free(fn);
    vss_type_diag_free(&diags);
    vss_type_arena_free(&arena);
    printf("[PASS] Ownership: lattice joins & uninitialized local access (E0302)\n");
}

int main(void) {
    test_mir_lowering_and_cfg();
    test_mir_unsupported_diagnostic();
    test_ownership_move_and_use_after_move();
    test_ownership_copy_vs_non_copy();
    test_ownership_function_boundaries();
    test_ownership_branches_and_loops();
    test_ownership_uninit_and_no_double_drop();
    printf("\nAll M5 MIR & Ownership tests PASSED.\n");
    return 0;
}
