#include "lib/util.h"

static const char* g_name;
static char g_type;

static void ferr(const char* msg, const char* path) {
    char b[400];
    snprintf(b, sizeof(b), "find: %s: %s\n", msg, path);
    sys_write(2, b, strlen(b));
}

static int pat_match(const char* p, const char* s) {
    if (*p == '*') {
        while (*p == '*') p++;
        if (!*p) return 1;
        while (*s) {
            if (pat_match(p, s)) return 1;
            s++;
        }
        return pat_match(p, s);
    }
    if (!*p) return !*s;
    if (*p == '?' || *p == *s) return pat_match(p + 1, s + 1);
    return 0;
}

static int join2(const char* a, const char* b, char* out, size_t cap) {
    size_t la = strlen(a), lb = strlen(b);
    int slash = (la > 0 && a[la - 1] != '/');
    if (la + (size_t)slash + lb + 1 > cap) return -1;
    memcpy(out, a, la);
    size_t p = la;
    if (slash) out[p++] = '/';
    memcpy(out + p, b, lb);
    out[p + lb] = 0;
    return 0;
}

static int visit(const char* path, int depth, int* rc) {
    if (depth > 32) return 0;
    struct stat st;
    if (sys_stat(path, &st) != 0) {
        ferr("cannot stat", path);
        *rc = 1;
        return 0;
    }
    int is_dir = (st.flags & FS_FLAG_DIRECTORY) != 0;
    int is_link = (st.flags & FS_FLAG_SYMLINK) != 0;
    int match = 1;
    if (g_name) {
        if (!pat_match(g_name, u_base(path))) match = 0;
    }
    if (g_type == 'd' && !is_dir) match = 0;
    if (g_type == 'f' && (is_dir || is_link)) match = 0;
    if (match) printf("%s\n", path);
    if (is_dir && !is_link) {
        int dfd = (int)sys_open(path, O_RDONLY | O_DIRECTORY, 0);
        if (dfd < 0) {
            ferr("cannot open directory", path);
            *rc = 1;
            return 0;
        }
        char ent[128];
        for (;;) {
            long n = sys_getdents(dfd, ent, sizeof(ent));
            if (n <= 0) break;
            if (!strcmp(ent, ".") || !strcmp(ent, "..")) continue;
            char child[256];
            if (join2(path, ent, child, sizeof(child)) != 0) {
                ferr("path too long", path);
                *rc = 1;
                break;
            }
            visit(child, depth + 1, rc);
        }
        sys_close(dfd);
    }
    return 0;
}

int main(int argc, char** argv) {
    const char* paths[32];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-name")) {
            if (++i >= argc) { printf("usage: find [path...] [-name PATTERN] [-type f|d]\n"); return 1; }
            g_name = argv[i];
        } else if (!strcmp(argv[i], "-type")) {
            if (++i >= argc) { printf("usage: find [path...] [-name PATTERN] [-type f|d]\n"); return 1; }
            if (argv[i][1] || (argv[i][0] != 'f' && argv[i][0] != 'd')) {
                printf("find: -type must be f or d\n");
                return 1;
            }
            g_type = argv[i][0];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("usage: find [path...] [-name PATTERN] [-type f|d]\n");
            return 0;
        } else if (npaths < (int)(sizeof(paths) / sizeof(paths[0]))) {
            paths[npaths++] = argv[i];
        }
    }
    if (npaths == 0) paths[npaths++] = ".";
    int rc = 0;
    for (int i = 0; i < npaths; i++) visit(paths[i], 0, &rc);
    return rc;
}
