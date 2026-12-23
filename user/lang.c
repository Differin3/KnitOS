#include "lib/util.h"

static int is_value(const char* s, const char* a, const char* b) {
    return strcmp(s, a) == 0 || strcmp(s, b) == 0;
}

int main(int argc, char** argv) {
    if (argc == 1) {
        char buf[32];
        int fd = (int)sys_open("/etc/locale", O_RDONLY, 0);
        long n = fd >= 0 ? sys_read(fd, buf, sizeof(buf) - 1) : -1;
        if (fd >= 0) sys_close(fd);
        if (n > 0) {
            buf[n] = 0;
            printf("locale: %s\n", buf);
        } else {
            printf("locale: en (default)\n");
        }
        return 0;
    }
    if (argc != 2 || !is_value(argv[1], "en", "ru")) {
        printf("usage: lang [en|ru]\n");
        return 1;
    }
    int fd = (int)sys_open("/etc/locale", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        printf("lang: cannot write /etc/locale (root required)\n");
        return 1;
    }
    int ok = sys_write(fd, argv[1], 2) == 2;
    sys_close(fd);
    if (!ok) {
        printf("lang: write failed\n");
        return 1;
    }
    printf("locale: %s\n", argv[1]);
    return 0;
}
