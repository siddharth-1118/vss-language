#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdint.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <pthread.h>
#endif

#include "common.h"
#include "value.h"
#include "object.h"
#include "env.h"
#include "compiler.h"
#include "lexer.h"
#include "parser.h"
#include "vm.h"
#include "interpreter.h"

static VSS_Value stress_dummy_method(size_t argc, VSS_Value *argv, bool *err, char **msg) {
    (void)argc; (void)argv; (void)err; (void)msg;
    return vss_value_new_number(1.0);
}

static void map_put(VSS_Value m, const char *k, VSS_Value v) {
    VSS_ValMap *mp = m.as.map;
    for (size_t i = 0; i < mp->count; i++) {
        if (strcmp(mp->entries[i].key, k) == 0) {
            vss_value_release(mp->entries[i].value);
            mp->entries[i].value = v;
            return;
        }
    }
    mp->entries = realloc(mp->entries, sizeof(VSS_ValMapEntry) * (mp->count + 1));
    mp->entries[mp->count].key = malloc(strlen(k) + 1);
    strcpy(mp->entries[mp->count].key, k);
    mp->entries[mp->count].value = v;
    mp->count++;
}

static uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_targeted_gc_scenarios(void) {
    vss_gc_collect();

    /* 1 & 2. Self-referential list & map */
    VSS_Value sl = vss_value_new_list();
    vss_value_retain(sl);
    vss_val_list_append(sl.as.list, sl);
    vss_value_release(sl);

    VSS_Value sm = vss_value_new_map();
    vss_value_retain(sm);
    map_put(sm, "self", sm);
    vss_value_release(sm);
    assert(vss_gc_collect() == 2);

    /* 3 & 4. Two-node and multi-node (5-node) mixed cycles */
    VSS_Value ring[5];
    for (int i = 0; i < 5; i++) {
        ring[i] = (i % 2 == 0) ? vss_value_new_list() : vss_value_new_map();
    }
    for (int i = 0; i < 5; i++) {
        VSS_Value next = ring[(i + 1) % 5];
        vss_value_retain(next);
        if (ring[i].type == VSS_VAL_LIST) {
            vss_val_list_append(ring[i].as.list, next);
        } else {
            map_put(ring[i], "next", next);
        }
    }
    for (int i = 0; i < 5; i++) vss_value_release(ring[i]);
    assert(vss_gc_collect() == 5);

    /* 5 & 6. Multiple incoming references + shared child between live and dead */
    VSS_Value shared = vss_value_new_list();
    vss_val_list_append(shared.as.list, vss_value_new_number(99));
    VSS_Value live_root = vss_value_new_list();
    vss_value_retain(shared);
    vss_val_list_append(live_root.as.list, shared);

    VSS_Value dead1 = vss_value_new_list();
    VSS_Value dead2 = vss_value_new_list();
    vss_value_retain(shared);
    vss_val_list_append(dead1.as.list, shared);
    vss_value_retain(shared);
    vss_val_list_append(dead2.as.list, shared);
    vss_value_retain(dead2);
    vss_val_list_append(dead1.as.list, dead2);
    vss_value_retain(dead1);
    vss_val_list_append(dead2.as.list, dead1);

    vss_value_release(shared);
    vss_value_release(dead1);
    vss_value_release(dead2);
    assert(vss_gc_collect() == 2);
    assert(live_root.as.list->items[0].as.list->ref_count == 1);
    assert(live_root.as.list->items[0].as.list->items[0].as.number == 99);
    vss_value_release(live_root);

    /* 7, 8, 9, 10. Bound methods retaining receivers, inside own receivers, multi-bound cycles */
    VSS_Value m_self = vss_value_new_map();
    map_put(m_self, "fn", vss_value_new_bound_native(m_self, stress_dummy_method, "keys"));
    vss_value_release(m_self);
    assert(vss_gc_collect() == 2);

    VSS_Value c0 = vss_value_new_list();
    VSS_Value c1 = vss_value_new_map();
    VSS_Value b0 = vss_value_new_bound_native(c1, stress_dummy_method, "keys");
    VSS_Value b1 = vss_value_new_bound_native(c0, stress_dummy_method, "push");
    VSS_Value b2 = vss_value_new_bound_native(c0, stress_dummy_method, "pop");
    vss_val_list_append(c0.as.list, b0);
    map_put(c1, "a", b1);
    map_put(c1, "b", b2);
    vss_value_release(c0);
    vss_value_release(c1);
    assert(vss_gc_collect() == 5);

    /* 11. Repeated collection with changing reachability */
    VSS_Value anchor = vss_value_new_list();
    VSS_Value cyc = vss_value_new_list();
    vss_value_retain(cyc);
    vss_val_list_append(cyc.as.list, cyc);
    vss_value_retain(cyc);
    vss_val_list_append(anchor.as.list, cyc);
    vss_value_release(cyc);
    assert(vss_gc_collect() == 0); /* still reachable via anchor */
    vss_value_release(anchor.as.list->items[0]);
    anchor.as.list->count = 0;
    assert(vss_gc_collect() == 1); /* now unreachable */
    vss_value_release(anchor);

    /* 12. VM shutdown with reachable and unreachable cycles */
    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    const char *src =
        "make keep_cyc becomes []\n"
        "put keep_cyc into keep_cyc\n"
        "task mk_dead\n"
        "    make d becomes []\n"
        "    put d.push into d\n"
        "finish\n"
        "mk_dead()\n";
    VSS_Lexer lex;
    vss_lexer_init(&lex, src);
    VSS_Parser par;
    vss_parser_init(&par, &lex);
    VSS_Block ast = vss_parse_program(&par);
    assert(!par.had_error);
    VSS_ObjFunction *fn = vss_compile_program(ast);
    assert(fn != NULL);
    assert(vss_vm_run(fn, env));
    vss_function_release(fn);
    vss_block_free(ast);
    vss_env_release(env);
    size_t vm_collected = vss_gc_collect();
    printf("  VM shutdown gc_collected=%zu\n", vm_collected);
    assert(vm_collected >= 1);

    printf("PASS: test_targeted_gc_scenarios (12/12 scenarios)\n");
}

