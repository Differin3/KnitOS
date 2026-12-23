#include "lib/util.h"

int main(int argc, char** argv) {
    int append = 0;
    int out[32];
    int nout = 0;
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-a")) { append = 1; continue; }
        int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
        int fd = (int)sys_open(argv[i], flags, 0644);
        if (fd < 0) {
            printf("tee: %s: cannot open\n", argv[i]);
            rc = 1;
            continue;
        }
        if (nout < (int)(sizeof(out) / sizeof(out[0]))) out[nout++] = fd;
        else { sys_close(fd); printf("tee: too many files\n"); rc = 1; }
    }
    char buf[4096];
    for (;;) {
        long r = sys_read(0, buf, sizeof(buf));
        if (r < 0) { rc = 1; break; }
        if (r == 0) break;
        if (u_write_all(1, buf, (size_t)r) != 0) rc = 1;
        for (int i = 0; i < nout; i++) {
            if (u_write_all(out[i], buf, (size_t)r) != 0) rc = 1;
        }
    }
    for (int i = 0; i < nout; i++) sys_close(out[i]);
    return rc;
}
