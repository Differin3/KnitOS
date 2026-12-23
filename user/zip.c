/* Create ZIP archives (deflated files, optional directory entries) on top
   of miniz raw DEFLATE. Data descriptors are used so files can stream. */
#include "lib/util.h"
#include "lib/miniz/miniz_port.h"

#define ZIP_MAX_ENTRIES 256
#define ZIP_MAX_PATH 256
#define ZIP_MAX_DEPTH 16

struct zent {
    char* name;
    uint32_t crc;
    uint32_t csize;
    uint32_t usize;
    uint32_t offset;
    uint16_t flags;
    uint16_t method;
    uint16_t extattr;
};

static struct zent g_ents[ZIP_MAX_ENTRIES];
static int g_nents;
static int g_out = -1;
static uint32_t g_off;
static uint16_t g_dosdate = 0x0021; /* 1980-01-01 */
static uint16_t g_dostime = 0;

static void zip_err(const char* msg) {
    sys_write(2, "zip: ", 5);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static void zip_err_path(const char* msg, const char* path) {
    char b[400];
    snprintf(b, sizeof(b), "%s: %s", msg, path);
    zip_err(b);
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

static void put16(unsigned char* p, uint16_t v) {
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)((v >> 8) & 255);
}

static void put32(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)((v >> 8) & 255);
    p[2] = (unsigned char)((v >> 16) & 255);
    p[3] = (unsigned char)((v >> 24) & 255);
}

