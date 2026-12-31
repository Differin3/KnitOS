// pkg: local package manager for KnitOS.
// Repository: /pkg/repo/index (name version sha256 description),
// packages:   /pkg/repo/<name>.pkg (single executable payload),
// installed:  /usr/bin/<name>.elf, database /pkg/installed.
#include "lib/libk.h"

#define REPO_DIR "/pkg/repo"
#define INDEX    "/pkg/repo/index"
#define INSTALL_DB "/pkg/installed"
#define MAX_PACKAGE (200 * 1024)
#define MAX_LINE 512
#define MAX_INDEX (64 * 1024)

static int valid_name(const char* s) {
    if (!s || !*s) return 0;
    for (; *s; s++) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
              (*s >= '0' && *s <= '9') || *s == '_' || *s == '-' || *s == '.' ||
              *s == '+'))
            return 0;
    }
    if (strstr(s, "..")) return 0;
    return 1;
}

static long read_whole(const char* path, char** out, unsigned long* size) {
    struct stat st;
    if (sys_stat(path, &st) != 0 || (st.flags & FS_FLAG_DIRECTORY)) return -1;
    unsigned long n = st.size;
    if (n > MAX_PACKAGE) return -2;
    char* b = (char*)malloc(n + 1);
    if (!b) return -3;
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) { free(b); return -1; }
    unsigned long got = 0;
    while (got < n) {
        long r = sys_read(fd, b + got, n - got);
        if (r <= 0) break;
        got += (unsigned long)r;
    }
    sys_close(fd);
    b[got] = 0;
    *out = b;
    *size = got;
    return 0;
}

static int write_whole(const char* path, const void* data, unsigned long n, int mode) {
    int fd = (int)sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, (unsigned)mode);
    if (fd < 0) return -1;
    unsigned long off = 0;
    while (off < n) {
        long w = sys_write(fd, (const char*)data + off, n - off);
        if (w <= 0) { sys_close(fd); return -1; }
        off += (unsigned long)w;
    }
    sys_close(fd);
    sys_chmod(path, (unsigned)mode);
    return 0;
}

static void hex_hash(const void* data, unsigned long len, char out[65]) {
    static const char* dg = "0123456789abcdef";
    unsigned char h[32];
    if (kc_sha256(data, len, h) < 0) { out[0] = 0; return; }
    for (int i = 0; i < 32; i++) {
        out[i * 2] = dg[h[i] >> 4];
        out[i * 2 + 1] = dg[h[i] & 15];
    }
    out[64] = 0;
}

static int parse_fields(char* line, char** f, int max) {
    int n = 0;
    char* p = line;
    while (*p && n < max) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        f[n++] = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        if (*p) *p++ = 0;
    }
    return n;
}

/* Find name in the repository index. Returns 0 and copies fields. */
static int find_pkg(const char* name, char* version, int vcap,
                    char* hash, int hcap, char* desc, int dcap) {
    char* buf;
    unsigned long n;
    if (read_whole(INDEX, &buf, &n) != 0) return -1;
    int found = -1;
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (line[0] == '#') continue;
        char* f[6];
        int nf = parse_fields(line, f, 6);
        if (nf < 3 || strcmp(f[0], name) != 0) continue;
        strncpy(version, f[1], (size_t)vcap - 1); version[vcap - 1] = 0;
        strncpy(hash, f[2], (size_t)hcap - 1); hash[hcap - 1] = 0;
        desc[0] = 0;
        if (nf >= 4) {
            strncpy(desc, f[3], (size_t)dcap - 1);
            desc[dcap - 1] = 0;
            for (int i = 4; i < nf; i++) {
                if ((int)strlen(desc) + 2 < dcap) {
                    strcat(desc, " ");
                    strcat(desc, f[i]);
                }
            }
        }
        found = 0;
        break;
    }
    free(buf);
    return found;
}

