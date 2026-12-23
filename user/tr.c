#include "lib/util.h"

#define TR_MAX 200000

static void tr_err(const char* msg) {
    sys_write(2, "tr: ", 4);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static int expand_set(const char* s, unsigned char* out, int max) {
    int n = 0;
    while (*s) {
        char c = *s;
        if (c == '\\' && s[1]) {
            s++;
            c = *s;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'r') c = '\r';
        } else if (s[1] == '-' && s[2]) {
            unsigned char a = (unsigned char)c;
            unsigned char b = (unsigned char)s[2];
            if (a <= b) {
                for (unsigned int x = a; x <= b && n < max; x++) out[n++] = (unsigned char)x;
            } else {
                for (unsigned int x = a; x >= b && n < max; x--) {
                    out[n++] = (unsigned char)x;
                    if (x == b) break;
                }
            }
            s += 2;
            if (*s) s++;
            continue;
        }
        if (n < max) out[n++] = (unsigned char)c;
        s++;
    }
    return n;
}

int main(int argc, char** argv) {
    int del = 0, squeeze = 0;
    const char* args[8];
    int nargs = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1] && a[1] != 0) {
            int all_opt = 1;
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'd') del = 1;
                else if (*p == 's') squeeze = 1;
                else if (*p == 'h') {
                    printf("usage: tr [-d] [-s] SET1 [SET2]\n");
                    return 0;
                } else { all_opt = 0; break; }
            }
            if (all_opt) continue;
        }
        if (nargs < 8) args[nargs++] = a;
    }
    if (del) {
        if (nargs < 1) { tr_err("missing SET1"); return 1; }
    } else if (squeeze && nargs == 1) {
        /* squeeze only */
    } else if (nargs != 2) {
        tr_err("need SET1 and SET2 (or use -d/-s)");
        return 1;
    }
    unsigned char set1[512], set2[512];
    int n1 = expand_set(args[0], set1, sizeof(set1));
    int n2 = 0;
    if (nargs >= 2) n2 = expand_set(args[1], set2, sizeof(set2));

    int delmap[256], sqmap[256];
    int map_to[256];
    memset(delmap, 0, sizeof(delmap));
    memset(sqmap, 0, sizeof(sqmap));
    for (int i = 0; i < 256; i++) map_to[i] = -1;
    for (int i = 0; i < n1; i++) delmap[set1[i]] = 1;
    if (!del) {
        if (n2 == 0) { tr_err("missing SET2"); return 1; }
        for (int i = 0; i < n1; i++) {
            int j = i < n2 ? i : n2 - 1;
            map_to[set1[i]] = set2[j];
        }
    }
    if (squeeze) {
        if (del && n2 > 0) {
            for (int i = 0; i < n2; i++) sqmap[set2[i]] = 1;
        } else if (!del && n2 > 0) {
            for (int i = 0; i < n2; i++) sqmap[set2[i]] = 1;
        } else {
            for (int i = 0; i < n1; i++) sqmap[set1[i]] = 1;
        }
    }

    char* data = 0;
    size_t len = 0;
    if (u_read_all(0, &data, TR_MAX, &len) != 0) { tr_err("input too large or read error"); return 1; }
    char out[4096];
    size_t olen = 0;
    int have_last = 0;
    unsigned char last = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)data[i];
        if (del && delmap[c]) continue;
        if (!del && map_to[c] >= 0) c = (unsigned char)map_to[c];
        if (squeeze && sqmap[c] && have_last && last == c) continue;
        if (olen == sizeof(out)) { u_write_all(1, out, olen); olen = 0; }
        out[olen++] = (char)c;
        last = c;
        have_last = 1;
    }
    if (olen) u_write_all(1, out, olen);
    free(data);
    return 0;
}
