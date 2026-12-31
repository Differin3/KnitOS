/* Minimal libc shim for embedded Lua 5.4 on KnitOS. */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include "../syscall.h"

int errno;
char** g_lua_envp;

struct _lua_FILE {
    int fd;
    int eof;
    int err;
    int has_ungot;
    unsigned char ungot;
    int owned;
};
typedef struct _lua_FILE FILE;
static FILE g_stdin = {0, 0, 0, 0, 0, 0};
static FILE g_stdout = {1, 0, 0, 0, 0, 0};
static FILE g_stderr = {2, 0, 0, 0, 0, 0};
FILE* stdin = &g_stdin;
FILE* stdout = &g_stdout;
FILE* stderr = &g_stderr;

typedef struct {
    char* buf;
    size_t cap;
    size_t len;
} Sink;

static void sk_put(Sink* s, char c) {
    if (s->buf && s->len + 1 < s->cap) s->buf[s->len] = c;
    s->len++;
}
static void sk_str(Sink* s, const char* p) {
    while (p && *p) sk_put(s, *p++);
}
static void sk_pad(Sink* s, char c, int n) {
    while (n-- > 0) sk_put(s, c);
}
static void sk_field(Sink* s, const char* str, int width, int left, int zero) {
    int n = (int)strlen(str);
    if (n >= width) { sk_str(s, str); return; }
    int pad = width - n;
    if (left) { sk_str(s, str); sk_pad(s, ' ', pad); }
    else if (zero && (str[0] == '-' || str[0] == '+' || str[0] == ' ')) {
        sk_put(s, str[0]);
        sk_pad(s, '0', pad);
        sk_str(s, str + 1);
    } else {
        sk_pad(s, zero ? '0' : ' ', pad);
        sk_str(s, str);
    }
}
static void utoa_buf(unsigned long long v, int base, int upper, char* out) {
    char tmp[70];
    int n = 0;
    const char* dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!v) tmp[n++] = '0';
    while (v) { tmp[n++] = dg[v % (unsigned)base]; v /= (unsigned)base; }
    int k = 0;
    while (n > 0) out[k++] = tmp[--n];
    out[k] = 0;
}

