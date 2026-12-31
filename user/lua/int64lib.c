/* Minimal 64-bit division/modulo helpers normally provided by libgcc. */
#include <stdint.h>

uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t* rem) {
    if (d == 0) { if (rem) *rem = 0; return 0; }
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= ((uint64_t)1 << i); }
    }
    if (rem) *rem = r;
    return q;
}
uint64_t __udivdi3(uint64_t a, uint64_t b) { return __udivmoddi4(a, b, 0); }
uint64_t __umoddi3(uint64_t a, uint64_t b) {
    uint64_t r;
    __udivmoddi4(a, b, &r);
    return r;
}
int64_t __divdi3(int64_t a, int64_t b) {
    int neg = (a < 0) != (b < 0);
    uint64_t ua = a < 0 ? (uint64_t)(-a) : (uint64_t)a;
    uint64_t ub = b < 0 ? (uint64_t)(-b) : (uint64_t)b;
    uint64_t q = __udivmoddi4(ua, ub, 0);
    return neg ? -(int64_t)q : (int64_t)q;
}
int64_t __moddi3(int64_t a, int64_t b) {
    uint64_t ua = a < 0 ? (uint64_t)(-a) : (uint64_t)a;
    uint64_t ub = b < 0 ? (uint64_t)(-b) : (uint64_t)b;
    uint64_t r;
    __udivmoddi4(ua, ub, &r);
    return a < 0 ? -(int64_t)r : (int64_t)r;
}
int64_t __divmoddi4(int64_t a, int64_t b, int64_t* rem) {
    uint64_t ua = a < 0 ? (uint64_t)(-a) : (uint64_t)a;
    uint64_t ub = b < 0 ? (uint64_t)(-b) : (uint64_t)b;
    uint64_t r;
    uint64_t q = __udivmoddi4(ua, ub, &r);
    if (rem) *rem = a < 0 ? -(int64_t)r : (int64_t)r;
    return ((a < 0) != (b < 0)) ? -(int64_t)q : (int64_t)q;
}
