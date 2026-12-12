#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "common.h"
#include "value.h"
#include "object.h"
#include "env.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "compiler.h"
#include "vm.h"
#include "interpreter.h"
#include "explorer.h"

static void test_generator_iteration_and_lifecycle_vm(void) {
    const char *src =
        "coroutine task gen_vals needs n\n"
        "    make i becomes 0\n"
        "    during i below n\n"
        "        yield i\n"
        "        i becomes i + 1\n"
        "    finish\n"
        "    send n * 10\n"
        "finish\n"
        "make g becomes gen_vals(4)\n"
        "make sum becomes 0\n"
        "repeat each v in g\n"
        "    when v same_as 1\n"
        "        skip\n"
        "    finish\n"
        "    sum becomes sum + v\n"
        "finish\n"
        "make done_flag becomes g.is_done()\n"
        "make res_val becomes g.result()\n"
        "make safe_next becomes g.next()\n"
        "make comp becomes [x * 2 each x in gen_vals(3)]\n";

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(vss_semantic_analyze(ast));

    VSS_ObjFunction *fn = vss_compile_program(ast);
    vss_block_free(ast);
    assert(fn != NULL);

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    assert(vss_vm_run(fn, env));

    VSS_Value v = vss_value_new_empty();
    assert(vss_env_get(env, "sum", &v));
    assert(v.type == VSS_VAL_NUMBER && v.as.number == 5.0); /* 0 + 2 + 3 */
    vss_value_release(v);

    assert(vss_env_get(env, "done_flag", &v));
    assert(v.type == VSS_VAL_BOOL && v.as.boolean == true);
    vss_value_release(v);

    assert(vss_env_get(env, "res_val", &v));
    assert(v.type == VSS_VAL_NUMBER && v.as.number == 40.0);
    vss_value_release(v);

    assert(vss_env_get(env, "safe_next", &v));
    assert(v.type == VSS_VAL_EMPTY);
    vss_value_release(v);

    assert(vss_env_get(env, "comp", &v));
    assert(v.type == VSS_VAL_LIST && v.as.list->count == 3);
    assert(v.as.list->items[0].as.number == 0.0);
    assert(v.as.list->items[1].as.number == 2.0);
    assert(v.as.list->items[2].as.number == 4.0);
    vss_value_release(v);

    assert(vss_env_get(env, "g", &v));
    assert(vss_is_generator_instance(v));
    assert(vss_generator_is_done_instance(v));
    bool has_val = true;
    VSS_Value out = vss_value_new_empty();
    char *err = NULL;
    assert(vss_generator_step_instance(v, &has_val, &out, &err));
    assert(!has_val && out.type == VSS_VAL_EMPTY && err == NULL);
    vss_value_release(out);
    vss_generator_close_instance(v);
    vss_value_release(v);

    vss_env_release(env);
    vss_function_release(fn);
    printf("PASS: test_generator_iteration_and_lifecycle_vm\n");
}

static void test_explorer_iter_next_trace(void) {
    const char *src =
        "coroutine task pair_gen\n"
        "    yield 7\n"
        "    yield 11\n"
        "finish\n"
        "make total becomes 0\n"
        "repeat each x in pair_gen()\n"
        "    total becomes total + x\n"
        "finish\n"
        "say total\n";

    const char *json = vss_explore_source_json(src, 10000);
    assert(json != NULL);
    assert(strstr(json, "OP_ITER_NEXT") != NULL);
    assert(strstr(json, "\"output\":\"18\\n\"") != NULL || strstr(json, "18") != NULL);
    vss_explorer_free_json();
    printf("PASS: test_explorer_iter_next_trace\n");
}

static void test_generator_adversarial_handles_and_cleanup(void) {
    const char *src =
        "coroutine task gen_one needs v\n"
        "    yield v\n"
        "    yield v + 1\n"
        "    send v + 2\n"
        "finish\n"
        "make g1 becomes gen_one(10)\n"
        "make h1 becomes g1._state\n"
        "make first becomes g1.next()\n"
        "g1.close()\n"
        "g1.close()\n" /* double close */
        "make g2 becomes gen_one(100)\n" /* reuses slot 0 with incremented generation */
        "make stale_res becomes __generator_next(h1)\n"
        "make bad_frac becomes __generator_next(1.5)\n"
        "make bad_neg becomes __generator_next(-5)\n"
        "make bad_huge becomes __generator_next(9007199254740992)\n"
        "make g2_first becomes g2.next()\n"
        /* Leave g2 suspended to test VM destruction cleanup under ASan */
        "make abandoned becomes gen_one(999)\n"
        "make ab_first becomes abandoned.next()\n";

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(vss_semantic_analyze(ast));

    VSS_ObjFunction *fn = vss_compile_program(ast);
    vss_block_free(ast);
    assert(fn != NULL);

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    assert(vss_vm_run(fn, env));

    VSS_Value v = vss_value_new_empty();
    assert(vss_env_get(env, "first", &v) && v.type == VSS_VAL_NUMBER && v.as.number == 10.0);
    vss_value_release(v);
    assert(vss_env_get(env, "stale_res", &v) && v.type == VSS_VAL_EMPTY);
    vss_value_release(v);
    assert(vss_env_get(env, "bad_frac", &v) && v.type == VSS_VAL_EMPTY);
    vss_value_release(v);
    assert(vss_env_get(env, "bad_neg", &v) && v.type == VSS_VAL_EMPTY);
    vss_value_release(v);
    assert(vss_env_get(env, "bad_huge", &v) && v.type == VSS_VAL_EMPTY);
    vss_value_release(v);
    assert(vss_env_get(env, "g2_first", &v) && v.type == VSS_VAL_NUMBER && v.as.number == 100.0);
    vss_value_release(v);
    assert(vss_env_get(env, "ab_first", &v) && v.type == VSS_VAL_NUMBER && v.as.number == 999.0);
    vss_value_release(v);

    vss_env_release(env);
    vss_function_release(fn);
    printf("PASS: test_generator_adversarial_handles_and_cleanup\n");
}

int main(void) {
    test_generator_iteration_and_lifecycle_vm();
    test_explorer_iter_next_trace();
    test_generator_adversarial_handles_and_cleanup();
    printf("ALL GENERATOR C UNIT TESTS PASSED.\n");
    return 0;
}
