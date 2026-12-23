#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc != 3) {
        printf("usage: mv src dst\n");
        return 1;
    }
    const char* src = argv[1];
    const char* dst = argv[2];
    char dpath[256];
    if (u_is_dir(dst)) {
        snprintf(dpath, sizeof(dpath), "%s/%s", dst, u_base(src));
        dst = dpath;
    }
    if (sys_rename(src, dst) == 0) return 0;

    /* ramfs/другие ФС без rename: копируем обычный файл и удаляем исходный. */
    struct stat st;
    if (sys_stat(src, &st) != 0) { printf("mv: %s: not found\n", src); return 1; }
    if (st.flags & FS_FLAG_DIRECTORY) {
        printf("mv: %s: rename failed\n", src);
        return 1;
    }
    int in = (int)sys_open(src, O_RDONLY, 0);
    if (in < 0) { printf("mv: cannot open %s\n", src); return 1; }
    int out = (int)sys_open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        sys_close(in);
        printf("mv: cannot create %s\n", dst);
        return 1;
    }
    int rc = u_copy_fd(in, out);
    sys_close(in);
    sys_close(out);
    if (rc != 0) { printf("mv: write error on %s\n", dst); return 1; }
    sys_chmod(dst, st.mode & 0777u);
    if (sys_unlink(src) != 0) {
        printf("mv: %s: copied but could not remove source\n", src);
        return 1;
    }
    return 0;
}
