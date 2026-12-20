#include <stdint.h>

#ifdef _WIN32
#define VSS_TEST_EXPORT __declspec(dllexport)
#else
#define VSS_TEST_EXPORT __attribute__((visibility("default")))
#endif

VSS_TEST_EXPORT double add_doubles(double a, double b) {
    return a + b;
}

VSS_TEST_EXPORT double mix_call(int a, double b, const char *s, uint8_t *buf, double c) {
    if (buf && s) {
        buf[0] = (uint8_t)s[0];
        buf[1] = (uint8_t)a;
    }
    return (double)a + b + c + 5.0;
}
