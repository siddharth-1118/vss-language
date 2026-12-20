#include <stdint.h>
#include <stdio.h>

extern int64_t sys_fib(int64_t n);
extern int64_t sys_sum_sq(int64_t n);

int main(void) {
    int64_t f = sys_fib(10);
    int64_t s = sys_sum_sq(10);
    printf("NATIVE_SMOKE fib10=%lld sum_sq10=%lld\n", (long long)f, (long long)s);
    if (f != 55 || s != 385) {
        fprintf(stderr, "NATIVE_SMOKE FAIL: expected fib10=55, sum_sq10=385\n");
        return 1;
    }
    return 0;
}
