/* Minimal ustar tar: create/extract/list regular files and directories.
   Compression is composed with gzip via shell pipes, e.g.
   tar cf - dir | gzip > dir.tar.gz */
#include "lib/util.h"

#define TAR_BLOCK 512
#define TAR_MAX_PATH 256
#define TAR_MAX_DEPTH 16

static void tar_err(const char* msg) {
    sys_write(2, "tar: ", 5);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static void tar_err_path(const char* msg, const char* path) {
    char b[400];
    snprintf(b, sizeof(b), "%s: %s", msg, path);
    tar_err(b);
}

static int read_exact(int fd, void* buf, size_t n) {
    char* p = (char*)buf;
    size_t got = 0;
    while (got < n) {
        long r = sys_read(fd, p + got, n - got);
        if (r < 0) return -1;
        if (r == 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int read_block(int fd, unsigned char* b) {
    size_t got = 0;
    while (got < TAR_BLOCK) {
        long r = sys_read(fd, b + got, TAR_BLOCK - got);
        if (r < 0) return -1;
        if (r == 0) return got == 0 ? 0 : -1;
        got += (size_t)r;
    }
    return 1;
}

static long parse_octal(const unsigned char* p, size_t n) {
    long v = 0;
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
    for (; i < n; i++) {
        if (p[i] < '0' || p[i] > '7') break;
        v = (v << 3) + (p[i] - '0');
    }
    return v;
}

static void put_octal(unsigned char* p, size_t n, uint32_t v) {
    for (size_t i = 0; i < n - 1; i++) {
        p[n - 2 - i] = (unsigned char)('0' + (v & 7u));
        v >>= 3;
    }
    p[n - 1] = 0;
}

static int ends_slash(const char* s) {
    size_t n = strlen(s);
    return n > 0 && s[n - 1] == '/';
}

static int tar_write_header(int out, const char* name, const struct stat* st,
                            char type, uint32_t size) {
    unsigned char h[TAR_BLOCK];
    memset(h, 0, sizeof(h));
    char nm[101];
    char pre[156];
    size_t nlen = strlen(name);
    memset(nm, 0, sizeof(nm));
    memset(pre, 0, sizeof(pre));
    if (nlen <= 100) {
        memcpy(nm, name, nlen);
    } else {
        int split = -1;
        for (int i = (int)nlen - 1; i > 0; i--) {
            if (name[i] != '/') continue;
            size_t suffix = nlen - (size_t)i - 1;
            if (suffix <= 100 && (size_t)i <= 155) { split = i; break; }
        }
        if (split < 0 || nlen > 255) {
            tar_err_path("name too long", name);
            return -1;
        }
        memcpy(pre, name, (size_t)split);
        memcpy(nm, name + split + 1, nlen - (size_t)split - 1);
    }
    memcpy(h, nm, strlen(nm));
    put_octal(h + 100, 8, st->mode & 0777u);
    put_octal(h + 108, 8, st->uid);
    put_octal(h + 116, 8, st->gid);
    put_octal(h + 124, 12, size);
    put_octal(h + 136, 12, st->mtime);
    memset(h + 148, ' ', 8);
    h[156] = (unsigned char)type;
    memcpy(h + 257, "ustar", 5);
    memcpy(h + 263, "00", 2);
    memcpy(h + 345, pre, strlen(pre));
    long sum = 0;
    for (int i = 0; i < TAR_BLOCK; i++) sum += h[i];
    for (int i = 0; i < 6; i++) h[148 + 5 - i] = (unsigned char)('0' + (sum & 7)), sum >>= 3;
    h[154] = 0;
    h[155] = ' ';
    if (u_write_all(out, h, TAR_BLOCK) != 0) return -1;
    return 0;
}

static int read_skip(int fd, uint32_t n) {
    unsigned char b[TAR_BLOCK];
    while (n > 0) {
        size_t take = n > TAR_BLOCK ? TAR_BLOCK : n;
        if (read_exact(fd, b, take) != 0) return -1;
        n -= (uint32_t)take;
    }
    return 0;
}

static int tar_write_file_data(int fd, int out, uint32_t size) {
    unsigned char buf[TAR_BLOCK];
    uint32_t left = size;
    while (left > 0) {
        size_t take = left > TAR_BLOCK ? TAR_BLOCK : left;
        if (read_exact(fd, buf, take) != 0) return -1;
        if (u_write_all(out, buf, take) != 0) return -1;
        left -= (uint32_t)take;
    }
    uint32_t pad = (TAR_BLOCK - (size % TAR_BLOCK)) % TAR_BLOCK;
    if (pad) {
        memset(buf, 0, pad);
        if (u_write_all(out, buf, pad) != 0) return -1;
    }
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

static const char* strip_leading_slash(const char* p) {
    while (*p == '/') p++;
    return p;
}

static int tar_add(int out, const char* path, const char* name, int verbose,
                   int depth) {
    if (depth > TAR_MAX_DEPTH) { tar_err("directory nesting too deep"); return -1; }
    struct stat st;
    if (sys_stat(path, &st) != 0) {
        tar_err_path("cannot stat", path);
        return -1;
    }
    if (st.flags & FS_FLAG_SYMLINK) {
        tar_err_path("symlink skipped", path);
        return 0;
    }
    if (st.flags & FS_FLAG_DIRECTORY) {
        if (verbose) { printf("%s/\n", name); }
        if (tar_write_header(out, name, &st, '5', 0) != 0) return -1;
        int dfd = (int)sys_open(path, O_RDONLY | O_DIRECTORY, 0);
        if (dfd < 0) {
            tar_err_path("cannot open directory", path);
            return -1;
        }
        char entry[128];
        int rc = 0;
        for (;;) {
            long n = sys_getdents(dfd, entry, sizeof(entry));
            if (n <= 0) break;
            if (!strcmp(entry, ".") || !strcmp(entry, "..")) continue;
            char child_path[TAR_MAX_PATH];
            char child_name[TAR_MAX_PATH];
            if (join2(path, entry, child_path, sizeof(child_path)) != 0 ||
                join2(name, entry, child_name, sizeof(child_name)) != 0) {
                tar_err("path too long");
                rc = -1;
                break;
            }
            if (tar_add(out, child_path, child_name, verbose, depth + 1) != 0) {
                rc = -1;
                break;
            }
        }
        sys_close(dfd);
        return rc;
    }
    if (verbose) printf("%s\n", name);
    if (tar_write_header(out, name, &st, '0', st.size) != 0) return -1;
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) {
        tar_err_path("cannot open", path);
        return -1;
    }
    int rc = tar_write_file_data(fd, out, st.size);
    sys_close(fd);
    if (rc != 0) tar_err_path("read data error", path);
    return rc;
}

static int tar_create(int out, char** paths, int npaths, int verbose) {
    for (int i = 0; i < npaths; i++) {
        const char* stored = strip_leading_slash(paths[i]);
        while (stored[0] && stored[1] == 0 && stored[0] == '/') stored++;
        if (!stored[0]) {
            tar_err_path("refusing to archive empty path", paths[i]);
            return -1;
        }
        char nm[TAR_MAX_PATH];
        if (strlen(stored) >= sizeof(nm)) { tar_err("path too long"); return -1; }
        strcpy(nm, stored);
        size_t n = strlen(nm);
        while (n > 1 && nm[n - 1] == '/') nm[--n] = 0;
        if (tar_add(out, paths[i], nm, verbose, 0) != 0) return -1;
    }
    unsigned char zero[TAR_BLOCK * 2];
    memset(zero, 0, sizeof(zero));
    if (u_write_all(out, zero, sizeof(zero)) != 0) return -1;
    return 0;
}

static int mkdir_p(const char* path) {
    char tmp[TAR_MAX_PATH];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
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

static int ensure_parent(const char* path) {
    char tmp[TAR_MAX_PATH];
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1);
    size_t i = len;
    while (i > 0 && tmp[i - 1] != '/') i--;
    if (i == 0) return 0;
    tmp[i - 1] = 0;
    if (!tmp[0]) return 0;
    return mkdir_p(tmp);
}

/* Normalize safe relative path: drop leading "./" components, reject '..'
   and absolute paths. Returns 0 and writes the normalized path. */
static int safe_name(const char* name, char* out, size_t cap) {
    if (!name || name[0] == '/') return -1;
    const char* p = name;
    size_t o = 0;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        if (p[0] == '.' && (p[1] == '/' || p[1] == 0)) {
            p += (p[1] == '/') ? 2 : 1;
            continue;
        }
        const char* s = p;
        while (*p && *p != '/') p++;
        size_t l = (size_t)(p - s);
        if (l == 2 && s[0] == '.' && s[1] == '.') return -1;
        if (o + l + (o ? 1 : 0) >= cap) return -1;
        if (o) out[o++] = '/';
        memcpy(out + o, s, l);
        o += l;
    }
    out[o] = 0;
    return 0;
}

static int tar_read(int fd, int mode, int verbose) {
    unsigned char h[TAR_BLOCK];
    int rc = 0;
    for (;;) {
        int r = read_block(fd, h);
        if (r == 0) break;
        if (r < 0) { tar_err("truncated or unreadable archive"); rc = -1; break; }
        if (h[0] == 0) break;
        long sum = 0;
        for (int i = 0; i < TAR_BLOCK; i++) sum += (i >= 148 && i < 156) ? ' ' : h[i];
        long stored = parse_octal(h + 148, 8);
        if (stored != sum) { tar_err("bad header checksum"); rc = -1; break; }
        char name[TAR_MAX_PATH];
        char nm[101], pre[156];
        size_t nl = 0;
        while (nl < 100 && h[nl]) nl++;
        memcpy(nm, h, nl); nm[nl] = 0;
        size_t pl = 0;
        while (pl < 155 && h[345 + pl]) pl++;
        memcpy(pre, h + 345, pl); pre[pl] = 0;
        if (pl) snprintf(name, sizeof(name), "%s/%s", pre, nm);
        else snprintf(name, sizeof(name), "%s", nm);
        uint32_t size = (uint32_t)parse_octal(h + 124, 12);
        uint32_t modebits = (uint32_t)parse_octal(h + 100, 8) & 0777u;
        char type = (char)h[156];
        int is_dir = (type == '5');
        if (type == 0 || type == '0') {
            size_t nlen = strlen(name);
            if (nlen > 0 && name[nlen - 1] == '/') is_dir = 1;
        }
        if (mode == 't') {
            printf("%s\n", name);
            if (size) {
                if (read_skip(fd, size) != 0) { tar_err("truncated archive"); rc = -1; break; }
            }
            if (size % TAR_BLOCK) {
                if (read_skip(fd, TAR_BLOCK - (size % TAR_BLOCK)) != 0) {
                    tar_err("truncated archive"); rc = -1; break;
                }
            }
            continue;
        }
        char safe[TAR_MAX_PATH];
        int safe_ok = safe_name(name, safe, sizeof(safe));
        if (!safe_ok && safe[0] == 0) {
            /* "./" directory entry */
            if (!is_dir) { tar_err_path("unsafe member name", name); rc = -1; break; }
        } else if (safe_ok != 0) {
            tar_err_path("unsafe member name", name);
            rc = -1;
            break;
        }
        if (is_dir) {
            if (safe[0]) {
                if (mkdir_p(safe) != 0) { tar_err_path("mkdir failed", safe); rc = -1; break; }
                if (modebits) sys_chmod(safe, modebits);
                if (verbose) printf("%s/\n", safe);
            }
            if (size) { if (read_skip(fd, size) != 0) { tar_err("truncated archive"); rc = -1; break; } }
            if (size % TAR_BLOCK) {
                if (read_skip(fd, TAR_BLOCK - (size % TAR_BLOCK)) != 0) {
                    tar_err("truncated archive"); rc = -1; break;
                }
            }
            continue;
        }
        if (type == 0 || type == '0') {
            if (!safe[0]) { tar_err_path("invalid file name", name); rc = -1; break; }
            if (ensure_parent(safe) != 0) { tar_err_path("mkdir failed for", safe); rc = -1; break; }
            int out = (int)sys_open(safe, O_WRONLY | O_CREAT | O_TRUNC,
                                    modebits ? modebits : 0644);
            if (out < 0) { tar_err_path("cannot create", safe); rc = -1; break; }
            uint32_t left = size;
            int ok = 0;
            while (left > 0) {
                unsigned char b[TAR_BLOCK];
                size_t take = left > TAR_BLOCK ? TAR_BLOCK : left;
                if (read_exact(fd, b, take) != 0 || u_write_all(out, b, take) != 0) { ok = -1; break; }
                left -= (uint32_t)take;
            }
            sys_close(out);
            if (ok != 0) { tar_err_path("extract failed", safe); rc = -1; break; }
            if (modebits) sys_chmod(safe, modebits);
            if (verbose) printf("%s\n", safe);
            if (size % TAR_BLOCK) {
                if (read_skip(fd, TAR_BLOCK - (size % TAR_BLOCK)) != 0) { tar_err("truncated archive"); rc = -1; break; }
            }
            continue;
        }
        /* Unsupported types (links, pax, GNU sparse): skip their payload. */
        if (verbose) printf("tar: skipping unsupported member type '%c'\n", type);
        if (size) {
            if (read_skip(fd, size) != 0) { tar_err("truncated archive"); rc = -1; break; }
        }
        if (size % TAR_BLOCK) {
            if (read_skip(fd, TAR_BLOCK - (size % TAR_BLOCK)) != 0) { tar_err("truncated archive"); rc = -1; break; }
        }
    }
    return rc;
}

int main(int argc, char** argv) {
    int mode = 0, verbose = 0;
    const char* archive = 0;
    const char* chdir_to = 0;
    char* paths[64];
    int npaths = 0;
    int i = 1;
    int old_style = 1;
    while (i < argc) {
        char* a = argv[i];
        if (a[0] == '-' && a[1]) {
            old_style = 0;
            i++;
            for (char* p = a + 1; *p; p++) {
                if (*p == 'c' || *p == 'x' || *p == 't') {
                    if (mode && mode != *p) { tar_err("conflicting modes"); return 1; }
                    mode = *p;
                } else if (*p == 'v') verbose = 1;
                else if (*p == 'f') {
                    if (p[1]) { archive = p + 1; }
                    else if (i < argc) { archive = argv[i++]; }
                    else { tar_err("-f needs an archive name"); return 1; }
                    break;
                } else if (*p == 'C') {
                    if (p[1]) { chdir_to = p + 1; }
                    else if (i < argc) { chdir_to = argv[i++]; }
                    else { tar_err("-C needs a directory"); return 1; }
                    break;
                } else if (*p == 'h') {
                    printf("usage: tar c|x|t [-v] [-f archive] [-C dir] [path...]\n");
                    return 0;
                } else { tar_err("invalid option"); return 1; }
            }
        } else if (old_style && mode == 0 && !archive && npaths == 0 && i == 1) {
            /* Accept traditional "tar cf archive path". */
            old_style = 0;
            i++;
            for (char* p = a; *p; p++) {
                if (*p == 'c' || *p == 'x' || *p == 't') {
                    if (mode && mode != *p) { tar_err("conflicting modes"); return 1; }
                    mode = *p;
                } else if (*p == 'v') verbose = 1;
                else if (*p == 'f') {
                    if (p[1]) archive = p + 1;
                    else if (i < argc) archive = argv[i++];
                    else { tar_err("-f needs an archive name"); return 1; }
                    break;
                } else { tar_err("invalid option"); return 1; }
            }
        } else {
            if (npaths < (int)(sizeof(paths) / sizeof(paths[0]))) paths[npaths++] = a;
            i++;
        }
    }
    if (!mode) { tar_err("choose one of c, x, t"); return 1; }
    if (mode == 'c' && !npaths) { tar_err("no input paths"); return 1; }
    const char* arch = archive ? archive : "-";
    int creating = (mode == 'c');
    int afd;
    if (creating) {
        afd = (arch[0] == '-' && arch[1] == 0) ? 1
            : (int)sys_open(arch, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (afd < 0) { tar_err_path("cannot create archive", arch); return 1; }
    } else {
        afd = (arch[0] == '-' && arch[1] == 0) ? 0 : (int)sys_open(arch, O_RDONLY, 0);
        if (afd < 0) { tar_err_path("cannot open archive", arch); return 1; }
    }
    /* The archive path is resolved relative to the original cwd; -C affects
       member paths/extraction destinations only. */
    if (chdir_to) {
        if (sys_chdir(chdir_to) != 0) {
            tar_err_path("cannot chdir", chdir_to);
            if (creating && afd > 1) { sys_close(afd); sys_unlink(arch); }
            else if (!creating && afd > 0) sys_close(afd);
            return 1;
        }
    }
    int rc;
    if (creating) {
        rc = tar_create(afd, paths, npaths, verbose);
        if (afd > 1) sys_close(afd);
    } else {
        rc = tar_read(afd, mode, verbose);
        if (afd > 0) sys_close(afd);
    }
    return rc == 0 ? 0 : 1;
}
