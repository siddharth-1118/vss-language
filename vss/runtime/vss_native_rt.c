#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#define VSS_TLS __declspec(thread)
#else
#include <pthread.h>
#define VSS_TLS _Thread_local
#endif

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void __main__(void);

typedef struct {
    uint8_t *ptr;
    uint64_t len;
    uint64_t cap;
} VssNativeText;

static VSS_TLS uint8_t g_rt_has_err = 0;
static VSS_TLS char g_rt_err_msg[256] = {0};

#ifdef VSS_RT_TEST_HOOKS
static VSS_TLS int64_t g_inject_fail_after = -1;

#ifdef _WIN32
static volatile LONG64 g_alloc_count = 0;
static volatile LONG64 g_drop_count = 0;
#else
static uint64_t g_alloc_count = 0;
static uint64_t g_drop_count = 0;
#endif
#endif

static void rt_set_error(const char *msg) {
    g_rt_has_err = 1;
    if (msg) {
        snprintf(g_rt_err_msg, sizeof(g_rt_err_msg), "%s", msg);
    } else {
        snprintf(g_rt_err_msg, sizeof(g_rt_err_msg), "unknown runtime error");
    }
}

uint8_t __vss_rt_has_error(void) { return g_rt_has_err; }
const char *__vss_rt_last_error(void) { return g_rt_has_err ? g_rt_err_msg : ""; }
void __vss_rt_clear_error(void) { g_rt_has_err = 0; g_rt_err_msg[0] = '\0'; }

#ifdef VSS_RT_TEST_HOOKS
void __vss_rt_inject_alloc_fail_after(int64_t count) { g_inject_fail_after = count; }

void __vss_rt_reset_stats(void) {
#ifdef _WIN32
    InterlockedExchange64(&g_alloc_count, 0);
    InterlockedExchange64(&g_drop_count, 0);
#else
    __atomic_store_n(&g_alloc_count, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_drop_count, 0, __ATOMIC_SEQ_CST);
#endif
}

uint64_t __vss_rt_alloc_count(void) {
#ifdef _WIN32
    return (uint64_t)InterlockedCompareExchange64(&g_alloc_count, 0, 0);
#else
    return __atomic_load_n(&g_alloc_count, __ATOMIC_SEQ_CST);
#endif
}

uint64_t __vss_rt_drop_count(void) {
#ifdef _WIN32
    return (uint64_t)InterlockedCompareExchange64(&g_drop_count, 0, 0);
#else
    return __atomic_load_n(&g_drop_count, __ATOMIC_SEQ_CST);
#endif
}

static int rt_should_inject_fail(void) {
    if (g_inject_fail_after == 0) {
        g_inject_fail_after = -1;
        return 1;
    }
    if (g_inject_fail_after > 0) g_inject_fail_after--;
    return 0;
}

static void rt_inc_alloc(void) {
#ifdef _WIN32
    InterlockedIncrement64(&g_alloc_count);
#else
    __atomic_fetch_add(&g_alloc_count, 1, __ATOMIC_RELAXED);
#endif
}

static void rt_inc_drop(void) {
#ifdef _WIN32
    InterlockedIncrement64(&g_drop_count);
#else
    __atomic_fetch_add(&g_drop_count, 1, __ATOMIC_RELAXED);
#endif
}
#else
static int rt_should_inject_fail(void) { return 0; }
static void rt_inc_alloc(void) {}
static void rt_inc_drop(void) {}
#endif

void __vss_say_i64(int64_t v) { printf("%lld\n", (long long)v); }
void __vss_say_u64(uint64_t v) { printf("%llu\n", (unsigned long long)v); }
void __vss_say_f64(double v) { printf("%g\n", v); }
void __vss_say_bool(uint8_t v) { printf("%s\n", v ? "yes" : "no"); }

