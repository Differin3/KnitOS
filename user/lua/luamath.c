/* Minimal libm / time / locale shim for embedded Lua 5.4. */
#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <locale.h>
#include <signal.h>
#include <errno.h>
#include "../syscall.h"

double fabs(double x) { return x < 0 ? -x : x; }
double floor(double x) {
    if (x != x || x > 9.0e18 || x < -9.0e18) return x;
    long long i = (long long)x;
    if ((double)i > x) i--;
    return (double)i;
}
double ceil(double x) {
    if (x != x || x > 9.0e18 || x < -9.0e18) return x;
    long long i = (long long)x;
    if ((double)i < x) i++;
    return (double)i;
}
double trunc(double x) { return x < 0 ? ceil(x) : floor(x); }
double round(double x) { return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5); }
double fmod(double x, double y) {
    if (y == 0.0) return 0.0 / 0.0;
    double q = x / y;
    if (q != q || q > 9.0e18 || q < -9.0e18) return 0.0;
    return x - (double)(long long)q * y;
}
double sqrt(double x) {
    double r;
    __asm__ volatile("fsqrt" : "=t"(r) : "0"(x));
    return r;
}
double sin(double x) {
    double r;
    __asm__ volatile("fsin" : "=t"(r) : "0"(x));
    return r;
}
double cos(double x) {
    double r;
    __asm__ volatile("fcos" : "=t"(r) : "0"(x));
    return r;
}
double tan(double x) { return sin(x) / cos(x); }
double atan2(double y, double x) {
    double r;
    __asm__ volatile("fldl %1; fldl %2; fpatan; fstpl %0"
                     : "=m"(r) : "m"(y), "m"(x));
    return r;
}
double atan(double x) { return atan2(x, 1.0); }
double asin(double x) { return atan2(x, sqrt(1.0 - x * x)); }
double acos(double x) { return atan2(sqrt(1.0 - x * x), x); }
double log(double x) {
    double r;
    __asm__ volatile("fldln2; fldl %1; fyl2x; fstpl %0" : "=m"(r) : "m"(x));
    return r;
}
double log10(double x) {
    double r;
    __asm__ volatile("fldlg2; fldl %1; fyl2x; fstpl %0" : "=m"(r) : "m"(x));
    return r;
}
double log2(double x) { return log(x) * 1.4426950408889634; }
double exp(double x) {
    if (x > 709.0) return 1.0 / 0.0;
    if (x < -745.0) return 0.0;
    double kf = floor(x / 0.6931471805599453 + 0.5);
    int k = (int)kf;
    double r = x - kf * 0.6931471805599453;
    double e = 1.0, term = 1.0;
    for (int i = 1; i <= 14; i++) { term *= r / i; e += term; }
    while (k > 0) { e *= 2.0; k--; }
    while (k < 0) { e *= 0.5; k++; }
    return e;
}
double pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (y == (double)(long long)y && y > -1000.0 && y < 1000.0) {
        long long n = (long long)y;
        int neg = n < 0;
        if (neg) n = -n;
        double r = 1.0, b = x;
        while (n) {
            if (n & 1) r *= b;
            b *= b;
            n >>= 1;
        }
        return neg ? 1.0 / r : r;
    }
    if (x <= 0.0) return 0.0 / 0.0;
    return exp(y * log(x));
}
double ldexp(double x, int e) {
    while (e > 0) { x *= 2.0; e--; }
    while (e < 0) { x *= 0.5; e++; }
    return x;
}
double frexp(double x, int* e) {
    int k = 0;
    if (x == 0.0 || x != x) { if (e) *e = 0; return x; }
    int sign = x < 0; if (sign) x = -x;
    while (x >= 1.0) { x *= 0.5; k++; }
    while (x < 0.5) { x *= 2.0; k--; }
    if (e) *e = k;
    return sign ? -x : x;
}
double modf(double x, double* ip) {
    double t = trunc(x);
    if (ip) *ip = t;
    return x - t;
}
double sinh(double x) { double e = exp(x); return (e - 1.0 / e) * 0.5; }
double cosh(double x) { double e = exp(x); return (e + 1.0 / e) * 0.5; }
double tanh(double x) { double e = exp(2.0 * x); return (e - 1.0) / (e + 1.0); }
double fmin(double a, double b) { return a < b ? a : b; }
double fmax(double a, double b) { return a > b ? a : b; }
double copysign(double a, double b) { return b < 0 ? -fabs(a) : fabs(a); }

