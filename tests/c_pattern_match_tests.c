#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "common.h"
#include "ast.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "compiler.h"
#include "vm.h"
#include "interpreter.h"

static bool run_vm_source(const char *src, VSS_Env *env) {
    VSS_Lexer lex;
    vss_lexer_init(&lex, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lex);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        vss_block_free(ast);
        return false;
    }
    if (!vss_semantic_analyze(ast)) {
        vss_block_free(ast);
        return false;
    }
    VSS_ObjFunction *fn = vss_compile_program(ast);
    vss_block_free(ast);
    if (!fn) return false;
    bool ok = vss_vm_run(fn, env);
    vss_function_release(fn);
    return ok;
}

static bool parse_fails(const char *src) {
    VSS_Lexer lex;
    vss_lexer_init(&lex, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lex);
    VSS_Block ast = vss_parse_program(&parser);
    bool had_err = parser.had_error;
    vss_block_free(ast);
    return had_err;
}

static void test_vm_structural_patterns(void) {
    const char *src =
        "make res becomes \"\"\n"
        "make data becomes [10, 20, 30, 40]\n"
        "match data\n"
        "    case [a, gather mid, b] when a above 5 -> res becomes \"ok:\" + a + \":\" + (size of mid) + \":\" + b\n"
        "    otherwise -> res becomes \"fail\"\n"
        "finish\n"
        "make ev becomes map [\"kind\": \"msg\", \"meta\": map [\"v\": 2]]\n"
        "make tag becomes \"\"\n"
        "match ev\n"
        "    case map [\"kind\": \"msg\", \"meta\": map [\"v\": 1 through 5]] -> tag becomes \"v_ok\"\n"
        "    otherwise -> tag becomes \"v_bad\"\n"
        "finish\n";

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    assert(run_vm_source(src, env));

    VSS_Value v_res, v_tag;
    assert(vss_env_get(env, "res", &v_res));
    assert(v_res.type == VSS_VAL_STRING && strcmp(v_res.as.string->chars, "ok:10:2:40") == 0);
    vss_value_release(v_res);

    assert(vss_env_get(env, "tag", &v_tag));
    assert(v_tag.type == VSS_VAL_STRING && strcmp(v_tag.as.string->chars, "v_ok") == 0);
    vss_value_release(v_tag);

    vss_env_release(env);
    printf("PASS: test_vm_structural_patterns\n");
}

static void test_interpreter_structural_patterns(void) {
    const char *src =
        "make out becomes \"\"\n"
        "make num_out becomes 0\n"
        "match [\"ok\", 42]\n"
        "    case [\"err\", msg], [\"warn\", msg] -> out becomes msg\n"
        "    case [\"ok\", n: number] when n same_as 42\n"
        "        out becomes \"OK\"\n"
        "        num_out becomes n\n"
        "    otherwise -> out becomes \"NONE\"\n"
        "finish\n"
        "make r_out becomes \"\"\n"
        "match 15\n"
        "    case 1 to 10 -> r_out becomes \"low\"\n"
        "    case 10 through 20 -> r_out becomes \"mid\"\n"
        "    otherwise -> r_out becomes \"high\"\n"
        "finish\n";

    VSS_Lexer lex;
    vss_lexer_init(&lex, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lex);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(vss_semantic_analyze(ast));

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    VSS_FlowResult flow = vss_interpret(ast, env);
    assert(flow.type == VSS_FLOW_NORMAL);
    vss_value_release(flow.value);

    VSS_Value v_out, v_num, v_r;
    assert(vss_env_get(env, "out", &v_out));
    assert(v_out.type == VSS_VAL_STRING && strcmp(v_out.as.string->chars, "OK") == 0);
    vss_value_release(v_out);

    assert(vss_env_get(env, "num_out", &v_num));
    assert(v_num.type == VSS_VAL_NUMBER && v_num.as.number == 42.0);
    vss_value_release(v_num);

    assert(vss_env_get(env, "r_out", &v_r));
    assert(v_r.type == VSS_VAL_STRING && strcmp(v_r.as.string->chars, "mid") == 0);
    vss_value_release(v_r);

    vss_env_release(env);
    vss_block_free(ast);
    printf("PASS: test_interpreter_structural_patterns\n");
}

static void test_pattern_validation_errors(void) {
    /* Duplicate variable in same pattern */
    assert(parse_fails("match [1, 2]\n    case [x, x] -> say x\nfinish\n"));
    /* Mismatched variables across OR-pattern alternatives */
    assert(parse_fails("match [1, 2]\n    case [\"a\", x], [\"b\"] -> say \"bad\"\nfinish\n"));
    /* Multiple gather clauses in one list pattern */
    assert(parse_fails("match [1, 2]\n    case [gather a, gather b] -> say a\nfinish\n"));
    printf("PASS: test_pattern_validation_errors\n");
}

int main(void) {
    test_vm_structural_patterns();
    test_interpreter_structural_patterns();
    test_pattern_validation_errors();
    printf("ALL C PATTERN MATCH TESTS PASSED!\n");
    return 0;
}
