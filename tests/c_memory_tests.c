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
#include "semantic.h"
#include "vm.h"
#include "chunk.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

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

static VSS_Value dummy_bound_fn(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args; (void)err; (void)msg;
    return vss_value_new_empty();
}

static void test_bound_native_refcount_and_cycle_gc(void) {
    vss_gc_collect();

    VSS_Value lst = vss_value_new_list();
    VSS_Value bound = vss_value_new_bound_native(lst, dummy_bound_fn, "dummy");
    assert(lst.as.list->ref_count == 2);

    /* Cycle: list -> bound_native -> list */
    vss_value_retain(bound);
    vss_val_list_append(lst.as.list, bound);
    assert(bound.as.bound_native->ref_count == 2);

    /* Cycle-safe to_string must terminate cleanly */
    vss_value_retain(lst);
    vss_val_list_append(lst.as.list, lst);
    char *str = vss_value_to_string(lst);
    assert(str != NULL && strstr(str, "[...]") != NULL);
    free(str);

    vss_value_release(bound);
    vss_value_release(lst);

    size_t collected = vss_gc_collect();
    assert(collected >= 2);
    printf("PASS: test_bound_native_refcount_and_cycle_gc (collected=%zu)\n", collected);
}

static void test_gc_live_receiver_and_mutual_bound_cycles(void) {
    vss_gc_collect();

    /* 1. White cycle holding bound method on a live (BLACK) receiver B */
    VSS_Value b = vss_value_new_list();
    vss_val_list_append(b.as.list, vss_value_new_number(7));
    VSS_Value a = vss_value_new_list();
    VSS_Value bn_b = vss_value_new_bound_native(b, dummy_bound_fn, "push");
    vss_val_list_append(a.as.list, bn_b); /* transfers bn_b */
    vss_value_retain(a);
    vss_val_list_append(a.as.list, a);    /* self-cycle on a */
    assert(b.as.list->ref_count == 2);

    vss_value_release(a);
    size_t c1 = vss_gc_collect();
    assert(c1 == 2);
    assert(b.as.list->ref_count == 1); /* B must NOT be leaked */
    vss_value_release(b);

    /* 2. Mutually referential bound methods: L1 -> L2.push, L2 -> L1.push */
    VSS_Value l1 = vss_value_new_list();
    VSS_Value l2 = vss_value_new_list();
    vss_val_list_append(l1.as.list, vss_value_new_bound_native(l2, dummy_bound_fn, "push"));
    vss_val_list_append(l2.as.list, vss_value_new_bound_native(l1, dummy_bound_fn, "push"));
    vss_value_release(l1);
    vss_value_release(l2);
    size_t c2 = vss_gc_collect();
    assert(c2 == 4);

    /* 3. DAG (repeated shared reference) vs cycle in vss_value_to_string */
    VSS_Value leaf = vss_value_new_list();
    vss_val_list_append(leaf.as.list, vss_value_new_number(1));
    vss_val_list_append(leaf.as.list, vss_value_new_number(2));
    VSS_Value parent = vss_value_new_list();
    vss_value_retain(leaf);
    vss_val_list_append(parent.as.list, leaf);
    vss_value_retain(leaf);
    vss_val_list_append(parent.as.list, leaf);
    char *dag_str = vss_value_to_string(parent);
    assert(dag_str != NULL && strcmp(dag_str, "[[1, 2], [1, 2]]") == 0);
    free(dag_str);
    vss_value_release(leaf);
    vss_value_release(parent);

    /* 4. Repeated creation/destruction + repeated GC */
    for (int i = 0; i < 500; i++) {
        VSS_Value tmp = vss_value_new_list();
        VSS_Value m = vss_value_new_bound_native(tmp, dummy_bound_fn, "push");
        vss_value_release(m);
        vss_value_release(tmp);
    }
    assert(vss_gc_collect() == 0);
    assert(vss_gc_collect() == 0);

    printf("PASS: test_gc_live_receiver_and_mutual_bound_cycles\n");
}