uint8_t __vss_text_from_literal(const char *lit, uint64_t len, VssNativeText *out) {
    if (!out) {
        rt_set_error("null output text pointer");
        return 0;
    }
    out->ptr = NULL;
    out->len = 0;
    out->cap = 0;
    if (len >= UINT64_MAX - 1 || len > (uint64_t)SIZE_MAX - 1) {
        rt_set_error("text allocation overflow");
        return 0;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return 0;
    }
    size_t alloc_sz = (size_t)len + 1;
    uint8_t *buf = (uint8_t *)malloc(alloc_sz);
    if (!buf) {
        rt_set_error("out of memory allocating text");
        return 0;
    }
    rt_inc_alloc();
    if (lit && len > 0) {
        memcpy(buf, lit, (size_t)len);
    }
    buf[len] = '\0';
    out->ptr = buf;
    out->len = len;
    out->cap = (uint64_t)alloc_sz;
    return 1;
}

void __vss_text_drop(VssNativeText *t) {
    if (!t) return;
    if (t->cap > 0 && t->ptr) {
        free(t->ptr);
        rt_inc_drop();
    }
    t->ptr = NULL;
    t->len = 0;
    t->cap = 0;
}

int64_t __vss_text_len(const VssNativeText *t) {
    if (!t) return 0;
    return (int64_t)t->len;
}

void __vss_say_text(const VssNativeText *t) {
    if (t && t->ptr && t->len > 0) {
        fwrite(t->ptr, 1, (size_t)t->len, stdout);
    }
    putchar('\n');
}

void __vss_bounds_trap(void) {
    fprintf(stderr, "runtime error: array index out of bounds.\n");
    exit(1);
}

/* ---- Platform Lock/Condvar Abstraction ---- */
#ifdef _WIN32
typedef CRITICAL_SECTION VssLock;
typedef CONDITION_VARIABLE VssCond;
#define vss_lock_init(l) InitializeCriticalSection(l)
#define vss_lock_destroy(l) DeleteCriticalSection(l)
#define vss_lock_acquire(l) EnterCriticalSection(l)
#define vss_lock_release(l) LeaveCriticalSection(l)
#define vss_cond_init(c) InitializeConditionVariable(c)
#define vss_cond_destroy(c) ((void)0)
#define vss_cond_wait(c, l) SleepConditionVariableCS(c, l, INFINITE)
#define vss_cond_signal(c) WakeConditionVariable(c)
#define vss_cond_broadcast(c) WakeAllConditionVariable(c)
#else
typedef pthread_mutex_t VssLock;
typedef pthread_cond_t VssCond;
#define vss_lock_init(l) pthread_mutex_init(l, NULL)
#define vss_lock_destroy(l) pthread_mutex_destroy(l)
#define vss_lock_acquire(l) pthread_mutex_lock(l)
#define vss_lock_release(l) pthread_mutex_unlock(l)
#define vss_cond_init(c) pthread_cond_init(c, NULL)
#define vss_cond_destroy(c) pthread_cond_destroy(c)
#define vss_cond_wait(c, l) pthread_cond_wait(c, l)
#define vss_cond_signal(c) pthread_cond_signal(c)
#define vss_cond_broadcast(c) pthread_cond_broadcast(c)
#endif

/* ---- Shared[T] (Non-atomic RC, !Send, !Sync) ---- */

typedef struct {
    uint64_t rc;
    uint64_t size;
    void (*drop_fn)(void *);
    uint8_t data[];
} VssSharedBox;

void *__vss_shared_new(const void *val_ptr, uint64_t val_size, void (*drop_fn)(void *)) {
    if (val_size > SIZE_MAX - sizeof(VssSharedBox)) {
        rt_set_error("shared_new size overflow");
        return NULL;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return NULL;
    }
    VssSharedBox *b = (VssSharedBox *)malloc(sizeof(VssSharedBox) + (size_t)val_size);
    if (!b) {
        rt_set_error("out of memory in shared_new");
        return NULL;
    }
    b->rc = 1;
    b->size = val_size;
    b->drop_fn = drop_fn;
    if (val_ptr && val_size > 0) memcpy(b->data, val_ptr, (size_t)val_size);
    else if (val_size > 0) memset(b->data, 0, (size_t)val_size);
    return b;
}

