#include "lib/util.h"

#define UNIQ_MAX 200000

static void flush_line(const char* line, unsigned int count, int show_count) {
    if (show_count) printf("%u ", count);
    printf("%s\n", line);
}

int main(int argc, char** argv) {
    int show_count = 0;
    const char* file = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c")) show_count = 1;
        else if (!file) file = argv[i];
        else { printf("usage: uniq [-c] [file]\n"); return 1; }
    }
    int fd = u_open_input(file);
    if (fd < 0) {
        printf("uniq: %s: cannot open\n", file);
        return 1;
    }
    char* data = 0;
    size_t len = 0;
    if (u_read_all(fd, &data, UNIQ_MAX, &len) != 0) {
        printf("uniq: %s: file too large or read error\n", file ? file : "-");
        if (fd > 0) sys_close(fd);
        return 1;
    }
    if (fd > 0) sys_close(fd);
    char* prev = 0;
    unsigned int count = 0;
    size_t pos = 0;
    while (pos < len) {
        char* line = data + pos;
        while (pos < len && data[pos] != '\n') pos++;
        if (pos < len) { data[pos] = 0; pos++; }
        if (prev && !strcmp(prev, line)) {
            count++;
        } else {
            if (prev) flush_line(prev, count, show_count);
            prev = line;
            count = 1;
        }
    }
    if (prev) flush_line(prev, count, show_count);
    free(data);
    return 0;
}
