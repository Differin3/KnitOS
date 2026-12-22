// SFTP v3 subsystem for KnitOS sshd.
//
// Runs as a normal user-space process with stdin/stdout connected to the SSH
// session channel by sshd. Implements the subset of draft-ietf-secsh-filexfer-02
// needed by OpenSSH `sftp` and `scp` (modern SFTP mode):
//   INIT/VERSION, REALPATH, STAT/LSTAT/FSTAT, OPENDIR/READDIR/CLOSE,
//   OPEN/READ/WRITE, MKDIR/RMDIR/REMOVE/RENAME, SETSTAT(permissions).
// Paths are resolved by the kernel FS with normal uid/gid permission checks.
#include "lib/libk.h"

#define SFTP_MAX_PKT 40000u

#define SSH_FXP_INIT        1
#define SSH_FXP_VERSION     2
#define SSH_FXP_OPEN        3
#define SSH_FXP_CLOSE       4
#define SSH_FXP_READ        5
#define SSH_FXP_WRITE       6
#define SSH_FXP_LSTAT       7
#define SSH_FXP_FSTAT       8
#define SSH_FXP_SETSTAT     9
#define SSH_FXP_FSETSTAT    10
#define SSH_FXP_OPENDIR     11
#define SSH_FXP_READDIR     12
#define SSH_FXP_REMOVE      13
#define SSH_FXP_MKDIR       14
#define SSH_FXP_RMDIR       15
#define SSH_FXP_REALPATH    16
#define SSH_FXP_STAT        17
#define SSH_FXP_RENAME      18
#define SSH_FXP_READLINK    19
#define SSH_FXP_SYMLINK     20
#define SSH_FXP_STATUS      101
#define SSH_FXP_HANDLE      102
#define SSH_FXP_DATA        103
#define SSH_FXP_NAME        104
#define SSH_FXP_ATTRS       105
#define SSH_FXP_EXTENDED    200

#define SSH_FX_OK                0
#define SSH_FX_EOF               1
#define SSH_FX_NO_SUCH_FILE      2
#define SSH_FX_PERMISSION_DENIED 3
#define SSH_FX_FAILURE           4
#define SSH_FX_BAD_MESSAGE       5
#define SSH_FX_OP_UNSUPPORTED    8

#define SSH_FILEXFER_ATTR_SIZE        0x00000001u
#define SSH_FILEXFER_ATTR_UIDGID      0x00000002u
#define SSH_FILEXFER_ATTR_PERMISSIONS 0x00000004u
#define SSH_FILEXFER_ATTR_ACMODTIME   0x00000008u
#define SSH_FILEXFER_ATTR_EXTENDED    0x80000000u

#define SSH_FXF_READ   0x00000001u
#define SSH_FXF_WRITE  0x00000002u
#define SSH_FXF_APPEND 0x00000004u
#define SSH_FXF_CREAT  0x00000008u
#define SSH_FXF_TRUNC  0x00000010u
#define SSH_FXF_EXCL   0x00000020u

#define MAX_HANDLES 16

static uint8_t g_in[SFTP_MAX_PKT];
static uint8_t g_out[SFTP_MAX_PKT];

struct rd { const uint8_t* p; uint32_t len; uint32_t pos; int bad; };
struct wr { uint8_t* p; uint32_t cap; uint32_t pos; int bad; };

static uint8_t rd_u8(struct rd* r) {
    if (r->pos >= r->len) { r->bad = 1; return 0; }
    return r->p[r->pos++];
}
static uint32_t rd_u32(struct rd* r) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v = (v << 8) | rd_u8(r);
    return v;
}
static uint64_t rd_u64(struct rd* r) {
    uint64_t hi = rd_u32(r);
    uint64_t lo = rd_u32(r);
    return (hi << 32) | lo;
}
static const uint8_t* rd_str(struct rd* r, uint32_t* n) {
    *n = 0;
    if (r->pos + 4 > r->len) { r->bad = 1; r->pos = r->len; return r->p + r->len; }
    uint32_t l = rd_u32(r);
    if (r->bad || l > r->len - r->pos) {
        r->bad = 1; r->pos = r->len; return r->p + r->len;
    }
    const uint8_t* d = r->p + r->pos;
    r->pos += l;
    *n = l;
    return d;
}
static int rd_path(struct rd* r, char* out, int cap) {
    uint32_t n = 0;
    const uint8_t* s = rd_str(r, &n);
    if (r->bad || n >= (uint32_t)cap) { r->bad = 1; out[0] = 0; return -1; }
    memcpy(out, s, n);
    out[n] = 0;
    return 0;
}

