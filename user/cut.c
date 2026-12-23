#include "lib/util.h"

#define CUT_MAX 200000

static void cut_err(const char* msg) {
    sys_write(2, "cut: ", 5);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static int in_fields(int field, const unsigned char* sel, int max) {
    return field >= 1 && field <= max && sel[field];
}

static int parse_fields(const char* spec, unsigned char* sel) {
    const char* p = spec;
    int max = 0;
    while (*p) {
        while (*p == ',' || *p == ' ') p++;
        if (!*p) break;
        unsigned int a = 0, b = 0;
        int have = 0;
        while (*p >= '0' && *p <= '9') { a = a * 10 + (unsigned)(*p - '0'); p++; have = 1; }
        if (!have) return -1;
        if (*p == '-') {
            p++;
            int have2 = 0;
            while (*p >= '0' && *p <= '9') { b = b * 10 + (unsigned)(*p - '0'); p++; have2 = 1; }
            if (!have2) return -1;
        } else {
            b = a;
        }
        if (a == 0 || b == 0 || a > 255 || b > 255 || b < a) return -1;
        for (unsigned int x = a; x <= b; x++) sel[x] = 1;
        if ((int)b > max) max = (int)b;
        if (*p == ',') p++;
        else if (*p) return -1;
    }
    return max;
}

int main(int argc, char** argv) {
    char delim = '\t';
    const char* fspec = 0;
    const char* file = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1]) {
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'd') {
                    if (p[1]) { delim = p[1]; break; }
                    if (++i >= argc) { cut_err("-d needs a delimiter"); return 1; }
                    if (argv[i][0] == 0) { cut_err("empty delimiter"); return 1; }
                    delim = argv[i][0];
                    break;
                } else if (*p == 'f') {
                    if (p[1]) { fspec = p + 1; break; }
                    if (++i >= argc) { cut_err("-f needs a field list"); return 1; }
                    fspec = argv[i];
                    break;
                } else if (*p == 'h') {
                    printf("usage: cut -d DELIM -f LIST [file]\n");
                    return 0;
                } else { cut_err("invalid option"); return 1; }
            }
        } else if (!file) {
            file = a;
        } else {
            cut_err("too many file arguments");
            return 1;
        }
    }
    if (!fspec) { cut_err("missing -f"); return 1; }
    unsigned char sel[256];
    memset(sel, 0, sizeof(sel));
    if (parse_fields(fspec, sel) < 0) { cut_err("bad field list"); return 1; }

    int fd = u_open_input(file);
    if (fd < 0) { cut_err("cannot open input"); return 1; }
    char* data = 0;
    size_t len = 0;
    if (u_read_all(fd, &data, CUT_MAX, &len) != 0) {
        if (fd > 0) sys_close(fd);
        cut_err("input too large or read error");
        return 1;
    }
    if (fd > 0) sys_close(fd);
    size_t pos = 0;
    while (pos < len) {
        char* line = data + pos;
        size_t end = pos;
        while (end < len && data[end] != '\n') end++;
        size_t line_len = end - pos;
        if (end < len) { data[end] = 0; pos = end + 1; }
        else pos = len;
        (void)line_len;
        int field = 1;
        int printed = 0;
        char* start = line;
        for (char* p = line;; p++) {
            if (*p == delim || *p == 0) {
                if (in_fields(field, sel, 255)) {
                    if (printed) putchar(delim);
                    u_write_all(1, start, (size_t)(p - start));
                    printed = 1;
                }
                if (*p == 0) break;
                field++;
                start = p + 1;
            }
        }
        putchar('\n');
    }
    free(data);
    return 0;
}
