/* gzip compressor: writes a gzip member using miniz raw DEFLATE.
   Use gunzip (or zcat) for decompression. */
#include "lib/util.h"
#include "lib/miniz/miniz_port.h"

static void gz_err(const char* msg) {
    sys_write(2, "gzip: ", 6);
    sys_write(2, msg, strlen(msg));
    sys_write(2, "\n", 1);
}

static void put_le32(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)((v >> 8) & 255);
    p[2] = (unsigned char)((v >> 16) & 255);
    p[3] = (unsigned char)((v >> 24) & 255);
}

static int ends_with_gz(const char* s) {
    size_t n = strlen(s);
    return n > 3 && s[n - 3] == '.' && s[n - 2] == 'g' && s[n - 1] == 'z';
}

static int gz_compress(int in, int out, int level) {
    static const unsigned char hdr[10] = {
        0x1f, 0x8b, 8, 0,     /* ID1 ID2 CM FLG */
        0, 0, 0, 0,           /* MTIME */
        0, 3                  /* XFL, OS=Unix */
    };
    if (u_write_all(out, hdr, sizeof(hdr)) != 0) return -1;

    mz_stream s;
    memset(&s, 0, sizeof(s));
    if (mz_deflateInit2(&s, level, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS,
                        9, MZ_DEFAULT_STRATEGY) != MZ_OK) {
        gz_err("compression init failed (out of memory?)");
        return -1;
    }
    unsigned char ibuf[4096], obuf[4096];
    uint32_t crc = 0, total = 0;
    int rc = 0;
    for (;;) {
        long n = sys_read(in, ibuf, sizeof(ibuf));
        if (n < 0) { rc = -1; break; }
        if (n == 0) break;
        crc = (uint32_t)mz_crc32(crc, ibuf, (size_t)n);
        total += (uint32_t)n;
        s.next_in = ibuf;
        s.avail_in = (unsigned int)n;
        while (s.avail_in > 0) {
            s.next_out = obuf;
            s.avail_out = sizeof(obuf);
            int r = mz_deflate(&s, MZ_NO_FLUSH);
            size_t made = sizeof(obuf) - s.avail_out;
            if (made && u_write_all(out, obuf, made) != 0) { rc = -1; break; }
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
            if (made && u_write_all(out, obuf, made) != 0) { rc = -1; break; }
            if (r == MZ_STREAM_END) break;
            if (r != MZ_OK && r != MZ_BUF_ERROR) { rc = -1; break; }
            if (made == 0) { rc = -1; break; }
        }
    }
    mz_deflateEnd(&s);
    if (rc != 0) { gz_err("compression failed"); return -1; }
    unsigned char tr[8];
    put_le32(tr, crc);
    put_le32(tr + 4, total);
    if (u_write_all(out, tr, sizeof(tr)) != 0) return -1;
    return 0;
}

static int process_one(const char* in_path, int to_stdout, int keep, int level) {
    int in = u_open_input(in_path);
    if (in < 0) {
        char b[300];
        snprintf(b, sizeof(b), "gzip: cannot open %s", in_path ? in_path : "-");
        gz_err(b);
        return 1;
    }
    int out = 1;
    char out_path[320];
    int file_mode = (in_path && !u_is_dash(in_path) && !to_stdout);
    if (file_mode) {
        if (ends_with_gz(in_path)) {
            gz_err("already has .gz suffix");
            if (in > 0) sys_close(in);
            return 1;
        }
        size_t n = strlen(in_path);
        if (n + 4 > sizeof(out_path)) {
            gz_err("path too long");
            if (in > 0) sys_close(in);
            return 1;
        }
        memcpy(out_path, in_path, n);
        memcpy(out_path + n, ".gz", 4);
        out = (int)sys_open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) {
            char b[360];
            snprintf(b, sizeof(b), "gzip: cannot create %s", out_path);
            gz_err(b);
            if (in > 0) sys_close(in);
            return 1;
        }
    }
    int rc = gz_compress(in, out, level);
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
    int to_stdout = 0, keep = 0, level = 6;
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
                    printf("usage: gzip [-c] [-k] [-1..-9] [file...]\n");
                    return 0;
                } else if (*p >= '1' && *p <= '9') level = *p - '0';
                else { gz_err("invalid option (use gunzip for decompression)"); return 1; }
            }
        } else if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) {
            files[nfiles++] = a;
        }
    }
    if (nfiles == 0) return process_one(0, 1, keep, level);
    if (to_stdout && nfiles != 1) {
        gz_err("-c supports only one file argument");
        return 1;
    }
    int rc = 0;
    for (int i = 0; i < nfiles; i++) {
        if (process_one(files[i], to_stdout, keep, level) != 0) rc = 1;
    }
    return rc;
}