void __vss_shared_drop(void **slot_ptr) {
    if (!slot_ptr || !*slot_ptr) return;
    VssSharedBox *b = (VssSharedBox *)*slot_ptr;
    *slot_ptr = NULL;
    if (b->rc == 0) return;
    b->rc--;
    if (b->rc == 0) {
        if (b->drop_fn) b->drop_fn(b->data);
        free(b);
    }
}

/* ---- SyncShared[T] (Atomic RC, Send + Sync iff T: Send + Sync) ---- */

typedef struct {
#ifdef _WIN32
    volatile LONG64 rc;
#else
    int64_t rc;
#endif
    uint64_t size;
    void (*drop_fn)(void *);
    uint8_t data[];
} VssSyncSharedBox;

void *__vss_sync_shared_new(const void *val_ptr, uint64_t val_size, void (*drop_fn)(void *)) {
    if (val_size > SIZE_MAX - sizeof(VssSyncSharedBox)) {
        rt_set_error("sync_shared_new size overflow");
        return NULL;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return NULL;
    }
    VssSyncSharedBox *b = (VssSyncSharedBox *)malloc(sizeof(VssSyncSharedBox) + (size_t)val_size);
    if (!b) {
        rt_set_error("out of memory in sync_shared_new");
        return NULL;
    }
    b->rc = 1;
    b->size = val_size;
    b->drop_fn = drop_fn;
    if (val_ptr && val_size > 0) memcpy(b->data, val_ptr, (size_t)val_size);
    else if (val_size > 0) memset(b->data, 0, (size_t)val_size);
    return b;
}

