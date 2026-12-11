#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"
#include "systems/type_env.h"

static bool check_source(const char *src, VSS_SysTypeChecker *out_tc) {
    vss_sys_checker_init(out_tc, src);
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    bool ok = vss_sys_check_program(out_tc, ast);
    vss_block_free(ast);
    return ok;
}

static void test_1_valid_primitives(void) {
    VSS_SysTypeChecker tc;
    const char *src =
        "make a: i8 becomes 1\n"
        "make b: i16 becomes 2\n"
        "make c: i32 becomes 3\n"
        "make d: i64 becomes 4\n"
        "make e: u8 becomes 5\n"
        "make f: u16 becomes 6\n"
        "make g: u32 becomes 7\n"
        "make h: u64 becomes 8\n"
        "make x: f32 becomes 1.5\n"
        "make y: f64 becomes 2.5\n"
        "keep flag: Bool becomes yes\n"
        "keep msg: Text becomes \"hello\"\n";
    bool ok = check_source(src, &tc);
    if (!ok) vss_type_diag_print_all(&tc.diags);
    assert(ok);
    vss_sys_checker_free(&tc);
    printf("[PASS] 1. Valid primitive types\n");
}

static void test_2_valid_expressions(void) {
    VSS_SysTypeChecker tc;
    const char *src =
        "make x: i32 becomes 10 + 20 * 3\n"
        "keep cond: Bool becomes (x above 10) and (not no)\n"
        "when cond\n"
        "    say x\n"
        "finish\n"
        "keep arr becomes [1, 2, 3]\n"
        "keep elem: i64 becomes arr item 0\n";
    bool ok = check_source(src, &tc);
    if (!ok) vss_type_diag_print_all(&tc.diags);
    assert(ok);
    vss_sys_checker_free(&tc);
    printf("[PASS] 2. Valid expressions\n");
}

static void test_3_valid_functions(void) {
    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, "");

    VSS_SysType *params[2] = {tc.arena.t_i32, tc.arena.t_i32};
    VSS_SysType *fn_t = vss_sys_type_fn(&tc.arena, params, 2, tc.arena.t_i32);
    assert(vss_type_env_define(&tc.env, "add_i32", VSS_SYM_FN, fn_t, false, 1, 1));

    VSS_SysType *args[2] = {tc.arena.t_int_lit, tc.arena.t_i32};
    VSS_SysType *ret = vss_sys_check_call_types(&tc, "add_i32", fn_t, args, 2, 2, 1);
    assert(vss_sys_type_equals(ret, tc.arena.t_i32));
    assert(!vss_type_diag_has_errors(&tc.diags));

    vss_sys_checker_free(&tc);
    printf("[PASS] 3. Valid function call checking\n");
}

static void test_4_valid_local_inference(void) {
    VSS_SysTypeChecker tc;
    const char *src =
        "make count = 10\n"
        "make enabled = yes\n"
        "make message = \"Hello\"\n"
        "make ratio = 3.14\n";
    assert(check_source(src, &tc));

    const VSS_SysSymbol *s_count = vss_type_env_lookup(&tc.env, "count");
    const VSS_SysSymbol *s_enabled = vss_type_env_lookup(&tc.env, "enabled");
    const VSS_SysSymbol *s_msg = vss_type_env_lookup(&tc.env, "message");
    const VSS_SysSymbol *s_ratio = vss_type_env_lookup(&tc.env, "ratio");

    assert(s_count && vss_sys_type_equals(s_count->type, tc.arena.t_i64));
    assert(s_enabled && vss_sys_type_equals(s_enabled->type, tc.arena.t_bool));
    assert(s_msg && vss_sys_type_equals(s_msg->type, tc.arena.t_text));
    assert(s_ratio && vss_sys_type_equals(s_ratio->type, tc.arena.t_f64));

    vss_sys_checker_free(&tc);
    printf("[PASS] 4. Valid local inference (i64, Bool, Text, f64)\n");
}

