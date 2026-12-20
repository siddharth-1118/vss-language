#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *ptr;
    uint64_t len;
    uint64_t cap;
} VssNativeText;

uint8_t __vss_rt_has_error(void) { return 0; }

uint8_t __vss_text_from_literal(const char *lit, uint64_t len, VssNativeText *out) {
    if (!out) return 0;
    size_t alloc_sz = (size_t)len + 1;
    uint8_t *buf = (uint8_t *)malloc(alloc_sz);
    if (!buf) return 0;
    if (lit && len > 0) memcpy(buf, lit, (size_t)len);
    buf[len] = '\0';
    out->ptr = buf;
    out->len = len;
    out->cap = (uint64_t)alloc_sz;
    return 1;
}

void __vss_text_drop(VssNativeText *t) {
    if (!t) return;
    if (t->cap > 0 && t->ptr) free(t->ptr);
    t->ptr = NULL;
    t->len = 0;
    t->cap = 0;
}

void __vss_say_i64(int64_t v) { printf("%lld\n", (long long)v); }
void __vss_say_u64(uint64_t v) { printf("%llu\n", (unsigned long long)v); }
void __vss_say_f64(double v) { printf("%g\n", v); }
void __vss_say_bool(uint8_t v) { printf("%s\n", v ? "yes" : "no"); }
void __vss_say_text(const VssNativeText *t) {
    if (t && t->ptr && t->len > 0) fwrite(t->ptr, 1, (size_t)t->len, stdout);
    putchar('\n');
}

/* Compiled natively by Cranelift in m10_suite.obj */
extern void echo_text(VssNativeText *sret, const VssNativeText *t);
extern int64_t text_roundtrip(void);
extern int64_t array_ops(int64_t idx);
extern int64_t array_text_drop(void);
extern int64_t shape_and_proj(void);
extern int64_t tuple_and_option(void);
extern int64_t choice_test(uint32_t c);
extern int64_t branch_text_drop(uint8_t flag);
extern int64_t early_return_text(uint8_t flag);
extern int64_t large_text_test(void);

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--trap-oob") == 0) {
        volatile int64_t r = array_ops(4);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--trap-neg-oob") == 0) {
        volatile int64_t r = array_ops(-1);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }

    /* 1. Text ABI (C <-> VSS sret + arg + move-ownership transfer + idempotent drop) */
    VssNativeText in_t, out_t;
    __vss_text_from_literal("hello_m10", 9, &in_t);
    echo_text(&out_t, &in_t); /* ownership of in_t moves into echo_text -> out_t */
    assert(out_t.len == 9 && memcmp(out_t.ptr, "hello_m10", 9) == 0);
    __vss_text_drop(&out_t);
    __vss_text_drop(&out_t); /* idempotent double-drop safe */

    assert(text_roundtrip() == 1);

    /* 2. Fixed-size array ops + dynamic in-bounds indexing */
    assert(array_ops(0) == 10 + 99);
    assert(array_ops(2) == 30 + 99);
    assert(array_ops(3) == 40 + 99);
    assert(array_text_drop() == 2);

    /* 3. Shape reversed-key init, nested Shape, edit Outer ref projection: 150 + 5 + 7 = 162 */
    assert(shape_and_proj() == 162);

    /* 4. Tuple & Option[Text] with non-Copy drop */
    assert(tuple_and_option() == 33);

    /* 5. Choices unit variant discrimination */
    assert(choice_test(0) == 1); /* Red */
    assert(choice_test(1) == 2); /* Green */
    assert(choice_test(2) == 3); /* Blue */

    /* 6. Branch-dependent & early-return Text drop */
    assert(branch_text_drop(1) == 10);
    assert(branch_text_drop(0) == 20);
    assert(early_return_text(1) == 77);
    assert(early_return_text(0) == 88);

    /* 7. Large Text (4096 bytes) via C ABI + VSS native */
    char big_buf[4097];
    memset(big_buf, 'Z', 4096);
    big_buf[4096] = '\0';
    VssNativeText big_in, big_out;
    __vss_text_from_literal(big_buf, 4096, &big_in);
    echo_text(&big_out, &big_in);
    assert(big_out.len == 4096 && memcmp(big_out.ptr, big_buf, 4096) == 0);
    __vss_text_drop(&big_out);
    assert(large_text_test() == 4096);

    printf("[PASS] M10 Native Verifier: Text ABI/drop (incl 4KB), [T;N] + bounds, Shape/Outer/edit proj, Tuple, Option[Text], Choices, branch/early drops\n");
    return 0;
}