void *__vss_sync_shared_clone(void *box_ptr) {
    if (!box_ptr) {
        rt_set_error("sync_shared_clone null pointer");
        return NULL;
    }
    VssSyncSharedBox *b = (VssSyncSharedBox *)box_ptr;
#ifdef _WIN32
    for (;;) {
        LONG64 cur = InterlockedCompareExchange64(&b->rc, 0, 0);
        if (cur <= 0 || cur >= INT64_MAX - 1) {
            rt_set_error("sync_shared_clone refcount overflow or dead box");
            return NULL;
        }
        if (InterlockedCompareExchange64(&b->rc, cur + 1, cur) == cur) {
            return b;
        }
    }
#else
    int64_t cur = __atomic_load_n(&b->rc, __ATOMIC_RELAXED);
    for (;;) {
        if (cur <= 0 || cur >= INT64_MAX - 1) {
            rt_set_error("sync_shared_clone refcount overflow or dead box");
            return NULL;
        }
        if (__atomic_compare_exchange_n(&b->rc, &cur, cur + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            return b;
        }
    }
#endif
}

int64_t __vss_sync_shared_get_i64(void *box_ptr) {
    if (!box_ptr) {
        rt_set_error("sync_shared_get null pointer");
        return 0;
    }
    VssSyncSharedBox *b = (VssSyncSharedBox *)box_ptr;
    int64_t v = 0;
    if (b->size >= sizeof(int64_t)) memcpy(&v, b->data, sizeof(int64_t));
    else if (b->size > 0) memcpy(&v, b->data, (size_t)b->size);
    return v;
}

void __vss_sync_shared_get(void *box_ptr, void *out_ptr, uint64_t val_size) {
    if (!box_ptr || !out_ptr) {
        rt_set_error("sync_shared_get null pointer");
        return;
    }
    VssSyncSharedBox *b = (VssSyncSharedBox *)box_ptr;
    size_t n = (size_t)(val_size < b->size ? val_size : b->size);
    if (n > 0) memcpy(out_ptr, b->data, n);
}

void *__vss_sync_shared_data_ptr(void *box_ptr) {
    if (!box_ptr) return NULL;
    return ((VssSyncSharedBox *)box_ptr)->data;
}

void __vss_sync_shared_drop(void **slot_ptr) {
    if (!slot_ptr || !*slot_ptr) return;
    VssSyncSharedBox *b = (VssSyncSharedBox *)*slot_ptr;
    *slot_ptr = NULL;
#ifdef _WIN32
    if (InterlockedDecrement64(&b->rc) == 0) {
        if (b->drop_fn) b->drop_fn(b->data);
        free(b);
    }
#else
    if (__atomic_sub_fetch(&b->rc, 1, __ATOMIC_ACQ_REL) == 0) {
        if (b->drop_fn) b->drop_fn(b->data);
        free(b);
    }
#endif
}

/* ---- Mutex[T] ---- */

typedef struct {
    VssLock cs;
    uint64_t size;
    void (*drop_fn)(void *);
    uint8_t data[];
} VssMutexBox;

void *__vss_mutex_new(const void *val_ptr, uint64_t val_size, void (*drop_fn)(void *)) {
    if (val_size > SIZE_MAX - sizeof(VssMutexBox)) {
        rt_set_error("mutex_new size overflow");
        return NULL;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return NULL;
    }
    VssMutexBox *m = (VssMutexBox *)malloc(sizeof(VssMutexBox) + (size_t)val_size);
    if (!m) {
        rt_set_error("out of memory in mutex_new");
        return NULL;
    }
    vss_lock_init(&m->cs);
    m->size = val_size;
    m->drop_fn = drop_fn;
    if (val_ptr && val_size > 0) memcpy(m->data, val_ptr, (size_t)val_size);
    else if (val_size > 0) memset(m->data, 0, (size_t)val_size);
    return m;
}

int64_t __vss_mutex_get_i64(void *m_ptr) {
    if (!m_ptr) {
        rt_set_error("mutex_get null pointer");
        return 0;
    }
    VssMutexBox *m = (VssMutexBox *)m_ptr;
    vss_lock_acquire(&m->cs);
    int64_t v = 0;
    if (m->size >= sizeof(int64_t)) memcpy(&v, m->data, sizeof(int64_t));
    vss_lock_release(&m->cs);
    return v;
}

void __vss_mutex_get(void *m_ptr, void *out_ptr, uint64_t val_size) {
    if (!m_ptr || !out_ptr) {
        rt_set_error("mutex_get null pointer");
        return;
    }
    VssMutexBox *m = (VssMutexBox *)m_ptr;
    vss_lock_acquire(&m->cs);
    size_t n = (size_t)(val_size < m->size ? val_size : m->size);
    if (n > 0) memcpy(out_ptr, m->data, n);
    vss_lock_release(&m->cs);
}

void __vss_mutex_set_i64(void *m_ptr, int64_t val) {
    if (!m_ptr) {
        rt_set_error("mutex_set null pointer");
        return;
    }
    VssMutexBox *m = (VssMutexBox *)m_ptr;
    vss_lock_acquire(&m->cs);
    if (m->size >= sizeof(int64_t)) memcpy(m->data, &val, sizeof(int64_t));
    vss_lock_release(&m->cs);
}

void __vss_mutex_set(void *m_ptr, const void *val_ptr, uint64_t val_size) {
    if (!m_ptr || !val_ptr) {
        rt_set_error("mutex_set null pointer");
        return;
    }
    VssMutexBox *m = (VssMutexBox *)m_ptr;
    vss_lock_acquire(&m->cs);
    size_t n = (size_t)(val_size < m->size ? val_size : m->size);
    if (n > 0) memcpy(m->data, val_ptr, n);
    vss_lock_release(&m->cs);
}

#define VSS_DEF_MUTEX_ADD(SUFFIX, CTYPE) \
CTYPE __vss_mutex_add_##SUFFIX(void *m_ptr, CTYPE delta) { \
    if (!m_ptr) { \
        rt_set_error("mutex_add null pointer"); \
        return (CTYPE)0; \
    } \
    VssMutexBox *m = (VssMutexBox *)m_ptr; \
    vss_lock_acquire(&m->cs); \
    CTYPE v = (CTYPE)0; \
    if (m->size >= sizeof(CTYPE)) { \
        memcpy(&v, m->data, sizeof(CTYPE)); \
        v += delta; \
        memcpy(m->data, &v, sizeof(CTYPE)); \
    } \
    vss_lock_release(&m->cs); \
    return v; \
}