/* ---- time / locale ---- */
time_t time(time_t* t) {
    long v = sys_time();
    if (t) *t = (time_t)v;
    return (time_t)v;
}
clock_t clock(void) {
    struct sysinfo_s si;
    if (sys_sysinfo(&si) == 0) return (clock_t)si.uptime_ms * 1000;
    return 0;
}
double difftime(time_t a, time_t b) { return (double)(a - b); }
static struct tm g_tm;
struct tm* gmtime(const time_t* tp) {
    long s = tp ? (long)*tp : (long)time(0);
    long days = s / 86400;
    long rem = s % 86400;
    if (rem < 0) { rem += 86400; days--; }
    g_tm.tm_hour = (int)(rem / 3600);
    g_tm.tm_min = (int)((rem % 3600) / 60);
    g_tm.tm_sec = (int)(rem % 60);
    g_tm.tm_wday = (int)((days + 4) % 7); if (g_tm.tm_wday < 0) g_tm.tm_wday += 7;
    /* civil_from_days (Howard Hinnant) */
    long z = days + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    g_tm.tm_year = (int)(y - 1900);
    g_tm.tm_mon = (int)m - 1;
    g_tm.tm_mday = (int)d;
    g_tm.tm_yday = 0;
    g_tm.tm_isdst = 0;
    return &g_tm;
}
struct tm* localtime(const time_t* tp) { return gmtime(tp); }
time_t mktime(struct tm* t) {
    if (!t) return -1;
    /* Enough for os.time({year=...,month=...,day=...}). */
    int y = t->tm_year + 1900, m = t->tm_mon + 1;
    if (m <= 2) { y--; m += 12; }
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t->tm_mday - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + (long)doe - 719468;
    return (time_t)(days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec);
}
static void putnum(char* buf, size_t cap, size_t* pos, long v, int width) {
    char tmp[16];
    int n = 0;
    unsigned long u = v < 0 ? (unsigned long)(-v) : (unsigned long)v;
    if (!u) tmp[n++] = '0';
    while (u) { tmp[n++] = (char)('0' + u % 10); u /= 10; }
    while (n < width && n < 15) tmp[n++] = '0';
    while (n > 0 && *pos + 1 < cap) buf[(*pos)++] = tmp[--n];
}
size_t strftime(char* buf, size_t cap, const char* fmt, const struct tm* t) {
    if (!buf || !cap || !fmt || !t) return 0;
    size_t p = 0;
    static const char* wd[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char* mo[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    for (; *fmt && p + 1 < cap; fmt++) {
        if (*fmt != '%') { buf[p++] = *fmt; continue; }
        fmt++;
        switch (*fmt) {
            case 'Y': putnum(buf, cap, &p, t->tm_year + 1900, 4); break;
            case 'm': putnum(buf, cap, &p, t->tm_mon + 1, 2); break;
            case 'd': putnum(buf, cap, &p, t->tm_mday, 2); break;
            case 'H': putnum(buf, cap, &p, t->tm_hour, 2); break;
            case 'M': putnum(buf, cap, &p, t->tm_min, 2); break;
            case 'S': putnum(buf, cap, &p, t->tm_sec, 2); break;
            case 'y': putnum(buf, cap, &p, (t->tm_year + 1900) % 100, 2); break;
            case 'w': putnum(buf, cap, &p, t->tm_wday, 1); break;
            case 'a': { const char* s = wd[t->tm_wday % 7];
                        while (*s && p + 1 < cap) buf[p++] = *s++; break; }
            case 'b': { const char* s = mo[(t->tm_mon + 12) % 12];
                        while (*s && p + 1 < cap) buf[p++] = *s++; break; }
            case 'c': { char tmp[64]; strftime(tmp, sizeof(tmp), "%a %b %d %H:%M:%S %Y", t);
                        for (char* s = tmp; *s && p + 1 < cap; s++) buf[p++] = *s; break; }
            case 'x': { char tmp[32]; strftime(tmp, sizeof(tmp), "%m/%d/%y", t);
                        for (char* s = tmp; *s && p + 1 < cap; s++) buf[p++] = *s; break; }
            case 'X': { char tmp[32]; strftime(tmp, sizeof(tmp), "%H:%M:%S", t);
                        for (char* s = tmp; *s && p + 1 < cap; s++) buf[p++] = *s; break; }
            case '%': buf[p++] = '%'; break;
            case 'Z': buf[p++] = 'U'; if (p + 1 < cap) buf[p++] = 'T'; if (p + 1 < cap) buf[p++] = 'C'; break;
            case 'j': putnum(buf, cap, &p, 1, 3); break;
            default: buf[p++] = '%'; if (p + 1 < cap) buf[p++] = *fmt; break;
        }
    }
    buf[p] = 0;
    return p;
}
static char g_locale_name[] = "C";
char* setlocale(int cat, const char* loc) { (void)cat; (void)loc; return g_locale_name; }
static struct lconv g_lconv = { ".", "", "", "", "", "", "", "", "", "", 127, 127,
                                127, 127, 127, 127, 127, 127 };
struct lconv* localeconv(void) { return &g_lconv; }
sighandler_t signal(int sig, sighandler_t h) { (void)sig; (void)h; return SIG_DFL; }
int raise(int sig) { (void)sig; return 0; }