static void test_extended_adversarial_gc_scenarios(void) {
    vss_gc_collect();

    /* 13. Deeply connected 100-node cycle */
    VSS_Value deep_ring[100];
    for (int i = 0; i < 100; i++) deep_ring[i] = vss_value_new_list();
    for (int i = 0; i < 100; i++) {
        vss_value_retain(deep_ring[(i + 1) % 100]);
        vss_val_list_append(deep_ring[i].as.list, deep_ring[(i + 1) % 100]);
    }
    for (int i = 0; i < 100; i++) vss_value_release(deep_ring[i]);
    assert(vss_gc_collect() == 100);

    /* 14. Wide 100-fanout graph with back-edges */
    VSS_Value hub = vss_value_new_list();
    for (int i = 0; i < 100; i++) {
        VSS_Value leaf = vss_value_new_list();
        vss_value_retain(hub);
        vss_val_list_append(leaf.as.list, hub);
        vss_val_list_append(hub.as.list, leaf);
    }
    vss_value_release(hub);
    assert(vss_gc_collect() == 101);

    /* 15. Diamond-shaped dead graph with bottom cycle */
    VSS_Value top = vss_value_new_list();
    VSS_Value left = vss_value_new_list();
    VSS_Value right = vss_value_new_list();
    VSS_Value bot = vss_value_new_list();
    vss_value_retain(left); vss_val_list_append(top.as.list, left);
    vss_value_retain(right); vss_val_list_append(top.as.list, right);
    vss_value_retain(bot); vss_val_list_append(left.as.list, bot);
    vss_value_retain(bot); vss_val_list_append(right.as.list, bot);
    vss_value_retain(top); vss_val_list_append(bot.as.list, top);
    vss_value_release(top);
    vss_value_release(left);
    vss_value_release(right);
    vss_value_release(bot);
    assert(vss_gc_collect() == 4);

    /* 16. Cycle containing VSS_VAL_INSTANCE + fields map + list + bound_native */
    VSS_Value cls = vss_value_new_class("Node", NULL);
    VSS_Value inst = vss_value_new_instance(cls.as.klass);
    VSS_Value lst = vss_value_new_list();
    vss_val_list_append(lst.as.list, vss_value_new_bound_native(inst, stress_dummy_method, "m"));
    map_put((VSS_Value){.type = VSS_VAL_MAP, .as = {.map = inst.as.instance->fields}}, "lst", lst);
    vss_value_release(inst);
    vss_value_release(cls);
    assert(vss_gc_collect() == 6); /* inst + fields + lst + bound_native + cls + methods */

    /* 17. Re-anchored before collection: becomes unreachable, then re-anchored, then collected */
    VSS_Value r = vss_value_new_list();
    vss_value_retain(r);
    vss_val_list_append(r.as.list, r);
    VSS_Value holder = vss_value_new_list();
    vss_value_retain(r);
    vss_val_list_append(holder.as.list, r);
    vss_value_release(r); /* buffered as purple, still held by holder */
    assert(vss_gc_collect() == 0);
    /* Re-acquire and re-release multiple times */
    VSS_Value r_ref = holder.as.list->items[0];
    vss_value_retain(r_ref);
    vss_value_release(r_ref);
    assert(vss_gc_collect() == 0);
    vss_value_release(holder);
    assert(vss_gc_collect() == 1);

    /* 18. Repeated collection without intervening allocations */
    assert(vss_gc_collect() == 0);
    assert(vss_gc_collect() == 0);
    assert(vss_gc_collect() == 0);

    /* 19. Multiple collection cycles with mixed value types (string, number, bool, empty, buffer) */
    for (int round = 0; round < 10; round++) {
        VSS_Value m = vss_value_new_map();
        map_put(m, "s", vss_value_new_string("hello"));
        map_put(m, "n", vss_value_new_number((double)round));
        map_put(m, "b", vss_value_new_bool(round % 2 == 0));
        map_put(m, "e", vss_value_new_empty());
        map_put(m, "buf", vss_value_new_buffer(16));
        vss_value_retain(m);
        map_put(m, "self", m);
        vss_value_release(m);
        assert(vss_gc_collect() == 1);
    }

    /* 20. Multiple incoming references from 10 dead roots to 1 shared cycle */
    VSS_Value core = vss_value_new_list();
    vss_value_retain(core);
    vss_val_list_append(core.as.list, core);
    for (int i = 0; i < 10; i++) {
        VSS_Value p = vss_value_new_list();
        vss_value_retain(core);
        vss_val_list_append(p.as.list, core);
        vss_value_release(p);
    }
    vss_value_release(core);
    assert(vss_gc_collect() == 1);

    /* 21. Bound native referencing map holding another bound native referencing list */
    VSS_Value l_a = vss_value_new_list();
    VSS_Value m_b = vss_value_new_map();
    VSS_Value bn_a = vss_value_new_bound_native(l_a, stress_dummy_method, "push");
    VSS_Value bn_b = vss_value_new_bound_native(m_b, stress_dummy_method, "keys");
    vss_val_list_append(l_a.as.list, bn_b);
    map_put(m_b, "k", bn_a);
    vss_value_release(l_a);
    vss_value_release(m_b);
    assert(vss_gc_collect() == 4);

    /* 22. Duplicate edges from single node to same child */
    VSS_Value dup_p = vss_value_new_list();
    VSS_Value dup_c = vss_value_new_list();
    for (int i = 0; i < 5; i++) {
        vss_value_retain(dup_c);
        vss_val_list_append(dup_p.as.list, dup_c);
    }
    vss_value_retain(dup_p);
    vss_val_list_append(dup_c.as.list, dup_p);
    vss_value_release(dup_p);
    vss_value_release(dup_c);
    assert(vss_gc_collect() == 2);

    printf("PASS: test_extended_adversarial_gc_scenarios (scenarios 13-22 + 10 rounds)\n");
}