/* ---- floating-point formatting (%.f / %e / %g) ---- */
static int fdigits(double v, int sig, char* d, int* pe) {
    int e = 0;
    if (sig < 1) sig = 1;
    if (sig > 60) sig = 60;
    if (v == 0.0) {
        for (int i = 0; i < sig; i++) d[i] = '0';
        d[sig] = 0;
        *pe = 0;
        return sig;
    }
    while (v >= 10.0) { v /= 10.0; e++; }
    while (v < 1.0) { v *= 10.0; e--; }
    for (int i = 0; i < sig; i++) {
        int dig = (int)v;
        if (dig < 0) dig = 0;
        if (dig > 9) dig = 9;
        d[i] = (char)('0' + dig);
        v = (v - (double)dig) * 10.0;
    }
    if (v >= 5.0) {
        int i = sig - 1;
        while (i >= 0 && d[i] == '9') { d[i] = '0'; i--; }
        if (i >= 0) d[i] = (char)(d[i] + 1);
        else { d[0] = '1'; for (int k = 1; k < sig; k++) d[k] = '0'; e++; }
    }
    d[sig] = 0;
    *pe = e;
    return sig;
}
static char* put_exp(char* q, int e, char ec) {
    *q++ = ec;
    if (e < 0) { *q++ = '-'; e = -e; } else *q++ = '+';
    if (e < 10) *q++ = '0';
    if (e >= 100) { *q++ = (char)('0' + e / 100); e %= 100; }
    if (e >= 10) { *q++ = (char)('0' + (e / 10) % 10); }
    *q++ = (char)('0' + e % 10);
    *q = 0;
    return q;
}
static void fmt_float_raw(char* out, double v, char spec, int prec, int alt) {
    char* q = out;
    if (v != v) { strcpy(out, "nan"); return; }
    if (v < 0) { *q++ = '-'; v = -v; }
    if (v > 1.7976931348623157e308) {
        *q++ = 'i'; *q++ = 'n'; *q++ = 'f'; *q = 0; return;
    }
    int p = prec < 0 ? 6 : prec;
    if (p > 50) p = 50;
    int upper = (spec == 'E' || spec == 'G');
    if (spec == 'f' || spec == 'F') {
        int e = 0;
        if (v != 0.0) {
            double t = v;
            while (t >= 10.0) { t /= 10.0; e++; }
            while (t < 1.0) { t *= 10.0; e--; }
        }
        int sig = (e >= 0) ? (e + 1 + p) : (p + e + 1);
        if (sig < 1) sig = 1;
        char d[64];
        int n = fdigits(v, sig, d, &e);
        if (e >= 0) {
            for (int i = 0; i <= e; i++) *q++ = (i < n) ? d[i] : '0';
            if (p > 0) {
                *q++ = '.';
                for (int i = 0; i < p; i++) {
                    int k = e + 1 + i;
                    *q++ = (k < n) ? d[k] : '0';
                }
            }
        } else {
            *q++ = '0';
            if (p > 0) {
                *q++ = '.';
                int z = -e - 1;
                for (int i = 0; i < p; i++) {
                    if (i < z) *q++ = '0';
                    else {
                        int k = i - z;
                        *q++ = (k < n) ? d[k] : '0';
                    }
                }
            }
        }
        *q = 0;
    } else if (spec == 'e' || spec == 'E') {
        int e = 0;
        char d[64];
        int n = fdigits(v, p + 1, d, &e);
        *q++ = d[0];
        if (p > 0 || alt) *q++ = '.';
        for (int i = 1; i <= p; i++) *q++ = (i < n) ? d[i] : '0';
        put_exp(q, e, upper ? 'E' : 'e');
    } else { /* g / G */
        int gp = p == 0 ? 1 : p;
        char d[64];
        int e = 0;
        int n = fdigits(v, gp, d, &e);
        if (e < -4 || e >= gp) {
            *q++ = d[0];
            int frac = gp - 1;
            if (frac > 0 || alt) *q++ = '.';
            for (int i = 1; i < gp; i++) *q++ = (i < n) ? d[i] : '0';
            if (!alt) {
                while (q > out + 1 && q[-1] == '0') q--;
                if (q > out + 1 && q[-1] == '.' && !alt) q--;
            }
            put_exp(q, e, upper ? 'E' : 'e');
        } else {
            int dec = gp - 1 - e;
            if (dec < 0) dec = 0;
            if (e >= 0) {
                for (int i = 0; i <= e; i++) *q++ = (i < n) ? d[i] : '0';
                if (dec > 0) {
                    *q++ = '.';
                    for (int i = 0; i < dec; i++) {
                        int k = e + 1 + i;
                        *q++ = (k < n) ? d[k] : '0';
                    }
                }
            } else {
                *q++ = '0';
                if (dec > 0) {
                    *q++ = '.';
                    int z = -e - 1;
                    for (int i = 0; i < dec; i++) {
                        if (i < z) *q++ = '0';
                        else {
                            int k = i - z;
                            *q++ = (k < n) ? d[k] : '0';
                        }
                    }
                }
            }
            if (!alt) {
                while (q > out + 1 && q[-1] == '0') q--;
                if (q > out + 1 && q[-1] == '.') q--;
            }
            *q = 0;
        }
    }
}