VSS_DEF_MUTEX_ADD(i8, int8_t)
VSS_DEF_MUTEX_ADD(i16, int16_t)
VSS_DEF_MUTEX_ADD(i32, int32_t)
VSS_DEF_MUTEX_ADD(i64, int64_t)
VSS_DEF_MUTEX_ADD(u8, uint8_t)
VSS_DEF_MUTEX_ADD(u16, uint16_t)
VSS_DEF_MUTEX_ADD(u32, uint32_t)
VSS_DEF_MUTEX_ADD(u64, uint64_t)
VSS_DEF_MUTEX_ADD(f32, float)
VSS_DEF_MUTEX_ADD(f64, double)
#undef VSS_DEF_MUTEX_ADD

void __vss_mutex_drop(void **slot_ptr) {
    if (!slot_ptr || !*slot_ptr) return;
    VssMutexBox *m = (VssMutexBox *)*slot_ptr;
    *slot_ptr = NULL;
    vss_lock_destroy(&m->cs);
    if (m->drop_fn) m->drop_fn(m->data);
    free(m);
}

/* ---- Channel[T] ---- */

typedef struct {
    VssLock cs;
    VssCond not_full;
    VssCond not_empty;
    uint64_t cap;
    uint64_t head;
    uint64_t tail;
    uint64_t count;
    uint64_t elem_size;
    uint8_t is_text;
    uint8_t closed;
    uint8_t *buf;
} VssChannelBox;

void *__vss_channel_new(int64_t cap, uint64_t elem_size, uint8_t is_text) {
    if (cap <= 0) cap = 1;
    if ((uint64_t)cap > SIZE_MAX / (elem_size ? elem_size : 1)) {
        rt_set_error("channel capacity overflow");
        return NULL;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return NULL;
    }
    VssChannelBox *ch = (VssChannelBox *)calloc(1, sizeof(VssChannelBox));
    if (!ch) {
        rt_set_error("out of memory allocating channel");
        return NULL;
    }
    ch->buf = (uint8_t *)calloc((size_t)cap, (size_t)(elem_size ? elem_size : 1));
    if (!ch->buf) {
        free(ch);
        rt_set_error("out of memory allocating channel buffer");
        return NULL;
    }
    vss_lock_init(&ch->cs);
    vss_cond_init(&ch->not_full);
    vss_cond_init(&ch->not_empty);
    ch->cap = (uint64_t)cap;
    ch->elem_size = elem_size;
    ch->is_text = is_text;
    return ch;
}

uint8_t __vss_channel_send(void *ch_ptr, void *val_ptr) {
    if (!ch_ptr || !val_ptr) {
        rt_set_error("channel_send null pointer");
        return 0;
    }
    VssChannelBox *ch = (VssChannelBox *)ch_ptr;
    vss_lock_acquire(&ch->cs);
    while (ch->count == ch->cap && !ch->closed) {
        vss_cond_wait(&ch->not_full, &ch->cs);
    }
    if (ch->closed) {
        vss_lock_release(&ch->cs);
        /* Ownership was moved into send; drop & zero Text so caller/temp never leaks! */
        if (ch->is_text) {
            __vss_text_drop((VssNativeText *)val_ptr);
        }
        return 0;
    }
    uint8_t *slot = ch->buf + (ch->tail * ch->elem_size);
    memcpy(slot, val_ptr, (size_t)ch->elem_size);
    if (ch->is_text) {
        memset(val_ptr, 0, (size_t)ch->elem_size);
    }
    ch->tail = (ch->tail + 1) % ch->cap;
    ch->count++;
    vss_cond_signal(&ch->not_empty);
    vss_lock_release(&ch->cs);
    return 1;
}

