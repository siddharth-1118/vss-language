#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/backend.h"
#include "systems/borrow.h"
#include "systems/layout.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool compile_m10_1_obj(const char *src, const char *obj_path, VSS_TypeDiagList *out_diags) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        vss_block_free(ast);
        return false;
    }

    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, src);
    VSS_MirProgram prog;
    vss_mir_program_init(&prog);

    bool ok = vss_sys_check_program(&tc, ast);
    if (ok) ok = vss_mir_lower_program(&tc, ast, &prog);
    if (ok) ok = vss_ownership_analyze_program(&prog, &tc.diags);
    if (ok) ok = vss_borrow_check_program(&prog, &tc.diags);
    if (ok) {
        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = obj_path;
        vss_backend_detect_host_target(&opts.target);
        opts.overwrite = true;
        ok = vss_backend_compile_program(&prog, &tc, &opts);
    }

    if (out_diags) {
        for (size_t i = 0; i < tc.diags.count; i++) {
            const VSS_TypeDiag *d = &tc.diags.items[i];
            vss_type_diag_emit(out_diags, d->code, d->line, 0, NULL, NULL, "%s", d->message);
        }
    }

    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    vss_block_free(ast);
    return ok;
}

static void test_layout_overflow_guards(void) {
    VSS_TargetConfig tgt;
    vss_backend_detect_host_target(&tgt);
    VSS_TypeArena arena;
    vss_type_arena_init(&arena);

    assert(vss_layout_align_up(SIZE_MAX - 2, 8) == SIZE_MAX);

    VSS_SysType *huge_arr = vss_sys_type_array(&arena, arena.t_u64, SIZE_MAX / 4);
    VSS_TypeLayout lay;
    assert(!vss_layout_compute(&tgt, huge_arr, &lay));

    vss_type_arena_free(&arena);
    printf("[PASS] M10.1 Layout Overflow Guards: align_up saturation & array mul overflow rejected\n");
}

static void test_m10_1_rejections_and_option_partial(void) {
    /* 1. Unsupported None / Result / Slice rejected cleanly */
    {
        const char *bad_none =
            "profile systems\n"
            "make x: Option[i64] = None\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_none);
        assert(!compile_m10_1_obj(bad_none, "m10_1_bad.obj", &diags));
        vss_type_diag_free(&diags);
    }
    {
        const char *bad_res =
            "profile systems\n"
            "task f(r: Result[i64, Text]) -> i64\n"
            "    send 0\n"
            "finish\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_res);
        assert(!compile_m10_1_obj(bad_res, "m10_1_bad2.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0701"));
        vss_type_diag_free(&diags);
    }
    /* 2. Static OOB index rejected (E0215) */
    {
        const char *bad_oob =
            "profile systems\n"
            "make a: [i64; 2] = [1, 2]\n"
            "make x: i64 = a item 5\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_oob);
        assert(!compile_m10_1_obj(bad_oob, "m10_1_bad3.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0215"));
        vss_type_diag_free(&diags);
    }
    /* 3. Partial move / edit move rejected (E0316 / E0301) */
    {
        const char *bad_pm =
            "profile systems\n"
            "shape P\n"
            "    field a: Text\n"
            "    field b: Text\n"
            "finish\n"
            "make p: P = P { a: \"x\", b: \"y\" }\n"
            "make x: Text = p.a\n"
            "make y: Text = p.a\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_pm);
        assert(!compile_m10_1_obj(bad_pm, "m10_1_bad4.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0304"));
        vss_type_diag_free(&diags);
    }
    printf("[PASS] M10.1 Rejections: None, Result (E0701), static OOB (E0215), partial move (E0304)\n");
}

static void test_emit_m10_1_module_and_stress(void) {
    const char *src =
        "profile systems\n"
        "shape PairText\n"
        "    field first: Text\n"
        "    field second: Text\n"
        "    field tag: i64\n"
        "finish\n"
        "task m10_1_text_empty() -> i64\n"
        "    make e: Text = \"\"\n"
        "    send 1\n"
        "finish\n"
        "task m10_1_text_ret(flag: bool) -> Text\n"
        "    when flag\n"
        "        send \"ret_true\"\n"
        "    finish\n"
        "    send \"ret_false\"\n"
        "finish\n"
        "task m10_1_agg_multi_text() -> i64\n"
        "    make tup: (Text, Text, Text) = (\"t0\", \"t1\", \"t2\")\n"
        "    make arr: [Text; 3] = [\"a0\", \"a1\", \"a2\"]\n"
        "    make p: PairText = PairText { tag: 9, second: \"s2\", first: \"s1\" }\n"
        "    send p.tag\n"
        "finish\n"
        "task m10_1_call_chain() -> i64\n"
        "    make kept: Text = \"caller_kept\"\n"
        "    make sub: Text = m10_1_text_ret(yes)\n"
        "    send 42\n"
        "finish\n"
        "task m10_1_branch_and_loop(n: i64) -> i64\n"
        "    make i: i64 = 0\n"
        "    during i below n\n"
        "        make loop_txt: Text = \"loop_item\"\n"
        "        when i same_as 3\n"
        "            make mv: Text = loop_txt\n"
        "        finish\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send i\n"
        "finish\n"
        "task m10_1_abi_multi_agg(a: PairText, b: (Text, i64)) -> PairText\n"
        "    send a\n"
        "finish\n"
        "task m10_1_array_oob(idx: i64) -> i64\n"
        "    make t: [Text; 2] = [\"x\", \"y\"]\n"
        "    make arr: [(i64, i64); 2] = [(10, 20), (30, 40)]\n"
        "    make v: (i64, i64) = arr item idx\n"
        "    send 1\n"
        "finish\n";

    char *big_lit = (char *)malloc(8193);
    assert(big_lit != NULL);
    memset(big_lit, 'M', 8192);
    big_lit[8192] = '\0';

    size_t cap = strlen(src) + 8400;
    char *full_src = (char *)malloc(cap);
    assert(full_src != NULL);
    snprintf(full_src, cap,
        "%s"
        "task m10_1_text_large() -> i64\n"
        "    make lg: Text = \"%s\"\n"
        "    send 8192\n"
        "finish\n",
        src, big_lit);
    free(big_lit);

    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, full_src);
    bool ok = compile_m10_1_obj(full_src, "m10_1_suite.obj", &diags);
    if (!ok) vss_type_diag_print_all(&diags);
    assert(ok);
    vss_type_diag_free(&diags);

    for (int iter = 0; iter < 10; iter++) {
        VSS_TypeDiagList sd;
        vss_type_diag_init(&sd, src);
        assert(compile_m10_1_obj(src, "m10_1_stress.obj", &sd));
        vss_type_diag_free(&sd);
    }
    remove("m10_1_stress.obj");
    free(full_src);
    printf("[PASS] M10.1 Module emitted to m10_1_suite.obj + 10x repeated compile stress\n");
}

int main(void) {
    assert(vss_backend_init());
    test_layout_overflow_guards();
    test_m10_1_rejections_and_option_partial();
    test_emit_m10_1_module_and_stress();
    vss_backend_shutdown();
    printf("\nAll M10.1 Audit C tests PASSED.\n");
    return 0;
}