static void wr_u8(struct wr* w, uint8_t v) {
    if (w->pos < w->cap) w->p[w->pos++] = v; else w->bad = 1;
}
static void wr_u32(struct wr* w, uint32_t v) {
    wr_u8(w, (uint8_t)(v >> 24)); wr_u8(w, (uint8_t)(v >> 16));
    wr_u8(w, (uint8_t)(v >> 8)); wr_u8(w, (uint8_t)v);
}
static void wr_u64(struct wr* w, uint64_t v) {
    wr_u32(w, (uint32_t)(v >> 32));
    wr_u32(w, (uint32_t)v);
}
static void wr_raw(struct wr* w, const void* d, uint32_t n) {
    if (n > w->cap - w->pos) { w->bad = 1; n = w->cap - w->pos; }
    memcpy(w->p + w->pos, d, n);
    w->pos += n;
}
static void wr_str(struct wr* w, const void* d, uint32_t n) {
    wr_u32(w, n);
    wr_raw(w, d, n);
}

static int g_eof;
static int read_full(void* buf, uint32_t n) {
    uint8_t* p = (uint8_t*)buf;
    uint32_t got = 0;
    while (got < n) {
        long r = sys_read(0, p + got, n - got);
        if (r <= 0) return -1;
        got += (uint32_t)r;
    }
    return 0;
}
static int write_full(const void* buf, uint32_t n) {
    const uint8_t* p = (const uint8_t*)buf;
    uint32_t sent = 0;
    while (sent < n) {
        long r = sys_write(1, p + sent, n - sent);
        if (r <= 0) return -1;
        sent += (uint32_t)r;
    }
    return 0;
}
static struct wr resp_begin(void) {
    struct wr w;
    w.p = g_out + 4;
    w.cap = SFTP_MAX_PKT - 4;
    w.pos = 0;
    w.bad = 0;
    return w;
}
static void resp_send(struct wr* w) {
    uint32_t len = w->pos;
    g_out[0] = (uint8_t)(len >> 24); g_out[1] = (uint8_t)(len >> 16);
    g_out[2] = (uint8_t)(len >> 8);  g_out[3] = (uint8_t)len;
    write_full(g_out, 4 + len);
}
static void reply_status(uint32_t id, uint32_t code, const char* msg) {
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_STATUS);
    wr_u32(&w, id);
    wr_u32(&w, code);
    wr_str(&w, msg, (uint32_t)strlen(msg));
    wr_str(&w, "", 0);
    resp_send(&w);
}

/* ---------------- handles ---------------- */
struct fh { int used; int fd; int is_dir; char path[256]; };
static struct fh g_fh[MAX_HANDLES];

static int fh_alloc(void) {
    for (int i = 0; i < MAX_HANDLES; i++) {
        if (!g_fh[i].used) {
            g_fh[i].used = 1;
            g_fh[i].fd = -1;
            g_fh[i].is_dir = 0;
            g_fh[i].path[0] = 0;
            return i;
        }
    }
    return -1;
}
static void fh_close(int idx) {
    if (idx < 0 || idx >= MAX_HANDLES || !g_fh[idx].used) return;
    if (g_fh[idx].fd >= 0) sys_close(g_fh[idx].fd);
    g_fh[idx].used = 0;
    g_fh[idx].fd = -1;
}
static int fh_from_req(struct rd* r) {
    uint32_t n = 0;
    const uint8_t* h = rd_str(r, &n);
    if (r->bad || n != 4) return -1;
    uint32_t idx = ((uint32_t)h[0] << 24) | ((uint32_t)h[1] << 16) |
                   ((uint32_t)h[2] << 8) | (uint32_t)h[3];
    if (idx >= MAX_HANDLES || !g_fh[idx].used) return -1;
    return (int)idx;
}
static void reply_handle(uint32_t id, int idx) {
    uint8_t h[4] = { (uint8_t)(idx >> 24), (uint8_t)(idx >> 16),
                     (uint8_t)(idx >> 8), (uint8_t)idx };
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_HANDLE);
    wr_u32(&w, id);
    wr_str(&w, h, 4);
    resp_send(&w);
}

