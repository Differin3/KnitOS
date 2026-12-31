// config: tiny KEY=VALUE configuration file editor for /etc.
#include "lib/libk.h"

#define CFG_MAX (32 * 1024)
#define LINE_MAX 512

static long read_all(const char* path, char* buf, int cap) {
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) return -1;
    long n = 0;
    while (n < cap - 1) {
        long r = sys_read(fd, buf + n, (unsigned long)(cap - 1 - n));
        if (r <= 0) break;
        n += r;
    }
    sys_close(fd);
    buf[n] = 0;
    return n;
}

static int write_all(const char* path, const char* buf, long n) {
    int fd = (int)sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    long off = 0;
    while (off < n) {
        long w = sys_write(fd, buf + off, (unsigned long)(n - off));
        if (w <= 0) { sys_close(fd); return -1; }
        off += w;
    }
    sys_close(fd);
    return 0;
}

static int parse_kv(const char* line, char* key, int kcap, char* val, int vcap) {
    const char* p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '#' || *p == '\n' || *p == '\r') return 0;
    int k = 0;
    while (*p && *p != '=' && *p != '\n' && *p != '\r' && k < kcap - 1) key[k++] = *p++;
    key[k] = 0;
    while (k > 0 && (key[k - 1] == ' ' || key[k - 1] == '\t')) key[--k] = 0;
    if (*p != '=') return 0;
    p++;
    int v = 0;
    while (*p && *p != '\n' && *p != '\r' && v < vcap - 1) val[v++] = *p++;
    val[v] = 0;
    while (v > 0 && (val[v - 1] == ' ' || val[v - 1] == '\t')) val[--v] = 0;
    return k > 0;
}

static int cmd_get(const char* path, const char* key) {
    static char buf[CFG_MAX];
    if (read_all(path, buf, sizeof(buf)) < 0) { printf("config: cannot open %s\n", path); return 1; }
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char k[LINE_MAX], v[LINE_MAX];
        if (parse_kv(line, k, sizeof(k), v, sizeof(v)) && strcmp(k, key) == 0) {
            printf("%s\n", v);
            return 0;
        }
    }
    return 1;
}

static int cmd_set(const char* path, const char* key, const char* value, int unset) {
    static char buf[CFG_MAX], out[CFG_MAX];
    long n = read_all(path, buf, sizeof(buf));
    if (n < 0) n = 0;
    char* p = buf;
    long o = 0;
    int done = 0;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char k[LINE_MAX], v[LINE_MAX];
        int kv = parse_kv(line, k, sizeof(k), v, sizeof(v));
        if (kv && strcmp(k, key) == 0) {
            if (!done) {
                if (!unset) {
                    int l = snprintf(out + o, sizeof(out) - (size_t)o, "%s=%s\n", key, value);
                    if (l > 0) o += l;
                }
                done = 1;
            }
            continue;
        }
        int l = (int)strlen(line);
        if (o + l + 2 < (long)sizeof(out)) {
            memcpy(out + o, line, (size_t)l);
            o += l;
            out[o++] = '\n';
        }
    }
    if (!done && !unset) {
        int l = snprintf(out + o, sizeof(out) - (size_t)o, "%s=%s\n", key, value);
        if (l > 0) o += l;
    }
    if (write_all(path, out, o) != 0) {
        printf("config: cannot write %s\n", path);
        return 1;
    }
    return 0;
}

static int cmd_list(const char* path) {
    static char buf[CFG_MAX];
    if (read_all(path, buf, sizeof(buf)) < 0) { printf("config: cannot open %s\n", path); return 1; }
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char k[LINE_MAX], v[LINE_MAX];
        if (parse_kv(line, k, sizeof(k), v, sizeof(v))) printf("%s=%s\n", k, v);
    }
    return 0;
}

static void usage(void) {
    printf("config: KEY=VALUE editor for /etc\n");
    printf("  config get FILE KEY\n");
    printf("  config set FILE KEY VALUE\n");
    printf("  config unset FILE KEY\n");
    printf("  config list FILE\n");
}

int main(int argc, char** argv) {
    if (argc >= 4 && !strcmp(argv[1], "get")) return cmd_get(argv[2], argv[3]);
    if (argc >= 5 && !strcmp(argv[1], "set")) return cmd_set(argv[2], argv[3], argv[4], 0);
    if (argc >= 4 && !strcmp(argv[1], "unset")) return cmd_set(argv[2], argv[3], "", 1);
    if (argc >= 3 && !strcmp(argv[1], "list")) return cmd_list(argv[2]);
    usage();
    return 1;
}
