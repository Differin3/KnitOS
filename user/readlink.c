#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        printf("usage: readlink link\n");
        return 1;
    }
    char buf[256];
    long n = sys_readlink(argv[1], buf, sizeof(buf));
    if (n < 0) {
        char b[400];
        snprintf(b, sizeof(b), "readlink: %s: not a symlink\n", argv[1]);
        sys_write(2, b, strlen(b));
        return 1;
    }
    u_write_all(1, buf, (size_t)n);
    putchar('\n');
    return 0;
}