static int fmt_core(Sink* s, const char* fmt, va_list ap) {
    while (*fmt) {
        if (*fmt != '%') { sk_put(s, *fmt++); continue; }
        fmt++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;;) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zero = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '#') alt = 1;
            else break;
            fmt++;
        }
        int width = 0;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; if (width < 0) { left = 1; width = -width; } }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
            if (prec < 0) prec = 0;
        }
        int lng = 0; /* 0=int, 1=long, 2=long long */
        if (*fmt == 'l') { fmt++; lng = 1; if (*fmt == 'l') { fmt++; lng = 2; } }
        else if (*fmt == 'z' || *fmt == 't' || *fmt == 'j') { fmt++; lng = 1; }
        else if (*fmt == 'h') { fmt++; if (*fmt == 'h') fmt++; }
        char conv = *fmt ? *fmt++ : 0;
        if (!conv) break;
        char nb[256];
        if (conv == 'd' || conv == 'i') {
            long long v = lng == 2 ? va_arg(ap, long long) :
                          lng == 1 ? (long long)va_arg(ap, long) :
                                     (long long)va_arg(ap, int);
            int neg = v < 0;
            unsigned long long uv = neg ? (unsigned long long)(-v) : (unsigned long long)v;
            char tmp[40];
            utoa_buf(uv, 10, 0, tmp);
            int k = 0;
            if (neg) nb[k++] = '-';
            else if (plus) nb[k++] = '+';
            else if (space) nb[k++] = ' ';
            char full[80];
            int f = 0;
            for (int i = 0; i < k; i++) full[f++] = nb[i];
            for (int i = 0; tmp[i]; i++) full[f++] = tmp[i];
            full[f] = 0;
            sk_field(s, full, width, left, zero);
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            unsigned long long v = lng == 2 ? va_arg(ap, unsigned long long) :
                                   lng == 1 ? (unsigned long long)va_arg(ap, unsigned long) :
                                              (unsigned long long)va_arg(ap, unsigned int);
            char full[80];
            if (alt && conv == 'x') { full[0] = '0'; full[1] = 'x'; }
            else if (alt && conv == 'X') { full[0] = '0'; full[1] = 'X'; }
            else full[0] = 0;
            char tmp[70];
            utoa_buf(v, conv == 'o' ? 8 : 16, conv == 'X', tmp);
            strcat(full, tmp);
            sk_field(s, full, width, left, zero);
        } else if (conv == 'c') {
            char full[2];
            full[0] = (char)va_arg(ap, int);
            full[1] = 0;
            sk_field(s, full, width, left, 0);
        } else if (conv == 's') {
            const char* str = va_arg(ap, const char*);
            if (!str) str = "(null)";
            if (prec >= 0) {
                char tmp[512];
                int n = 0;
                while (str[n] && n < prec && n < (int)sizeof(tmp) - 1) { tmp[n] = str[n]; n++; }
                tmp[n] = 0;
                sk_field(s, tmp, width, left, 0);
            } else {
                sk_field(s, str, width, left, 0);
            }
        } else if (conv == 'p') {
            char tmp[70];
            utoa_buf((unsigned long)(uintptr_t)va_arg(ap, void*), 16, 0, tmp);
            char full[80];
            strcpy(full, "0x");
            strcat(full, tmp);
            sk_field(s, full, width, left, 0);
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' ||
                   conv == 'g' || conv == 'G') {
            double v = va_arg(ap, double);
            fmt_float_raw(nb, v, conv, prec, alt);
            sk_field(s, nb, width, left, zero);
        } else if (conv == '%') {
            sk_put(s, '%');
        } else {
            sk_put(s, '%');
            sk_put(s, conv);
        }
    }
    return (int)s->len;
}

int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap) {
    Sink s = { buf, cap, 0 };
    va_list cp;
    va_copy(cp, ap);
    int n = fmt_core(&s, fmt, cp);
    va_end(cp);
    if (cap) {
        size_t t = s.len < cap ? s.len : cap - 1;
        buf[t] = 0;
    }
    return n;
}
int snprintf(char* buf, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}
int vsprintf(char* buf, const char* fmt, va_list ap) {
    return vsnprintf(buf, 0x40000000u, fmt, ap);
}
int sprintf(char* buf, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}
int vfprintf(FILE* f, const char* fmt, va_list ap) {
    va_list cp;
    va_copy(cp, ap);
    int need = vsnprintf(0, 0, fmt, cp);
    va_end(cp);
    if (need < 0) return -1;
    char* buf = (char*)malloc((size_t)need + 1);
    if (!buf) return -1;
    va_copy(cp, ap);
    vsnprintf(buf, (size_t)need + 1, fmt, cp);
    va_end(cp);
    fwrite(buf, 1, (size_t)need, f);
    free(buf);
    return need;
}
int fprintf(FILE* f, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}
int vprintf(const char* fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vprintf(fmt, ap);
    va_end(ap);
    return n;
}