static int installed_version(const char* name, char* version, int cap) {
    char* buf;
    unsigned long n;
    if (read_whole(INSTALL_DB, &buf, &n) != 0) return 0;
    int found = 0;
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char* f[3];
        int nf = parse_fields(line, f, 3);
        if (nf >= 2 && strcmp(f[0], name) == 0) {
            strncpy(version, f[1], (size_t)cap - 1);
            version[cap - 1] = 0;
            found = 1;
            break;
        }
    }
    free(buf);
    return found;
}

static int set_installed(const char* name, const char* version, int add) {
    static char out[4096];
    int o = 0;
    char* buf = 0;
    unsigned long n = 0;
    if (read_whole(INSTALL_DB, &buf, &n) != 0) n = 0;
    char* p = buf;
    int changed = 0;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (!line[0]) continue;
        char copy[MAX_LINE];
        strncpy(copy, line, sizeof(copy) - 1);
        copy[sizeof(copy) - 1] = 0;
        char* f[3];
        int nf = parse_fields(copy, f, 3);
        if (nf >= 1 && strcmp(f[0], name) == 0) {
            if (!add) { changed = 1; continue; }
        }
        int ll = (int)strlen(line);
        if (o + ll + 2 < (int)sizeof(out)) {
            memcpy(out + o, line, (size_t)ll);
            o += ll;
            out[o++] = '\n';
        }
    }
    if (buf) free(buf);
    if (add) {
        int ll = snprintf(out + o, sizeof(out) - (size_t)o, "%s %s\n", name, version);
        if (ll > 0) o += ll;
        changed = 1;
    }
    if (!changed) return 0;
    if (o >= (int)sizeof(out)) return -1;
    return write_whole(INSTALL_DB, out, (unsigned long)o, 0644);
}

static int cmd_install(const char* name) {
    if (!valid_name(name)) { printf("pkg: invalid package name\n"); return 1; }
    char version[64], hash[80], desc[160];
    if (find_pkg(name, version, sizeof(version), hash, sizeof(hash),
                 desc, sizeof(desc)) != 0) {
        printf("pkg: package not found: %s\n", name);
        return 1;
    }
    char path[200], target[200];
    snprintf(path, sizeof(path), REPO_DIR "/%s.pkg", name);
    char* data;
    unsigned long size;
    if (read_whole(path, &data, &size) != 0) {
        printf("pkg: cannot read %s\n", path);
        return 1;
    }
    char got[65];
    hex_hash(data, size, got);
    int bad = strcmp(got, hash) != 0;
    if (bad) {
        printf("pkg: sha256 mismatch for %s\n", name);
        free(data);
        return 1;
    }
    sys_mkdir("/usr");
    sys_mkdir("/usr/bin");
    snprintf(target, sizeof(target), "/usr/bin/%s.elf", name);
    if (write_whole(target, data, size, 0755) != 0) {
        printf("pkg: cannot write %s\n", target);
        free(data);
        return 1;
    }
    free(data);
    if (set_installed(name, version, 1) != 0) {
        printf("pkg: cannot update installed database\n");
        return 1;
    }
    printf("installed %s %s\n", name, version);
    return 0;
}

static int cmd_remove(const char* name) {
    if (!valid_name(name)) { printf("pkg: invalid package name\n"); return 1; }
    char version[64];
    if (!installed_version(name, version, sizeof(version))) {
        printf("pkg: not installed: %s\n", name);
        return 1;
    }
    char target[200];
    snprintf(target, sizeof(target), "/usr/bin/%s.elf", name);
    if (sys_unlink(target) < 0) {
        printf("pkg: cannot remove %s\n", target);
        return 1;
    }
    if (set_installed(name, version, 0) != 0) {
        printf("pkg: cannot update installed database\n");
        return 1;
    }
    printf("removed %s\n", name);
    return 0;
}

static int cmd_list(void) {
    char* buf;
    unsigned long n;
    if (read_whole(INDEX, &buf, &n) != 0) {
        printf("pkg: no repository index at %s\n", INDEX);
        return 1;
    }
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (line[0] && line[0] != '#') printf("%s\n", line);
    }
    free(buf);
    return 0;
}

