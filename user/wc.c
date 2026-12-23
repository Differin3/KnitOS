#include "lib/util.h"

static int wc_fd(int fd, unsigned int* lines, unsigned int* words,
                 unsigned int* bytes) {
    char buf[4096];
    unsigned int l = 0, w = 0, b = 0;
    int in_word = 0;
    for (;;) {
        long r = sys_read(fd, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) break;
        b += (unsigned int)r;
        for (long i = 0; i < r; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (c == '\n') l++;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                c == '\v' || c == '\f') {
                in_word = 0;
            } else if (!in_word) {
                w++;
                in_word = 1;
            }
        }
    }
    *lines = l;
    *words = w;
    *bytes = b;
    return 0;
}

int main(int argc, char** argv) {
    int show_l = 0, show_w = 0, show_c = 0, any_opt = 0;
    const char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1] && !a[2]) {
            if (a[1] == 'l') { show_l = 1; any_opt = 1; }
            else if (a[1] == 'w') { show_w = 1; any_opt = 1; }
            else if (a[1] == 'c') { show_c = 1; any_opt = 1; }
            else { printf("wc: unknown option: %s\n", a); return 1; }
        } else if (a[0] == '-' && a[1] && a[2]) {
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'l') { show_l = 1; any_opt = 1; }
                else if (*p == 'w') { show_w = 1; any_opt = 1; }
                else if (*p == 'c') { show_c = 1; any_opt = 1; }
                else { printf("wc: unknown option: %s\n", a); return 1; }
            }
        } else if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) {
            files[nfiles++] = argv[i];
        }
    }
    if (!any_opt) { show_l = show_w = show_c = 1; }
    if (nfiles == 0) files[nfiles++] = "-";
    unsigned int tl = 0, tw = 0, tc = 0;
    int rc = 0;
    for (int f = 0; f < nfiles; f++) {
        int fd = u_open_input(files[f]);
        if (fd < 0) {
            printf("wc: %s: cannot open\n", files[f]);
            rc = 1;
            continue;
        }
        unsigned int l = 0, w = 0, c = 0;
        if (wc_fd(fd, &l, &w, &c) != 0) {
            printf("wc: %s: read error\n", files[f]);
            rc = 1;
        } else {
            tl += l; tw += w; tc += c;
            int first = 1;
            if (show_l) { printf("%u", l); first = 0; }
            if (show_w) { if (!first) putchar(' '); printf("%u", w); first = 0; }
            if (show_c) { if (!first) putchar(' '); printf("%u", c); first = 0; }
            if (files[f][0] != '-' || files[f][1]) printf(" %s", files[f]);
            putchar('\n');
        }
        if (fd > 0) sys_close(fd);
    }
    if (nfiles > 1) {
        int first = 1;
        if (show_l) { printf("%u", tl); first = 0; }
        if (show_w) { if (!first) putchar(' '); printf("%u", tw); first = 0; }
        if (show_c) { if (!first) putchar(' '); printf("%u", tc); first = 0; }
        printf(" total\n");
    }
    return rc;
}