static void test_5_invalid_assignments(void) {
    VSS_SysTypeChecker tc;
    assert(!check_source("keep k: i32 becomes 5\nk becomes 6\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0101"));
    vss_sys_checker_free(&tc);

    assert(!check_source("undeclared becomes 10\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0102"));
    vss_sys_checker_free(&tc);

    assert(!check_source("make x: i32 becomes 1\nx becomes \"bad\"\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));
    vss_sys_checker_free(&tc);

    printf("[PASS] 5. Invalid assignments rejected (E0101, E0102, E0201)\n");
}

static void test_6_invalid_function_calls(void) {
    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, "");

    VSS_SysType *params[2] = {tc.arena.t_i32, tc.arena.t_bool};
    VSS_SysType *fn_t = vss_sys_type_fn(&tc.arena, params, 2, tc.arena.t_unit);

    /* Wrong arity */
    VSS_SysType *one_arg[1] = {tc.arena.t_i32};
    VSS_SysType *r1 = vss_sys_check_call_types(&tc, "f", fn_t, one_arg, 1, 1, 1);
    assert(r1->kind == VSS_SYS_TYPE_ERROR);
    assert(vss_type_diag_has_code(&tc.diags, "E0206"));

    /* Wrong arg type */
    VSS_SysType *bad_args[2] = {tc.arena.t_i32, tc.arena.t_text};
    VSS_SysType *r2 = vss_sys_check_call_types(&tc, "f", fn_t, bad_args, 2, 2, 1);
    assert(r2->kind == VSS_SYS_TYPE_ERROR);
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));

    /* Non-callable */
    VSS_SysType *r3 = vss_sys_check_call_types(&tc, "n", tc.arena.t_i64, one_arg, 1, 3, 1);
    assert(r3->kind == VSS_SYS_TYPE_ERROR);
    assert(vss_type_diag_has_code(&tc.diags, "E0206"));

    vss_sys_checker_free(&tc);
    printf("[PASS] 6. Invalid function calls rejected (E0206, E0201)\n");
}

static void test_7_invalid_return_types(void) {
    VSS_SysTypeChecker tc;
    const char *src = "send \"wrong\"\n";
    vss_sys_checker_init(&tc, src);
    tc.current_return_type = tc.arena.t_i32;

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(!vss_sys_check_program(&tc, ast));
    assert(vss_type_diag_has_code(&tc.diags, "E0207"));

    vss_block_free(ast);
    vss_sys_checker_free(&tc);
    printf("[PASS] 7. Invalid return type rejected (E0207)\n");
}