static int cmd_installed(void) {
    char* buf;
    unsigned long n;
    if (read_whole(INSTALL_DB, &buf, &n) != 0) {
        printf("pkg: no packages installed\n");
        return 0;
    }
    if (n) sys_write(1, buf, n);
    free(buf);
    return 0;
}

static int cmd_info(const char* name) {
    if (!valid_name(name)) { printf("pkg: invalid package name\n"); return 1; }
    char version[64], hash[80], desc[160];
    if (find_pkg(name, version, sizeof(version), hash, sizeof(hash),
                 desc, sizeof(desc)) != 0) {
        printf("pkg: package not found: %s\n", name);
        return 1;
    }
    char iv[64];
    int inst = installed_version(name, iv, sizeof(iv));
    printf("name: %s\nversion: %s\nsha256: %s\ndescription: %s\ninstalled: %s%s\n",
           name, version, hash, desc[0] ? desc : "-", inst ? "yes " : "no",
           inst ? iv : "");
    return 0;
}

static int cmd_update(void) {
    char* buf;
    unsigned long n;
    if (read_whole(INDEX, &buf, &n) != 0) {
        printf("pkg: no repository index at %s\n", INDEX);
        return 1;
    }
    int count = 0;
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (line[0] && line[0] != '#') count++;
    }
    free(buf);
    printf("repository %s: %d package(s)\n", REPO_DIR, count);
    return 0;
}

static int cmd_verify(void) {
    char* buf;
    unsigned long n;
    if (read_whole(INDEX, &buf, &n) != 0) {
        printf("pkg: no repository index\n");
        return 1;
    }
    int bad = 0, count = 0;
    char* p = buf;
    while (p && *p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        if (!line[0] || line[0] == '#') continue;
        char* f[6];
        int nf = parse_fields(line, f, 6);
        if (nf < 3 || !valid_name(f[0])) { printf("pkg: bad index line\n"); bad++; continue; }
        char path[200];
        snprintf(path, sizeof(path), REPO_DIR "/%s.pkg", f[0]);
        char* data;
        unsigned long size;
        if (read_whole(path, &data, &size) != 0) {
            printf("pkg: missing %s\n", path);
            bad++;
            continue;
        }
        char got[65];
        hex_hash(data, size, got);
        if (strcmp(got, f[2]) != 0) {
            printf("pkg: sha256 mismatch %s\n", f[0]);
            bad++;
        }
        free(data);
        count++;
    }
    free(buf);
    printf("verified %d package(s), %d error(s)\n", count, bad);
    return bad ? 1 : 0;
}

static void usage(void) {
    printf("pkg: local package manager\n");
    printf("  pkg list                 list repository packages\n");
    printf("  pkg installed            list installed packages\n");
    printf("  pkg info NAME            show package details\n");
    printf("  pkg install NAME         verify sha256 and install to /usr/bin/NAME.elf\n");
    printf("  pkg remove NAME          uninstall package\n");
    printf("  pkg update               read repository index\n");
    printf("  pkg verify               verify all package hashes\n");
}

int main(int argc, char** argv) {
    if (argc < 2) { usage(); return 1; }
    const char* c = argv[1];
    if (!strcmp(c, "list")) return cmd_list();
    if (!strcmp(c, "installed")) return cmd_installed();
    if (!strcmp(c, "update")) return cmd_update();
    if (!strcmp(c, "verify")) return cmd_verify();
    if (!strcmp(c, "install") && argc >= 3) return cmd_install(argv[2]);
    if (!strcmp(c, "remove") && argc >= 3) return cmd_remove(argv[2]);
    if (!strcmp(c, "info") && argc >= 3) return cmd_info(argv[2]);
    if (!strcmp(c, "help") || !strcmp(c, "-h") || !strcmp(c, "--help")) { usage(); return 0; }
    usage();
    return 1;
}
