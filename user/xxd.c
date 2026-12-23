#include "lib/util.h"

int main(int argc, char** argv) {
    const char* file = 0;
    if (argc > 2) { printf("usage: xxd [file]\n"); return 1; }
    if (argc == 2) file = argv[1];
    int fd = u_open_input(file);
    if (fd < 0) {
        char b[300];
        snprintf(b, sizeof(b), "xxd: cannot open %s\n", file ? file : "-");
        sys_write(2, b, strlen(b));
        return 1;
    }
    static const char hex[] = "0123456789abcdef";
    unsigned char buf[16];
    unsigned long off = 0;
    for (;;) {
        size_t n = 0;
        while (n < sizeof(buf)) {
            long r = sys_read(fd, buf + n, sizeof(buf) - n);
            if (r < 0) { if (fd > 0) sys_close(fd); return 1; }
            if (r == 0) break;
            n += (size_t)r;
        }
        if (n == 0) break;
        char line[128];
        size_t p = 0;
        for (int shift = 28; shift >= 0; shift -= 4) line[p++] = hex[(off >> shift) & 15];
        line[p++] = ':';
        line[p++] = ' ';
        for (size_t i = 0; i < 16; i++) {
            if (i < n) {
                line[p++] = hex[buf[i] >> 4];
                line[p++] = hex[buf[i] & 15];
            } else {
                line[p++] = ' ';
                line[p++] = ' ';
            }
            line[p++] = ' ';
        }
        line[p++] = ' ';
        for (size_t i = 0; i < 16; i++) {
            if (i < n) {
                unsigned char c = buf[i];
                line[p++] = (c >= 32 && c < 127) ? (char)c : '.';
            } else {
                line[p++] = ' ';
            }
        }
        line[p++] = '\n';
        u_write_all(1, line, p);
        off += n;
        if (n < sizeof(buf)) break;
    }
    if (fd > 0) sys_close(fd);
    return 0;
}