static void test_8_invalid_operators(void) {
    VSS_SysTypeChecker tc;
    assert(!check_source("make s becomes \"hi\" + 5\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0203"));
    vss_sys_checker_free(&tc);

    assert(!check_source("make b becomes not 5\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0203"));
    vss_sys_checker_free(&tc);

    assert(!check_source("make a: i32 becomes 1\nmake b: u32 becomes 2\nmake c becomes a + b\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0203"));
    vss_sys_checker_free(&tc);

    assert(!check_source("when 1\n    say \"no\"\nfinish\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));
    vss_sys_checker_free(&tc);

    printf("[PASS] 8. Invalid operators & conditions rejected (E0203, E0201)\n");
}

static void test_9_casts(void) {
    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, "");

    assert(vss_sys_type_equals(vss_sys_check_cast(&tc, tc.arena.t_i32, tc.arena.t_i64, 1, 1), tc.arena.t_i64));
    assert(vss_sys_type_equals(vss_sys_check_cast(&tc, tc.arena.t_f64, tc.arena.t_i32, 2, 1), tc.arena.t_i32));
    assert(!vss_type_diag_has_errors(&tc.diags));

    VSS_SysType *bad = vss_sys_check_cast(&tc, tc.arena.t_text, tc.arena.t_i64, 3, 1);
    assert(bad->kind == VSS_SYS_TYPE_ERROR);
    assert(vss_type_diag_has_code(&tc.diags, "E0204"));

    vss_sys_checker_free(&tc);
    printf("[PASS] 9. Valid and invalid casts (E0204)\n");
}

static void test_10_scopes_and_shadowing(void) {
    VSS_SysTypeChecker tc;
    /* Duplicate in same scope */
    assert(!check_source("make x: i32 becomes 1\nmake x: i32 becomes 2\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0103"));
    vss_sys_checker_free(&tc);

    /* Shadowing in inner block allowed */
    const char *shadow_src =
        "make x: i32 becomes 1\n"
        "when yes\n"
        "    make x: Text becomes \"inner\"\n"
        "    say x\n"
        "finish\n"
        "make y: i32 becomes x + 1\n";
    assert(check_source(shadow_src, &tc));
    vss_sys_checker_free(&tc);

    /* Independent context isolation */
    VSS_SysTypeChecker tc_a, tc_b;
    assert(check_source("make isolated: i32 becomes 7\n", &tc_a));
    assert(!check_source("say isolated\n", &tc_b));
    assert(vss_type_diag_has_code(&tc_b.diags, "E0102"));
    vss_sys_checker_free(&tc_a);
    vss_sys_checker_free(&tc_b);

    printf("[PASS] 10. Scopes, shadowing, duplicate & isolation tests\n");
}

static void test_11_generics_and_composites(void) {
    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, "");

    VSS_SysType *opt_i32 = vss_sys_resolve_type_name(&tc, "Option[i32]", 1, 1);
    VSS_SysType *opt_i32_2 = vss_sys_type_option(&tc.arena, tc.arena.t_i32);
    assert(vss_sys_type_equals(opt_i32, opt_i32_2));

    VSS_SysType *res_t = vss_sys_resolve_type_name(&tc, "Result[Text, i32]", 2, 1);
    VSS_SysType *res_t2 = vss_sys_type_result(&tc.arena, tc.arena.t_text, tc.arena.t_i32);
    assert(vss_sys_type_equals(res_t, res_t2));

    VSS_SysType *sl = vss_sys_resolve_type_name(&tc, "Slice[u8]", 3, 1);
    assert(sl->kind == VSS_SYS_TYPE_SLICE && sl->as.slice.elem == tc.arena.t_u8);

    VSS_SysType *arr = vss_sys_resolve_type_name(&tc, "[i32; 4]", 4, 1);
    assert(arr->kind == VSS_SYS_TYPE_ARRAY && arr->as.array.len == 4 && arr->as.array.elem == tc.arena.t_i32);

    VSS_SysType *tup = vss_sys_resolve_type_name(&tc, "(i32, Bool)", 5, 1);
    assert(tup->kind == VSS_SYS_TYPE_TUPLE && tup->as.tuple.count == 2);

    /* Generic substitution */
    VSS_SysType *t_param = vss_sys_type_generic_param(&tc.arena, "T", 0);
    VSS_SysType *opt_param = vss_sys_type_option(&tc.arena, t_param);
    VSS_SysType *sub_args[1] = {tc.arena.t_i32};
    VSS_SysType *sub_res = vss_sys_type_substitute(&tc.arena, opt_param, sub_args, 1);
    assert(vss_sys_type_equals(sub_res, opt_i32));

    /* Wrong generic arity */
    VSS_SysType *bad_opt = vss_sys_resolve_type_name(&tc, "Option[i32, Bool]", 6, 1);
    assert(bad_opt->kind == VSS_SYS_TYPE_ERROR);
    assert(vss_type_diag_has_code(&tc.diags, "E0245"));

    vss_sys_checker_free(&tc);
    printf("[PASS] 11. Generic type representation, substitution & arity checks\n");
}

static void test_12_profile_detection_and_shapes(void) {
    assert(vss_sys_source_has_systems_profile("profile systems\nmake x = 1\n"));
    assert(vss_sys_source_has_systems_profile("note header\n\nprofile systems\n"));
    assert(!vss_sys_source_has_systems_profile("make x becomes 1\n"));
    assert(!vss_sys_source_has_systems_profile("profile standard\n"));

    VSS_SysTypeChecker tc;
    const char *shape_src =
        "shape Point\n"
        "    field x: f64\n"
        "    field y: f64\n"
        "finish\n"
        "keep p becomes Point { x: 1.5, y: 2.5 }\n"
        "keep px: f64 becomes p.x\n";
    assert(check_source(shape_src, &tc));
    vss_sys_checker_free(&tc);

    printf("[PASS] 12. Profile detection & shape field checking\n");
}

int main(void) {
    test_1_valid_primitives();
    test_2_valid_expressions();
    test_3_valid_functions();
    test_4_valid_local_inference();
    test_5_invalid_assignments();
    test_6_invalid_function_calls();
    test_7_invalid_return_types();
    test_8_invalid_operators();
    test_9_casts();
    test_10_scopes_and_shadowing();
    test_11_generics_and_composites();
    test_12_profile_detection_and_shapes();
    printf("\nAll 12 M3 Systems Type System test suites PASSED.\n");
    return 0;
}
