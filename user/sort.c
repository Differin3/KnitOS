#include "lib/util.h"

#define SORT_MAX 200000
#define SORT_LINES 4096

static int read_inputs(char** argv, int nfiles, char** out, size_t* outlen) {
    char* data = (char*)malloc(1);
    if (!data) return -1;
    size_t len = 0, cap = 1;
    data[0] = 0;
    for (int f = (nfiles ? 0 : -1); f < nfiles; f++) {
        const char* name = (f < 0) ? "-" : argv[f];
        int fd = u_open_input(name);
        if (fd < 0) {
            printf("sort: %s: cannot open\n", name);
            free(data);
            return -1;
        }
        char buf[4096];
        for (;;) {
            long r = sys_read(fd, buf, sizeof(buf));
            if (r < 0) {
                printf("sort: %s: read error\n", name);
                if (fd > 0) sys_close(fd);
                free(data);
                return -1;
            }
            if (r == 0) break;
            if (len + (size_t)r + 1 > cap) {
                size_t ncap = cap * 2;
                while (ncap < len + (size_t)r + 1) ncap *= 2;
                if (ncap > SORT_MAX + 1) ncap = SORT_MAX + 1;
                if (len + (size_t)r + 1 > SORT_MAX + 1) {
                    printf("sort: input too large\n");
                    if (fd > 0) sys_close(fd);
                    free(data);
                    return -1;
                }
                char* nd = (char*)realloc(data, ncap);
                if (!nd) {
                    if (fd > 0) sys_close(fd);
                    free(data);
                    return -1;
                }
                data = nd;
                cap = ncap;
            }
            memcpy(data + len, buf, (size_t)r);
            len += (size_t)r;
        }
        if (fd > 0) sys_close(fd);
    }
    data[len] = 0;
    *out = data;
    *outlen = len;
    return 0;
}

int main(int argc, char** argv) {
    int rev = 0, uniq = 0;
    char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r")) rev = 1;
        else if (!strcmp(argv[i], "-u")) uniq = 1;
        else if (!strcmp(argv[i], "-ru") || !strcmp(argv[i], "-ur")) { rev = 1; uniq = 1; }
        else if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) files[nfiles++] = argv[i];
    }
    char* data = 0;
    size_t len = 0;
    if (read_inputs(nfiles ? files : 0, nfiles, &data, &len) != 0) return 1;
    if (!nfiles) {
        /* read_inputs with nfiles=0 runs the stdin pass through f=-1 */
    }
    char* lines[SORT_LINES];
    int nl = 0;
    size_t pos = 0;
    while (pos < len && nl < SORT_LINES) {
        lines[nl++] = data + pos;
        while (pos < len && data[pos] != '\n') pos++;
        if (pos < len) { data[pos] = 0; pos++; }
    }
    for (int gap = nl / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < nl; i++) {
            char* v = lines[i];
            int j = i;
            while (j >= gap) {
                int c = strcmp(lines[j - gap], v);
                if ((!rev && c <= 0) || (rev && c >= 0)) break;
                lines[j] = lines[j - gap];
                j -= gap;
            }
            lines[j] = v;
        }
    }
    for (int i = 0; i < nl; i++) {
        if (uniq && i > 0 && !strcmp(lines[i], lines[i - 1])) continue;
        printf("%s\n", lines[i]);
    }
    free(data);
    return 0;
}
