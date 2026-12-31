// systemctl: userland wrapper over the kernel service manager (sys_kcmd).
#include "lib/libk.h"

int main(int argc, char** argv) {
    char line[512];
    int p = 0;
    for (int i = 0; i < argc && p < (int)sizeof(line) - 2; i++) {
        if (i) line[p++] = ' ';
        for (const char* s = argv[i]; *s && p < (int)sizeof(line) - 1; s++)
            line[p++] = *s;
    }
    line[p] = 0;
    static char out[4096];
    long n = sys_kcmd(line, out, sizeof(out));
    if (n < 0) {
        printf("systemctl: service manager unavailable\n");
        return 1;
    }
    if (n > 0) sys_write(1, out, (unsigned long)n);
    return 0;
}
