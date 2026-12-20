#include <assert.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Symbols compiled natively by Cranelift in m9_1_suite.obj */
extern int8_t i8_ops(int8_t a, int8_t b);
extern uint8_t u8_lt(uint8_t a, uint8_t b);
extern int16_t i16_sub(int16_t a, int16_t b);
extern uint16_t u16_mul(uint16_t a, uint16_t b);
extern int32_t i32_div(int32_t a, int32_t b);
extern uint32_t u32_rem(uint32_t a, uint32_t b);
extern uint8_t i64_lt(int64_t a, int64_t b);
extern uint8_t u64_lt(uint64_t a, uint64_t b);
extern int64_t i64_div(int64_t a, int64_t b);
extern int64_t i64_rem(int64_t a, int64_t b);
extern int8_t cast_i64_to_i8(int64_t x);
extern uint64_t cast_u8_to_u64(uint8_t x);
extern int64_t cast_f64_to_i64(double x);
extern double cast_f32_to_f64(float x);
extern uint8_t f64_eq(double a, double b);
extern uint8_t f64_ne(double a, double b);
extern uint8_t f64_lt(double a, double b);
extern void add_via_refs(int64_t *dst, const int64_t *src);
extern int64_t *pick_ref(uint8_t cond, int64_t *a, int64_t *b);
extern int64_t test_ref_lifecycle(void);
extern int64_t fib_rec(int64_t n);
extern int64_t nested_call(int64_t n);
extern int64_t sum8(int64_t a, int64_t b, int64_t c, int64_t d,
                    int64_t e, int64_t f, int64_t g, int64_t h);

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--trap-div-zero") == 0) {
        volatile int64_t r = i64_div(10, 0);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--trap-rem-zero") == 0) {
        volatile int64_t r = i64_rem(10, 0);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--trap-min-div-neg1") == 0) {
        volatile int64_t r = i64_div(INT64_MIN, -1);
        printf("UNEXPECTED=%lld\n", (long long)r);
        return 0;
    }

    /* 1. Integer widths & signed/unsigned arithmetic */
    assert(i8_ops(100, 27) == 127);
    assert(i8_ops(-100, -28) == -128);
    assert(u8_lt(255, 1) == 0);
    assert(u8_lt(1, 255) == 1);
    assert(i16_sub(-32000, 768) == -32768);
    assert(u16_mul(256, 255) == 65280);
    assert(i32_div(INT32_MIN, 2) == (INT32_MIN / 2));
    assert(u32_rem(UINT32_MAX, 10) == (UINT32_MAX % 10));

    /* 2. Signed vs unsigned 64-bit comparison */
    assert(i64_lt(-1, 1) == 1);
    assert(u64_lt(UINT64_MAX, 1) == 0);
    assert(i64_div(-100, 7) == -14);
    assert(i64_rem(-100, 7) == -2);

    /* 3. Casts (narrowing, widening, float<->int saturation) */
    assert(cast_i64_to_i8(0x1FF) == -1);
    assert(cast_u8_to_u64(250) == 250ULL);
    assert(cast_f32_to_f64(-1.5f) == -1.5);
    assert(cast_f64_to_i64(NAN) == 0);
    assert(cast_f64_to_i64(INFINITY) == INT64_MAX);
    assert(cast_f64_to_i64(-INFINITY) == INT64_MIN);

    /* 4. IEEE-754 floating-point edge cases */
    assert(f64_eq(-0.0, 0.0) == 1);
    assert(f64_eq(NAN, NAN) == 0);
    assert(f64_ne(NAN, NAN) == 1);
    assert(f64_lt(NAN, 1.0) == 0);
    assert(f64_lt(-INFINITY, INFINITY) == 1);

    /* 5. References, stack slots, parameter/return refs, and C<->VSS interop */
    int64_t a = 100, b = 200;
    int64_t *picked = pick_ref(1, &a, &b);
    assert(picked == &a);
    add_via_refs(picked, &b);
    assert(a == 300 && b == 200);
    assert(test_ref_lifecycle() == 55);

    /* 6. Recursion, nested calls & 8-argument Windows x64 ABI */
    assert(fib_rec(10) == 55);
    assert(nested_call(10) == 89);
    assert(sum8(1, 2, 3, 4, 5, 6, 7, 8) == 36);

    printf("[PASS] M9.1 Native Verifier: i8..u64 boundaries, NaN/Inf/-0.0, refs, recursion, 8-arg Win64 ABI\n");
    return 0;
}
