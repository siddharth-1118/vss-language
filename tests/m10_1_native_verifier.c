#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Include the actual native runtime implementation, renaming its main() */
#define main __vss_rt_unused_main
#include "vss_native_rt.c"
#undef main

typedef struct {
    VssNativeText first;
    VssNativeText second;
    int64_t tag;
} VssPairText;

typedef struct {
    VssNativeText t;
    int64_t num;
} VssTupTextI64;

extern int64_t m10_1_text_empty(void);
extern int64_t m10_1_text_large(void);
extern void m10_1_text_ret(VssNativeText *sret, uint8_t flag);
extern int64_t m10_1_agg_multi_text(void);
extern int64_t m10_1_call_chain(void);
extern int64_t m10_1_branch_and_loop(int64_t n);
extern void m10_1_abi_multi_agg(VssPairText *sret, const VssPairText *a, const VssTupTextI64 *b);
extern int64_t m10_1_array_oob(int64_t idx);

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--trap-oob") == 0) {
        volatile int64_t r = m10_1_array_oob(2);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--trap-neg-oob") == 0) {
        volatile int64_t r = m10_1_array_oob(-1);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }

    /* 1. Empty & Large Text exact drop instrumentation */
    __vss_rt_clear_error();
    __vss_rt_inject_alloc_fail_after(-1);
    __vss_rt_reset_stats();
    assert(m10_1_text_empty() == 1);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    __vss_rt_reset_stats();
    assert(m10_1_text_large() == 8192);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 2. Multi-Text Tuple + Array + Shape exact drop count (3 + 3 + 2 = 8 allocs, 8 drops) */
    __vss_rt_reset_stats();
    assert(m10_1_agg_multi_text() == 9);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 8 && __vss_rt_drop_count() == 8);

    /* 3. Loop + branch-dependent move exact drop count (10 iterations = 10 allocs, 10 drops) */
    __vss_rt_reset_stats();
    assert(m10_1_branch_and_loop(10) == 10);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 10 && __vss_rt_drop_count() == 10);

    /* 4. Multi-aggregate ABI C <-> VSS sret + caller/callee ownership */
    __vss_rt_reset_stats();
    VssPairText in_p, out_p;
    VssTupTextI64 in_tup;
    assert(__vss_text_from_literal("p_first", 7, &in_p.first) == 1);
    assert(__vss_text_from_literal("p_second", 8, &in_p.second) == 1);
    in_p.tag = 77;
    assert(__vss_text_from_literal("tup_b", 5, &in_tup.t) == 1);
    in_tup.num = 55;
    m10_1_abi_multi_agg(&out_p, &in_p, &in_tup);
    assert(!__vss_rt_has_error());
    assert(out_p.tag == 77 && out_p.first.len == 7 && out_p.second.len == 8);
    __vss_text_drop(&out_p.first);
    __vss_text_drop(&out_p.second);
    __vss_text_drop(&out_p.first); /* idempotent double-drop */
    assert(__vss_rt_alloc_count() == 3 && __vss_rt_drop_count() == 3);

    /* 5. Deterministic Allocation-Failure Injection Tests */
    /* 5a. Fail on 1st allocation inside multi-Text aggregate */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(0);
    (void)m10_1_agg_multi_text();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 0 && __vss_rt_drop_count() == 0);

    /* 5b. Fail on 2nd allocation (partial Tuple init: 1st Text allocated, 2nd fails -> 1st cleaned up!) */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(1);
    (void)m10_1_agg_multi_text();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 5c. Fail on 5th allocation (Tuple of 3 done + 1st Array elem done, 2nd Array elem fails -> 4 cleaned up!) */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(4);
    (void)m10_1_agg_multi_text();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 4 && __vss_rt_drop_count() == 4);

    /* 5d. Fail inside callee after caller allocated 'kept' -> caller cleans up 'kept' on callee error! */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(1);
    (void)m10_1_call_chain();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 5e. Fail on Text return -> sret is safely zeroed */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(0);
    VssNativeText ret_t;
    ret_t.ptr = (uint8_t *)(uintptr_t)0xDEADBEEF;
    ret_t.cap = 999;
    m10_1_text_ret(&ret_t, 1);
    assert(__vss_rt_has_error());
    assert(ret_t.ptr == NULL && ret_t.len == 0 && ret_t.cap == 0);
    assert(__vss_rt_alloc_count() == 0 && __vss_rt_drop_count() == 0);

    __vss_rt_clear_error();
    __vss_rt_inject_alloc_fail_after(-1);

    /* 6. In-bounds [Text; 2] access */
    __vss_rt_reset_stats();
    assert(m10_1_array_oob(1) == 1);
    assert(__vss_rt_alloc_count() == 2 && __vss_rt_drop_count() == 2);

    printf("[PASS] M10.1 Native Verifier: exact drop counts, OOM injection (1st/2nd/5th/callee/sret), multi-agg ABI\n");
    return 0;
}
