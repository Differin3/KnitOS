// M4: minimal user-space shell (fork/exec/wait/pipe over the syscall ABI).
#include "lib/libk.h"

#define LMAX 256
#define AMAX 24

static char g_line[LMAX];
static char g_cmdline[LMAX];
static char* g_argv[AMAX + 1];

static int read_line(char* buf, int cap) {
    int n = 0;
    while (n < cap - 1) {
        char c;
        long r = sys_read(0, &c, 1);
        if (r < 0) return -1;
        if (r == 0) { if (n == 0) return -2; break; }
        if (c == '\n') break;
        if (c == '\r') continue;
        buf[n++] = c;
    }
    buf[n] = 0;
    return n;
}

static int tokenize(char* s, char** argv, int max) {
    int n = 0;
    while (*s && n < max) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        if (*s == '|') { argv[n++] = (char*)"|"; s++; continue; }
        if (*s == '<') { argv[n++] = (char*)"<"; s++; continue; }
        if (*s == '>') {
            if (s[1] == '>') { argv[n++] = (char*)">>"; s += 2; }
            else { argv[n++] = (char*)">"; s++; }
            continue;
        }
        char* start = s;
        while (*s && *s != ' ' && *s != '\t' && *s != '|' && *s != '<' && *s != '>') s++;
        if (*s) {
            char op = *s;
            char next = (op == '>' && s[1] == '>') ? '>' : 0;
            *s = 0;
            if (n < max) argv[n++] = start;
            if (op == '|' && n < max) { argv[n++] = (char*)"|"; s++; }
            else if (op == '<' && n < max) { argv[n++] = (char*)"<"; s++; }
            else if (op == '>' && n < max) {
                if (next) { argv[n++] = (char*)">>"; s += 2; }
                else { argv[n++] = (char*)">"; s++; }
            } else s++;
        } else if (n < max) {
            argv[n++] = start;
        }
    }
    argv[n] = 0;
    return n;
}

static void get_username(int uid, char* out, int cap);

static int find_external(const char* cmd, char* path, size_t cap) {
    if (strchr(cmd, '/')) {
        snprintf(path, cap, "%s", cmd);
        int fd = (int)sys_open(path, O_RDONLY, 0);
        if (fd < 0) return -1;
        sys_close(fd);
        return 0;
    }
    static const char* dirs[] = {"/tmp", "/bin", "/usr/bin", 0};
    for (int i = 0; dirs[i]; i++) {
        snprintf(path, cap, "%s/%s.elf", dirs[i], cmd);
        int fd = (int)sys_open(path, O_RDONLY, 0);
        if (fd >= 0) { sys_close(fd); return 0; }
        snprintf(path, cap, "%s/%s", dirs[i], cmd);
        fd = (int)sys_open(path, O_RDONLY, 0);
        if (fd >= 0) { sys_close(fd); return 0; }
    }
    return -1;
}

static void run_exec(char** argv) {
    char path[200];
    if (!argv || !argv[0] || find_external(argv[0], path, sizeof(path)) != 0) {
        printf("sh: %s: not found\n", (argv && argv[0]) ? argv[0] : "?");
        sys_exit(127);
    }
    sys_execve(path, argv, 0);
    printf("sh: %s: exec failed\n", argv[0]);
    sys_exit(126);
}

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

/* ---------------- ls / rmdir / grep ---------------- */
#define SH_LS_MAX 128
struct sh_ls_entry {
    char name[128];
    int is_dir;
};

