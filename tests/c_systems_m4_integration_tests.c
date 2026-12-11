#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"
#include "systems/type_env.h"

static bool parse_and_check(const char *src, VSS_SysTypeChecker *tc) {
    vss_sys_checker_init(tc, src);
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    bool ok = vss_sys_check_program(tc, ast);
    vss_block_free(ast);
    return ok;
}

static void test_m4_positive_source_pipeline(void) {
    VSS_SysTypeChecker tc;
    const char *src =
        "profile systems\n"
        "make count: i64 = 100\n"
        "make name: Text = \"VSS\"\n"
        "make active: Bool = yes\n"
        "make f1: f64 = 1.0\n"
        "make f2: f32 = 2.5\n"
        "make inf_i = 42\n"
        "make inf_f = 1.0\n"
        "make arr: [i32; 3] = [1, 2, 3]\n"
        "make pair: (i32, Bool) = (7, yes)\n"
        "make opt: Option[i64] = Some(10)\n"
        "make cast_v: i64 = (7 as i32) as i64\n"
        "task add_nums(a: i64, b: i64) -> i64\n"
        "    send a + b\n"
        "finish\n"
        "task sub_nums needs a: i32, b: i32 sends i32\n"
        "    send a - b\n"
        "finish\n"
        "make s1: i64 = add_nums(count, cast_v)\n"
        "make s2: i32 = sub_nums(10, 3)\n";
    bool ok = parse_and_check(src, &tc);
    if (!ok) vss_type_diag_print_all(&tc.diags);
    assert(ok);

    /* Verify 1.0 inferred as f64 and 42 inferred as i64 */
    const VSS_SysSymbol *s_inf_i = vss_type_env_lookup(&tc.env, "inf_i");
    const VSS_SysSymbol *s_inf_f = vss_type_env_lookup(&tc.env, "inf_f");
    assert(s_inf_i && vss_sys_type_equals(s_inf_i->type, tc.arena.t_i64));
    assert(s_inf_f && vss_sys_type_equals(s_inf_f->type, tc.arena.t_f64));

    vss_sys_checker_free(&tc);
    printf("[PASS] M4 Positive: primitives, 1.0 vs 1, inference, arrays, tuples, Option[T], casts, tasks\n");
}

static void test_m4_nested_generics_and_types(void) {
    VSS_SysTypeChecker tc;
    const char *src =
        "profile systems\n"
        "make nested: Option[Option[i32]] = Some(Some(5))\n"
        "task id_res(x: Result[Text, i32]) -> Result[Text, i32]\n"
        "    send x\n"
        "finish\n"
        "task use_slice(s: Slice[u8]) -> Empty\n"
        "    send empty\n"
        "finish\n";
    bool ok = parse_and_check(src, &tc);
    if (!ok) vss_type_diag_print_all(&tc.diags);
    assert(ok);
    vss_sys_checker_free(&tc);
    printf("[PASS] M4 Positive: nested generics, Result[T, E], Slice[u8]\n");
}

static void test_m4_negative_source_cases(void) {
    VSS_SysTypeChecker tc;

    /* 1. Invalid arithmetic: i32 + u32 and Text + i64 */
    assert(!parse_and_check("make a: i32 = 1\nmake b: u32 = 2\nmake c = a + b\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0203"));
    vss_sys_checker_free(&tc);

    assert(!parse_and_check("make c = \"hi\" + 1\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0203"));
    vss_sys_checker_free(&tc);

    /* 2. Assigning Text to i64 & int literal to f64 without float syntax */
    assert(!parse_and_check("make x: i64 = \"Text\"\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));
    vss_sys_checker_free(&tc);

    assert(!parse_and_check("make f: f64 = 1\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));
    vss_sys_checker_free(&tc);

    /* 3. Returning Bool from i64 function */
    assert(!parse_and_check("task f(a: i64) -> i64\n    send yes\nfinish\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0207"));
    vss_sys_checker_free(&tc);

    /* 4. Incorrect function argument type & arity */
    assert(!parse_and_check("task f(a: i64) -> i64\n    send a\nfinish\nmake r = f(\"bad\")\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0201"));
    vss_sys_checker_free(&tc);

    assert(!parse_and_check("task f(a: i64) -> i64\n    send a\nfinish\nmake r = f(1, 2)\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0206"));
    vss_sys_checker_free(&tc);

    /* 5. Incorrect generic arity */
    assert(!parse_and_check("make x: Option[i32, Bool] = Some(1)\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0245"));
    vss_sys_checker_free(&tc);

    /* 6. Invalid cast */
    assert(!parse_and_check("make x = \"hi\" as i64\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0204"));
    vss_sys_checker_free(&tc);

    /* 7. Undefined identifier */
    assert(!parse_and_check("make x = missing_var + 1\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0102"));
    vss_sys_checker_free(&tc);

    /* 8. Duplicate declaration */
    assert(!parse_and_check("make x: i32 = 1\nmake x: i32 = 2\n", &tc));
    assert(vss_type_diag_has_code(&tc.diags, "E0103"));
    vss_sys_checker_free(&tc);

    /* 9. Shadowing allowed in inner block */
    assert(parse_and_check("make x: i32 = 1\nwhen yes\n    make x: Text = \"ok\"\n    say x\nfinish\nmake y: i32 = x + 1\n", &tc));
    vss_sys_checker_free(&tc);

    printf("[PASS] M4 Negative: all diagnostic codes (E0102, E0103, E0201, E0203, E0204, E0206, E0207, E0245)\n");
}

static void test_m4_malformed_input_no_crash(void) {
    const char *malformed[] = {
        "make x: Option[ = 1\n",
        "task f(a: ) ->\n",
        "make t = (1, \n",
        "make c = 1 as\n"
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        VSS_Lexer lexer;
        vss_lexer_init(&lexer, malformed[i]);
        VSS_Parser parser;
        vss_parser_init(&parser, &lexer);
        VSS_Block ast = vss_parse_program(&parser);
        assert(parser.had_error);
        vss_block_free(ast);
    }
    printf("[PASS] M4 Malformed input: parser recovers without crashing or leaking\n");
}

int main(void) {
    test_m4_positive_source_pipeline();
    test_m4_nested_generics_and_types();
    test_m4_negative_source_cases();
    test_m4_malformed_input_no_crash();
    printf("\nAll M4 source-level integration tests PASSED.\n");
    return 0;
}