static void test_randomized_gc_graphs(void) {
    vss_gc_collect();
    uint32_t seeds[4] = { 0x12345678u, 0xCAFEBABEu, 0xDEADBEEFu, 0xA5A55A5Au };
    size_t total_nodes = 0;
    size_t total_live_retained = 0;
    size_t total_unreachable_identified = 0;
    size_t pass1_gc_reclaimed = 0;
    size_t pass2_gc_reclaimed = 0;

    for (int s = 0; s < 4; s++) {
        uint32_t rng = seeds[s];
        for (int iter = 0; iter < 250; iter++) {
            int n = 8 + (int)(xorshift32(&rng) % 16); /* 8..23 nodes */
            VSS_Value nodes[24];
            bool keep[24];
            int adj[24][4];
            int adj_cnt[24];
            memset(adj_cnt, 0, sizeof(adj_cnt));

            for (int i = 0; i < n; i++) {
                uint32_t kind = xorshift32(&rng) % 3;
                if (kind == 0 || i == 0) {
                    nodes[i] = vss_value_new_list();
                } else if (kind == 1) {
                    nodes[i] = vss_value_new_map();
                } else {
                    int target = (int)(xorshift32(&rng) % (uint32_t)i);
                    nodes[i] = vss_value_new_bound_native(nodes[target], stress_dummy_method, "m");
                    adj[i][adj_cnt[i]++] = target;
                }
                keep[i] = (xorshift32(&rng) % 4 == 0);
                total_nodes++;
            }

            /* Wire random edges (including cycles) */
            for (int i = 0; i < n; i++) {
                if (nodes[i].type == VSS_VAL_BOUND_NATIVE) continue;
                int edges = 1 + (int)(xorshift32(&rng) % 3);
                for (int e = 0; e < edges; e++) {
                    int dst = (int)(xorshift32(&rng) % (uint32_t)n);
                    vss_value_retain(nodes[dst]);
                    adj[i][adj_cnt[i]++] = dst;
                    if (nodes[i].type == VSS_VAL_LIST) {
                        vss_val_list_append(nodes[i].as.list, nodes[dst]);
                    } else {
                        char key[16];
                        snprintf(key, sizeof(key), "e%d", e);
                        map_put(nodes[i], key, nodes[dst]);
                    }
                }
            }

            /* Compute ground-truth reachability via BFS from kept roots */
            bool reachable[24];
            memset(reachable, 0, sizeof(reachable));
            int queue[24];
            int qh = 0, qt = 0;
            for (int i = 0; i < n; i++) {
                if (keep[i]) {
                    reachable[i] = true;
                    queue[qt++] = i;
                }
            }
            while (qh < qt) {
                int u = queue[qh++];
                for (int k = 0; k < adj_cnt[u]; k++) {
                    int v = adj[u][k];
                    if (!reachable[v]) {
                        reachable[v] = true;
                        queue[qt++] = v;
                    }
                }
            }
            for (int i = 0; i < n; i++) {
                if (reachable[i]) total_live_retained++;
                else total_unreachable_identified++;
            }

            /* Drop stack references for non-kept nodes */
            for (int i = 0; i < n; i++) {
                if (!keep[i]) vss_value_release(nodes[i]);
            }

            pass1_gc_reclaimed += vss_gc_collect();

            /* Verify kept nodes remain valid and stringifiable */
            for (int i = 0; i < n; i++) {
                if (keep[i]) {
                    char *str = vss_value_to_string(nodes[i]);
                    assert(str != NULL);
                    free(str);
                    vss_value_release(nodes[i]);
                }
            }

            pass2_gc_reclaimed += vss_gc_collect();
            assert(vss_gc_collect() == 0);
        }
    }

    size_t total_gc_reclaimed = pass1_gc_reclaimed + pass2_gc_reclaimed;
    assert(total_gc_reclaimed <= total_nodes);
    size_t refcount_freed = total_nodes - total_gc_reclaimed;
    printf("PASS: test_randomized_gc_graphs (1000 graphs, total=%zu, live=%zu, unreach=%zu, pass1_gc=%zu, pass2_gc=%zu, total_gc=%zu, refcount_freed=%zu)\n",
           total_nodes, total_live_retained, total_unreachable_identified,
           pass1_gc_reclaimed, pass2_gc_reclaimed, total_gc_reclaimed, refcount_freed);
}

