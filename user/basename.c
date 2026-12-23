#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        printf("usage: basename path\n");
        return 1;
    }
    const char* s = argv[1];
    size_t len = strlen(s);
    while (len > 1 && s[len - 1] == '/') len--;
    if (len == 1 && s[0] == '/') { putchar('/'); putchar('\n'); return 0; }
    size_t start = 0;
    for (size_t i = 0; i < len; i++) if (s[i] == '/') start = i + 1;
    u_write_all(1, s + start, len - start);
    putchar('\n');
    return 0;
}
