#include "lib/util.h"

#define B64_MAX 200000

static const char B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int encode(const unsigned char* in, size_t n) {
    char out[80];
    int olen = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned int v = (unsigned int)in[i] << 16;
        if (i + 1 < n) v |= (unsigned int)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[olen++] = B64[(v >> 18) & 63];
        out[olen++] = B64[(v >> 12) & 63];
        out[olen++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
        out[olen++] = (i + 2 < n) ? B64[v & 63] : '=';
        if (olen == 76) { out[olen++] = '\n'; if (u_write_all(1, out, 77) != 0) return -1; olen = 0; }
    }
    if (olen) {
        out[olen++] = '\n';
        if (u_write_all(1, out, (size_t)olen) != 0) return -1;
    }
    return 0;
}

static int decode(const unsigned char* in, size_t n) {
    int v[4], q = 0;
    unsigned char ob[1024];
    int on = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = in[i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        int x = (c == '=') ? 64 : b64val((char)c);
        if (x < 0) { printf("base64: invalid character\n"); return -1; }
        v[q++] = x;
        if (q == 4) {
            unsigned int val = ((unsigned int)v[0] << 18) | ((unsigned int)v[1] << 12) |
                               ((unsigned int)(v[2] & 63) << 6) | (unsigned int)(v[3] & 63);
            ob[on++] = (unsigned char)((val >> 16) & 255);
            if (v[2] != 64) ob[on++] = (unsigned char)((val >> 8) & 255);
            if (v[3] != 64) ob[on++] = (unsigned char)(val & 255);
            q = 0;
            if (on >= 1000) { if (u_write_all(1, ob, (size_t)on) != 0) return -1; on = 0; }
        }
    }
    if (q && q != 4) { printf("base64: truncated input\n"); return -1; }
    if (on) { if (u_write_all(1, ob, (size_t)on) != 0) return -1; }
    return 0;
}

int main(int argc, char** argv) {
    int dec = 0;
    const char* file = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d")) dec = 1;
        else if (!file) file = argv[i];
        else { printf("usage: base64 [-d] [file]\n"); return 1; }
    }
    int fd = u_open_input(file);
    if (fd < 0) { printf("base64: %s: cannot open\n", file); return 1; }
    char* data = 0;
    size_t len = 0;
    if (u_read_all(fd, &data, B64_MAX, &len) != 0) {
        printf("base64: %s: file too large or read error\n", file ? file : "-");
        if (fd > 0) sys_close(fd);
        return 1;
    }
    if (fd > 0) sys_close(fd);
    int rc = dec ? decode((unsigned char*)data, len) : encode((unsigned char*)data, len);
    free(data);
    return rc == 0 ? 0 : 1;
}
