#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("usage: chmod MODE file...\n");
        return 1;
    }
    unsigned int mode;
    if (u_parse_octal(argv[1], &mode) != 0) {
        printf("chmod: bad mode: %s\n", argv[1]);
        return 1;
    }
    int rc = 0;
    for (int i = 2; i < argc; i++) {
        if (sys_chmod(argv[i], mode & 0777u) != 0) {
            printf("chmod: %s: failed\n", argv[i]);
            rc = 1;
        }
    }
    return rc;
}