/* ---------------- attrs ---------------- */
static void wr_attrs(struct wr* w, const struct stat* st) {
    uint32_t perm = st->mode & 07777u;
    if (st->flags & FS_FLAG_DIRECTORY) perm |= 0040000u;
    else if (st->flags & FS_FLAG_SYMLINK) perm |= 0120000u;
    else perm |= 0100000u;
    wr_u32(w, SSH_FILEXFER_ATTR_SIZE | SSH_FILEXFER_ATTR_UIDGID |
              SSH_FILEXFER_ATTR_PERMISSIONS | SSH_FILEXFER_ATTR_ACMODTIME);
    wr_u64(w, st->size);
    wr_u32(w, st->uid);
    wr_u32(w, st->gid);
    wr_u32(w, perm);
    wr_u32(w, st->atime);
    wr_u32(w, st->mtime);
}
struct sftp_attrs {
    int have_size; uint64_t size;
    int have_mode; uint32_t mode;
};
static void rd_attrs(struct rd* r, struct sftp_attrs* a) {
    memset(a, 0, sizeof(*a));
    uint32_t flags = rd_u32(r);
    if (flags & SSH_FILEXFER_ATTR_SIZE) { a->size = rd_u64(r); a->have_size = 1; }
    if (flags & SSH_FILEXFER_ATTR_UIDGID) { rd_u32(r); rd_u32(r); }
    if (flags & SSH_FILEXFER_ATTR_PERMISSIONS) { a->mode = rd_u32(r); a->have_mode = 1; }
    if (flags & SSH_FILEXFER_ATTR_ACMODTIME) { rd_u32(r); rd_u32(r); }
    if (flags & SSH_FILEXFER_ATTR_EXTENDED) {
        uint32_t cnt = rd_u32(r);
        for (uint32_t i = 0; i < cnt && !r->bad; i++) {
            uint32_t n;
            rd_str(r, &n);
            rd_str(r, &n);
        }
    }
    if (flags & ~(SSH_FILEXFER_ATTR_SIZE | SSH_FILEXFER_ATTR_UIDGID |
                  SSH_FILEXFER_ATTR_PERMISSIONS | SSH_FILEXFER_ATTR_ACMODTIME |
                  SSH_FILEXFER_ATTR_EXTENDED)) r->bad = 1;
}
static void reply_attrs(uint32_t id, const struct stat* st) {
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_ATTRS);
    wr_u32(&w, id);
    wr_attrs(&w, st);
    resp_send(&w);
}

/* ---------------- paths ---------------- */
static void resolve_path(const char* in, char* out, int cap) {
    if (!in[0]) {
        if (sys_getcwd(out, (unsigned long)cap) < 0) { strncpy(out, "/", (size_t)cap - 1); out[cap - 1] = 0; }
        return;
    }
    if (in[0] == '/') {
        strncpy(out, in, (size_t)cap - 1);
        out[cap - 1] = 0;
        return;
    }
    char cwd[256];
    if (sys_getcwd(cwd, sizeof(cwd)) < 0) cwd[0] = 0;
    if (strcmp(in, ".") == 0) {
        strncpy(out, cwd[0] ? cwd : "/", (size_t)cap - 1);
        out[cap - 1] = 0;
        return;
    }
    if (cwd[0] && strcmp(cwd, "/") != 0) snprintf(out, (size_t)cap, "%s/%s", cwd, in);
    else snprintf(out, (size_t)cap, "/%s", in);
}
static void join_path(const char* dir, const char* name, char* out, int cap) {
    int dl = (int)strlen(dir);
    if (dl > 0 && dir[dl - 1] == '/') snprintf(out, (size_t)cap, "%s%s", dir, name);
    else snprintf(out, (size_t)cap, "%s/%s", dir, name);
}

