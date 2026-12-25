#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define main __vss_rt_unused_main
#include "vss_native_rt.c"
#undef main

extern int64_t test_temp_and_say(void);
extern int64_t test_loop_cond_temps(void);
extern int64_t test_reassignments(void);
extern int64_t test_unjoined_text_thread(void);
extern int64_t test_generic_copy_concurrency(void);
extern int64_t test_narrow_cmp_and_lifetime_shape(void);

int main(void) {
    __vss_rt_clear_error();
    __vss_rt_inject_alloc_fail_after(-1);

    /* 1. Temporary literal in `say` and discarded Text return: 2 allocs, 2 drops */
    __vss_rt_reset_stats();
    assert(test_temp_and_say() == 7);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 2 && __vss_rt_drop_count() == 2);

    /* 2. Loop condition temporaries across 5 iterations (6 evals): exact alloc == drop */
    __vss_rt_reset_stats();
    assert(test_loop_cond_temps() == 5);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 6 && __vss_rt_drop_count() == 6);

    /* 3. Local, field, and array element reassignments: 7 allocs, 7 drops */
    __vss_rt_reset_stats();
    assert(test_reassignments() == 11);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 7 && __vss_rt_drop_count() == 7);

    /* 4. Unjoined JoinHandle[Text]: child Text alloc is dropped when JoinHandle drops */
    __vss_rt_reset_stats();
    assert(test_unjoined_text_thread() == 33);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 5. Generic Copy concurrency primitives (i32, f64, (i32, Bool), Bool) */
    assert(test_generic_copy_concurrency() == 100);
    assert(!__vss_rt_has_error());

    /* 6. Narrow i32/f32 comparisons and lifetime-parameterized Shape['a] */
    assert(test_narrow_cmp_and_lifetime_shape() == 7);
    assert(!__vss_rt_has_error());

    printf("[PASS] Native Soundness & Leaks Verifier: temp/loop/reassign/thread-drop leaks = 0, generic Copy ABI & narrow cmp verified!\n");
    return 0;
}