#ifdef _WIN32
static DWORD WINAPI thread_gc_worker(LPVOID arg) {
#else
static void *thread_gc_worker(void *arg) {
#endif
    uint32_t seed = *(uint32_t *)arg;
    for (int i = 0; i < 100; i++) {
        VSS_Value a = vss_value_new_list();
        VSS_Value b = vss_value_new_map();
        VSS_Value bn = vss_value_new_bound_native(a, stress_dummy_method, "push");
        vss_val_list_append(a.as.list, vss_value_new_bound_native(b, stress_dummy_method, "keys"));
        map_put(b, "fn", bn);
        if (xorshift32(&seed) % 2 == 0) {
            vss_value_retain(a);
            vss_val_list_append(a.as.list, a);
        }
        vss_value_release(a);
        vss_value_release(b);
        assert(vss_gc_collect() == 4);
    }
    return 0;
}

static void test_multithreaded_independent_gc(void) {
    uint32_t seeds[4] = { 101u, 202u, 303u, 404u };
#ifdef _WIN32
    HANDLE threads[4];
    for (int i = 0; i < 4; i++) {
        threads[i] = CreateThread(NULL, 0, thread_gc_worker, &seeds[i], 0, NULL);
        assert(threads[i] != NULL);
    }
    WaitForMultipleObjects(4, threads, TRUE, INFINITE);
    for (int i = 0; i < 4; i++) CloseHandle(threads[i]);
#else
    pthread_t threads[4];
    for (int i = 0; i < 4; i++) {
        assert(pthread_create(&threads[i], NULL, thread_gc_worker, &seeds[i]) == 0);
    }
    for (int i = 0; i < 4; i++) pthread_join(threads[i], NULL);
#endif
    printf("PASS: test_multithreaded_independent_gc (4 threads x 100 cycles)\n");
}

#ifdef _WIN32
static CRITICAL_SECTION g_test_compile_cs;
static DWORD WINAPI thread_vm_worker(LPVOID arg) {
#else
static pthread_mutex_t g_test_compile_mtx = PTHREAD_MUTEX_INITIALIZER;
static void *thread_vm_worker(void *arg) {
#endif
    int tid = *(int *)arg;
    const char *script =
        "make nums becomes [1, 2, 3, 4]\n"
        "make doubled becomes nums.map({ x -> x * 2 })\n"
        "when doubled.join(\",\") not_same_as \"2,4,6,8\"\n"
        "    raise \"vm worker mismatch\"\n"
        "finish\n"
        "make c becomes []\n"
        "put c.push into c\n"
        "make m becomes map [ \"a\": 1 ]\n"
        "set m field \"self\" becomes m\n";
    for (int r = 0; r < 5; r++) {
#ifdef _WIN32
        EnterCriticalSection(&g_test_compile_cs);
#else
        pthread_mutex_lock(&g_test_compile_mtx);
#endif
        VSS_Env *env = vss_env_new(NULL);
        vss_register_builtins(env);
        VSS_Lexer lex;
        vss_lexer_init(&lex, script);
        VSS_Parser par;
        vss_parser_init(&par, &lex);
        VSS_Block ast = vss_parse_program(&par);
        assert(!par.had_error);
        VSS_ObjFunction *fn = vss_compile_program(ast);
        assert(fn != NULL);
        vss_block_free(ast);
#ifdef _WIN32
        LeaveCriticalSection(&g_test_compile_cs);
#else
        pthread_mutex_unlock(&g_test_compile_mtx);
#endif

        assert(vss_vm_run(fn, env));
        vss_function_release(fn);
        vss_env_release(env);
        size_t freed = vss_gc_collect();
        if (freed < 3) {
            fprintf(stderr, "thread_vm_worker tid=%d r=%d freed=%zu\n", tid, r, freed);
        }
        assert(freed >= 3);
    }
    (void)tid;
    return 0;
}

static void test_multithreaded_independent_vm(void) {
    int tids[4] = { 1, 2, 3, 4 };
#ifdef _WIN32
    InitializeCriticalSection(&g_test_compile_cs);
    HANDLE threads[4];
    for (int i = 0; i < 4; i++) {
        threads[i] = CreateThread(NULL, 0, thread_vm_worker, &tids[i], 0, NULL);
        assert(threads[i] != NULL);
    }
    WaitForMultipleObjects(4, threads, TRUE, INFINITE);
    for (int i = 0; i < 4; i++) CloseHandle(threads[i]);
    DeleteCriticalSection(&g_test_compile_cs);
#else
    pthread_t threads[4];
    for (int i = 0; i < 4; i++) {
        assert(pthread_create(&threads[i], NULL, thread_vm_worker, &tids[i]) == 0);
    }
    for (int i = 0; i < 4; i++) pthread_join(threads[i], NULL);
#endif
    printf("PASS: test_multithreaded_independent_vm (4 threads x 5 VM runs)\n");
}

int main(void) {
    test_targeted_gc_scenarios();
    test_extended_adversarial_gc_scenarios();
    test_randomized_gc_graphs();
    test_multithreaded_independent_gc();
    test_multithreaded_independent_vm();
    printf("ALL GC STRESS TESTS PASSED.\n");
    return 0;
}
