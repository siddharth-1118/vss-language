#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "common.h"
#include "value.h"
#include "object.h"
#include "env.h"
#include "compiler.h"
#include "interpreter.h"
#include "lexer.h"
#include "parser.h"
#include "vm.h"

static void test_closure_receiver_refcount(void) {
    VSS_ObjFunction *fn = vss_function_new("method", 0);
    VSS_ObjClass *klass = vss_value_new_class("TestCls", NULL).as.klass;
    VSS_Value inst = vss_value_new_instance(klass);
    assert(inst.as.instance->ref_count == 1);

    VSS_ObjClosure *cls = vss_closure_new(fn);
    cls->receiver = inst;
    vss_value_retain(inst);
    assert(inst.as.instance->ref_count == 2);

    /* Retaining and releasing the closure must NOT leak receiver ref_count */
    vss_closure_retain(cls);
    vss_closure_retain(cls);
    assert(inst.as.instance->ref_count == 2);
    vss_closure_release(cls);
    vss_closure_release(cls);
    assert(inst.as.instance->ref_count == 2);

    /* Final closure release drops receiver ref_count back to 1 */
    vss_closure_release(cls);
    assert(inst.as.instance->ref_count == 1);

    vss_value_release(inst);
    VSS_Value k_val;
    k_val.type = VSS_VAL_CLASS;
    k_val.as.klass = klass;
    vss_value_release(k_val);
    vss_function_release(fn);
    printf("PASS: test_closure_receiver_refcount\n");
}

static void test_cycle_gc_collection(void) {
    vss_gc_collect();

    VSS_Value a = vss_value_new_list();
    VSS_Value b = vss_value_new_list();
    vss_value_retain(b);
    vss_val_list_append(a.as.list, b);
    vss_value_retain(a);
    vss_val_list_append(b.as.list, a);

    /* Drop external references; only the cycle keeps them alive */
    vss_value_release(a);
    vss_value_release(b);

    size_t collected = vss_gc_collect();
    assert(collected >= 2);
    printf("PASS: test_cycle_gc_collection (collected=%zu)\n", collected);
}

static void test_env_hash_table(void) {
    VSS_Env *root = vss_env_new(NULL);
    char name_buf[32];
    for (int i = 0; i < 200; i++) {
        snprintf(name_buf, sizeof(name_buf), "var_%d", i);
        VSS_Value v = vss_value_new_number((double)i);
        assert(vss_env_define(root, name_buf, v));
        vss_value_release(v);
    }
    /* Duplicate define must fail */
    VSS_Value dup = vss_value_new_number(999);
    assert(!vss_env_define(root, "var_42", dup));
    vss_value_release(dup);

    /* Assign & get */
    VSS_Value nv = vss_value_new_number(1234.5);
    assert(vss_env_assign(root, "var_199", nv));
    vss_value_release(nv);

    VSS_Value out = vss_value_new_empty();
    assert(vss_env_get(root, "var_199", &out));
    assert(out.type == VSS_VAL_NUMBER && out.as.number == 1234.5);
    vss_value_release(out);

    /* Constant protection */
    VSS_Value cv = vss_value_new_number(3.14);
    assert(vss_env_define_const(root, "PI_CONST", cv));
    vss_value_release(cv);
    VSS_Value cv2 = vss_value_new_number(3.0);
    assert(!vss_env_assign(root, "PI_CONST", cv2));
    vss_value_release(cv2);

    vss_env_release(root);
    printf("PASS: test_env_hash_table\n");
}

static bool run_vss_snippet(const char *src) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        vss_block_free(ast);
        return false;
    }
    VSS_ObjFunction *func = vss_compile_program(ast);
    vss_block_free(ast);
    if (!func) return false;
    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    bool ok = vss_vm_run(func, env);
    vss_function_release(func);
    vss_env_release(env);
    return ok;
}

static void test_exception_unwinding_and_traps(void) {
    const char *ok_prog =
        "make log becomes []\n"
        "task f\n"
        "    attempt\n"
        "        send 10\n"
        "    always\n"
        "        put 1 into log\n"
        "    finish\n"
        "finish\n"
        "make v becomes f()\n"
        "when v not_same_as 10 or (size of log) not_same_as 1\n"
        "    raise \"fail\"\n"
        "finish\n";
    assert(run_vss_snippet(ok_prog));

    const char *uncaught_with_always =
        "attempt\n"
        "    make x becomes 1\n"
        "rescue IndexError as e\n"
        "    make y becomes 2\n"
        "always\n"
        "    make z becomes 3\n"
        "finish\n"
        "attempt\n"
        "    raise \"boom\"\n"
        "rescue ZeroDivisionError as z\n"
        "    make w becomes 0\n"
        "always\n"
        "    make cleanup becomes 1\n"
        "finish\n";
    assert(!run_vss_snippet(uncaught_with_always));
    printf("PASS: test_exception_unwinding_and_traps\n");
}

int main(void) {
    test_closure_receiver_refcount();
    test_cycle_gc_collection();
    test_env_hash_table();
    test_exception_unwinding_and_traps();
    printf("ALL C UNIT TESTS PASSED.\n");
    return 0;
}