uint8_t __vss_channel_recv(void *ch_ptr, void *out_ptr) {
    if (!ch_ptr || !out_ptr) {
        rt_set_error("channel_recv null pointer");
        return 0;
    }
    VssChannelBox *ch = (VssChannelBox *)ch_ptr;
    vss_lock_acquire(&ch->cs);
    while (ch->count == 0 && !ch->closed) {
        vss_cond_wait(&ch->not_empty, &ch->cs);
    }
    if (ch->count == 0 && ch->closed) {
        memset(out_ptr, 0, (size_t)ch->elem_size);
        vss_lock_release(&ch->cs);
        rt_set_error("channel closed while receiving");
        return 0;
    }
    uint8_t *slot = ch->buf + (ch->head * ch->elem_size);
    memcpy(out_ptr, slot, (size_t)ch->elem_size);
    memset(slot, 0, (size_t)ch->elem_size);
    ch->head = (ch->head + 1) % ch->cap;
    ch->count--;
    vss_cond_signal(&ch->not_full);
    vss_lock_release(&ch->cs);
    return 1;
}

void __vss_channel_close(void *ch_ptr) {
    if (!ch_ptr) return;
    VssChannelBox *ch = (VssChannelBox *)ch_ptr;
    vss_lock_acquire(&ch->cs);
    ch->closed = 1;
    vss_cond_broadcast(&ch->not_full);
    vss_cond_broadcast(&ch->not_empty);
    vss_lock_release(&ch->cs);
}

void __vss_channel_drop(void **slot_ptr) {
    if (!slot_ptr || !*slot_ptr) return;
    VssChannelBox *ch = (VssChannelBox *)*slot_ptr;
    *slot_ptr = NULL;
    vss_lock_acquire(&ch->cs);
    if (ch->is_text) {
        for (uint64_t i = 0; i < ch->count; i++) {
            uint64_t idx = (ch->head + i) % ch->cap;
            __vss_text_drop((VssNativeText *)(ch->buf + (idx * ch->elem_size)));
        }
    }
    ch->count = 0;
    vss_lock_release(&ch->cs);
    vss_cond_destroy(&ch->not_full);
    vss_cond_destroy(&ch->not_empty);
    vss_lock_destroy(&ch->cs);
    free(ch->buf);
    free(ch);
}

/* ---- Thread / JoinHandle[R] ---- */

typedef struct {
#ifdef _WIN32
    HANDLE th;
#else
    pthread_t th;
#endif
    void (*trampoline)(void *arg, void *ret);
    uint8_t *arg_buf;
    uint64_t arg_size;
    uint8_t *ret_buf;
    uint64_t ret_size;
    void (*ret_drop_fn)(void *);
    uint8_t child_has_err;
    char child_err_msg[256];
    uint8_t joined;
} VssJoinHandle;

