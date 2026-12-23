#include "lib/util.h"

#define TAIL_MAX 200000

static int tail_fd(int fd, int lines, const char* name) {
    if (lines <= 0) return 0;
    char* data = 0;
    size_t len = 0;
    if (u_read_all(fd, &data, TAIL_MAX, &len) != 0) {
        printf("tail: %s: file too large or read error\n", name);
        return -1;
    }
    size_t pos = len;
    if (pos > 0 && data[pos - 1] == '\n') pos--;
    size_t start = 0;
    unsigned int count = 0;
    for (size_t i = pos; i > 0; i--) {
        if (data[i - 1] == '\n') {
            count++;
            if (count >= (unsigned int)lines) { start = i; break; }
        }
    }
    int rc = u_write_all(1, data + start, len - start);
    free(data);
    return rc;
}

int main(int argc, char** argv) {
    int lines = 10;
    const char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n")) {
            if (++i >= argc) { printf("tail: -n needs a number\n"); return 1; }
            const char* e = 0;
            unsigned v;
            if (u_parse_u32(argv[i], &e, &v) != 0 || *e) {
                printf("tail: bad number: %s\n", argv[i]);
                return 1;
            }
            lines = (int)v;
        } else if (argv[i][0] == '-' && argv[i][1] == 'n' && argv[i][2]) {
            const char* e = 0;
            unsigned v;
            if (u_parse_u32(argv[i] + 2, &e, &v) != 0 || *e) {
                printf("tail: bad number: %s\n", argv[i]);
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
            printf("tail: %s: cannot open\n", files[f]);
            rc = 1;
            continue;
        }
        if (nfiles > 1) {
            if (f > 0) putchar('\n');
            printf("==> %s <==\n", files[f]);
        }
        if (tail_fd(fd, lines, files[f]) != 0) rc = 1;
        if (fd > 0) sys_close(fd);
    }
    return rc;
}