/* ---------------- operations ---------------- */
static int handle_open(struct rd* r, uint32_t id) {
    char path[256];
    if (rd_path(r, path, sizeof(path)) != 0) return -1;
    uint32_t pf = rd_u32(r);
    struct sftp_attrs at;
    rd_attrs(r, &at);
    if (r->bad) return -1;
    int oflags;
    if ((pf & SSH_FXF_READ) && (pf & SSH_FXF_WRITE)) oflags = O_RDWR;
    else if (pf & SSH_FXF_WRITE) oflags = O_WRONLY;
    else oflags = O_RDONLY;
    if (pf & SSH_FXF_CREAT) oflags |= O_CREAT;
    if (pf & SSH_FXF_TRUNC) oflags |= O_TRUNC;
    if (pf & SSH_FXF_EXCL) oflags |= O_EXCL;
    if (pf & SSH_FXF_APPEND) oflags |= O_APPEND;
    uint32_t mode = at.have_mode ? (at.mode & 0777u) : 0644u;
    if (mode == 0) mode = 0644u;
    int fd = (int)sys_open(path, oflags, mode);
    if (fd < 0) {
        reply_status(id, SSH_FX_FAILURE, "open failed");
        return 0;
    }
    int h = fh_alloc();
    if (h < 0) {
        sys_close(fd);
        reply_status(id, SSH_FX_FAILURE, "no free handles");
        return 0;
    }
    g_fh[h].fd = fd;
    g_fh[h].is_dir = 0;
    strncpy(g_fh[h].path, path, sizeof(g_fh[h].path) - 1);
    g_fh[h].path[sizeof(g_fh[h].path) - 1] = 0;
    reply_handle(id, h);
    return 0;
}

static int handle_read(struct rd* r, uint32_t id) {
    int h = fh_from_req(r);
    uint64_t off = rd_u64(r);
    uint32_t want = rd_u32(r);
    if (h < 0 || r->bad) { reply_status(id, SSH_FX_FAILURE, "bad handle"); return 0; }
    if (g_fh[h].is_dir) { reply_status(id, SSH_FX_FAILURE, "is a directory"); return 0; }
    if (off > 0x7FFFFFFFull || want > 32768u) { reply_status(id, SSH_FX_FAILURE, "bad read"); return 0; }
    if (want == 0) { reply_status(id, SSH_FX_EOF, "End of file"); return 0; }
    if (sys_lseek(g_fh[h].fd, (long)off, SEEK_SET) < 0) {
        reply_status(id, SSH_FX_FAILURE, "seek failed");
        return 0;
    }
    static uint8_t data[32768];
    uint32_t got = 0;
    while (got < want) {
        long n = sys_read(g_fh[h].fd, data + got, want - got);
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    if (got == 0) { reply_status(id, SSH_FX_EOF, "End of file"); return 0; }
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_DATA);
    wr_u32(&w, id);
    wr_str(&w, data, got);
    resp_send(&w);
    return 0;
}

static int handle_write(struct rd* r, uint32_t id) {
    int h = fh_from_req(r);
    uint64_t off = rd_u64(r);
    uint32_t dn = 0;
    const uint8_t* data = rd_str(r, &dn);
    if (h < 0 || r->bad) { reply_status(id, SSH_FX_FAILURE, "bad handle"); return 0; }
    if (g_fh[h].is_dir || off > 0x7FFFFFFFull) {
        reply_status(id, SSH_FX_FAILURE, "bad write");
        return 0;
    }
    if (sys_lseek(g_fh[h].fd, (long)off, SEEK_SET) < 0) {
        reply_status(id, SSH_FX_FAILURE, "seek failed");
        return 0;
    }
    uint32_t sent = 0;
    while (sent < dn) {
        long n = sys_write(g_fh[h].fd, data + sent, dn - sent);
        if (n <= 0) { reply_status(id, SSH_FX_FAILURE, "write failed"); return 0; }
        sent += (uint32_t)n;
    }
    reply_status(id, SSH_FX_OK, "Ok");
    return 0;
}

static int handle_stat(struct rd* r, uint32_t id) {
    char path[256];
    if (rd_path(r, path, sizeof(path)) != 0) return -1;
    struct stat st;
    if (sys_stat(path, &st) < 0) {
        reply_status(id, SSH_FX_NO_SUCH_FILE, "No such file");
        return 0;
    }
    reply_attrs(id, &st);
    return 0;
}

static int handle_fstat(struct rd* r, uint32_t id) {
    int h = fh_from_req(r);
    if (h < 0 || r->bad) { reply_status(id, SSH_FX_FAILURE, "bad handle"); return 0; }
    struct stat st;
    if (sys_fstat(g_fh[h].fd, &st) < 0) {
        reply_status(id, SSH_FX_FAILURE, "fstat failed");
        return 0;
    }
    reply_attrs(id, &st);
    return 0;
}

