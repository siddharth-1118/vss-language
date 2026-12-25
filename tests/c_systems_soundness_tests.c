#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/borrow.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool run_frontend_pipeline(const char *src, VSS_SysTypeChecker *tc, VSS_MirProgram *prog) {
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

static void assert_fails_with(const char *src, const char *code, const char *label) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    bool ok = run_frontend_pipeline(src, &tc, &prog);
    if (ok || !vss_type_diag_has_code(&tc.diags, code)) {
        fprintf(stderr, "FAIL (%s): expected failure %s, got ok=%d\n", label, code, ok);
        vss_type_diag_print_all(&tc.diags);
        assert(false);
    }
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
}

static void assert_passes(const char *src, const char *label) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;
    bool ok = run_frontend_pipeline(src, &tc, &prog);
    if (!ok) {
        fprintf(stderr, "FAIL (%s): expected pass\n", label);
        vss_type_diag_print_all(&tc.diags);
        assert(false);
    }
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
}

static void test_return_path_exhaustiveness(void) {
    assert_fails_with(
        "profile systems\n"
        "task missing_otherwise(flag: Bool) -> i64\n"
        "    when flag\n"
        "        send 1\n"
        "    finish\n"
        "finish\n",
        "E0207",
        "when without otherwise");

    assert_fails_with(
        "profile systems\n"
        "task partial_otherwise(flag: Bool) -> i64\n"
        "    when flag\n"
        "        send 1\n"
        "    otherwise\n"
        "        say \"no send\"\n"
        "    finish\n"
        "finish\n",
        "E0207",
        "when with non-returning otherwise");

    assert_passes(
        "profile systems\n"
        "task complete_when(flag: Bool) -> i64\n"
        "    when flag\n"
        "        send 1\n"
        "    otherwise\n"
        "        send 2\n"
        "    finish\n"
        "finish\n",
        "exhaustive when/otherwise");

    printf("[PASS] Return-path exhaustiveness (when/otherwise E0207)\n");
}

static void test_set_field_and_set_item_checks(void) {
    assert_fails_with(
        "profile systems\n"
        "shape Box\n"
        "    field x: i64\n"
        "finish\n"
        "keep b: Box = Box { x: 1 }\n"
        "b.x = 2\n",
        "E0101",
        "immutable keep field mutation");

    assert_fails_with(
        "profile systems\n"
        "shape Box\n"
        "    field x: i64\n"
        "finish\n"
        "make b: Box = Box { x: 1 }\n"
        "keep r: view Box = view b\n"
        "r.x = 2\n",
        "E0312",
        "view reference field mutation");

    assert_fails_with(
        "profile systems\n"
        "shape Box\n"
        "    field x: i64\n"
        "finish\n"
        "make b: Box = Box { x: 1 }\n"
        "b.missing = 2\n",
        "E0212",
        "unknown field assignment");

    assert_fails_with(
        "profile systems\n"
        "shape Box\n"
        "    field x: i64\n"
        "finish\n"
        "make b: Box = Box { x: 1 }\n"
        "b.x = \"wrong\"\n",
        "E0201",
        "field assignment type mismatch");

    assert_fails_with(
        "profile systems\n"
        "keep arr: [i64; 2] = [1, 2]\n"
        "arr item 0 = 9\n",
        "E0101",
        "immutable keep array element mutation");

    assert_fails_with(
        "profile systems\n"
        "make arr: [i64; 2] = [1, 2]\n"
        "keep r: view [i64; 2] = view arr\n"
        "r item 0 = 9\n",
        "E0312",
        "view reference array element mutation");

    assert_fails_with(
        "profile systems\n"
        "make arr: [i64; 2] = [1, 2]\n"
        "arr item 5 = 9\n",
        "E0215",
        "static out-of-bounds array element mutation");

    assert_fails_with(
        "profile systems\n"
        "make arr: [i64; 2] = [1, 2]\n"
        "arr item 0 = \"bad\"\n",
        "E0201",
        "array element assignment type mismatch");

    assert_fails_with(
        "profile systems\n"
        "shape Box\n"
        "    field label: Text\n"
        "finish\n"
        "make b: Box = Box { label: \"hi\" }\n"
        "keep r: view Text = view b.label\n"
        "b.label = \"new\"\n"
        "say *r\n",
        "E0315",
        "overwrite borrowed field rejected by borrow checker");

    assert_passes(
        "profile systems\n"
        "shape Box\n"
        "    field label: Text\n"
        "    field count: i32\n"
        "finish\n"
        "task bump(r: edit Box) -> Empty\n"
        "    r.count = r.count + 1\n"
        "    r.label = \"bumped\"\n"
        "finish\n"
        "make b: Box = Box { label: \"init\", count: 0 }\n"
        "bump(edit b)\n",
        "mutable edit reference field mutation");

    printf("[PASS] SET_FIELD / SET_ITEM mutability, bounds, type, and borrow checks\n");
}

static void test_reassignment_and_inference_soundness(void) {
    assert_fails_with(
        "profile systems\n"
        "make m: Mutex[Bool] = mutex_new(yes)\n"
        "make bad: Bool = mutex_add(view m, no)\n",
        "E0203",
        "mutex_add on non-numeric Mutex[Bool]");

    assert_passes(
        "profile systems\n"
        "task echo(t: Text) -> Text\n"
        "    send t\n"
        "finish\n"
        "make s: Text = \"first\"\n"
        "s = echo(s)\n"
        "say s\n",
        "self-reassignment x = echo(x)");

    assert_passes(
        "profile systems\n"
        "shape Pair\n"
        "    field x: i32\n"
        "    field y: f32\n"
        "finish\n"
        "make p = Pair { x: 4, y: 1.5 }\n"
        "when p.x below 10\n"
        "    say p.x + 1\n"
        "finish\n"
        "make arr = [1, 2, 3]\n"
        "make first = arr item 0\n"
        "when first below 5\n"
        "    say first\n"
        "finish\n",
        "unannotated aggregate inference and narrow comparisons");

    printf("[PASS] Self-reassignment, mutex_add numeric guard, and MIR expr_type/op_hint\n");
}

int main(void) {
    test_return_path_exhaustiveness();
    test_set_field_and_set_item_checks();
    test_reassignment_and_inference_soundness();
    printf("\nAll Systems soundness C tests PASSED.\n");
    return 0;
}
