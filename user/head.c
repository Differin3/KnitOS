#include "lib/util.h"

static int head_fd(int fd, int lines) {
    if (lines <= 0) return 0;
    char buf[4096];
    int seen = 0;
    for (;;) {
        long r = sys_read(fd, buf, sizeof(buf));
        if (r < 0) return -1;
        if (r == 0) return 0;
        size_t cut = (size_t)r;
        for (size_t i = 0; i < (size_t)r; i++) {
            if (buf[i] == '\n') {
                seen++;
                if (seen >= lines) { cut = i + 1; break; }
            }
        }
        if (u_write_all(1, buf, cut) != 0) return -1;
        if (seen >= lines || cut < (size_t)r) return 0;
    }
}

int main(int argc, char** argv) {
    int lines = 10;
    const char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n")) {
            if (++i >= argc) { printf("head: -n needs a number\n"); return 1; }
            const char* e = 0;
            unsigned v;
            if (u_parse_u32(argv[i], &e, &v) != 0 || *e) {
                printf("head: bad number: %s\n", argv[i]);
                return 1;
            }
            lines = (int)v;
        } else if (argv[i][0] == '-' && argv[i][1] == 'n' && argv[i][2]) {
            const char* e = 0;
            unsigned v;
            if (u_parse_u32(argv[i] + 2, &e, &v) != 0 || *e) {
                printf("head: bad number: %s\n", argv[i]);
                return 1;
            }
            lines = (int)v;
        } else if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) {
            files[nfiles++] = argv[i];
        }
    }
    if (nfiles == 0) files[nfiles++] = "-";
    int rc = 0;
    for (int f = 0; f < nfiles; f++) {
        int fd = u_open_input(files[f]);
        if (fd < 0) {
            printf("head: %s: cannot open\n", files[f]);
            rc = 1;
            continue;
        }
        if (nfiles > 1) {
            if (f > 0) putchar('\n');
            printf("==> %s <==\n", files[f]);
        }
        if (head_fd(fd, lines) != 0) {
            printf("head: %s: read error\n", files[f]);
            rc = 1;
        }
        if (fd > 0) sys_close(fd);
    }
    return rc;
}
