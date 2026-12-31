/* Small shared helpers for native KnitOS userland utilities. */
#ifndef USER_LIB_UTIL_H
#define USER_LIB_UTIL_H

#include "lib/libk.h"
#include "lib/catalog.h"

static inline int u_write_all(int fd, const void* buf, size_t n) {
    const char* p = (const char*)buf;
    while (n > 0) {
        long w = sys_write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static inline int u_copy_fd(int in, int out) {
    char buf[4096];
    for (;;) {
        long r = sys_read(in, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (u_write_all(out, buf, (size_t)r) != 0) return -1;
    }
}

static inline const char* u_base(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

static inline int u_is_dir(const char* path) {
    struct stat st;
    return sys_stat(path, &st) == 0 && (st.flags & FS_FLAG_DIRECTORY);
}

static inline int u_is_dash(const char* s) {
    return s && s[0] == '-' && s[1] == 0;
}

static inline int u_open_input(const char* path) {
    if (!path || u_is_dash(path)) return 0;
    return (int)sys_open(path, O_RDONLY, 0);
}

/* Parse unsigned decimal; optionally stop at first non-digit. */
static inline int u_parse_u32(const char* s, const char** end, unsigned int* out) {
    unsigned int v = 0;
    int any = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (unsigned int)(*s - '0');
        s++;
        any = 1;
    }
    if (!any) return -1;
    if (end) *end = s;
    *out = v;
    return 0;
}

static inline int u_parse_octal(const char* s, unsigned int* out) {
    unsigned int v = 0;
    int any = 0;
    while (*s) {
        if (*s < '0' || *s > '7') return -1;
        v = (v << 3) | (unsigned int)(*s - '0');
        s++;
        any = 1;
    }
    if (!any) return -1;
    *out = v;
    return 0;
}

static inline void u_mode_str(unsigned int mode, char out[5]) {
    static const char oct[] = "01234567";
    for (int i = 0; i < 3; i++) {
        out[2 - i] = oct[mode & 7u];
        mode >>= 3;
    }
    out[3] = 0;
}

/* Read a whole fd into a malloc'ed NUL-terminated buffer, up to max bytes.
   Returns 0 / -1 and sets *out/*outlen. */
static inline int u_read_all(int fd, char** out, size_t max, size_t* outlen) {
    size_t cap = 4096;
    size_t len = 0;
    char* b = (char*)malloc(cap + 1);
    if (!b) return -1;
    for (;;) {
        if (len == cap) {
            if (cap >= max) {
                char probe;
                long r = sys_read(fd, &probe, 1);
                if (r == 0) break;
                free(b);
                return -1;
            }
            size_t ncap = cap * 2;
            if (ncap > max) ncap = max;
            char* nb = (char*)realloc(b, ncap + 1);
            if (!nb) { free(b); return -1; }
            b = nb;
            cap = ncap;
        }
        long r = sys_read(fd, b + len, cap - len);
        if (r < 0) { free(b); return -1; }
        if (r == 0) break;
        len += (size_t)r;
    }
    b[len] = 0;
    *out = b;
    if (outlen) *outlen = len;
    return 0;
}

#endif
