/* Extract/list ZIP archives (stored or raw-DEFLATE members). */
#include "lib/util.h"
#include "lib/miniz/miniz_port.h"

#define ZIP_MAX_PATH 256

static void unzip_err(const char* msg) {
    sys_write(2, "unzip: ", 7);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static void unzip_err_path(const char* msg, const char* path) {
    char b[400];
    snprintf(b, sizeof(b), "%s: %s", msg, path);
    unzip_err(b);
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

static uint16_t get16(const unsigned char* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int skip_bytes(int fd, uint32_t n) {
    char b[512];
    while (n > 0) {
        uint32_t take = n > sizeof(b) ? (uint32_t)sizeof(b) : n;
        if (read_exact(fd, b, take) != 0) return -1;
        n -= take;
    }
    return 0;
}

static int mkdir_p(const char* path) {
    char tmp[ZIP_MAX_PATH];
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
    char tmp[ZIP_MAX_PATH];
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

/* Read exactly csize compressed bytes from fd, inflate them to out, maintain
   the central-directory CRC/ISIZE check. */
static int inflate_to(int fd, uint32_t csize, int out, uint32_t want_crc,
                      uint32_t want_usize) {
    mz_stream s;
    memset(&s, 0, sizeof(s));
    if (mz_inflateInit2(&s, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
        unzip_err("decompression init failed (out of memory?)");
        return -1;
    }
    unsigned char ibuf[4096], obuf[4096];
    uint32_t left = csize;
    uint32_t crc = 0, total = 0;
    int eof = 0, rc = 0;
    for (;;) {
        if (s.avail_in == 0) {
            if (left > 0) {
                uint32_t take = left > sizeof(ibuf) ? (uint32_t)sizeof(ibuf) : left;
                if (read_exact(fd, ibuf, take) != 0) { rc = -1; break; }
                left -= take;
                s.next_in = ibuf;
                s.avail_in = take;
            } else {
                eof = 1;
            }
        }
        s.next_out = obuf;
        s.avail_out = sizeof(obuf);
        int st = mz_inflate(&s, (eof && s.avail_in == 0) ? MZ_FINISH : MZ_NO_FLUSH);
        size_t made = sizeof(obuf) - s.avail_out;
        if (made) {
            crc = (uint32_t)mz_crc32(crc, obuf, made);
            total += (uint32_t)made;
            if (u_write_all(out, obuf, made) != 0) { rc = -1; break; }
        }
        if (st == MZ_STREAM_END) break;
        if (st == MZ_OK) {
            if (made == 0 && eof && s.avail_in == 0) { rc = -1; break; }
            continue;
        }
        if (st == MZ_BUF_ERROR) {
            if (eof && s.avail_in == 0) { rc = -1; break; }
            continue;
        }
        rc = -1;
        break;
    }
    mz_inflateEnd(&s);
    if (rc != 0) {
        unzip_err("deflate stream is invalid");
        return -1;
    }
    if (crc != want_crc || total != want_usize) {
        unzip_err("CRC/size mismatch");
        return -1;
    }
    return 0;
}

static int copy_stored(int fd, uint32_t csize, int out, uint32_t want_crc,
                       uint32_t want_usize) {
    if (csize != want_usize) { unzip_err("stored-size mismatch"); return -1; }
    unsigned char buf[4096];
    uint32_t left = csize;
    uint32_t crc = 0;
    while (left > 0) {
        uint32_t take = left > sizeof(buf) ? (uint32_t)sizeof(buf) : left;
        if (read_exact(fd, buf, take) != 0) return -1;
        crc = (uint32_t)mz_crc32(crc, buf, take);
        if (u_write_all(out, buf, take) != 0) return -1;
        left -= take;
    }
    if (crc != want_crc) { unzip_err("stored CRC mismatch"); return -1; }
    return 0;
}

static int find_eocd(int fd, long* fsize_out, uint32_t* entries_out,
                     uint32_t* cd_size_out, uint32_t* cd_off_out) {
    long size = sys_lseek(fd, 0, SEEK_END);
    if (size < 22) return -1;
    uint32_t tail = size < 65557 ? (uint32_t)size : 65557;
    unsigned char* buf = (unsigned char*)malloc(tail);
    if (!buf) return -1;
    if (sys_lseek(fd, size - (long)tail, SEEK_SET) < 0 ||
        read_exact(fd, buf, tail) != 0) { free(buf); return -1; }
    int found = -1;
    for (int i = (int)tail - 22; i >= 0; i--) {
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
            uint32_t comment = get16(buf + i + 20);
            if ((uint32_t)i + 22 + comment <= tail) { found = i; break; }
        }
    }
    if (found < 0) { free(buf); return -1; }
    uint32_t entries = get16(buf + found + 10);
    *fsize_out = size;
    *entries_out = entries;
    *cd_size_out = get32(buf + found + 12);
    *cd_off_out = get32(buf + found + 16);
    free(buf);
    return 0;
}

static int list_or_extract(int fd, int list, const char* destdir) {
    long fsize = 0;
    uint32_t entries = 0, cd_size = 0, cd_off = 0;
    if (find_eocd(fd, &fsize, &entries, &cd_size, &cd_off) != 0) {
        unzip_err("cannot find ZIP end-of-central-directory");
        return -1;
    }
    (void)cd_size;
    if (entries == 0xffff || cd_off == 0xffffffffu) {
        unzip_err("ZIP64 archives are not supported");
        return -1;
    }
    if (!list && destdir) {
        if (mkdir_p(destdir) != 0) { unzip_err_path("cannot create directory", destdir); return -1; }
        if (sys_chdir(destdir) != 0) { unzip_err_path("cannot chdir", destdir); return -1; }
    }
    if (sys_lseek(fd, cd_off, SEEK_SET) < 0) { unzip_err("bad central directory offset"); return -1; }
    int rc = 0;
    for (uint32_t idx = 0; idx < entries; idx++) {
        unsigned char h[46];
        long hpos = sys_lseek(fd, 0, SEEK_CUR);
        if (hpos < 0 || read_exact(fd, h, sizeof(h)) != 0) { unzip_err("truncated central directory"); rc = -1; break; }
        if (get32(h) != 0x02014b50u) { unzip_err("bad central directory signature"); rc = -1; break; }
        uint16_t flags = get16(h + 8);
        uint16_t method = get16(h + 10);
        uint32_t want_crc = get32(h + 16);
        uint32_t csize = get32(h + 20);
        uint32_t usize = get32(h + 24);
        uint16_t nlen = get16(h + 28);
        uint16_t elen = get16(h + 30);
        uint16_t clen = get16(h + 32);
        uint32_t loff = get32(h + 42);
        long next_cd = hpos + 46 + nlen + elen + clen;
        if (nlen == 0 || nlen >= ZIP_MAX_PATH) {
            unzip_err("entry name too long"); rc = -1; break;
        }
        char name[ZIP_MAX_PATH];
        if (read_exact(fd, name, nlen) != 0) { unzip_err("truncated entry name"); rc = -1; break; }
        name[nlen] = 0;
        if (sys_lseek(fd, next_cd, SEEK_SET) < 0) { unzip_err("seek failed"); rc = -1; break; }
        int is_dir = 0;
        size_t nl = strlen(name);
        if (nl > 0 && name[nl - 1] == '/') is_dir = 1;
        if (list) {
            printf("%u %u %s\n", usize, csize, name);
            continue;
        }
        if (flags & 0x0001) {
            unzip_err_path("encrypted entry skipped", name);
            rc = -1;
            continue;
        }
        if (method != 0 && method != 8) {
            unzip_err_path("unsupported compression method", name);
            rc = -1;
            continue;
        }
        if (sys_lseek(fd, (long)loff, SEEK_SET) < 0) { unzip_err("bad local header offset"); rc = -1; break; }
        unsigned char lh[30];
        if (read_exact(fd, lh, sizeof(lh)) != 0 || get32(lh) != 0x04034b50u) {
            unzip_err_path("bad local header", name); rc = -1; break;
        }
        uint16_t lnlen = get16(lh + 26);
        uint16_t lelen = get16(lh + 28);
        long data_pos = (long)loff + 30 + lnlen + lelen;
        if (sys_lseek(fd, data_pos, SEEK_SET) < 0) { unzip_err("seek to data failed"); rc = -1; break; }
        char safe[ZIP_MAX_PATH];
        int sn = safe_name(name, safe, sizeof(safe));
        if (sn != 0) { unzip_err_path("unsafe entry name", name); rc = -1; break; }
        if (is_dir) {
            if (safe[0] && mkdir_p(safe) != 0) { unzip_err_path("mkdir failed", safe); rc = -1; break; }
            if (sys_lseek(fd, next_cd, SEEK_SET) < 0) { unzip_err("seek failed"); rc = -1; break; }
            continue;
        }
        if (!safe[0]) { unzip_err_path("invalid entry name", name); rc = -1; break; }
        if (ensure_parent(safe) != 0) { unzip_err_path("mkdir failed for", safe); rc = -1; break; }
        int out = (int)sys_open(safe, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) { unzip_err_path("cannot create", safe); rc = -1; break; }
        int er = (method == 0)
            ? copy_stored(fd, csize, out, want_crc, usize)
            : inflate_to(fd, csize, out, want_crc, usize);
        sys_close(out);
        if (er != 0) {
            unzip_err_path("extract failed", safe);
            sys_unlink(safe);
            rc = -1;
            break;
        }
        if (sys_lseek(fd, next_cd, SEEK_SET) < 0) { unzip_err("seek failed"); rc = -1; break; }
    }
    return rc;
}

int main(int argc, char** argv) {
    int list = 0;
    const char* archive = 0;
    const char* destdir = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1]) {
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'l') list = 1;
                else if (*p == 'd') {
                    if (p[1]) { destdir = p + 1; }
                    else if (i + 1 < argc) { destdir = argv[++i]; }
                    else { unzip_err("-d needs a directory"); return 1; }
                    break;
                } else if (*p == 'h') {
                    printf("usage: unzip [-l] [-d dir] archive.zip\n");
                    return 0;
                } else { unzip_err("invalid option"); return 1; }
            }
        } else if (!archive) {
            archive = a;
        } else {
            unzip_err("too many arguments");
            return 1;
        }
    }
    if (!archive) {
        printf("usage: unzip [-l] [-d dir] archive.zip\n");
        return 1;
    }
    int fd = (int)sys_open(archive, O_RDONLY, 0);
    if (fd < 0) { unzip_err_path("cannot open", archive); return 1; }
    int rc = list_or_extract(fd, list, destdir);
    sys_close(fd);
    return rc == 0 ? 0 : 1;
}