static int sh_ls_cmp(const struct sh_ls_entry* a, const struct sh_ls_entry* b) {
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    return strcmp(a->name, b->name);
}
static void sh_ls_sort(struct sh_ls_entry* e, int n) {
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (sh_ls_cmp(&e[i], &e[j]) > 0) {
                struct sh_ls_entry tmp = e[i];
                e[i] = e[j];
                e[j] = tmp;
            }
        }
    }
}
static void sh_ls_join(const char* dir, const char* name, char* out, int cap) {
    int dl = (int)strlen(dir);
    if (dl > 0 && dir[dl - 1] == '/') snprintf(out, (size_t)cap, "%s%s", dir, name);
    else snprintf(out, (size_t)cap, "%s/%s", dir, name);
}
static void sh_ls_perms(const struct stat* st, char* out) {
    if (st->flags & FS_FLAG_DIRECTORY) out[0] = 'd';
    else if (st->flags & FS_FLAG_SYMLINK) out[0] = 'l';
    else out[0] = '-';
    static const char rwx[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++)
        out[1 + i] = (st->mode & (1u << (8 - i))) ? rwx[i] : '-';
    out[10] = 0;
}
static void sh_ls_long(const char* name, const struct stat* st) {
    char perm[11];
    sh_ls_perms(st, perm);
    printf("%s %u %u:%u %u %s\n", perm, st->nlink,
           (unsigned int)st->uid, (unsigned int)st->gid,
           (unsigned int)st->size, name);
}
static void sh_ls_dir(const char* path, int longfmt, int show_all) {
    int fd = (int)sys_open(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        printf("ls: cannot open directory '%s'\n", path);
        return;
    }
    static struct sh_ls_entry entries[SH_LS_MAX];
    int count = 0;
    char name[128];
    long n;
    while ((n = sys_getdents(fd, name, sizeof(name))) > 0) {
        if (!show_all && name[0] == '.') continue;
        if (count >= SH_LS_MAX) break;
        strncpy(entries[count].name, name, sizeof(entries[count].name) - 1);
        entries[count].name[sizeof(entries[count].name) - 1] = 0;
        char full[384];
        sh_ls_join(path, name, full, sizeof(full));
        struct stat st;
        entries[count].is_dir = (sys_stat(full, &st) == 0 &&
                                 (st.flags & FS_FLAG_DIRECTORY)) ? 1 : 0;
        count++;
    }
    sys_close(fd);
    sh_ls_sort(entries, count);
    for (int i = 0; i < count; i++) {
        if (!longfmt) {
            printf("%s%s\n", entries[i].name, entries[i].is_dir ? "/" : "");
        } else {
            char full[384];
            sh_ls_join(path, entries[i].name, full, sizeof(full));
            struct stat st;
            if (sys_stat(full, &st) == 0) sh_ls_long(entries[i].name, &st);
            else printf("%s\n", entries[i].name);
        }
    }
}
static void sh_ls_one(const char* path, int longfmt, int show_all) {
    struct stat st;
    if (sys_stat(path, &st) < 0) {
        printf("ls: cannot access '%s': No such file or directory\n", path);
        return;
    }
    if (st.flags & FS_FLAG_DIRECTORY) {
        sh_ls_dir(path, longfmt, show_all);
    } else if (longfmt) {
        sh_ls_long(path, &st);
    } else {
        printf("%s\n", path);
    }
}
static void sh_ls(char** argv) {
    int longfmt = 0, show_all = 0;
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; argv[i]; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            for (const char* p = argv[i] + 1; *p; p++) {
                if (*p == 'l') longfmt = 1;
                else if (*p == 'a') show_all = 1;
                else if (*p == '1') { /* one per line: always */ }
                else { printf("ls: invalid option -- '%c'\n", *p); return; }
            }
        } else if (npaths < (int)(sizeof(paths) / sizeof(paths[0]))) {
            paths[npaths++] = argv[i];
        }
    }
    if (npaths == 0) {
        char cwdbuf[160];
        if (sys_getcwd(cwdbuf, sizeof(cwdbuf)) < 0) strcpy(cwdbuf, "/");
        sh_ls_one(cwdbuf, longfmt, show_all);
        return;
    }
    if (npaths == 1) {
        sh_ls_one(paths[0], longfmt, show_all);
        return;
    }
    for (int i = 0; i < npaths; i++) {
        if (i > 0) putchar('\n');
        printf("%s:\n", paths[i]);
        sh_ls_one(paths[i], longfmt, show_all);
    }
}

static void sh_rmdir(char** argv) {
    if (!argv[1]) { printf("rmdir: usage: rmdir <dir>\n"); return; }
    if (sys_unlink(argv[1]) < 0) printf("rmdir: %s: failed (not empty or missing)\n", argv[1]);
}