static void test_compiler_constant_ownership_and_cleanup(void) {
    /* 1. Direct chunk constant ownership + deduplication */
    VSS_Chunk chunk;
    vss_chunk_init(&chunk);
    VSS_Value s1 = vss_value_new_string("dup_const_key");
    VSS_Value s2 = vss_value_new_string("dup_const_key");
    assert(s1.as.string->ref_count == 1);
    assert(s2.as.string->ref_count == 1);

    int idx1 = vss_chunk_add_constant(&chunk, s1);
    assert(idx1 == 0);
    assert(s1.as.string->ref_count == 2);
    vss_value_release(s1);
    assert(s1.as.string->ref_count == 1);

    int idx2 = vss_chunk_add_constant(&chunk, s2);
    assert(idx2 == 0);
    /* Deduplication must not retain s2; caller releases s2 to ref_count 0 */
    assert(s2.as.string->ref_count == 1);
    vss_value_release(s2);
    vss_chunk_free(&chunk);

    /* 2. Repeated compilation & destruction (nested tasks, closures, objects, assigns, dup strings) */
    const char *src =
        "object Box\n"
        "    field val\n"
        "    task create needs v\n"
        "        mine.val becomes v\n"
        "    finish\n"
        "finish\n"
        "task outer needs a, b\n"
        "    make s becomes \"shared_literal\"\n"
        "    make t becomes \"shared_literal\"\n"
        "    make fn becomes { x -> x + a + b }\n"
        "    send fn(1)\n"
        "finish\n"
        "make r becomes outer(2, 3)\n"
        "r becomes r + 1\n";

    for (int i = 0; i < 50; i++) {
        VSS_Lexer lex;
        vss_lexer_init(&lex, src);
        VSS_Parser par;
        vss_parser_init(&par, &lex);
        VSS_Block ast = vss_parse_program(&par);
        assert(!par.had_error);
        VSS_ObjFunction *fn = vss_compile_program(ast);
        assert(fn != NULL);
        vss_block_free(ast);
        vss_function_release(fn);
    }

    printf("PASS: test_compiler_constant_ownership_and_cleanup\n");
}

#ifdef _WIN32
static DWORD WINAPI tls_cleanup_worker(LPVOID arg) {
#else
static void *tls_cleanup_worker(void *arg) {
#endif
    (void)arg;
    VSS_Value l = vss_value_new_list();
    vss_value_retain(l);
    vss_val_list_append(l.as.list, l);
    VSS_Value m = vss_value_new_map();
    VSS_Value bn = vss_value_new_bound_native(m, dummy_bound_fn, "keys");
    vss_value_release(m);
    vss_value_release(bn);
    vss_value_release(l);
    vss_gc_thread_cleanup();
    vss_gc_thread_cleanup(); /* idempotent */
    return 0;
}

static void test_thread_local_gc_cleanup_lifecycle(void) {
    for (int i = 0; i < 8; i++) {
#ifdef _WIN32
        HANDLE th = CreateThread(NULL, 0, tls_cleanup_worker, NULL, 0, NULL);
        assert(th != NULL);
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_t th;
        assert(pthread_create(&th, NULL, tls_cleanup_worker, NULL) == 0);
        assert(pthread_join(th, NULL) == 0);
#endif
    }
    vss_gc_thread_cleanup();
    printf("PASS: test_thread_local_gc_cleanup_lifecycle\n");
}

static void test_diagnostic_list_lifecycle(void) {
    const char *bad_syn = "make a becomes 10\nwhen a above\nfinish\n";
    const char *bad_sem =
        "make a: number becomes \"bad1\"\n"
        "make b: boolean becomes 42\n";

    for (int i = 0; i < 20; i++) {
        VSS_DiagList syn_diags;
        vss_diag_list_init(&syn_diags);
        VSS_Lexer lex;
        vss_lexer_init(&lex, bad_syn);
        VSS_Parser par;
        vss_parser_init(&par, &lex);
        vss_parser_set_diagnostics(&par, &syn_diags);
        VSS_Block ast = vss_parse_program(&par);
        assert(par.had_error);
        assert(syn_diags.count >= 1);
        vss_block_free(ast);
        vss_diag_list_free(&syn_diags);

        VSS_DiagList sem_diags;
        vss_diag_list_init(&sem_diags);
        vss_lexer_init(&lex, bad_sem);
        vss_parser_init(&par, &lex);
        vss_parser_set_diagnostics(&par, &sem_diags);
        ast = vss_parse_program(&par);
        assert(!par.had_error);
        bool ok = vss_semantic_analyze_with_diagnostics(ast, &sem_diags);
        assert(!ok);
        assert(sem_diags.count == 2);
        vss_block_free(ast);
        vss_diag_list_free(&sem_diags);
    }

    printf("PASS: test_diagnostic_list_lifecycle\n");
}

int main(void) {
    test_closure_receiver_refcount();
    test_cycle_gc_collection();
    test_env_hash_table();
    test_exception_unwinding_and_traps();
    test_bound_native_refcount_and_cycle_gc();
    test_gc_live_receiver_and_mutual_bound_cycles();
    test_compiler_constant_ownership_and_cleanup();
    test_thread_local_gc_cleanup_lifecycle();
    test_diagnostic_list_lifecycle();
    printf("ALL C UNIT TESTS PASSED.\n");
    return 0;
}
