#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define main __vss_rt_unused_main
#include "vss_native_rt.c"
#undef main

extern int64_t m11_1_sync_shared_contention(void);
extern int64_t m11_1_mpmc_channel(void);
extern int64_t m11_1_mutex_contention(void);
extern int64_t m11_1_closed_channel_text(void);
extern int64_t m11_1_sync_shared_oom_text(void);
extern int64_t m11_1_thread_spawn_oom_text(void);

int main(void) {
    __vss_rt_clear_error();
    __vss_rt_inject_alloc_fail_after(-1);

    /* 1. Concurrent SyncShared[Text] clone/drop contention across 4 threads (alloc=1, drop=1) */
    __vss_rt_reset_stats();
    assert(m11_1_sync_shared_contention() == 4);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 2. Multi-producer / Multi-consumer Channel[Text] (2 prod x 5, 2 cons x 5 = 10) */
    __vss_rt_reset_stats();
    assert(m11_1_mpmc_channel() == 10);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 10 && __vss_rt_drop_count() == 10);

    /* 3. Mutex contention across 4 threads (4 * 200 = 800) */
    assert(m11_1_mutex_contention() == 800);
    assert(!__vss_rt_has_error());

    /* 4. Closed channel send with moved Text must NOT leak (alloc=1, drop=1) */
    __vss_rt_reset_stats();
    assert(m11_1_closed_channel_text() == 1);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 5. sync_shared_new(Text) OOM after Text alloc must NOT leak Text (alloc=1, drop=1) */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(1); /* Text succeeds, sync_shared_new fails */
    (void)m11_1_sync_shared_oom_text();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 6. thread_spawn(w, Text) OOM after Text alloc must NOT leak Text (alloc=1, drop=1) */
    __vss_rt_clear_error();
    __vss_rt_reset_stats();
    __vss_rt_inject_alloc_fail_after(1); /* Text succeeds, thread_spawn fails */
    (void)m11_1_thread_spawn_oom_text();
    assert(__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    __vss_rt_clear_error();
    __vss_rt_inject_alloc_fail_after(-1);

    /* 7. Refcount underflow/dead-box guards */
    void *null_ss = NULL;
    assert(__vss_sync_shared_clone(null_ss) == NULL);
    assert(__vss_rt_has_error());
    __vss_rt_clear_error();

    printf("[PASS] M11.1 Native Verifier: SyncShared contention, MPMC Channel[Text], Mutex, closed-send & OOM leak-freedom\n");
    return 0;
}