static int zwrite(const void* buf, size_t n) {
    if (u_write_all(g_out, buf, n) != 0) return -1;
    g_off += (uint32_t)n;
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

static const char* norm_stored(const char* p) {
    while (*p == '/') p++;
    while (p[0] == '.' && p[1] == '/') p += 2;
    return p;
}

static int add_entry(const char* name, uint16_t flags, uint16_t method,
                     uint32_t crc, uint32_t csize, uint32_t usize,
                     uint32_t offset, uint16_t extattr) {
    if (g_nents >= ZIP_MAX_ENTRIES) { zip_err("too many entries"); return -1; }
    size_t n = strlen(name);
    if (n == 0 || n > ZIP_MAX_PATH) { zip_err("bad entry name"); return -1; }
    char* copy = (char*)malloc(n + 1);
    if (!copy) { zip_err("out of memory"); return -1; }
    memcpy(copy, name, n + 1);
    struct zent* e = &g_ents[g_nents++];
    e->name = copy;
    e->flags = flags;
    e->method = method;
    e->crc = crc;
    e->csize = csize;
    e->usize = usize;
    e->offset = offset;
    e->extattr = extattr;
    return 0;
}

static int write_local(const char* name, uint16_t flags, uint16_t method,
                       uint32_t crc, uint32_t csize, uint32_t usize) {
    size_t n = strlen(name);
    if (n > 65535) return -1;
    unsigned char h[30];
    memset(h, 0, sizeof(h));
    put32(h, 0x04034b50u);
    put16(h + 4, 20);          /* version needed */
    put16(h + 6, flags);
    put16(h + 8, method);
    put16(h + 10, g_dostime);
    put16(h + 12, g_dosdate);
    put32(h + 14, crc);
    put32(h + 18, csize);
    put32(h + 22, usize);
    put16(h + 26, (uint16_t)n);
    put16(h + 28, 0);
    if (zwrite(h, sizeof(h)) != 0) return -1;
    if (zwrite(name, n) != 0) return -1;
    return 0;
}

static int write_central(void) {
    uint32_t cd_off = g_off;
    for (int i = 0; i < g_nents; i++) {
        struct zent* e = &g_ents[i];
        size_t n = strlen(e->name);
        unsigned char h[46];
        memset(h, 0, sizeof(h));
        put32(h, 0x02014b50u);
        put16(h + 4, 20);             /* version made by */
        put16(h + 6, 20);             /* version needed */
        put16(h + 8, e->flags);
        put16(h + 10, e->method);
        put16(h + 12, g_dostime);
        put16(h + 14, g_dosdate);
        put32(h + 16, e->crc);
        put32(h + 20, e->csize);
        put32(h + 24, e->usize);
        put16(h + 28, (uint16_t)n);
        put16(h + 30, 0);             /* extra */
        put16(h + 32, 0);             /* comment */
        put16(h + 34, 0);             /* disk start */
        put16(h + 36, 0);             /* internal attr */
        put32(h + 38, e->extattr);
        put32(h + 42, e->offset);
        if (zwrite(h, sizeof(h)) != 0 || zwrite(e->name, n) != 0) return -1;
    }
    uint32_t cd_size = g_off - cd_off;
    unsigned char e[22];
    memset(e, 0, sizeof(e));
    put32(e, 0x06054b50u);
    put16(e + 4, 0);
    put16(e + 6, 0);
    put16(e + 8, (uint16_t)g_nents);
    put16(e + 10, (uint16_t)g_nents);
    put32(e + 12, cd_size);
    put32(e + 16, cd_off);
    put16(e + 20, 0);
    return zwrite(e, sizeof(e));
}

static int compress_file(int in, uint32_t* crc_out, uint32_t* csize_out,
                         uint32_t* usize_out) {
    mz_stream s;
    memset(&s, 0, sizeof(s));
    if (mz_deflateInit2(&s, 6, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS,
                        9, MZ_DEFAULT_STRATEGY) != MZ_OK) {
        zip_err("compression init failed (out of memory?)");
        return -1;
    }
    unsigned char ibuf[4096], obuf[4096];
    uint32_t crc = 0, csize = 0, usize = 0;
    int rc = 0;
    for (;;) {
        long n = sys_read(in, ibuf, sizeof(ibuf));
        if (n < 0) { rc = -1; break; }
        if (n == 0) break;
        crc = (uint32_t)mz_crc32(crc, ibuf, (size_t)n);
        usize += (uint32_t)n;
        s.next_in = ibuf;
        s.avail_in = (unsigned int)n;
        while (s.avail_in > 0) {
            s.next_out = obuf;
            s.avail_out = sizeof(obuf);
            int r = mz_deflate(&s, MZ_NO_FLUSH);
            size_t made = sizeof(obuf) - s.avail_out;
            if (made && zwrite(obuf, made) != 0) { rc = -1; break; }
            csize += (uint32_t)made;
            if (r != MZ_OK && r != MZ_BUF_ERROR) { rc = -1; break; }
            if (r == MZ_STREAM_END) break;
            if (made == 0 && s.avail_in > 0) { rc = -1; break; }
        }
        if (rc != 0) break;
    }
    if (rc == 0) {
        for (;;) {
            s.next_in = 0;
            s.avail_in = 0;
            s.next_out = obuf;
            s.avail_out = sizeof(obuf);
            int r = mz_deflate(&s, MZ_FINISH);
            size_t made = sizeof(obuf) - s.avail_out;
            if (made && zwrite(obuf, made) != 0) { rc = -1; break; }
            csize += (uint32_t)made;
            if (r == MZ_STREAM_END) break;
            if (r != MZ_OK && r != MZ_BUF_ERROR) { rc = -1; break; }
            if (made == 0) { rc = -1; break; }
        }
    }
    mz_deflateEnd(&s);
    if (rc != 0) { zip_err("compression failed"); return -1; }
    *crc_out = crc;
    *csize_out = csize;
    *usize_out = usize;
    return 0;
}

static int add_dir(const char* stored_in, int extattr) {
    char stored[ZIP_MAX_PATH];
    size_t n = strlen(stored_in);
    if (n == 0) return 0;
    if (n + 2 > sizeof(stored)) { zip_err("path too long"); return -1; }
    memcpy(stored, stored_in, n);
    if (stored[n - 1] != '/') stored[n++] = '/';
    stored[n] = 0;
    if (g_nents >= ZIP_MAX_ENTRIES) { zip_err("too many entries"); return -1; }
    uint32_t off = g_off;
    if (write_local(stored, 0, 0, 0, 0, 0) != 0) return -1;
    return add_entry(stored, 0, 0, 0, 0, 0, off, (uint16_t)extattr);
}

static int add_file(const char* fs_path, const char* stored_name) {
    struct stat st;
    if (sys_stat(fs_path, &st) != 0) { zip_err_path("cannot stat", fs_path); return -1; }
    if (st.flags & FS_FLAG_DIRECTORY) return 1;
    if (st.flags & FS_FLAG_SYMLINK) { zip_err_path("symlink skipped", fs_path); return 0; }
    int in = (int)sys_open(fs_path, O_RDONLY, 0);
    if (in < 0) { zip_err_path("cannot open", fs_path); return -1; }
    if (g_nents >= ZIP_MAX_ENTRIES) { zip_err("too many entries"); sys_close(in); return -1; }
    uint32_t off = g_off;
    if (write_local(stored_name, 0x0008, 8, 0, 0, 0) != 0) { sys_close(in); return -1; }
    uint32_t crc = 0, csize = 0, usize = 0;
    int rc = compress_file(in, &crc, &csize, &usize);
    sys_close(in);
    if (rc != 0) return -1;
    unsigned char d[16];
    put32(d, 0x08074b50u);
    put32(d + 4, crc);
    put32(d + 8, csize);
    put32(d + 12, usize);
    if (zwrite(d, sizeof(d)) != 0) return -1;
    return add_entry(stored_name, 0x0008, 8, crc, csize, usize, off, 0);
}

static int add_path(const char* fs_path, const char* stored_in, int depth) {
    if (depth > ZIP_MAX_DEPTH) { zip_err("directory nesting too deep"); return -1; }
    struct stat st;
    if (sys_stat(fs_path, &st) != 0) { zip_err_path("cannot stat", fs_path); return -1; }
    if (st.flags & FS_FLAG_SYMLINK) { zip_err_path("symlink skipped", fs_path); return 0; }
    if (st.flags & FS_FLAG_DIRECTORY) {
        const char* stored = norm_stored(stored_in);
        char base[ZIP_MAX_PATH];
        size_t bl = strlen(stored);
        while (bl > 1 && stored[bl - 1] == '/') bl--;
        if (bl >= sizeof(base)) { zip_err("path too long"); return -1; }
        memcpy(base, stored, bl);
        base[bl] = 0;
        if (base[0] && !(base[0] == '.' && base[1] == 0)) {
            if (add_dir(base, 0x10) != 0) return -1;
        }
        int dfd = (int)sys_open(fs_path, O_RDONLY | O_DIRECTORY, 0);
        if (dfd < 0) { zip_err_path("cannot open directory", fs_path); return -1; }
        char ent[128];
        int rc = 0;
        for (;;) {
            long r = sys_getdents(dfd, ent, sizeof(ent));
            if (r <= 0) break;
            if (!strcmp(ent, ".") || !strcmp(ent, "..")) continue;
            char child_path[ZIP_MAX_PATH], child_store[ZIP_MAX_PATH];
            if (join2(fs_path, ent, child_path, sizeof(child_path)) != 0) {
                zip_err("path too long"); rc = -1; break;
            }
            if (base[0] && !(base[0] == '.' && base[1] == 0)) {
                if (join2(base, ent, child_store, sizeof(child_store)) != 0) {
                    zip_err("path too long"); rc = -1; break;
                }
            } else {
                if (strlen(ent) >= sizeof(child_store)) { zip_err("path too long"); rc = -1; break; }
                strcpy(child_store, ent);
            }
            int cr = add_path(child_path, child_store, depth + 1);
            if (cr < 0) { rc = -1; break; }
        }
        sys_close(dfd);
        return rc;
    }
    const char* stored = norm_stored(stored_in);
    if (!stored[0] || (stored[0] == '.' && stored[1] == 0)) {
        zip_err_path("invalid file name", fs_path);
        return -1;
    }
    return add_file(fs_path, stored) < 0 ? -1 : 0;
}

int main(int argc, char** argv) {
    const char* archive = 0;
    char* inputs[64];
    int ninputs = 0;
    int quiet = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1]) {
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'r' || *p == 'q') { if (*p == 'q') quiet = 1; }
                else if (*p == 'h') {
                    printf("usage: zip [-r] archive.zip file...\n");
                    return 0;
                } else { zip_err("invalid option"); return 1; }
            }
        } else if (!archive) {
            archive = a;
        } else if (ninputs < (int)(sizeof(inputs) / sizeof(inputs[0]))) {
            inputs[ninputs++] = (char*)a;
        }
    }
    if (!archive || ninputs == 0) {
        printf("usage: zip [-r] archive.zip file...\n");
        return 1;
    }
    g_out = (int)sys_open(archive, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (g_out < 0) { zip_err_path("cannot create", archive); return 1; }
    g_off = 0;
    g_nents = 0;
    int rc = 0;
    for (int i = 0; i < ninputs && rc == 0; i++) {
        if (add_path(inputs[i], inputs[i], 0) < 0) rc = -1;
        else if (!quiet) printf("adding: %s\n", inputs[i]);
    }
    if (rc == 0) {
        if (write_central() != 0) rc = -1;
    }
    sys_close(g_out);
    if (rc != 0) {
        sys_unlink(archive);
        return 1;
    }
    return 0;
}
