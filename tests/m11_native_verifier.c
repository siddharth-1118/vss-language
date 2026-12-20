#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define main __vss_rt_unused_main
#include "vss_native_rt.c"
#undef main

extern int64_t m11_spawn_scalar(int64_t x);
extern int64_t m11_spawn_text_transfer(void);
extern int64_t m11_sync_shared_mutex(void);
extern int64_t m11_channel_text_fifo(void);
extern int64_t m11_unjoined_handle_drop(void);
extern int64_t m11_child_oom_call(void);

static unsigned __stdcall tls_isolation_worker(void *raw) {
    int id = *(int *)raw;
    __vss_rt_clear_error();
    if (id == 0) {
        /* Only thread 0 injects OOM; threads 1..3 must remain unaffected */
        __vss_rt_inject_alloc_fail_after(0);
        VssNativeText t;
        assert(__vss_text_from_literal("fail", 4, &t) == 0);
        assert(__vss_rt_has_error() == 1);
    } else {
        __vss_rt_inject_alloc_fail_after(-1);
        for (int i = 0; i < 100; i++) {
            VssNativeText t;
            assert(__vss_text_from_literal("ok_tls", 6, &t) == 1);
            assert(__vss_rt_has_error() == 0);
            __vss_text_drop(&t);
        }
    }
    __vss_rt_clear_error();
    return 0;
}

int main(void) {
    /* 1. Basic thread spawn & join scalar */
    __vss_rt_clear_error();
    assert(m11_spawn_scalar(32) == 42);
    assert(!__vss_rt_has_error());

    /* 2. Concurrent Text ownership transfer across thread boundary + exact drop */
    __vss_rt_reset_stats();
    assert(m11_spawn_text_transfer() == 12);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* 3. SyncShared[Mutex[i64]] across 4 concurrent threads (4 * 100 * 10 = 4000) */
    assert(m11_sync_shared_mutex() == 4000);
    assert(!__vss_rt_has_error());

    /* 4. Bounded Channel[Text] FIFO producer -> consumer + exact drop count */
    __vss_rt_reset_stats();
    assert(m11_channel_text_fifo() == 3);
    assert(!__vss_rt_has_error());
    assert(__vss_rt_alloc_count() == 3 && __vss_rt_drop_count() == 3);

    /* 5. Unjoined JoinHandle dropped cleanly (waits for child without UAF) */
    assert(m11_unjoined_handle_drop() == 1);

    /* 6. Repeated spawn/join stress (30 iterations) */
    __vss_rt_reset_stats();
    for (int i = 0; i < 30; i++) {
        assert(m11_spawn_scalar(i) == i + 10);
        assert(m11_spawn_text_transfer() == 12);
    }
    assert(__vss_rt_alloc_count() == 30 && __vss_rt_drop_count() == 30);

    /* 7. Thread-local error state isolation across 4 concurrent OS threads */
    __vss_rt_reset_stats();
    HANDLE ths[4];
    int ids[4] = {0, 1, 2, 3};
    for (int i = 0; i < 4; i++) {
        ths[i] = (HANDLE)_beginthreadex(NULL, 0, tls_isolation_worker, &ids[i], 0, NULL);
        assert(ths[i] != 0);
    }
    WaitForMultipleObjects(4, ths, TRUE, INFINITE);
    for (int i = 0; i < 4; i++) CloseHandle(ths[i]);
    assert(__vss_rt_has_error() == 0);
    assert(__vss_rt_alloc_count() == 300 && __vss_rt_drop_count() == 300);

    /* 8. Adversarial runtime checks: repeated join, closed channel recv, unconsumed queued Text drop */
    void *null_h = NULL;
    int64_t dummy_ret = 0;
    assert(__vss_thread_join(&null_h, &dummy_ret) == 0);
    assert(__vss_rt_has_error() == 1);
    __vss_rt_clear_error();

    void *ch = __vss_channel_new(4, sizeof(VssNativeText), 1);
    assert(ch != NULL);
    __vss_rt_reset_stats();
    VssNativeText uncons;
    assert(__vss_text_from_literal("queued_unconsumed", 17, &uncons) == 1);
    assert(__vss_channel_send(ch, &uncons) == 1);
    assert(uncons.ptr == NULL); /* moved into channel */
    __vss_channel_close(ch);
    assert(__vss_channel_send(ch, &uncons) == 0); /* closed send fails */
    __vss_channel_drop(&ch);
    assert(ch == NULL);
    assert(__vss_rt_alloc_count() == 1 && __vss_rt_drop_count() == 1);

    /* Closed empty channel recv sets error */
    void *ch2 = __vss_channel_new(2, sizeof(int64_t), 0);
    __vss_channel_close(ch2);
    int64_t rval = 0;
    assert(__vss_channel_recv(ch2, &rval) == 0);
    assert(__vss_rt_has_error() == 1);
    __vss_rt_clear_error();
    __vss_channel_drop(&ch2);

    printf("[PASS] M11 Native Verifier (ASan): spawn/join, Text transfer, SyncShared[Mutex], Channel[Text], TLS isolation, stress, unconsumed drop\n");
    return 0;
}
