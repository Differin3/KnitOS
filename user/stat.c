#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("usage: stat file...\n");
        return 1;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        struct stat st;
        if (sys_stat(argv[i], &st) != 0) {
            printf("stat: %s: not found\n", argv[i]);
            rc = 1;
            continue;
        }
        char ms[5];
        u_mode_str(st.mode & 0777u, ms);
        printf("%s: size=%u mode=%s uid=%u gid=%u nlink=%u flags=%u\n",
               argv[i], (unsigned)st.size, ms, (unsigned)st.uid,
               (unsigned)st.gid, (unsigned)st.nlink, (unsigned)st.flags);
    }
    return rc;
}
