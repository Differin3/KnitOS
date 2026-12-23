#include "lib/util.h"

static void lnerr(const char* msg, const char* path) {
    char b[400];
    snprintf(b, sizeof(b), "ln: %s: %s\n", msg, path);
    sys_write(2, b, strlen(b));
}

int main(int argc, char** argv) {
    int symbolic = 0;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "-s")) { symbolic = 1; i++; }
    if (argc - i != 2) {
        printf("usage: ln [-s] target link\n");
        return 1;
    }
    const char* target = argv[i];
    const char* link = argv[i + 1];
    if (symbolic) {
        char abs[256];
        const char* tgt = target;
        if (target[0] != '/') {
            char cwd[160];
            if (sys_getcwd(cwd, sizeof(cwd)) < 0) { lnerr("cannot get cwd", target); return 1; }
            if (strlen(cwd) + 1 + strlen(target) + 1 > sizeof(abs)) {
                lnerr("path too long", target);
                return 1;
            }
            snprintf(abs, sizeof(abs), "%s/%s", cwd, target);
            tgt = abs;
        }
        if (sys_symlink(tgt, link) != 0) { lnerr("cannot create symlink", link); return 1; }
    } else {
        if (sys_link(target, link) != 0) { lnerr("cannot create hard link", link); return 1; }
    }
    return 0;
}
