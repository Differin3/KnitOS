#include "lib/util.h"

static int mk_one(const char* path, int parents) {
    if (!path || !path[0]) return -1;
    if (!parents) return sys_mkdir(path) == 0 ? 0 : -1;
    char tmp[256];
    size_t len = strlen(path);
    if (len >= sizeof(tmp) || len == 0) return -1;
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = 0;
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] != '/') continue;
        tmp[i] = 0;
        if (tmp[0] && sys_mkdir(tmp) != 0 && !u_is_dir(tmp)) return -1;
        tmp[i] = '/';
    }
    if (sys_mkdir(tmp) != 0 && !u_is_dir(tmp)) return -1;
    return 0;
}

int main(int argc, char** argv) {
    int parents = 0;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "-p")) { parents = 1; i++; }
    if (i >= argc) {
        printf("usage: mkdir [-p] dir...\n");
        return 1;
    }
    int rc = 0;
    for (; i < argc; i++) {
        if (mk_one(argv[i], parents) != 0) {
            printf("mkdir: %s: failed\n", argv[i]);
            rc = 1;
        }
    }
    return rc;
}