static int handle_opendir(struct rd* r, uint32_t id) {
    char path[256];
    if (rd_path(r, path, sizeof(path)) != 0) return -1;
    int fd = (int)sys_open(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        reply_status(id, SSH_FX_NO_SUCH_FILE, "No such directory");
        return 0;
    }
    int h = fh_alloc();
    if (h < 0) {
        sys_close(fd);
        reply_status(id, SSH_FX_FAILURE, "no free handles");
        return 0;
    }
    g_fh[h].fd = fd;
    g_fh[h].is_dir = 1;
    strncpy(g_fh[h].path, path, sizeof(g_fh[h].path) - 1);
    g_fh[h].path[sizeof(g_fh[h].path) - 1] = 0;
    reply_handle(id, h);
    return 0;
}

static void make_longname(const char* name, const struct stat* st, char* out, int cap) {
    char perm[11];
    int is_dir = (st->flags & FS_FLAG_DIRECTORY) != 0;
    perm[0] = is_dir ? 'd' : ((st->flags & FS_FLAG_SYMLINK) ? 'l' : '-');
    static const char rwx[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++)
        perm[1 + i] = (st->mode & (1u << (8 - i))) ? rwx[i] : '-';
    perm[10] = 0;
    snprintf(out, (size_t)cap, "%s %u %s", perm, (unsigned int)st->size, name);
}

static int handle_readdir(struct rd* r, uint32_t id) {
    int h = fh_from_req(r);
    if (h < 0 || r->bad || !g_fh[h].is_dir) {
        reply_status(id, SSH_FX_FAILURE, "bad directory handle");
        return 0;
    }
    char name[256];
    long n = sys_getdents(g_fh[h].fd, name, sizeof(name) - 1);
    if (n <= 0) {
        reply_status(id, SSH_FX_EOF, "End of file");
        return 0;
    }
    name[n - 1] = 0;   /* sys_getdents returns length with NUL */
    char full[520];
    join_path(g_fh[h].path, name, full, sizeof(full));
    struct stat st;
    int have_st = sys_stat(full, &st) == 0;
    char longname[384];
    if (have_st) make_longname(name, &st, longname, sizeof(longname));
    else {
        strncpy(longname, name, sizeof(longname) - 1);
        longname[sizeof(longname) - 1] = 0;
    }
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_NAME);
    wr_u32(&w, id);
    wr_u32(&w, 1);
    wr_str(&w, name, (uint32_t)strlen(name));
    wr_str(&w, longname, (uint32_t)strlen(longname));
    if (have_st) wr_attrs(&w, &st);
    else wr_u32(&w, 0);
    resp_send(&w);
    return 0;
}

static int handle_realpath(struct rd* r, uint32_t id) {
    char path[256], out[512];
    if (rd_path(r, path, sizeof(path)) != 0) return -1;
    resolve_path(path, out, sizeof(out));
    struct wr w = resp_begin();
    wr_u8(&w, SSH_FXP_NAME);
    wr_u32(&w, id);
    wr_u32(&w, 1);
    wr_str(&w, out, (uint32_t)strlen(out));
    wr_str(&w, out, (uint32_t)strlen(out));
    wr_u32(&w, 0); /* attrs: none */
    resp_send(&w);
    return 0;
}

