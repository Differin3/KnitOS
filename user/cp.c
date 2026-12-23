#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc != 3) {
        printf("usage: cp src dst\n");
        return 1;
    }
    const char* src = argv[1];
    const char* dst = argv[2];
    char dpath[256];
    struct stat sst;
    if (sys_stat(src, &sst) != 0) {
        printf("cp: %s: not found\n", src);
        return 1;
    }
    if (sst.flags & FS_FLAG_DIRECTORY) {
        printf("cp: %s: is a directory (recursive copy not supported)\n", src);
        return 1;
    }
    if (u_is_dir(dst)) {
        snprintf(dpath, sizeof(dpath), "%s/%s", dst, u_base(src));
        dst = dpath;
    }
    if (!strcmp(src, dst)) {
        printf("cp: %s and %s are the same file\n", src, dst);
        return 1;
    }
    int in = (int)sys_open(src, O_RDONLY, 0);
    if (in < 0) { printf("cp: cannot open %s\n", src); return 1; }
    int out = (int)sys_open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        sys_close(in);
        printf("cp: cannot create %s\n", dst);
        return 1;
    }
    int rc = u_copy_fd(in, out);
    sys_close(in);
    sys_close(out);
    if (rc != 0) {
        printf("cp: write error on %s\n", dst);
        return 1;
    }
    sys_chmod(dst, sst.mode & 0777u);
    return 0;
}
