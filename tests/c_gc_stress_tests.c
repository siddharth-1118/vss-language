#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdint.h>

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

static void test_randomized_gc_graphs(void) {
    vss_gc_collect();
    uint32_t seeds[3] = { 0x12345678u, 0xCAFEBABEu, 0xDEADBEEFu };
    size_t total_nodes = 0;
    size_t total_collected = 0;

    for (int s = 0; s < 3; s++) {
        uint32_t rng = seeds[s];
        for (int iter = 0; iter < 150; iter++) {
            int n = 8 + (int)(xorshift32(&rng) % 16);
            VSS_Value nodes[24];
            bool keep[24];
            for (int i = 0; i < n; i++) {
                uint32_t kind = xorshift32(&rng) % 3;
                if (kind == 0) {
                    nodes[i] = vss_value_new_list();
                } else if (kind == 1) {
                    nodes[i] = vss_value_new_map();
                } else {
                    int target = (i > 0) ? (int)(xorshift32(&rng) % (uint32_t)i) : 0;
                    if (i == 0) {
                        nodes[i] = vss_value_new_list();
                    } else {
                        nodes[i] = vss_value_new_bound_native(nodes[target], stress_dummy_method, "m");
                    }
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
                    if (nodes[i].type == VSS_VAL_LIST) {
                        vss_val_list_append(nodes[i].as.list, nodes[dst]);
                    } else {
                        char key[16];
                        snprintf(key, sizeof(key), "e%d", e);
                        map_put(nodes[i], key, nodes[dst]);
                    }
                }
            }

            /* Drop stack references for non-kept nodes */
            for (int i = 0; i < n; i++) {
                if (!keep[i]) vss_value_release(nodes[i]);
            }

            total_collected += vss_gc_collect();

            /* Verify kept nodes remain valid and stringifiable */
            for (int i = 0; i < n; i++) {
                if (keep[i]) {
                    char *str = vss_value_to_string(nodes[i]);
                    assert(str != NULL);
                    free(str);
                    vss_value_release(nodes[i]);
                }
            }

            total_collected += vss_gc_collect();
            assert(vss_gc_collect() == 0);
        }
    }

    printf("PASS: test_randomized_gc_graphs (450 graphs, nodes=%zu, gc_collected=%zu)\n",
           total_nodes, total_collected);
}

int main(void) {
    test_targeted_gc_scenarios();
    test_randomized_gc_graphs();
    printf("ALL GC STRESS TESTS PASSED.\n");
    return 0;
}
