#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        printf("usage: dirname path\n");
        return 1;
    }
    const char* s = argv[1];
    size_t len = strlen(s);
    while (len > 1 && s[len - 1] == '/') len--;
    size_t slash = len;
    while (slash > 0 && s[slash - 1] != '/') slash--;
    if (slash == 0) {
        putchar('.'); putchar('\n');
        return 0;
    }
    size_t end = slash - 1;
    while (end > 0 && s[end - 1] == '/') end--;
    if (end == 0) {
        putchar('/'); putchar('\n');
        return 0;
    }
    u_write_all(1, s, end);
    putchar('\n');
    return 0;
}
