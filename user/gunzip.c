/* gunzip: decompress a gzip member using miniz raw INFLATE. */
#include "lib/util.h"
#include "lib/miniz/miniz_port.h"

static void gu_err(const char* msg) {
    sys_write(2, "gunzip: ", 8);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static int read_exact(int fd, unsigned char* buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        long r = sys_read(fd, buf + got, n - got);
        if (r < 0) return -1;
        if (r == 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int read_byte(int fd, int* out) {
    unsigned char c;
    if (read_exact(fd, &c, 1) != 0) return -1;
    *out = c;
    return 0;
}

static uint32_t get_le32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int ends_with_gz(const char* s) {
    size_t n = strlen(s);
    return n > 3 && s[n - 3] == '.' && s[n - 2] == 'g' && s[n - 1] == 'z';
}

static int skip_header(int in) {
    unsigned char hdr[10];
    if (read_exact(in, hdr, sizeof(hdr)) != 0) return -1;
    if (hdr[0] != 0x1f || hdr[1] != 0x8b || hdr[2] != 8) return -1;
    unsigned char flg = hdr[3];
    if (flg & 0xe0) return -1;
    if (flg & 0x04) {
        unsigned char x[2];
        if (read_exact(in, x, 2) != 0) return -1;
        unsigned int n = (unsigned int)x[0] | ((unsigned int)x[1] << 8);
        while (n--) { int c; if (read_byte(in, &c) != 0) return -1; }
    }
    if (flg & 0x08) {
        int c;
        do { if (read_byte(in, &c) != 0) return -1; } while (c != 0);
    }
    if (flg & 0x10) {
        int c;
        do { if (read_byte(in, &c) != 0) return -1; } while (c != 0);
    }
    if (flg & 0x02) {
        unsigned char h[2];
        if (read_exact(in, h, 2) != 0) return -1;
    }
    return 0;
}

static int gz_decompress(int in, int out) {
    if (skip_header(in) != 0) {
        gu_err("not a valid gzip stream");
        return -1;
    }
    mz_stream s;
    memset(&s, 0, sizeof(s));
    if (mz_inflateInit2(&s, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
        gu_err("decompression init failed (out of memory?)");
        return -1;
    }
    unsigned char ibuf[4096], obuf[4096];
    uint32_t crc = 0, total = 0;
    int eof = 0, rc = 0;
    for (;;) {
        if (s.avail_in == 0 && !eof) {
            long n = sys_read(in, ibuf, sizeof(ibuf));
            if (n < 0) { rc = -1; break; }
            if (n == 0) eof = 1;
            else { s.next_in = ibuf; s.avail_in = (unsigned int)n; }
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
    int trailer_bad = 0;
    if (rc == 0) {
        unsigned char tr[8];
        unsigned int have = 0;
        if (s.avail_in > 0) {
            unsigned int take = s.avail_in < 8 ? s.avail_in : 8;
            memcpy(tr, s.next_in, take);
            have = take;
        }
        while (have < 8) {
            long n = sys_read(in, tr + have, 8 - have);
            if (n <= 0) { rc = -1; break; }
            have += (unsigned int)n;
        }
        if (rc == 0) {
            if (get_le32(tr) != crc || get_le32(tr + 4) != total) {
                gu_err("CRC/length check failed");
                trailer_bad = 1;
                rc = -1;
            }
        }
    }
    mz_inflateEnd(&s);
    if (rc != 0 && !trailer_bad) gu_err("decompression failed");
    return rc;
}

static int process_one(const char* in_path, int to_stdout, int keep) {
    int in = u_open_input(in_path);
    if (in < 0) {
        char b[300];
        snprintf(b, sizeof(b), "gunzip: cannot open %s", in_path ? in_path : "-");
        gu_err(b);
        return 1;
    }
    int out = 1;
    char out_path[320];
    int file_mode = (in_path && !u_is_dash(in_path) && !to_stdout);
    if (file_mode) {
        if (!ends_with_gz(in_path)) {
            gu_err("unknown suffix (expected .gz)");
            if (in > 0) sys_close(in);
            return 1;
        }
        size_t n = strlen(in_path);
        if (n - 3 >= sizeof(out_path)) {
            gu_err("path too long");
            if (in > 0) sys_close(in);
            return 1;
        }
        memcpy(out_path, in_path, n - 3);
        out_path[n - 3] = 0;
        out = (int)sys_open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) {
            char b[360];
            snprintf(b, sizeof(b), "gunzip: cannot create %s", out_path);
            gu_err(b);
            if (in > 0) sys_close(in);
            return 1;
        }
    }
    int rc = gz_decompress(in, out);
    if (in > 0) sys_close(in);
    if (file_mode) sys_close(out);
    if (rc != 0) {
        if (file_mode) sys_unlink(out_path);
        return 1;
    }
    if (file_mode && !keep) sys_unlink(in_path);
    return 0;
}

int main(int argc, char** argv) {
    int to_stdout = 0, keep = 0;
    const char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] == '-' && a[1] == '-' && a[2] == 0) {
            if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) files[nfiles++] = a;
            continue;
        }
        if (a[0] == '-' && a[1]) {
            for (const char* p = a + 1; *p; p++) {
                if (*p == 'c') to_stdout = 1;
                else if (*p == 'k') keep = 1;
                else if (*p == 'h') {
                    printf("usage: gunzip [-c] [-k] [file.gz...]\n");
                    return 0;
                } else { gu_err("invalid option"); return 1; }
            }
        } else if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) {
            files[nfiles++] = a;
        }
    }
    if (nfiles == 0) return process_one(0, 1, keep);
    int rc = 0;
    for (int i = 0; i < nfiles; i++) {
        if (process_one(files[i], to_stdout, keep) != 0) rc = 1;
    }
    return rc;
}