static char sh_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}
static int sh_ci_contains(const char* hay, int hlen, const char* needle, int nlen, int icase) {
    if (nlen == 0) return 1;
    for (int i = 0; i + nlen <= hlen; i++) {
        int j = 0;
        for (; j < nlen; j++) {
            char a = hay[i + j], b = needle[j];
            if (icase) { a = sh_lower(a); b = sh_lower(b); }
            if (a != b) break;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static void sh_grep(char** argv) {
    int icase = 0, num = 0, invert = 0;
    int ai = 1;
    while (argv[ai] && argv[ai][0] == '-' && argv[ai][1]) {
        for (const char* p = argv[ai] + 1; *p; p++) {
            if (*p == 'i') icase = 1;
            else if (*p == 'n') num = 1;
            else if (*p == 'v') invert = 1;
        }
        ai++;
    }
    const char* pat = argv[ai];
    if (!pat) {
        printf("grep: usage: grep [-i] [-n] [-v] <pattern> <file>...\n");
        return;
    }
    int file_count = 0;
    for (int k = ai + 1; argv[k]; k++) file_count++;
    if (file_count == 0) {
        printf("grep: no input files\n");
        return;
    }
    int patlen = (int)strlen(pat);
    static char buf[32768];
    for (int k = ai + 1; argv[k]; k++) {
        int fd = (int)sys_open(argv[k], O_RDONLY, 0);
        if (fd < 0) { printf("grep: %s: no such file\n", argv[k]); continue; }
        long total = 0;
        while (total < (long)sizeof(buf) - 1) {
            long n = sys_read(fd, buf + total, (unsigned long)(sizeof(buf) - 1 - (size_t)total));
            if (n <= 0) break;
            total += n;
        }
        sys_close(fd);
        buf[total] = 0;
        long pos = 0;
        int lineno = 1;
        while (pos < total) {
            long ls = pos;
            while (pos < total && buf[pos] != '\n') pos++;
            long le = pos;
            if (pos < total) pos++;
            int match = sh_ci_contains(buf + ls, (int)(le - ls), pat, patlen, icase);
            if (invert) match = !match;
            if (match) {
                if (file_count > 1) printf("%s:", argv[k]);
                if (num) printf("%d:", lineno);
                sys_write(1, buf + ls, (unsigned long)(le - ls));
                putchar('\n');
            }
            lineno++;
        }
    }
}

/* Runtime language choice: /etc/locale contains "en" or "ru". It is read on
   each help request so `lang ru` applies to already running shells too. */
static int sh_locale_ru(void) {
    char b[8];
    int fd = (int)sys_open("/etc/locale", O_RDONLY, 0);
    if (fd < 0) return 0;
    long n = sys_read(fd, b, sizeof(b) - 1);
    sys_close(fd);
    return n >= 2 && b[0] == 'r' && b[1] == 'u';
}

static void sh_print_help(void) {
    int ru = sh_locale_ru();
    if (ru) {
        printf("Оболочка пользователя KnitOS\n");
        printf("  builtins: cd pwd ls [-l] [-a] [path...] cat touch rm rmdir\n");
        printf("            grep [-i] [-n] [-v] <pattern> <file>...\n");
        printf("            echo id whoami exit help [?] sshkey (root: add|list|remove)\n");
        printf("  apps:     hello demo3 argtest ptytest launcher httpd sh ksshd sshd ftop nano sftp-server lang\n");
        printf("  coreutils: mkdir cp mv stat chmod chown head tail wc sort uniq tee base64 sha256sum\n");
        printf("  tools:    find ln readlink cut tr xxd seq basename dirname tar gzip gunzip zcat zip unzip\n");
        printf("  shell:    конвейер |, перенаправление < > >>; поиск ELF в /tmp /bin /usr/bin\n");
        printf("  nano <file>   редактор (^O/^S сохранить, ^X выход, стрелки, Home/End)\n");
        printf("  ftop [N]      монитор ресурсов\n");
        printf("  остальные команды (find ps df ping ...) выполняет консоль ядра\n");
        printf("  оболочка работает с вашим uid. Полный список:\n\n");
    } else {
        printf("KnitOS user shell\n");
        printf("  builtins: cd pwd ls [-l] [-a] [path...] cat touch rm rmdir\n");
        printf("            grep [-i] [-n] [-v] <pattern> <file>...\n");
        printf("            echo id whoami exit help [?] sshkey (root: add|list|remove)\n");
        printf("  apps:     hello demo3 argtest ptytest launcher httpd sh ksshd sshd ftop nano sftp-server lang\n");
        printf("  coreutils: mkdir cp mv stat chmod chown head tail wc sort uniq tee base64 sha256sum\n");
        printf("  tools:    find ln readlink cut tr xxd seq basename dirname tar gzip gunzip zcat zip unzip\n");
        printf("  shell:    pipeline |, redirection < > >>; binaries searched in /tmp /bin /usr/bin\n");
        printf("  nano <file>   editor (^O/^S save, ^X exit, arrows, Home/End)\n");
        printf("  ftop [N]      resource monitor\n");
        printf("  other commands (find ps df ping ...) run through the kernel console\n");
        printf("  shell with your uid. Full list:\n\n");
    }
    static char hbuf[4096];
    long n = sys_kcmd("help", hbuf, sizeof(hbuf));
    if (n > 0) sys_write(1, hbuf, (unsigned long)n);
    else printf(ru ? "  (справка ядра недоступна)\n" : "  (kernel help unavailable)\n");
}

static void run_builtin(char** argv, int* handled) {
    *handled = 1;
    if (!strcmp(argv[0], "exit")) {
        sys_exit(0);
    } else if (!strcmp(argv[0], "cd")) {
        const char* d = argv[1] ? argv[1] : (sys_getuid() == 0 ? "/root" : "/");
        if (sys_chdir(d) < 0) printf("sh: cd: %s: no such dir\n", d);
    } else if (!strcmp(argv[0], "pwd")) {
        char cwd[160];
        if (sys_getcwd(cwd, sizeof(cwd)) >= 0) printf("%s\n", cwd);
    } else if (!strcmp(argv[0], "echo")) {
        for (int i = 1; argv[i]; i++) {
            if (i > 1) putchar(' ');
            printf("%s", argv[i]);
        }
        putchar('\n');
    } else if (!strcmp(argv[0], "id")) {
        char u[32];
        get_username((int)sys_getuid(), u, sizeof(u));
        printf("uid=%d(%s) gid=%d\n", (int)sys_getuid(), u, (int)sys_getgid());
    } else if (!strcmp(argv[0], "whoami")) {
        char u[32];
        get_username((int)sys_getuid(), u, sizeof(u));
        printf("%s\n", u);
    } else if (!strcmp(argv[0], "ls")) {
        sh_ls(argv);
    } else if (!strcmp(argv[0], "rmdir")) {
        sh_rmdir(argv);
    } else if (!strcmp(argv[0], "grep")) {
        sh_grep(argv);
    } else if (!strcmp(argv[0], "cat")) {
        if (!argv[1]) {
            /* Без аргумента читаем stdin (как в Linux). */
            char buf[512];
            long n;
            while ((n = sys_read(0, buf, sizeof(buf))) > 0)
                sys_write(1, buf, (unsigned long)n);
            return;
        }
        int fd = (int)sys_open(argv[1], O_RDONLY, 0);
        if (fd < 0) { printf("cat: %s: no such file\n", argv[1]); return; }
        char buf[512];
        long n;
        while ((n = sys_read(fd, buf, sizeof(buf))) > 0) sys_write(1, buf, (unsigned long)n);
        sys_close(fd);
    } else if (!strcmp(argv[0], "touch")) {
        if (!argv[1]) { printf("touch: usage: touch <file>\n"); return; }
        int fd = (int)sys_open(argv[1], O_CREAT | O_WRONLY, 0);
        if (fd < 0) printf("touch: %s: failed\n", argv[1]);
        else sys_close(fd);
    } else if (!strcmp(argv[0], "rm")) {
        if (!argv[1]) { printf("rm: usage: rm <file>\n"); return; }
        if (sys_unlink(argv[1]) < 0) printf("rm: %s: failed\n", argv[1]);
    } else if (!strcmp(argv[0], "sshkey")) {
        int argc = 0;
        while (argv[argc]) argc++;
        sshkey_cmd(argc, argv);
    } else if (!strcmp(argv[0], "help") || !strcmp(argv[0], "?")) {
        sh_print_help();
    } else {
        *handled = 0;
    }
}

static int count_args(char** av) {
    int n = 0;
    while (av[n]) n++;
    return n;
}

struct redir {
    const char* in;
    const char* out;
    int append;
};

/* Remove <, >, >> path tokens from av[]. */
static int parse_redirs(char** av, struct redir* r) {
    int n = count_args(av);
    int keep = 0;
    for (int i = 0; i < n; i++) {
        int op = 0;
        if (!strcmp(av[i], "<")) op = 1;
        else if (!strcmp(av[i], ">")) op = 2;
        else if (!strcmp(av[i], ">>")) op = 3;
        if (!op) { av[keep++] = av[i]; continue; }
        if (i + 1 >= n) {
            printf("sh: redirection: missing filename\n");
            av[keep] = 0;
            return -1;
        }
        const char* f = av[++i];
        if (op == 1) r->in = f;
        else { r->out = f; r->append = (op == 3); }
    }
    av[keep] = 0;
    return 0;
}

/* Runs in a forked child: closing 0/1 makes open() return these exact fds. */
static int apply_child_redirs(const struct redir* r) {
    if (r->in) {
        sys_close(0);
        int fd = (int)sys_open(r->in, O_RDONLY, 0);
        if (fd != 0) {
            if (fd > 0) sys_close(fd);
            printf("sh: cannot open %s\n", r->in);
            return -1;
        }
    }
    if (r->out) {
        sys_close(1);
        int flags = O_WRONLY | O_CREAT | (r->append ? O_APPEND : O_TRUNC);
        int fd = (int)sys_open(r->out, flags, 0644);
        if (fd != 1) {
            if (fd > 1) sys_close(fd);
            printf("sh: cannot open %s\n", r->out);
            return -1;
        }
    }
    return 0;
}

static void build_kline(char** av, char* out, size_t cap) {
    size_t p = 0;
    for (int i = 0; av[i]; i++) {
        if (i && p + 1 < cap) out[p++] = ' ';
        for (const char* s = av[i]; *s && p + 1 < cap; s++) out[p++] = *s;
    }
    if (cap) out[p] = 0;
}

static void child_run(char** argv) {
    int handled = 0;
    run_builtin(argv, &handled);
    if (handled) sys_exit(0);
    /* Userland binaries take precedence over kernel console commands, so
       /tmp/mkdir.elf etc. can be used in pipelines and with redirection. */
    char path[200];
    if (argv[0] && find_external(argv[0], path, sizeof(path)) == 0) run_exec(argv);
    static char kout[4096];
    char kline[LMAX];
    build_kline(argv, kline, sizeof(kline));
    long n = sys_kcmd(kline, kout, sizeof(kout));
    if (n >= 0) {
        if (n > 0) sys_write(1, kout, (unsigned long)n);
        sys_exit(0);
    }
    run_exec(argv);
}

/* ---------------- редактор строки (raw PTY) ---------------- */

#define HIST_MAX 16

static char g_hist[HIST_MAX][LMAX];
static int  g_hist_count = 0;
static int  g_hist_pos = -1;

static void hist_add(const char* s) {
    if (!s[0]) return;
    if (g_hist_count > 0 && !strcmp(g_hist[g_hist_count - 1], s)) return;
    if (g_hist_count < HIST_MAX) {
        strcpy(g_hist[g_hist_count++], s);
    } else {
        for (int i = 1; i < HIST_MAX; i++) strcpy(g_hist[i - 1], g_hist[i]);
        strcpy(g_hist[HIST_MAX - 1], s);
    }
}

static void emit(const char* s) { sys_write(1, s, (unsigned long)strlen(s)); }

/* Имя пользователя по uid из /etc/passwd (как в Linux). */
static void get_username(int uid, char* out, int cap) {
    const char* def = (uid == 0) ? "root" : "user";
    int fd = (int)sys_open("/etc/passwd", O_RDONLY, 0);
    if (fd < 0) goto fallback;
    {
        static char pbuf[2048];
        long n = sys_read(fd, pbuf, sizeof(pbuf) - 1);
        sys_close(fd);
        if (n <= 0) goto fallback;
        pbuf[n] = 0;
        char* p = pbuf;
        while (*p) {
            char* line = p;
            while (*p && *p != '\n') p++;
            if (*p == '\n') { *p = 0; p++; }
            char* c1 = strchr(line, ':');
            if (!c1) continue;
            *c1 = 0;
            char* c2 = strchr(c1 + 1, ':');
            if (!c2) continue;
            int u = 0;
            for (char* q = c2 + 1; *q && *q != ':'; q++) u = u * 10 + (*q - '0');
            if (u == uid) {
                int i = 0;
                while (line[i] && i < cap - 1) { out[i] = line[i]; i++; }
                out[i] = 0;
                return;
            }
        }
    }
fallback:
    strncpy(out, def, cap - 1);
    out[cap - 1] = 0;
}

static void redraw(const char* prompt, const char* buf, int len, int pos) {
    emit("\r");
    emit(prompt);
    if (len > 0) sys_write(1, buf, (unsigned long)len);
    emit("\x1b[K");
    int back = len - pos;
    if (back > 0) {
        char esc[16];
        int k = 0;
        esc[k++] = 0x1b; esc[k++] = '[';
        int v = back, d[8], n = 0;
        while (v) { d[n++] = v % 10; v /= 10; }
        while (n) esc[k++] = (char)('0' + d[--n]);
        esc[k++] = 'D';
        esc[k] = 0;
        emit(esc);
    }
}

static const char* g_cmds[] = {
    "cd", "pwd", "ls", "cat", "touch", "rm", "rmdir", "grep", "echo", "id", "exit", "help",
    "uname", "uptime", "ps", "ifconfig", "df", "ping", "traceroute", "netstat",
    "ports", "date", "version", "whoami", "users", "groups", "find", "log",
    "arp", "route", "httpget", "dhcp", "dns",
    "hello", "demo3", "argtest", "ptytest", "launcher", "httpd", "sh", "ksshd", "sshd", "ftop", "nano",
    "sshkey",
    0
};

static void complete(char* buf, int* lenp, int* posp, int cap, const char* prompt) {
    int len = *lenp, pos = *posp;
    int start = pos;
    while (start > 0 && buf[start - 1] != ' ' && buf[start - 1] != '\t') start--;
    int wlen = pos - start;
    const char* word = buf + start;
    int first_cmd = (start == 0);

    static char matches[64][64];
    int nmatch = 0;
    if (first_cmd) {
        for (int i = 0; g_cmds[i] && nmatch < 64; i++) {
            if (wlen == 0 || strncmp(g_cmds[i], word, wlen) == 0) {
                strncpy(matches[nmatch], g_cmds[i], 63);
                matches[nmatch][63] = 0;
                nmatch++;
            }
        }
    }
    /* файлы текущего каталога */
    {
        char cwd[128];
        const char* d = ".";
        if (sys_getcwd(cwd, sizeof(cwd)) >= 0) d = cwd;
        int fd = (int)sys_open(d, O_RDONLY | O_DIRECTORY, 0);
        if (fd >= 0) {
            char name[64];
            long n;
            while ((n = sys_getdents(fd, name, sizeof(name))) > 0 && nmatch < 64) {
                if (wlen == 0 || strncmp(name, word, wlen) == 0) {
                    strncpy(matches[nmatch], name, 63);
                    matches[nmatch][63] = 0;
                    nmatch++;
                }
            }
            sys_close(fd);
        }
    }

    if (nmatch == 1) {
        const char* rest = matches[0] + wlen;
        int rl = (int)strlen(rest);
        if (len + rl < cap - 1) {
            for (int i = len; i >= pos; i--) buf[i + rl] = buf[i];
            for (int i = 0; i < rl; i++) buf[pos + i] = rest[i];
            len += rl; pos += rl;
            redraw(prompt, buf, len, pos);
        }
    } else if (nmatch > 1) {
        emit("\n");
        for (int i = 0; i < nmatch; i++) { emit(matches[i]); emit("  "); }
        emit("\n");
        redraw(prompt, buf, len, pos);
    }
    *lenp = len; *posp = pos;
}

static int read_line_edited(char* buf, int cap, const char* prompt) {
    int len = 0, pos = 0;
    g_hist_pos = -1;
    buf[0] = 0;
    emit(prompt);
    for (;;) {
        char c;
        long r = sys_read(0, &c, 1);
        if (r < 0) return -1;
        if (r == 0) { emit("\n"); return -2; }
        if (c == '\r' || c == '\n') { emit("\n"); buf[len] = 0; return len; }

        if (c == 0x7f || c == 0x08) {
            if (pos > 0) {
                for (int i = pos - 1; i < len - 1; i++) buf[i] = buf[i + 1];
                len--; pos--; buf[len] = 0;
                redraw(prompt, buf, len, pos);
            }
            continue;
        }
        if (c == 0x1b) {
            char a = 0, b = 0;
            if (sys_read(0, &a, 1) <= 0) continue;
            if (a == '[' || a == 'O') {
                if (sys_read(0, &b, 1) <= 0) continue;
                if (b == 'A') {
                    if (g_hist_count == 0) continue;
                    if (g_hist_pos < 0) g_hist_pos = g_hist_count;
                    if (g_hist_pos > 0) g_hist_pos--;
                    strcpy(buf, g_hist[g_hist_pos]);
                    len = pos = (int)strlen(buf);
                    redraw(prompt, buf, len, pos);
                } else if (b == 'B') {
                    if (g_hist_pos < 0) continue;
                    if (g_hist_pos < g_hist_count - 1) {
                        g_hist_pos++;
                        strcpy(buf, g_hist[g_hist_pos]);
                    } else {
                        g_hist_pos = -1; buf[0] = 0;
                    }
                    len = pos = (int)strlen(buf);
                    redraw(prompt, buf, len, pos);
                } else if (b == 'C') {
                    if (pos < len) { pos++; redraw(prompt, buf, len, pos); }
                } else if (b == 'D') {
                    if (pos > 0) { pos--; redraw(prompt, buf, len, pos); }
                } else if (b == 'H') {
                    pos = 0; redraw(prompt, buf, len, pos);
                } else if (b == 'F') {
                    pos = len; redraw(prompt, buf, len, pos);
                } else if (b == '3') {
                    char t; sys_read(0, &t, 1);   /* Delete: ESC [ 3 ~ */
                    if (pos < len) {
                        for (int i = pos; i < len - 1; i++) buf[i] = buf[i + 1];
                        len--; buf[len] = 0;
                        redraw(prompt, buf, len, pos);
                    }
                }
            }
            continue;
        }
        if (c == 0x03) { emit("^C\n"); len = pos = 0; buf[0] = 0; emit(prompt); continue; }
        if (c == 0x04) {
            if (len == 0) { emit("\n"); return -2; }
            if (pos < len) {
                for (int i = pos; i < len - 1; i++) buf[i] = buf[i + 1];
                len--; buf[len] = 0;
                redraw(prompt, buf, len, pos);
            }
            continue;
        }
        if (c == 0x01) { pos = 0; redraw(prompt, buf, len, pos); continue; }
        if (c == 0x05) { pos = len; redraw(prompt, buf, len, pos); continue; }
        if (c == 0x0b) { len = pos; buf[len] = 0; redraw(prompt, buf, len, pos); continue; }
        if (c == 0x15) { len = pos = 0; buf[0] = 0; redraw(prompt, buf, len, pos); continue; }
        if (c == '\t') { complete(buf, &len, &pos, cap, prompt); continue; }

        if ((unsigned char)c >= 0x20 && len < cap - 1) {
            for (int i = len; i > pos; i--) buf[i] = buf[i - 1];
            buf[pos] = c; len++; pos++;
            buf[len] = 0;
            if (pos == len) sys_write(1, &c, 1);
            else redraw(prompt, buf, len, pos);
        }
    }
}

static void run_line(char* line) {
    strcpy(g_cmdline, line);
    int na = tokenize(line, g_argv, AMAX);
    if (na == 0) return;

    int pipe_at = -1;
    for (int i = 0; i < na; i++) {
        if (!strcmp(g_argv[i], "|")) { pipe_at = i; break; }
    }
    if (pipe_at > 0 && pipe_at < na - 1) {
        g_argv[pipe_at] = 0;
        char** left = g_argv;
        char** right = &g_argv[pipe_at + 1];
        struct redir rl = {0, 0, 0};
        struct redir rr = {0, 0, 0};
        if (parse_redirs(left, &rl) != 0 || parse_redirs(right, &rr) != 0) return;
        if (count_args(left) == 0 || count_args(right) == 0) {
            printf("sh: empty command in pipeline\n");
            return;
        }
        int fds[2];
        if (sys_pipe(fds) < 0) { printf("sh: pipe failed\n"); return; }
        long p1 = sys_fork();
        if (p1 == 0) {
            sys_dup2(fds[1], 1);
            sys_close(fds[0]);
            sys_close(fds[1]);
            if (apply_child_redirs(&rl) != 0) sys_exit(1);
            child_run(left);
        }
        long p2 = sys_fork();
        if (p2 == 0) {
            sys_dup2(fds[0], 0);
            sys_close(fds[0]);
            sys_close(fds[1]);
            if (apply_child_redirs(&rr) != 0) sys_exit(1);
            child_run(right);
        }
        sys_close(fds[0]);
        sys_close(fds[1]);
        int st;
        if (p1 > 0) sys_waitpid((int)p1, &st);
        if (p2 > 0) sys_waitpid((int)p2, &st);
        return;
    }

    struct redir rd = {0, 0, 0};
    if (parse_redirs(g_argv, &rd) != 0) return;
    if (count_args(g_argv) == 0) {
        printf("sh: empty command\n");
        return;
    }
    if (rd.in || rd.out) {
        long pid = sys_fork();
        if (pid == 0) {
            if (apply_child_redirs(&rd) != 0) sys_exit(1);
            child_run(g_argv);
        }
        if (pid > 0) { int st; sys_waitpid((int)pid, &st); }
        else printf("sh: fork failed\n");
        return;
    }

    int handled = 0;
    run_builtin(g_argv, &handled);
    if (!handled) {
        /* Userland binaries first; kernel console commands are the fallback
           for names that have no /tmp, /bin or /usr/bin executable. */
        char path[200];
        if (find_external(g_argv[0], path, sizeof(path)) == 0) {
            long pid = sys_fork();
            if (pid == 0) run_exec(g_argv);
            if (pid > 0) { int st; sys_waitpid((int)pid, &st); }
            else printf("sh: fork failed\n");
            return;
        }
        static char kout[4096];
        long n = sys_kcmd(g_cmdline, kout, sizeof(kout));
        if (n >= 0) {
            if (n > 0) sys_write(1, kout, (unsigned long)n);
        } else {
            long pid = sys_fork();
            if (pid == 0) run_exec(g_argv);
            if (pid > 0) { int st; sys_waitpid((int)pid, &st); }
            else printf("sh: fork failed\n");
        }
    }
}

int main(int argc, char** argv) {
    /* Non-interactive: sh -c "command" (used by sshd for exec requests). */
    if (argc >= 3 && !strcmp(argv[1], "-c")) {
        char line[LMAX];
        strncpy(line, argv[2], LMAX - 1);
        line[LMAX - 1] = 0;
        run_line(line);
        return 0;
    }
    int tty = (sys_isatty(0) == 1);
    if (tty) sys_pty_raw(0, 1);
    for (;;) {
        char cwd[128];
        if (sys_getcwd(cwd, sizeof(cwd)) < 0) cwd[0] = 0;
        char who[32];
        get_username((int)sys_getuid(), who, sizeof(who));
        const char* sig = sys_getuid() == 0 ? "#" : "$";
        char prompt[160];
        strcpy(prompt, who);
        strcat(prompt, "@knitos:");
        strcat(prompt, cwd);
        strcat(prompt, sig);
        strcat(prompt, " ");
        int n;
        if (tty) {
            n = read_line_edited(g_line, sizeof(g_line), prompt);
        } else {
            printf("%s", prompt);
            n = read_line(g_line, sizeof(g_line));
        }
        if (n == -2) { if (!tty) printf("\n"); break; }
        if (n <= 0) continue;
        hist_add(g_line);
        run_line(g_line);
    }
    return 0;
}