#ifdef _WIN32
static unsigned __stdcall vss_thread_entry(void *raw) {
#else
static void *vss_thread_entry(void *raw) {
#endif
    VssJoinHandle *jh = (VssJoinHandle *)raw;
    __vss_rt_clear_error();
    jh->trampoline(jh->arg_buf, jh->ret_buf);
    if (__vss_rt_has_error()) {
        jh->child_has_err = 1;
        snprintf(jh->child_err_msg, sizeof(jh->child_err_msg), "%s", __vss_rt_last_error());
    }
    __vss_rt_clear_error();
    return 0;
}

void *__vss_thread_spawn(void (*trampoline)(void *, void *),
                           void *arg_ptr,
                           uint64_t arg_size,
                           uint64_t ret_size,
                           uint8_t move_arg,
                           void (*ret_drop_fn)(void *)) {
    if (!trampoline) {
        rt_set_error("thread_spawn null entry");
        return NULL;
    }
    if (rt_should_inject_fail()) {
        rt_set_error("injected allocation failure");
        return NULL;
    }

    VssJoinHandle *jh = (VssJoinHandle *)calloc(1, sizeof(VssJoinHandle));
    if (!jh) {
        rt_set_error("out of memory in thread_spawn");
        return NULL;
    }
    jh->trampoline = trampoline;
    jh->arg_size = arg_size;
    jh->ret_size = ret_size;
    jh->ret_drop_fn = ret_drop_fn;
    if (arg_size > 0) {
        jh->arg_buf = (uint8_t *)calloc(1, (size_t)arg_size);
        if (!jh->arg_buf) {
            free(jh);
            rt_set_error("out of memory for thread arg");
            return NULL;
        }
        if (arg_ptr) memcpy(jh->arg_buf, arg_ptr, (size_t)arg_size);
    }
    if (ret_size > 0) {
        jh->ret_buf = (uint8_t *)calloc(1, (size_t)ret_size);
        if (!jh->ret_buf) {
            free(jh->arg_buf);
            free(jh);
            rt_set_error("out of memory for thread ret");
            return NULL;
        }
    }
#ifdef _WIN32
    uintptr_t h = _beginthreadex(NULL, 0, vss_thread_entry, jh, 0, NULL);
    if (h == 0) {
        free(jh->ret_buf);
        free(jh->arg_buf);
        free(jh);
        rt_set_error("thread creation failed");
        return NULL;
    }
    jh->th = (HANDLE)h;
#else
    if (pthread_create(&jh->th, NULL, vss_thread_entry, jh) != 0) {
        free(jh->ret_buf);
        free(jh->arg_buf);
        free(jh);
        rt_set_error("thread creation failed");
        return NULL;
    }
#endif
    /* Ownership transferred to child thread only after OS thread creation succeeds! */
    if (move_arg && arg_ptr && arg_size > 0) {
        memset(arg_ptr, 0, (size_t)arg_size);
    }
    return jh;
}

uint8_t __vss_thread_join(void **handle_slot, void *out_ret) {
    if (!handle_slot || !*handle_slot) {
        rt_set_error("invalid or already joined thread handle");
        return 0;
    }
    VssJoinHandle *jh = (VssJoinHandle *)*handle_slot;
    *handle_slot = NULL;
    if (!jh->joined) {
#ifdef _WIN32
        WaitForSingleObject(jh->th, INFINITE);
        CloseHandle(jh->th);
#else
        pthread_join(jh->th, NULL);
#endif
        jh->joined = 1;
    }
    uint8_t ok = 1;
    if (jh->child_has_err) {
        rt_set_error(jh->child_err_msg);
        if (out_ret && jh->ret_size > 0) memset(out_ret, 0, (size_t)jh->ret_size);
        ok = 0;
    } else if (out_ret && jh->ret_buf && jh->ret_size > 0) {
        memcpy(out_ret, jh->ret_buf, (size_t)jh->ret_size);
    }
    free(jh->arg_buf);
    free(jh->ret_buf);
    free(jh);
    return ok;
}

void __vss_join_handle_drop(void **handle_slot) {
    if (!handle_slot || !*handle_slot) return;
    VssJoinHandle *jh = (VssJoinHandle *)*handle_slot;
    *handle_slot = NULL;
    if (!jh->joined) {
#ifdef _WIN32
        WaitForSingleObject(jh->th, INFINITE);
        CloseHandle(jh->th);
#else
        pthread_join(jh->th, NULL);
#endif
        jh->joined = 1;
        if (!jh->child_has_err && jh->ret_drop_fn && jh->ret_buf) {
            jh->ret_drop_fn(jh->ret_buf);
        }
    }
    free(jh->arg_buf);
    free(jh->ret_buf);
    free(jh);
}

int main(void) {
    __vss_rt_clear_error();
    __main__();
    if (__vss_rt_has_error()) {
        fprintf(stderr, "runtime error: %s.\n", __vss_rt_last_error());
        return 1;
    }
    return 0;
}