/* ---- FILE streams ---- */
FILE* fopen(const char* path, const char* mode) {
    int flags;
    if (!path || !mode) return 0;
    if (mode[0] == 'r') flags = O_RDONLY;
    else if (mode[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    else return 0;
    if (strchr(mode, '+')) flags = (flags & ~(O_RDONLY | O_WRONLY)) | O_RDWR;
    int fd = (int)sys_open(path, flags, 0644);
    if (fd < 0) return 0;
    FILE* f = (FILE*)malloc(sizeof(FILE));
    if (!f) { sys_close(fd); return 0; }
    f->fd = fd; f->eof = 0; f->err = 0; f->has_ungot = 0; f->ungot = 0; f->owned = 1;
    return f;
}
FILE* freopen(const char* path, const char* mode, FILE* f) {
    if (f && f->owned) fclose(f);
    return fopen(path, mode);
}
int fclose(FILE* f) {
    if (!f) return EOF;
    if (!f->owned) return 0;
    int r = (int)sys_close(f->fd);
    free(f);
    return r < 0 ? EOF : 0;
}
int fflush(FILE* f) { (void)f; return 0; }
int ferror(FILE* f) { return f ? f->err : 1; }
int feof(FILE* f) { return f ? f->eof : 1; }
void clearerr(FILE* f) { if (f) { f->err = 0; f->eof = 0; } }
size_t fread(void* ptr, size_t size, size_t nmemb, FILE* f) {
    if (!f || !ptr || size == 0 || nmemb == 0) return 0;
    unsigned char* p = (unsigned char*)ptr;
    size_t want = size * nmemb, got = 0;
    if (f->has_ungot) { p[got++] = f->ungot; f->has_ungot = 0; if (got == want) return nmemb; }
    while (got < want) {
        long n = sys_read(f->fd, p + got, (unsigned long)(want - got));
        if (n <= 0) { if (n == 0) f->eof = 1; else f->err = 1; break; }
        got += (size_t)n;
    }
    return got / size;
}
size_t fwrite(const void* ptr, size_t size, size_t nmemb, FILE* f) {
    if (!f || !ptr || size == 0 || nmemb == 0) return 0;
    const unsigned char* p = (const unsigned char*)ptr;
    size_t want = size * nmemb, off = 0;
    while (off < want) {
        long n = sys_write(f->fd, p + off, (unsigned long)(want - off));
        if (n <= 0) { f->err = 1; break; }
        off += (size_t)n;
    }
    return off / size;
}
int fgetc(FILE* f) {
    if (!f) return EOF;
    if (f->has_ungot) { f->has_ungot = 0; return f->ungot; }
    unsigned char c;
    long n = sys_read(f->fd, &c, 1);
    if (n <= 0) { if (n == 0) f->eof = 1; else f->err = 1; return EOF; }
    return c;
}
int getc(FILE* f) { return fgetc(f); }
int ungetc(int c, FILE* f) {
    if (!f || c == EOF) return EOF;
    f->ungot = (unsigned char)c;
    f->has_ungot = 1;
    f->eof = 0;
    return c;
}
char* fgets(char* s, int n, FILE* f) {
    if (!s || n <= 0 || !f) return 0;
    int i = 0;
    while (i + 1 < n) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return 0;
    s[i] = 0;
    return s;
}
int fputs(const char* s, FILE* f) {
    if (!s || !f) return EOF;
    size_t n = strlen(s);
    return fwrite(s, 1, n, f) == n ? 0 : EOF;
}
int puts(const char* s) {
    if (fputs(s, stdout) == EOF) return EOF;
    return fputc('\n', stdout) == EOF ? EOF : 0;
}
int fputc(int c, FILE* f) {
    unsigned char ch = (unsigned char)c;
    return fwrite(&ch, 1, 1, f) == 1 ? (int)ch : EOF;
}
int putchar(int c) { return fputc(c, stdout); }
int fseek(FILE* f, long off, int whence) {
    if (!f) return -1;
    f->has_ungot = 0;
    long r = sys_lseek(f->fd, off, whence);
    if (r < 0) return -1;
    f->eof = 0;
    return 0;
}
long ftell(FILE* f) {
    if (!f) return -1;
    return sys_lseek(f->fd, 0, SEEK_CUR);
}
FILE* tmpfile(void) { return 0; }
char* tmpnam(char* s) {
    static char buf[32];
    if (!s) s = buf;
    strcpy(s, "/tmp/lua.tmp");
    return s;
}
int remove(const char* p) { return sys_unlink(p) < 0 ? -1 : 0; }
int rename(const char* a, const char* b) { return sys_rename(a, b) < 0 ? -1 : 0; }
void setbuf(FILE* f, char* b) { (void)f; (void)b; }
int setvbuf(FILE* f, char* b, int m, size_t n) { (void)f; (void)b; (void)m; (void)n; return 0; }
FILE* popen(const char* c, const char* m) { (void)c; (void)m; return 0; }
int pclose(FILE* f) { (void)f; return -1; }

/* ---- ctype / string extras ---- */
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int toupper(int c) { return islower(c) ? c - 32 : c; }

void* memchr(const void* p, int c, size_t n) {
    const unsigned char* s = (const unsigned char*)p;
    for (size_t i = 0; i < n; i++) if (s[i] == (unsigned char)c) return (void*)(s + i);
    return 0;
}
size_t strspn(const char* s, const char* set) {
    size_t n = 0;
    while (s[n] && strchr(set, s[n])) n++;
    return n;
}
size_t strcspn(const char* s, const char* set) {
    size_t n = 0;
    while (s[n] && !strchr(set, s[n])) n++;
    return n;
}
char* strpbrk(const char* s, const char* set) {
    while (*s) { if (strchr(set, *s)) return (char*)s; s++; }
    return 0;
}
char* strncat(char* d, const char* s, size_t n) {
    char* p = d + strlen(d);
    while (*s && n--) *p++ = *s++;
    *p = 0;
    return d;
}
int strcoll(const char* a, const char* b) { return strcmp(a, b); }
char* strerror(int e) { (void)e; return "error"; }
char* strdup(const char* s) {
    size_t n = strlen(s) + 1;
    char* d = (char*)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* ---- stdlib extras ---- */
double atof(const char* s) { return strtod(s, 0); }
double strtod(const char* s, char** end) {
    const char* p = s;
    while (isspace((unsigned char)*p)) p++;
    int sign = 1;
    if (*p == '-' || *p == '+') { if (*p == '-') sign = -1; p++; }
    double v = 0.0;
    int any = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        while (isxdigit((unsigned char)*p)) {
            int d = isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10);
            v = v * 16.0 + d; p++; any = 1;
        }
        if (end) *end = (char*)(any ? p : s);
        return sign * v;
    }
    while (isdigit((unsigned char)*p)) { v = v * 10.0 + (*p++ - '0'); any = 1; }
    if (*p == '.') {
        p++;
        double frac = 0.1;
        while (isdigit((unsigned char)*p)) { v += (*p++ - '0') * frac; frac *= 0.1; any = 1; }
    }
    if (*p == 'e' || *p == 'E') {
        const char* save = p;
        p++;
        int es = 1;
        if (*p == '-' || *p == '+') { if (*p == '-') es = -1; p++; }
        if (isdigit((unsigned char)*p)) {
            int e = 0;
            while (isdigit((unsigned char)*p)) e = e * 10 + (*p++ - '0');
            int k = 0;
            while (k < e && k < 400) { v = es > 0 ? v * 10.0 : v / 10.0; k++; }
        } else p = save;
    }
    if (end) *end = (char*)(any ? p : s);
    return sign * v;
}
long strtol(const char* s, char** end, int base) {
    const char* p = s;
    while (isspace((unsigned char)*p)) p++;
    int sign = 1;
    if (*p == '-' || *p == '+') { if (*p == '-') sign = -1; p++; }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; base = 16; }
    else if (base == 0 && p[0] == '0') base = 8;
    if (base < 2 || base > 36) return 0;
    unsigned long v = 0;
    int any = 0;
    while (*p) {
        int d;
        if (isdigit((unsigned char)*p)) d = *p - '0';
        else if (isalpha((unsigned char)*p)) d = tolower((unsigned char)*p) - 'a' + 10;
        else break;
        if (d >= base) break;
        v = v * (unsigned)base + (unsigned)d;
        p++; any = 1;
    }
    if (end) *end = (char*)(any ? p : s);
    return sign * (long)v;
}
unsigned long strtoul(const char* s, char** end, int base) {
    return (unsigned long)strtol(s, end, base);
}
long long strtoll(const char* s, char** end, int base) {
    return (long long)strtol(s, end, base);
}
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
static unsigned int g_rand = 1;
int rand(void) { g_rand = g_rand * 1103515245u + 12345u; return (int)((g_rand >> 16) & 0x7fff); }
void srand(unsigned int s) { g_rand = s; }
void abort(void) { exit(1); }
int system(const char* c) { (void)c; return -1; }
char* getenv(const char* name) {
    if (!name || !g_lua_envp) return 0;
    size_t n = strlen(name);
    for (int i = 0; g_lua_envp[i]; i++) {
        if (!strncmp(g_lua_envp[i], name, n) && g_lua_envp[i][n] == '=')
            return g_lua_envp[i] + n + 1;
    }
    return 0;
}
void qsort(void* base, size_t n, size_t sz, int (*cmp)(const void*, const void*)) {
    unsigned char* a = (unsigned char*)base;
    for (size_t i = 1; i < n; i++) {
        size_t j = i;
        while (j > 0 && cmp(a + (j - 1) * sz, a + j * sz) > 0) {
            unsigned char tmp[256];
            if (sz > sizeof(tmp)) break;
            memcpy(tmp, a + j * sz, sz);
            memcpy(a + j * sz, a + (j - 1) * sz, sz);
            memcpy(a + (j - 1) * sz, tmp, sz);
            j--;
        }
    }
}
void* bsearch(const void* key, const void* base, size_t n, size_t sz,
              int (*cmp)(const void*, const void*)) {
    size_t lo = 0, hi = n;
    const unsigned char* a = (const unsigned char*)base;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = cmp(key, a + mid * sz);
        if (c == 0) return (void*)(a + mid * sz);
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}
