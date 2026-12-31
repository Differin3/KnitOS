// sshkey: upravlenie authorized_keys (root).
#include "lib/libk.h"

/* ---------------- sshkey: управление authorized_keys ---------------- */
static long sh_read_file(const char* path, char* buf, int cap) {
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) return -1;
    long total = 0;
    while (total < cap) {
        long n = sys_read(fd, buf + total, (unsigned long)(cap - total));
        if (n <= 0) break;
        total += n;
    }
    sys_close(fd);
    return total;
}

static int sh_write_file(const char* path, const char* buf, int n) {
    int fd = (int)sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int off = 0;
    while (off < n) {
        long w = sys_write(fd, buf + off, (unsigned long)(n - off));
        if (w <= 0) { sys_close(fd); return -1; }
        off += (int)w;
    }
    sys_close(fd);
    return 0;
}

static int sh_user_home(const char* name, char* out, int cap) {
    int fd = (int)sys_open("/etc/passwd", O_RDONLY, 0);
    if (fd < 0) return -1;
    static char pbuf[2048];
    long n = sys_read(fd, pbuf, sizeof(pbuf) - 1);
    sys_close(fd);
    if (n <= 0) return -1;
    pbuf[n] = 0;
    char* p = pbuf;
    while (*p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') { *p = 0; p++; }
        if (!line[0]) continue;
        char* f[8]; int nf = 0; char* q = line;
        while (nf < 8) {
            f[nf++] = q;
            char* c = strchr(q, ':');
            if (!c) break;
            *c = 0;
            q = c + 1;
        }
        if (nf < 4 || strcmp(f[0], name) != 0) continue;
        const char* home = "/";
        if (nf >= 7) home = f[5];
        else if (nf == 6) home = f[4];
        strncpy(out, home, (size_t)cap - 1);
        out[cap - 1] = 0;
        return 0;
    }
    return -1;
}

static void sshkey_usage(void) {
    printf("sshkey (root):\n");
    printf("  sshkey add <user> <base64-key> [comment]\n");
    printf("  sshkey list <user>\n");
    printf("  sshkey remove <user> <base64-key>\n");
    printf("key: second field of `ssh-keygen -t ed25519` .pub file\n");
}

static void sshkey_cmd(int argc, char** argv) {
    if (sys_getuid() != 0) { printf("sshkey: permission denied\n"); return; }
    if (argc < 3) { sshkey_usage(); return; }
    const char* sub = argv[1];
    const char* user = argv[2];
    char home[128];
    if (sh_user_home(user, home, sizeof(home)) != 0) {
        printf("sshkey: unknown user %s\n", user);
        return;
    }
    char dir[200], path[240];
    snprintf(dir, sizeof(dir), "%s/.ssh", home);
    snprintf(path, sizeof(path), "%s/.ssh/authorized_keys", home);
    static char data[4096];
    static char out[4096];

    if (!strcmp(sub, "add")) {
        if (argc < 4) { sshkey_usage(); return; }
        const char* b64 = argv[3];
        size_t bl = strlen(b64);
        if (bl < 16 || bl > 200) { printf("sshkey: bad key blob\n"); return; }
        sys_mkdir(dir);
        long en = sh_read_file(path, data, sizeof(data) - 1);
        if (en < 0) en = 0;
        data[en] = 0;
        if (strstr(data, b64)) { printf("sshkey: already present\n"); return; }
        char line[512];
        int ln = snprintf(line, sizeof(line), "ssh-ed25519 %s", b64);
        for (int i = 4; i < argc; i++) {
            int add = snprintf(line + ln, sizeof(line) - (size_t)ln, " %s", argv[i]);
            if (add < 0 || ln + add >= (int)sizeof(line) - 2) break;
            ln += add;
        }
        if (ln >= (int)sizeof(line) - 1) { printf("sshkey: line too long\n"); return; }
        line[ln++] = '\n'; line[ln] = 0;
        /* Файл мог быть создан `write` без завершающего перевода строки —
           иначе новый ключ склеится с последней строкой. */
        if (en > 0 && data[en - 1] != '\n') {
            if (en + 1 >= (int)sizeof(data)) { printf("sshkey: file full\n"); return; }
            data[en++] = '\n';
        }
        if (en + ln >= (int)sizeof(data)) { printf("sshkey: file full\n"); return; }
        memcpy(data + en, line, (size_t)ln);
        if (sh_write_file(path, data, (int)(en + ln)) != 0) printf("sshkey: write failed\n");
        else printf("sshkey: added key for %s\n", user);
    } else if (!strcmp(sub, "list")) {
        long en = sh_read_file(path, data, sizeof(data) - 1);
        if (en < 0) en = 0;
        data[en] = 0;
        if (en == 0) printf("sshkey: no keys for %s\n", user);
        else sys_write(1, data, (unsigned long)en);
    } else if (!strcmp(sub, "remove")) {
        if (argc < 4) { sshkey_usage(); return; }
        const char* b64 = argv[3];
        long en = sh_read_file(path, data, sizeof(data) - 1);
        if (en <= 0) { printf("sshkey: no keys for %s\n", user); return; }
        data[en] = 0;
        int o = 0, removed = 0;
        char* p = data;
        while (*p) {
            char* line = p;
            while (*p && *p != '\n') p++;
            char* next = (*p == '\n') ? p + 1 : p;
            char saved = *p;
            *p = 0;
            if (strstr(line, b64)) {
                removed++;
            } else {
                int ll = (int)strlen(line);
                if (o + ll + 1 < (int)sizeof(out)) {
                    memcpy(out + o, line, (size_t)ll);
                    o += ll;
                    out[o++] = '\n';
                }
            }
            *p = saved;
            p = next;
        }
        if (removed == 0) { printf("sshkey: key not found for %s\n", user); return; }
        if (sh_write_file(path, out, o) != 0) printf("sshkey: write failed\n");
        else printf("sshkey: removed %d key(s) for %s\n", removed, user);
    } else {
        sshkey_usage();
    }
}


int main(int argc, char** argv) { sshkey_cmd(argc, argv); return 0; }