static int handle_setstat(struct rd* r, uint32_t id, int fset) {
    char path[256];
    if (fset) {
        int h = fh_from_req(r);
        if (h < 0 || r->bad) { reply_status(id, SSH_FX_FAILURE, "bad handle"); return 0; }
        strncpy(path, g_fh[h].path, sizeof(path) - 1);
        path[sizeof(path) - 1] = 0;
    } else {
        if (rd_path(r, path, sizeof(path)) != 0) return -1;
    }
    struct sftp_attrs at;
    rd_attrs(r, &at);
    if (r->bad) return -1;
    if (at.have_mode) {
        if (sys_chmod(path, at.mode & 07777u) < 0) {
            reply_status(id, SSH_FX_PERMISSION_DENIED, "chmod failed");
            return 0;
        }
    }
    reply_status(id, SSH_FX_OK, "Ok");
    return 0;
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    for (;;) {
        uint8_t hdr[4];
        if (read_full(hdr, 4) != 0) break;
        uint32_t len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                       ((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];
        if (len < 1 || len > SFTP_MAX_PKT - 4) break;
        if (read_full(g_in, len) != 0) break;
        struct rd r; r.p = g_in; r.len = len; r.pos = 0; r.bad = 0;
        uint8_t type = rd_u8(&r);
        if (type == SSH_FXP_INIT) {
            uint32_t ver = rd_u32(&r);
            (void)ver;
            struct wr w = resp_begin();
            wr_u8(&w, SSH_FXP_VERSION);
            wr_u32(&w, 3);
            resp_send(&w);
            continue;
        }
        if (r.bad || r.pos + 4 > r.len) continue;
        uint32_t id = rd_u32(&r);
        int rc = 0;
        switch (type) {
        case SSH_FXP_OPEN:      rc = handle_open(&r, id); break;
        case SSH_FXP_CLOSE: {
            int h = fh_from_req(&r);
            if (h < 0 || r.bad) { reply_status(id, SSH_FX_FAILURE, "bad handle"); break; }
            fh_close(h);
            reply_status(id, SSH_FX_OK, "Ok");
            break;
        }
        case SSH_FXP_READ:      rc = handle_read(&r, id); break;
        case SSH_FXP_WRITE:     rc = handle_write(&r, id); break;
        case SSH_FXP_LSTAT:
        case SSH_FXP_STAT:      rc = handle_stat(&r, id); break;
        case SSH_FXP_FSTAT:     rc = handle_fstat(&r, id); break;
        case SSH_FXP_SETSTAT:   rc = handle_setstat(&r, id, 0); break;
        case SSH_FXP_FSETSTAT:  rc = handle_setstat(&r, id, 1); break;
        case SSH_FXP_OPENDIR:   rc = handle_opendir(&r, id); break;
        case SSH_FXP_READDIR:   rc = handle_readdir(&r, id); break;
        case SSH_FXP_REALPATH:  rc = handle_realpath(&r, id); break;
        case SSH_FXP_REMOVE: {
            char path[256];
            if (rd_path(&r, path, sizeof(path)) == 0 && !r.bad) {
                if (sys_unlink(path) == 0) reply_status(id, SSH_FX_OK, "Ok");
                else reply_status(id, SSH_FX_FAILURE, "remove failed");
            } else rc = -1;
            break;
        }
        case SSH_FXP_RMDIR: {
            char path[256];
            if (rd_path(&r, path, sizeof(path)) == 0 && !r.bad) {
                if (sys_unlink(path) == 0) reply_status(id, SSH_FX_OK, "Ok");
                else reply_status(id, SSH_FX_FAILURE, "rmdir failed");
            } else rc = -1;
            break;
        }
        case SSH_FXP_MKDIR: {
            char path[256];
            if (rd_path(&r, path, sizeof(path)) == 0 && !r.bad) {
                struct sftp_attrs at;
                rd_attrs(&r, &at);
                if (sys_mkdir(path) == 0) {
                    if (at.have_mode) sys_chmod(path, at.mode & 07777u);
                    reply_status(id, SSH_FX_OK, "Ok");
                } else {
                    reply_status(id, SSH_FX_FAILURE, "mkdir failed");
                }
            } else rc = -1;
            break;
        }
        case SSH_FXP_RENAME: {
            char a[256], b[256];
            if (rd_path(&r, a, sizeof(a)) == 0 && rd_path(&r, b, sizeof(b)) == 0 && !r.bad) {
                if (sys_rename(a, b) == 0) reply_status(id, SSH_FX_OK, "Ok");
                else reply_status(id, SSH_FX_FAILURE, "rename failed");
            } else rc = -1;
            break;
        }
        case SSH_FXP_EXTENDED: {
            uint32_t n = 0;
            rd_str(&r, &n);
            reply_status(id, SSH_FX_OP_UNSUPPORTED, "Operation unsupported");
            break;
        }
        default:
            reply_status(id, SSH_FX_OP_UNSUPPORTED, "Operation unsupported");
            break;
        }
        if (rc != 0) reply_status(id, SSH_FX_BAD_MESSAGE, "Bad message");
    }
    return 0;
}
