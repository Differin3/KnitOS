// M4: minimal user-space shell (fork/exec/wait/pipe over the syscall ABI).
#include "lib/libk.h"

#define LMAX 512
#define AMAX 40
#define VARS_MAX 24
#define VNAME_MAX 24
#define VVAL_MAX 128
#define EXPAND_MAX 2048
#define PARSE_MAX 4
#define TOK_MAX 512
#define SRC_MAX 8192
#define FUNC_MAX 8
#define FUNC_NAME 32
#define FUNC_BODY 1024
#define POS_MAX 16
#define POS_LEN 128

static char g_line[LMAX];
static char* g_argv[AMAX + 1];
static char* g_raw[AMAX + 1];
static char g_expand[EXPAND_MAX];
static char g_var_name[VARS_MAX][VNAME_MAX];
static char g_var_val[VARS_MAX][VVAL_MAX];
static unsigned char g_var_export[VARS_MAX];
static char g_envbuf[VARS_MAX][VVAL_MAX + VNAME_MAX + 2];
static char* g_envp[VARS_MAX + 1];
static int g_var_count = 0;
static int g_status = 0;

/* Shell 2.0: script token contexts, functions, positional parameters. */
static char g_src[PARSE_MAX][SRC_MAX];
static char* g_tokpool[PARSE_MAX][TOK_MAX];
static char** g_tok;
static int g_ntok;
static int g_parse_depth;
static const char* g_stop_word = "";
static char g_fun_name[FUNC_MAX][FUNC_NAME];
static char g_fun_body[FUNC_MAX][FUNC_BODY];
static int g_fun_count;
static char g_pos[PARSE_MAX][POS_MAX][POS_LEN];
static int g_pos_count[PARSE_MAX];
static int g_pos_depth;
static char g_argv0[POS_LEN] = "sh";
static int g_returning;
static int g_return_code;
static char g_loop_vals[64][POS_LEN];
static int g_loop_count;

static int run_text(const char* src);
static int call_function(const char* name, int argc, char** argv);
static int exec_source_file(const char* path);
static void run_line(const char* text);
static int exec_list(int* pp, const char* stops);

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

static int sh_locale_ru(void);
static const char* tr(const char* en, const char* ru) {
    return sh_locale_ru() ? ru : en;
}

static char* var_get(const char* name) {
    for (int i = 0; i < g_var_count; i++)
        if (!strcmp(g_var_name[i], name)) return g_var_val[i];
    return 0;
}
static void var_set(const char* name, const char* val) {
    if (!name || !*name) return;
    for (int i = 0; i < g_var_count; i++) {
        if (!strcmp(g_var_name[i], name)) {
            strncpy(g_var_val[i], val, VVAL_MAX - 1);
            g_var_val[i][VVAL_MAX - 1] = 0;
            return;
        }
    }
    if (g_var_count >= VARS_MAX) return;
    strncpy(g_var_name[g_var_count], name, VNAME_MAX - 1);
    g_var_name[g_var_count][VNAME_MAX - 1] = 0;
    strncpy(g_var_val[g_var_count], val, VVAL_MAX - 1);
    g_var_val[g_var_count][VVAL_MAX - 1] = 0;
    g_var_count++;
}

static int split_assignment(const char* tok, char* name, int ncap, const char** val);
static void var_mark_export(const char* name, int on);
static char** build_env(void) {
    int n = 0;
    for (int i = 0; i < g_var_count && n < VARS_MAX; i++) {
        if (!g_var_export[i]) continue;
        snprintf(g_envbuf[n], sizeof(g_envbuf[n]), "%s=%s",
                 g_var_name[i], g_var_val[i]);
        g_envp[n] = g_envbuf[n];
        n++;
    }
    g_envp[n] = 0;
    return g_envp;
}
static void load_env(char** envp) {
    for (int i = 0; envp && envp[i] && i < VARS_MAX; i++) {
        char name[VNAME_MAX];
        const char* val;
        if (split_assignment(envp[i], name, sizeof(name), &val)) {
            var_set(name, val);
            var_mark_export(name, 1);
        }
    }
}
static void var_mark_export(const char* name, int on) {
    for (int i = 0; i < g_var_count; i++)
        if (!strcmp(g_var_name[i], name)) { g_var_export[i] = on ? 1 : 0; return; }
    if (on) { var_set(name, ""); var_mark_export(name, 1); }
}
static void var_unset(const char* name) {
    for (int i = 0; i < g_var_count; i++) {
        if (!strcmp(g_var_name[i], name)) {
            for (int k = i; k + 1 < g_var_count; k++) {
                strcpy(g_var_name[k], g_var_name[k + 1]);
                strcpy(g_var_val[k], g_var_val[k + 1]);
                g_var_export[k] = g_var_export[k + 1];
            }
            g_var_count--;
            return;
        }
    }
}
static const char* pos_get(int n) {
    if (n <= 0 || n > g_pos_count[g_pos_depth]) return 0;
    return g_pos[g_pos_depth][n - 1];
}
static int find_function(const char* name) {
    for (int i = 0; i < g_fun_count; i++)
        if (!strcmp(g_fun_name[i], name)) return i;
    return -1;
}
static int is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static int is_name_char(char c) {
    return is_name_start(c) || (c >= '0' && c <= '9');
}

/* Разбивает строку на "сырые" слова и операторы, сохраняя кавычки и $.
   Операторы: ; && || | < > >>. Комментарий # в начале слова. */
static int tokenize_raw(char* s, char** out, int max) {
    int n = 0;
    while (*s) {
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (!*s) break;
        if (*s == '\n') { if (n < max) out[n++] = (char*)";"; s++; continue; }
        if (*s == '#') {
            while (*s && *s != '\n') s++;
            continue;
        }
        if (*s == ';') { if (n < max) out[n++] = (char*)";"; s++; continue; }
        if (*s == '{' || *s == '}') {
            if (n < max) out[n++] = (*s == '{') ? (char*)"{" : (char*)"}";
            s++;
            continue;
        }
        if (*s == '&' && s[1] == '&') {
            if (n < max) out[n++] = (char*)"&&";
            s += 2; continue;
        }
        if (*s == '|') {
            if (s[1] == '|') { if (n < max) out[n++] = (char*)"||"; s += 2; }
            else { if (n < max) out[n++] = (char*)"|"; s++; }
            continue;
        }
        if (*s == '<') { if (n < max) out[n++] = (char*)"<"; s++; continue; }
        if (*s == '>') {
            if (s[1] == '>') { if (n < max) out[n++] = (char*)">>"; s += 2; }
            else { if (n < max) out[n++] = (char*)">"; s++; }
            continue;
        }
        if (n >= max) break;
        char* start = s;
        while (*s) {
            if (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') break;
            if (*s == '{' || *s == '}') break;
            if (*s == '\\' && s[1]) { s += 2; continue; }
            if (*s == '\'' || *s == '"') {
                char q = *s++;
                while (*s && *s != q) {
                    if (q == '"' && *s == '\\' && s[1]) s += 2;
                    else s++;
                }
                if (*s == q) s++;
                continue;
            }
            if (*s == '$' && s[1] == '(') {
                s += 2;
                int depth = 1;
                while (*s && depth) {
                    if (*s == '\\' && s[1]) { s += 2; continue; }
                    if (*s == '\'' || *s == '"') {
                        char q = *s++;
                        while (*s && *s != q) { if (*s == '\\' && q == '"' && s[1]) s += 2; else s++; }
                        if (*s == q) s++;
                        continue;
                    }
                    if (*s == '(') depth++;
                    else if (*s == ')') depth--;
                    s++;
                }
                continue;
            }
            if (*s == '$' && s[1] == '{') {
                s += 2;
                while (*s && *s != '}') s++;
                if (*s == '}') s++;
                continue;
            }
            if (*s == ';' || *s == '|' || *s == '<' || *s == '>' ||
                (*s == '&' && s[1] == '&')) break;
            s++;
        }
        out[n++] = start;
        if (*s) {
            char op = *s;
            int two = (op == '&' || op == '|' || op == '>') && s[1] == op;
            *s = 0;
            s++;
            if (two) {
                if (n < max) {
                    if (op == '&') out[n++] = (char*)"&&";
                    else if (op == '|') out[n++] = (char*)"||";
                    else out[n++] = (char*)">>";
                }
                s++;
            } else if (n < max) {
                if (op == '\n' || op == ';') out[n++] = (char*)";";
                else if (op == '|') out[n++] = (char*)"|";
                else if (op == '<') out[n++] = (char*)"<";
                else if (op == '>') out[n++] = (char*)">";
                else if (op == '{') out[n++] = (char*)"{";
                else if (op == '}') out[n++] = (char*)"}";
            }
        }
    }
    if (n < max) out[n] = 0;
    else out[max - 1] = 0;
    return n;
}

static void app_str(char* d, int* p, int cap, const char* s) {
    while (s && *s && *p < cap - 1) d[(*p)++] = *s++;
}

/* Minimal integer arithmetic for $((...)): + - * / % and parentheses. */
static long arith_expr(const char** pp);
static long arith_prim(const char** pp) {
    while (**pp == ' ' || **pp == '\t') (*pp)++;
    if (**pp == '(') {
        (*pp)++;
        long v = arith_expr(pp);
        while (**pp == ' ' || **pp == '\t') (*pp)++;
        if (**pp == ')') (*pp)++;
        return v;
    }
    if (**pp == '-') { (*pp)++; return -arith_prim(pp); }
    if (**pp == '+') { (*pp)++; return arith_prim(pp); }
    if (**pp >= '0' && **pp <= '9') {
        long v = 0;
        while (**pp >= '0' && **pp <= '9') v = v * 10 + (**pp - '0'), (*pp)++;
        return v;
    }
    if (is_name_start(**pp)) {
        char name[VNAME_MAX];
        int n = 0;
        while (is_name_char(**pp) && n < VNAME_MAX - 1) name[n++] = *(*pp)++;
        name[n] = 0;
        const char* v = var_get(name);
        return v ? atoi(v) : 0;
    }
    return 0;
}
static long arith_term(const char** pp) {
    long v = arith_prim(pp);
    for (;;) {
        while (**pp == ' ' || **pp == '\t') (*pp)++;
        char c = **pp;
        if (c != '*' && c != '/' && c != '%') break;
        (*pp)++;
        long r = arith_prim(pp);
        if (c == '*') v *= r;
        else if (r) v = (c == '/') ? v / r : v % r;
    }
    return v;
}
static long arith_expr(const char** pp) {
    long v = arith_term(pp);
    for (;;) {
        while (**pp == ' ' || **pp == '\t') (*pp)++;
        char c = **pp;
        if (c != '+' && c != '-') break;
        (*pp)++;
        long r = arith_term(pp);
        v = (c == '+') ? v + r : v - r;
    }
    return v;
}

/* Run a command substitution in a child and append its output. */
static void cmdsub_append(const char* cmd, int len, char* d, int* p, int cap) {
    int fds[2];
    if (sys_pipe(fds) < 0) return;
    long pid = sys_fork();
    if (pid == 0) {
        sys_close(fds[0]);
        sys_dup2(fds[1], 1);
        sys_close(fds[1]);
        char tmp[LMAX];
        int n = len;
        if (n >= (int)sizeof(tmp)) n = (int)sizeof(tmp) - 1;
        for (int i = 0; i < n; i++) tmp[i] = cmd[i];
        tmp[n] = 0;
        run_text(tmp);
        sys_exit(g_status);
    }
    sys_close(fds[1]);
    if (pid < 0) { sys_close(fds[0]); return; }
    char out[1024];
    long total = 0, n;
    while (total < (long)sizeof(out) - 1 &&
           (n = sys_read(fds[0], out + total, sizeof(out) - 1 - total)) > 0)
        total += n;
    sys_close(fds[0]);
    int st = 0;
    sys_waitpid((int)pid, &st);
    while (total > 0 && (out[total - 1] == '\n' || out[total - 1] == '\r'))
        total--;
    for (long i = 0; i < total; i++) {
        char c = out[i];
        if (c == '\n' || c == '\r') c = ' ';
        if (*p < cap - 1) d[(*p)++] = c;
    }
}

static void pos_append_all(char* d, int* p, int cap) {
    for (int i = 0; i < g_pos_count[g_pos_depth]; i++) {
        if (i) { if (*p < cap - 1) d[(*p)++] = ' '; }
        app_str(d, p, cap, g_pos[g_pos_depth][i]);
    }
}

static int expand_word(const char* s, char* d, int cap, int* has_glob) {
    int p = 0;
    int single = 0, dbl = 0;
    *has_glob = 0;
    while (*s) {
        char c = *s++;
        if (single) {
            if (c == '\'') single = 0;
            else if (p < cap - 1) d[p++] = c;
            continue;
        }
        if (c == '\'') { single = 1; continue; }
        if (dbl && c == '"') { dbl = 0; continue; }
        if (!dbl && c == '"') { dbl = 1; continue; }
        if (c == '\\' && *s) {
            char n = *s++;
            if (p < cap - 1) d[p++] = n;
            continue;
        }
        if (c == '$') {
            if (*s == '?') {
                char tmp[16];
                s++;
                snprintf(tmp, sizeof(tmp), "%d", g_status);
                app_str(d, &p, cap, tmp);
                continue;
            }
            if (*s == '#') {
                char tmp[16];
                s++;
                snprintf(tmp, sizeof(tmp), "%d", g_pos_count[g_pos_depth]);
                app_str(d, &p, cap, tmp);
                continue;
            }
            if (*s == '0') {
                s++;
                app_str(d, &p, cap, g_argv0);
                continue;
            }
            if (*s >= '1' && *s <= '9') {
                int n = *s++ - '0';
                const char* v = pos_get(n);
                if (v) app_str(d, &p, cap, v);
                continue;
            }
            if (*s == '@' || *s == '*') {
                s++;
                pos_append_all(d, &p, cap);
                continue;
            }
            if (*s == '(') {
                if (s[1] == '(') {
                    const char* q = s + 2;
                    int depth = 0;
                    const char* end = 0;
                    while (*q) {
                        if (*q == '(') depth++;
                        else if (*q == ')') {
                            if (depth == 0) { end = q; break; }
                            depth--;
                        }
                        q++;
                    }
                    if (end && end[1] == ')') {
                        char expr[256];
                        int len = (int)(end - (s + 2));
                        if (len >= (int)sizeof(expr)) len = (int)sizeof(expr) - 1;
                        for (int i = 0; i < len; i++) expr[i] = s[2 + i];
                        expr[len] = 0;
                        const char* ep = expr;
                        long v = arith_expr(&ep);
                        char tmp[24];
                        snprintf(tmp, sizeof(tmp), "%ld", v);
                        app_str(d, &p, cap, tmp);
                        s = end + 2;
                        continue;
                    }
                } else {
                    const char* q = s + 1;
                    int depth = 1;
                    while (*q && depth) {
                        if (*q == '(') depth++;
                        else if (*q == ')') depth--;
                        if (depth) q++;
                    }
                    if (*q == ')') {
                        cmdsub_append(s + 1, (int)(q - (s + 1)), d, &p, cap);
                        s = q + 1;
                        continue;
                    }
                }
            }
            if (*s == '{') {
                const char* q = s + 1;
                while (*q && *q != '}') q++;
                if (*q == '}') {
                    char name[VNAME_MAX];
                    int len = (int)(q - (s + 1));
                    if (len >= VNAME_MAX) len = VNAME_MAX - 1;
                    for (int i = 0; i < len; i++) name[i] = s[1 + i];
                    name[len] = 0;
                    if (!strcmp(name, "#")) {
                        char tmp[16];
                        snprintf(tmp, sizeof(tmp), "%d", g_pos_count[g_pos_depth]);
                        app_str(d, &p, cap, tmp);
                    } else if (!strcmp(name, "@") || !strcmp(name, "*")) {
                        pos_append_all(d, &p, cap);
                    } else if (!strcmp(name, "0")) {
                        app_str(d, &p, cap, g_argv0);
                    } else if (name[0] >= '0' && name[0] <= '9') {
                        const char* v = pos_get(atoi(name));
                        if (v) app_str(d, &p, cap, v);
                    } else {
                        const char* v = var_get(name);
                        if (v) app_str(d, &p, cap, v);
                    }
                    s = q + 1;
                    continue;
                }
            }
            if (is_name_start(*s)) {
                const char* q = s;
                while (is_name_char(*q)) q++;
                char name[VNAME_MAX];
                int len = (int)(q - s);
                if (len >= VNAME_MAX) len = VNAME_MAX - 1;
                for (int i = 0; i < len; i++) name[i] = s[i];
                name[len] = 0;
                const char* v = var_get(name);
                if (v) {
                    app_str(d, &p, cap, v);
                    for (const char* t = v; *t; t++)
                        if (*t == '*' || *t == '?') *has_glob = 1;
                }
                s = q;
                continue;
            }
            if (p < cap - 1) d[p++] = '$';
            continue;
        }
        if (c == '*' || c == '?') *has_glob = 1;
        if (p < cap - 1) d[p++] = c;
    }
    if (p >= cap) p = cap - 1;
    d[p] = 0;
    return p;
}

static int split_assignment(const char* tok, char* name, int ncap, const char** val) {
    const char* eq = strchr(tok, '=');
    if (!eq || eq == tok || !is_name_start(tok[0])) return 0;
    for (const char* p = tok + 1; p < eq; p++) if (!is_name_char(*p)) return 0;
    int len = (int)(eq - tok);
    if (len >= ncap) return 0;
    for (int i = 0; i < len; i++) name[i] = tok[i];
    name[len] = 0;
    *val = eq + 1;
    return 1;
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
    sys_execve(path, argv, build_env());
    printf("sh: %s: exec failed\n", argv[0]);
    sys_exit(126);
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
    const char* lv = var_get("LANG");
    if (lv && lv[0]) {
        if ((lv[0] == 'e' || lv[0] == 'E') && (lv[1] == 'n' || lv[1] == 'N'))
            return 0;
        if ((lv[0] == 'r' || lv[0] == 'R') && (lv[1] == 'u' || lv[1] == 'U'))
            return 1;
    }
    char b[8];
    int fd = (int)sys_open("/etc/locale", O_RDONLY, 0);
    if (fd < 0) return 1;  /* no choice yet: Russian is the default help language */
    long n = sys_read(fd, b, sizeof(b) - 1);
    sys_close(fd);
    return !(n >= 2 && b[0] == 'e' && b[1] == 'n');
}

static void sh_print_help(void) {
    int ru = sh_locale_ru();
    if (ru) {
        printf("Оболочка пользователя KnitOS\n");
        printf("  builtins: cd pwd ls [-l] [-a] [path...] cat touch rm rmdir\n");
        printf("            grep [-i] [-n] [-v] <pattern> <file>...\n");
        printf("            echo id whoami exit help [?] test [ true false sleep sshkey\n");
        printf("  apps:     hello demo3 argtest ptytest launcher httpd sh ksshd sshd ftop nano sftp-server lang\n");
        printf("  coreutils: mkdir cp mv stat chmod chown head tail wc sort uniq tee base64 sha256sum\n");
        printf("  tools:    find ln readlink cut tr xxd seq basename dirname tar gzip gunzip zcat zip unzip\n");
        printf("  shell:    конвейер |, перенаправление < > >>; поиск ELF в /tmp /bin /usr/bin\n");
        printf("  scripts:  NAME=value, $NAME, ${NAME}, $?; '...' \"...\" \\; # комментарий;\n");
        printf("            ; && || и glob *.txt; sh script запускает файл; LANG=en|ru для сообщений\n");
        printf("  nano <file>   редактор (^O/^S сохранить, ^X выход, стрелки, Home/End)\n");
        printf("  ftop [N]      монитор ресурсов\n");
        printf("  остальные команды (find ps df ping ...) выполняет консоль ядра\n");
        printf("  оболочка работает с вашим uid. Полный список:\n\n");
    } else {
        printf("KnitOS user shell\n");
        printf("  builtins: cd pwd ls [-l] [-a] [path...] cat touch rm rmdir\n");
        printf("            grep [-i] [-n] [-v] <pattern> <file>...\n");
        printf("            echo id whoami exit help [?] test [ true false sleep sshkey\n");
        printf("  apps:     hello demo3 argtest ptytest launcher httpd sh ksshd sshd ftop nano sftp-server lang\n");
        printf("  coreutils: mkdir cp mv stat chmod chown head tail wc sort uniq tee base64 sha256sum\n");
        printf("  tools:    find ln readlink cut tr xxd seq basename dirname tar gzip gunzip zcat zip unzip\n");
        printf("  shell:    pipeline |, redirection < > >>; binaries searched in /tmp /bin /usr/bin\n");
        printf("  scripts:  NAME=value, $NAME, ${NAME}, $?; '...' \"...\" \\; # comment;\n");
        printf("            ; && || and glob *.txt; sh script runs a file; LANG=en|ru for messages\n");
        printf("  nano <file>   editor (^O/^S save, ^X exit, arrows, Home/End)\n");
        printf("  ftop [N]      resource monitor\n");
        printf("  other commands (find ps df ping ...) run through the kernel console\n");
        printf("  shell with your uid. Full list:\n\n");
    }
    static char hbuf[8192];
    long n = sys_kcmd(ru ? "help ru" : "help en", hbuf, sizeof(hbuf));
    if (n > 0) sys_write(1, hbuf, (unsigned long)n);
    else printf(ru ? "  (справка ядра недоступна)\n" : "  (kernel help unavailable)\n");
}

static int sh_test(int argc, char** argv) {
    int i = 1, end = argc;
    if (!strcmp(argv[0], "[")) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) return 2;
        end = argc - 1;
    }
    if (i >= end) return 1;
    int neg = 0;
    if (!strcmp(argv[i], "!") && i + 1 < end) { neg = 1; i++; }
    int res = 0;
    if (end - i == 1) {
        res = argv[i][0] != 0;
    } else if (end - i == 2) {
        const char* op = argv[i];
        const char* val = argv[i + 1];
        if (!strcmp(op, "-z")) res = val[0] == 0;
        else if (!strcmp(op, "-n")) res = val[0] != 0;
        else if (!strcmp(op, "-e") || !strcmp(op, "-f") || !strcmp(op, "-d")) {
            struct stat st;
            res = sys_stat(val, &st) == 0;
            if (res && !strcmp(op, "-f")) res = !(st.flags & FS_FLAG_DIRECTORY);
            if (res && !strcmp(op, "-d")) res = (st.flags & FS_FLAG_DIRECTORY) ? 1 : 0;
        } else {
            return 2;
        }
    } else if (end - i == 3) {
        const char* op = argv[i + 1];
        if (!strcmp(op, "=") || !strcmp(op, "!=")) {
            res = !strcmp(argv[i], argv[i + 2]);
            if (!strcmp(op, "!=")) res = !res;
        } else if (!strcmp(op, "-eq") || !strcmp(op, "-ne") ||
                   !strcmp(op, "-lt") || !strcmp(op, "-le") ||
                   !strcmp(op, "-gt") || !strcmp(op, "-ge")) {
            long a = atoi(argv[i]), b = atoi(argv[i + 2]);
            if (!strcmp(op, "-eq")) res = a == b;
            else if (!strcmp(op, "-ne")) res = a != b;
            else if (!strcmp(op, "-lt")) res = a < b;
            else if (!strcmp(op, "-le")) res = a <= b;
            else if (!strcmp(op, "-gt")) res = a > b;
            else res = a >= b;
        } else {
            return 2;
        }
    } else {
        return 2;
    }
    if (neg) res = !res;
    return res ? 0 : 1;
}

static int run_builtin(char** argv, int* handled) {
    int argc = 0;
    while (argv[argc]) argc++;
    *handled = 1;
    if (!strcmp(argv[0], "exit")) {
        int code = g_status;
        if (argv[1]) code = atoi(argv[1]);
        sys_exit(code);
        return code;
    } else if (!strcmp(argv[0], "true")) {
        return 0;
    } else if (!strcmp(argv[0], "false")) {
        return 1;
    } else if (!strcmp(argv[0], "sleep")) {
        int sec = argv[1] ? atoi(argv[1]) : 0;
        if (sec > 0) sys_sleep((unsigned long)sec * 1000UL);
        return 0;
    } else if (!strcmp(argv[0], "test") || !strcmp(argv[0], "[")) {
        return sh_test(argc, argv);
    } else if (!strcmp(argv[0], "cd")) {
        const char* d = argv[1] ? argv[1] : (sys_getuid() == 0 ? "/root" : "/");
        if (sys_chdir(d) < 0) {
            printf("sh: cd: %s: %s\n", d, tr("no such dir", "нет такого каталога"));
            return 1;
        }
        return 0;
    } else if (!strcmp(argv[0], "pwd")) {
        char cwd[160];
        if (sys_getcwd(cwd, sizeof(cwd)) >= 0) { printf("%s\n", cwd); return 0; }
        return 1;
    } else if (!strcmp(argv[0], "echo")) {
        for (int i = 1; argv[i]; i++) {
            if (i > 1) putchar(' ');
            printf("%s", argv[i]);
        }
        putchar('\n');
        return 0;
    } else if (!strcmp(argv[0], "id")) {
        char u[32];
        get_username((int)sys_getuid(), u, sizeof(u));
        printf("uid=%d(%s) gid=%d\n", (int)sys_getuid(), u, (int)sys_getgid());
        return 0;
    } else if (!strcmp(argv[0], "whoami")) {
        char u[32];
        get_username((int)sys_getuid(), u, sizeof(u));
        printf("%s\n", u);
        return 0;
    } else if (!strcmp(argv[0], "ls")) {
        sh_ls(argv);
        return 0;
    } else if (!strcmp(argv[0], "rmdir")) {
        sh_rmdir(argv);
        return 0;
    } else if (!strcmp(argv[0], "grep")) {
        sh_grep(argv);
        return 0;
    } else if (!strcmp(argv[0], "cat")) {
        if (!argv[1]) {
            /* Без аргумента читаем stdin (как в Linux). */
            char buf[512];
            long n;
            while ((n = sys_read(0, buf, sizeof(buf))) > 0)
                sys_write(1, buf, (unsigned long)n);
            return 0;
        }
        int fd = (int)sys_open(argv[1], O_RDONLY, 0);
        if (fd < 0) {
            printf("cat: %s: %s\n", argv[1], tr("no such file", "файл не найден"));
            return 1;
        }
        char buf[512];
        long n;
        while ((n = sys_read(fd, buf, sizeof(buf))) > 0) sys_write(1, buf, (unsigned long)n);
        sys_close(fd);
        return 0;
    } else if (!strcmp(argv[0], "touch")) {
        if (!argv[1]) { printf("touch: %s\n", tr("usage: touch <file>", "использование: touch <file>")); return 1; }
        int fd = (int)sys_open(argv[1], O_CREAT | O_WRONLY, 0);
        if (fd < 0) { printf("touch: %s: %s\n", argv[1], tr("failed", "ошибка")); return 1; }
        sys_close(fd);
        return 0;
    } else if (!strcmp(argv[0], "rm")) {
        if (!argv[1]) { printf("rm: %s\n", tr("usage: rm <file>", "использование: rm <file>")); return 1; }
        if (sys_unlink(argv[1]) < 0) { printf("rm: %s: %s\n", argv[1], tr("failed", "ошибка")); return 1; }
        return 0;
    } else if (!strcmp(argv[0], "export")) {
        if (argc < 2) {
            for (int i = 0; i < g_var_count; i++)
                if (g_var_export[i]) printf("%s=%s\n", g_var_name[i], g_var_val[i]);
            return 0;
        }
        for (int i = 1; i < argc; i++) {
            char name[VNAME_MAX];
            const char* val;
            if (split_assignment(argv[i], name, sizeof(name), &val)) {
                var_set(name, val);
                var_mark_export(name, 1);
            } else {
                if (!is_name_start(argv[i][0])) return 1;
                for (const char* q = argv[i]; *q; q++)
                    if (!is_name_char(*q)) return 1;
                var_mark_export(argv[i], 1);
            }
        }
        return 0;
    } else if (!strcmp(argv[0], "unset")) {
        for (int i = 1; i < argc; i++) var_unset(argv[i]);
        return 0;
    } else if (!strcmp(argv[0], "env")) {
        for (int i = 0; i < g_var_count; i++)
            if (g_var_export[i]) printf("%s=%s\n", g_var_name[i], g_var_val[i]);
        return 0;
    } else if (!strcmp(argv[0], "set")) {
        for (int i = 0; i < g_var_count; i++)
            printf("%s=%s\n", g_var_name[i], g_var_val[i]);
        return 0;
    } else if (!strcmp(argv[0], "shift")) {
        int n = argv[1] ? atoi(argv[1]) : 1;
        if (n <= 0) return 0;
        if (n > g_pos_count[g_pos_depth]) return 1;
        for (int i = n; i < g_pos_count[g_pos_depth]; i++)
            strcpy(g_pos[g_pos_depth][i - n], g_pos[g_pos_depth][i]);
        g_pos_count[g_pos_depth] -= n;
        return 0;
    } else if (!strcmp(argv[0], "return")) {
        g_returning = 1;
        g_return_code = argv[1] ? atoi(argv[1]) : g_status;
        return g_return_code;
    } else if (!strcmp(argv[0], "source") || !strcmp(argv[0], ".")) {
        if (!argv[1]) {
            printf("sh: %s\n", tr("source: missing file", "source: не указан файл"));
            return 1;
        }
        if (argc <= 2) return exec_source_file(argv[1]);
        if (g_pos_depth >= PARSE_MAX - 1) return 1;
        g_pos_depth++;
        int n = argc - 2;
        if (n > POS_MAX - 1) n = POS_MAX - 1;
        for (int i = 0; i < n; i++) {
            strncpy(g_pos[g_pos_depth][i], argv[2 + i], POS_LEN - 1);
            g_pos[g_pos_depth][i][POS_LEN - 1] = 0;
        }
        g_pos_count[g_pos_depth] = n;
        int rc = exec_source_file(argv[1]);
        g_pos_depth--;
        return rc;
    } else if (!strcmp(argv[0], "help") || !strcmp(argv[0], "?")) {
        sh_print_help();
        return 0;
    }
    *handled = 0;
    return 127;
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
            printf("sh: %s\n", tr("redirection: missing filename",
                                  "перенаправление: не указано имя файла"));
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
            printf("sh: %s %s\n", tr("cannot open", "не удалось открыть"), r->in);
            return -1;
        }
    }
    if (r->out) {
        sys_close(1);
        int flags = O_WRONLY | O_CREAT | (r->append ? O_APPEND : O_TRUNC);
        int fd = (int)sys_open(r->out, flags, 0644);
        if (fd != 1) {
            if (fd > 1) sys_close(fd);
            printf("sh: %s %s\n", tr("cannot open", "не удалось открыть"), r->out);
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
    int rc = run_builtin(argv, &handled);
    if (handled) sys_exit(rc);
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
    if (!argv[0]) sys_exit(127);
    sys_exit(127);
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

static int utf8_prev_col(const char* b, int p) {
    if (p <= 0) return 0;
    p--;
    while (p > 0 && ((unsigned char)b[p] & 0xC0) == 0x80) p--;
    return p;
}

static int utf8_next_col(const char* b, int len, int p) {
    if (p >= len) return len;
    p++;
    while (p < len && ((unsigned char)b[p] & 0xC0) == 0x80) p++;
    return p;
}

static int utf8_cols(const char* b, int n) {
    int c = 0;
    for (int i = 0; i < n; i++)
        if (((unsigned char)b[i] & 0xC0) != 0x80) c++;
    return c;
}

static void redraw(const char* prompt, const char* buf, int len, int pos) {
    emit("\r");
    emit(prompt);
    if (len > 0) sys_write(1, buf, (unsigned long)len);
    emit("\x1b[K");
    int back = utf8_cols(buf + pos, len - pos);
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
                int start = utf8_prev_col(buf, pos);
                int n = pos - start;
                for (int i = start; i < len - n; i++) buf[i] = buf[i + n];
                len -= n; pos = start; buf[len] = 0;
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
                    if (pos < len) { pos = utf8_next_col(buf, len, pos); redraw(prompt, buf, len, pos); }
                } else if (b == 'D') {
                    if (pos > 0) { pos = utf8_prev_col(buf, pos); redraw(prompt, buf, len, pos); }
                } else if (b == 'H') {
                    pos = 0; redraw(prompt, buf, len, pos);
                } else if (b == 'F') {
                    pos = len; redraw(prompt, buf, len, pos);
                } else if (b == '3') {
                    char t; sys_read(0, &t, 1);   /* Delete: ESC [ 3 ~ */
                    if (pos < len) {
                        int end = utf8_next_col(buf, len, pos);
                        int n = end - pos;
                        for (int i = pos; i < len - n; i++) buf[i] = buf[i + n];
                        len -= n; buf[len] = 0;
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
                int end = utf8_next_col(buf, len, pos);
                int n = end - pos;
                for (int i = pos; i < len - n; i++) buf[i] = buf[i + n];
                len -= n; buf[len] = 0;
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

static int glob_match(const char* pat, const char* name) {
    const char* star = 0;
    const char* ss = 0;
    while (*name) {
        if (*pat == '?' || *pat == *name) { pat++; name++; }
        else if (*pat == '*') { star = pat++; ss = name; }
        else if (star) { pat = star + 1; name = ++ss; }
        else return 0;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

static char g_glob_names[32][128];

static int glob_collect(const char* pat, char names[][128], int max) {
    const char* slash = 0;
    for (const char* q = pat; *q; q++) if (*q == '/') slash = q;
    char dir[160], base[128], prefix[160];
    if (slash) {
        int dlen = (int)(slash - pat);
        if (dlen == 0) { strcpy(dir, "/"); strcpy(prefix, "/"); }
        else {
            if (dlen >= (int)sizeof(dir)) dlen = (int)sizeof(dir) - 1;
            for (int i = 0; i < dlen; i++) dir[i] = pat[i];
            dir[dlen] = 0;
            strcpy(prefix, dir);
            strcat(prefix, "/");
        }
        strncpy(base, slash + 1, sizeof(base) - 1);
        base[sizeof(base) - 1] = 0;
    } else {
        if (sys_getcwd(dir, sizeof(dir)) < 0) strcpy(dir, "/");
        strcpy(prefix, "");
        strncpy(base, pat, sizeof(base) - 1);
        base[sizeof(base) - 1] = 0;
    }
    int fd = (int)sys_open(dir, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) return 0;
    int count = 0;
    char name[128];
    long n;
    while ((n = sys_getdents(fd, name, sizeof(name))) > 0) {
        if (name[0] == '.' && base[0] != '.') continue;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (!glob_match(base, name)) continue;
        if (count < max) {
            int plen = (int)strlen(prefix);
            int nlen = (int)strlen(name);
            if (plen + nlen >= 128) nlen = 127 - plen;
            for (int i = 0; i < plen; i++) names[count][i] = prefix[i];
            for (int i = 0; i < nlen; i++) names[count][plen + i] = name[i];
            names[count][plen + nlen] = 0;
            count++;
        }
    }
    sys_close(fd);
    return count;
}

static int run_pipeline(char** av) {
    int na = count_args(av);
    if (na == 0) return 0;

    int pipe_at = -1;
    for (int i = 0; i < na; i++) {
        if (!strcmp(av[i], "|")) { pipe_at = i; break; }
    }
    if (pipe_at > 0 && pipe_at < na - 1) {
        av[pipe_at] = 0;
        char** left = av;
        char** right = &av[pipe_at + 1];
        struct redir rl = {0, 0, 0};
        struct redir rr = {0, 0, 0};
        if (parse_redirs(left, &rl) != 0 || parse_redirs(right, &rr) != 0) return 1;
        if (count_args(left) == 0 || count_args(right) == 0) {
            printf("sh: %s\n", tr("empty command in pipeline", "пустая команда в конвейере"));
            return 1;
        }
        int fds[2];
        if (sys_pipe(fds) < 0) {
            printf("sh: %s\n", tr("pipe failed", "ошибка pipe"));
            return 1;
        }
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
        int st1 = 0, st2 = 0;
        if (p1 > 0) sys_waitpid((int)p1, &st1);
        if (p2 > 0) sys_waitpid((int)p2, &st2);
        if (p1 < 0 || p2 < 0) return 1;
        return st2;
    }

    struct redir rd = {0, 0, 0};
    if (parse_redirs(av, &rd) != 0) return 1;
    if (count_args(av) == 0) {
        printf("sh: %s\n", tr("empty command", "пустая команда"));
        return 1;
    }
    if (rd.in || rd.out) {
        long pid = sys_fork();
        if (pid == 0) {
            if (apply_child_redirs(&rd) != 0) sys_exit(1);
            child_run(av);
        }
        if (pid > 0) { int st = 0; sys_waitpid((int)pid, &st); return st; }
        printf("sh: %s\n", tr("fork failed", "ошибка fork"));
        return 1;
    }

    int handled = 0;
    int rc = run_builtin(av, &handled);
    if (handled) return rc;
    /* Userland binaries first; kernel console commands are the fallback
       for names that have no /tmp, /bin or /usr/bin executable. */
    char path[200];
    if (find_external(av[0], path, sizeof(path)) == 0) {
        long pid = sys_fork();
        if (pid == 0) run_exec(av);
        if (pid > 0) { int st = 0; sys_waitpid((int)pid, &st); return st; }
        printf("sh: %s\n", tr("fork failed", "ошибка fork"));
        return 1;
    }
    static char kout[4096];
    char kline[LMAX];
    build_kline(av, kline, sizeof(kline));
    long n = sys_kcmd(kline, kout, sizeof(kout));
    if (n >= 0) {
        if (n > 0) sys_write(1, kout, (unsigned long)n);
        return 0;
    }
    long pid = sys_fork();
    if (pid == 0) run_exec(av);
    if (pid > 0) { int st = 0; sys_waitpid((int)pid, &st); return st; }
    printf("sh: %s\n", tr("fork failed", "ошибка fork"));
    return 1;
}

static int execute_segment(char** raw, int nraw) {
    /* Propagate the session language to userland utilities. They read the
       kernel task field (SYS_GETLANG), which fork/exec inherit. */
    sys_setlang(sh_locale_ru());
    int pos = 0;
    int argc = 0;
    for (int i = 0; i < nraw && argc < AMAX; i++) {
        char* rt = raw[i];
        if (!strcmp(rt, "|") || !strcmp(rt, "<") ||
            !strcmp(rt, ">") || !strcmp(rt, ">>")) {
            g_argv[argc++] = rt;
            continue;
        }
        char wb[LMAX];
        int hg = 0;
        expand_word(rt, wb, sizeof(wb), &hg);
        if (hg) {
            int n = glob_collect(wb, g_glob_names, 32);
            if (n > 0) {
                for (int k = 0; k < n && argc < AMAX; k++) {
                    int len = (int)strlen(g_glob_names[k]);
                    if (pos + len + 1 > EXPAND_MAX) break;
                    char* dst = g_expand + pos;
                    for (int j = 0; j <= len; j++) dst[j] = g_glob_names[k][j];
                    pos += len + 1;
                    g_argv[argc++] = dst;
                }
                continue;
            }
        }
        int len = (int)strlen(wb);
        if (pos + len + 1 > EXPAND_MAX) break;
        char* dst = g_expand + pos;
        for (int j = 0; j <= len; j++) dst[j] = wb[j];
        pos += len + 1;
        g_argv[argc++] = dst;
    }
    g_argv[argc] = 0;
    if (argc == 0) return 0;
    int idx = 0;
    while (idx < argc) {
        char name[VNAME_MAX];
        const char* val;
        if (!split_assignment(g_argv[idx], name, sizeof(name), &val)) break;
        var_set(name, val);
        idx++;
    }
    if (idx >= argc) return 0;
    if (find_function(g_argv[idx]) >= 0) {
        int plain = 1;
        for (int i = idx; i < argc; i++)
            if (!strcmp(g_argv[i], "|") || !strcmp(g_argv[i], "<") ||
                !strcmp(g_argv[i], ">") || !strcmp(g_argv[i], ">>")) { plain = 0; break; }
        if (plain) {
            int rc = call_function(g_argv[idx], argc - idx - 1, &g_argv[idx + 1]);
            g_status = rc;
            return rc;
        }
    }
    return run_pipeline(&g_argv[idx]);
}

static int is_valid_name(const char* s) {
    if (!s || !is_name_start(*s)) return 0;
    while (*s) { if (!is_name_char(*s)) return 0; s++; }
    return 1;
}

static int stop_is(const char* t, const char* stops) {
    while (stops && *stops) {
        while (*stops == ' ') stops++;
        if (!*stops) break;
        const char* q = stops;
        while (*q && *q != ' ') q++;
        int len = (int)(q - stops);
        int ok = 1;
        for (int i = 0; i < len; i++)
            if (t[i] != stops[i]) { ok = 0; break; }
        if (ok && t[len] == 0) return 1;
        stops = q;
    }
    return 0;
}

static int sh_syntax(const char* where) {
    printf("sh: %s: %s\n", where, tr("syntax error", "ошибка синтаксиса"));
    return 2;
}

/* Skip tokens without execution until a top-level stop keyword. */
static void skip_to(int* pp, const char* stops) {
    int depth = 0, at_start = 1;
    g_stop_word = "";
    while (*pp < g_ntok) {
        const char* t = g_tok[*pp];
        if (depth == 0 && stop_is(t, stops)) { g_stop_word = t; return; }
        if (!strcmp(t, ";") || !strcmp(t, "&&") || !strcmp(t, "||")) {
            at_start = 1;
            (*pp)++;
            continue;
        }
        if (!strcmp(t, "{")) { depth++; (*pp)++; at_start = 1; continue; }
        if (!strcmp(t, "}")) { if (depth > 0) depth--; (*pp)++; at_start = 0; continue; }
        if (at_start && (!strcmp(t, "if") || !strcmp(t, "for") || !strcmp(t, "while"))) {
            depth++;
            at_start = 0;
            (*pp)++;
            continue;
        }
        if (depth > 0 && (!strcmp(t, "fi") || !strcmp(t, "done"))) {
            depth--;
            (*pp)++;
            at_start = 0;
            continue;
        }
        at_start = (!strcmp(t, "then") || !strcmp(t, "do") ||
                    !strcmp(t, "else") || !strcmp(t, "elif"));
        (*pp)++;
    }
}

static int try_func_def(int* pp) {
    int start = *pp;
    if (start >= g_ntok) return 0;
    char** tok = g_tok;
    char* t = tok[start];
    char name[FUNC_NAME];
    int consume = 0;
    int len = (int)strlen(t);
    if (len > 2 && t[len - 2] == '(' && t[len - 1] == ')') {
        if (len - 2 >= FUNC_NAME) return 0;
        for (int i = 0; i < len - 2; i++) name[i] = t[i];
        name[len - 2] = 0;
        if (!is_valid_name(name)) return 0;
        consume = 1;
    } else if (is_valid_name(t)) {
        if (start + 1 < g_ntok && !strcmp(tok[start + 1], "()")) {
            strncpy(name, t, FUNC_NAME - 1);
            name[FUNC_NAME - 1] = 0;
            consume = 2;
        } else if (start + 2 < g_ntok && !strcmp(tok[start + 1], "(") &&
                   !strcmp(tok[start + 2], ")")) {
            strncpy(name, t, FUNC_NAME - 1);
            name[FUNC_NAME - 1] = 0;
            consume = 3;
        }
    }
    if (!consume) return 0;
    int brace = start + consume;
    if (brace >= g_ntok || strcmp(tok[brace], "{")) return 0;
    int depth = 1, i = brace + 1;
    while (i < g_ntok && depth) {
        if (!strcmp(tok[i], "{")) depth++;
        else if (!strcmp(tok[i], "}")) depth--;
        if (depth) i++;
    }
    if (depth) return 0;
    int fi = find_function(name);
    if (fi < 0) {
        if (g_fun_count >= FUNC_MAX) return 0;
        fi = g_fun_count++;
        strncpy(g_fun_name[fi], name, FUNC_NAME - 1);
        g_fun_name[fi][FUNC_NAME - 1] = 0;
    }
    int p = 0;
    for (int k = brace + 1; k < i; k++) {
        if (k > brace + 1 && p < FUNC_BODY - 1) g_fun_body[fi][p++] = ' ';
        for (const char* q = tok[k]; *q && p < FUNC_BODY - 1; q++)
            g_fun_body[fi][p++] = *q;
    }
    g_fun_body[fi][p] = 0;
    *pp = i + 1;
    return 1;
}

static int exec_if(int* pp) {
    (*pp)++;
    int status = exec_list(pp, "then");
    if (strcmp(g_stop_word, "then")) return sh_syntax("if");
    int taken = 0, final = 0, need_body = 1;
    for (;;) {
        if (need_body) {
            (*pp)++;
            if (!taken && status == 0) {
                final = exec_list(pp, "elif else fi");
                taken = 1;
            } else {
                skip_to(pp, "elif else fi");
            }
        }
        need_body = 1;
        if (!strcmp(g_stop_word, "fi")) { (*pp)++; return final; }
        if (!strcmp(g_stop_word, "else")) {
            (*pp)++;
            if (!taken) { final = exec_list(pp, "fi"); taken = 1; }
            else skip_to(pp, "fi");
            if (!strcmp(g_stop_word, "fi")) { (*pp)++; return final; }
            return sh_syntax("if");
        }
        if (!strcmp(g_stop_word, "elif")) {
            (*pp)++;
            if (taken) {
                skip_to(pp, "then");
                if (strcmp(g_stop_word, "then")) return sh_syntax("if");
                (*pp)++;
                skip_to(pp, "elif else fi");
                need_body = 0;
                continue;
            }
            status = exec_list(pp, "then");
            if (strcmp(g_stop_word, "then")) return sh_syntax("if");
            continue;
        }
        return sh_syntax("if");
    }
}

static int exec_while(int* pp) {
    (*pp)++;
    int cond_pos = *pp;
    int final = 0;
    for (;;) {
        *pp = cond_pos;
        int st = exec_list(pp, "do");
        if (strcmp(g_stop_word, "do")) return sh_syntax("while");
        if (st != 0) {
            (*pp)++;
            skip_to(pp, "done");
            if (strcmp(g_stop_word, "done")) return sh_syntax("while");
            (*pp)++;
            return final;
        }
        (*pp)++;
        int body_pos = *pp;
        final = exec_list(pp, "done");
        if (strcmp(g_stop_word, "done")) return sh_syntax("while");
        if (g_returning) { (*pp)++; return final; }
        (void)body_pos;
    }
}

static int exec_for(int* pp) {
    (*pp)++;
    if (*pp >= g_ntok) return sh_syntax("for");
    char var[VNAME_MAX];
    strncpy(var, g_tok[(*pp)++], VNAME_MAX - 1);
    var[VNAME_MAX - 1] = 0;
    if (!is_valid_name(var)) return sh_syntax("for");
    int has_in = 0, vals_start = *pp, vals_end = *pp;
    if (*pp < g_ntok && !strcmp(g_tok[*pp], "in")) {
        has_in = 1;
        (*pp)++;
        vals_start = *pp;
        while (*pp < g_ntok && strcmp(g_tok[*pp], ";") && strcmp(g_tok[*pp], "do"))
            (*pp)++;
        vals_end = *pp;
    }
    if (*pp < g_ntok && !strcmp(g_tok[*pp], ";")) (*pp)++;
    if (*pp >= g_ntok || strcmp(g_tok[*pp], "do")) return sh_syntax("for");
    (*pp)++;
    int body_pos = *pp;
    g_loop_count = 0;
    if (has_in) {
        for (int k = vals_start; k < vals_end; k++) {
            char wb[LMAX];
            int hg = 0;
            expand_word(g_tok[k], wb, sizeof(wb), &hg);
            char* q = wb;
            while (*q) {
                while (*q == ' ' || *q == '\t' || *q == '\n') q++;
                if (!*q) break;
                char* s = q;
                while (*q && *q != ' ' && *q != '\t' && *q != '\n') q++;
                char save = *q;
                *q = 0;
                if (g_loop_count < 64) {
                    strncpy(g_loop_vals[g_loop_count], s, POS_LEN - 1);
                    g_loop_vals[g_loop_count][POS_LEN - 1] = 0;
                    g_loop_count++;
                }
                if (save) q++;
            }
        }
    } else {
        for (int i = 0; i < g_pos_count[g_pos_depth] && g_loop_count < 64; i++) {
            strncpy(g_loop_vals[g_loop_count], g_pos[g_pos_depth][i], POS_LEN - 1);
            g_loop_vals[g_loop_count][POS_LEN - 1] = 0;
            g_loop_count++;
        }
    }
    int final = 0;
    for (int i = 0; i < g_loop_count; i++) {
        var_set(var, g_loop_vals[i]);
        *pp = body_pos;
        final = exec_list(pp, "done");
        if (strcmp(g_stop_word, "done")) return sh_syntax("for");
        if (g_returning) break;
    }
    *pp = body_pos;
    skip_to(pp, "done");
    if (strcmp(g_stop_word, "done")) return sh_syntax("for");
    (*pp)++;
    return final;
}

static int exec_list(int* pp, const char* stops) {
    int status = 0, run_next = 1;
    g_stop_word = "";
    while (*pp < g_ntok) {
        const char* t = g_tok[*pp];
        if (!strcmp(t, ";")) { (*pp)++; run_next = 1; continue; }
        if (!strcmp(t, "&&")) { (*pp)++; run_next = (status == 0); continue; }
        if (!strcmp(t, "||")) { (*pp)++; run_next = (status != 0); continue; }
        if (stop_is(t, stops)) { g_stop_word = t; break; }
        if (g_returning) break;
        if (!strcmp(t, "if")) { status = exec_if(pp); g_status = status; continue; }
        if (!strcmp(t, "for")) { status = exec_for(pp); g_status = status; continue; }
        if (!strcmp(t, "while")) { status = exec_while(pp); g_status = status; continue; }
        if (!strcmp(t, "}")) { g_stop_word = t; break; }
        if (try_func_def(pp)) continue;
        int start = *pp;
        while (*pp < g_ntok) {
            t = g_tok[*pp];
            if (!strcmp(t, ";") || !strcmp(t, "&&") || !strcmp(t, "||") ||
                !strcmp(t, "}")) break;
            (*pp)++;
        }
        if (*pp > start && run_next) status = execute_segment(g_tok + start, *pp - start);
        g_status = status;
        if (*pp < g_ntok && !strcmp(g_tok[*pp], ";")) { (*pp)++; run_next = 1; }
    }
    return status;
}

static int run_text(const char* src) {
    if (g_parse_depth >= PARSE_MAX - 1) {
        printf("sh: %s\n", tr("nesting too deep", "слишком глубокая вложенность"));
        return 2;
    }
    g_parse_depth++;
    char* buf = g_src[g_parse_depth];
    strncpy(buf, src ? src : "", SRC_MAX - 1);
    buf[SRC_MAX - 1] = 0;
    char** saved_tok = g_tok;
    int saved_ntok = g_ntok;
    g_tok = g_tokpool[g_parse_depth];
    g_ntok = tokenize_raw(buf, g_tok, TOK_MAX);
    int pos = 0;
    g_stop_word = "";
    int st = exec_list(&pos, "");
    g_tok = saved_tok;
    g_ntok = saved_ntok;
    g_parse_depth--;
    return st;
}

static int call_function(const char* name, int argc, char** argv) {
    int fi = find_function(name);
    if (fi < 0) return 127;
    if (g_pos_depth >= PARSE_MAX - 1) return 1;
    int old_ret = g_returning, old_code = g_return_code;
    g_pos_depth++;
    int n = argc;
    if (n < 0) n = 0;
    if (n > POS_MAX - 1) n = POS_MAX - 1;
    for (int i = 0; i < n; i++) {
        strncpy(g_pos[g_pos_depth][i], argv[i] ? argv[i] : "", POS_LEN - 1);
        g_pos[g_pos_depth][i][POS_LEN - 1] = 0;
    }
    g_pos_count[g_pos_depth] = n;
    g_returning = 0;
    g_return_code = 0;
    int st = run_text(g_fun_body[fi]);
    int rc = g_returning ? g_return_code : st;
    g_pos_depth--;
    g_returning = old_ret;
    g_return_code = old_code;
    return rc;
}

static int exec_source_file(const char* path) {
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) {
        printf("sh: %s: %s\n", path, tr("cannot open script", "не удалось открыть скрипт"));
        return 1;
    }
    static char buf[SRC_MAX];
    long total = 0, n;
    while (total < (long)sizeof(buf) - 1 &&
           (n = sys_read(fd, buf + total, sizeof(buf) - 1 - total)) > 0)
        total += n;
    sys_close(fd);
    buf[total] = 0;
    char* p = buf;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
        (unsigned char)p[2] == 0xBF)
        p += 3;
    return run_text(p);
}

static void run_line(const char* text) {
    g_status = run_text(text);
}

static int run_script(const char* path) {
    return exec_source_file(path);
}

int main(int argc, char** argv, char** envp) {
    load_env(envp);
    /* Non-interactive: sh -c "command" [name [args...]]. */
    if (argc >= 3 && !strcmp(argv[1], "-c")) {
        if (argc >= 4) {
            strncpy(g_argv0, argv[3], POS_LEN - 1);
            g_argv0[POS_LEN - 1] = 0;
        } else {
            strcpy(g_argv0, "sh");
        }
        g_pos_depth = 0;
        g_pos_count[0] = 0;
        for (int i = 4; i < argc && g_pos_count[0] < POS_MAX - 1; i++) {
            strncpy(g_pos[0][g_pos_count[0]], argv[i], POS_LEN - 1);
            g_pos[0][g_pos_count[0]][POS_LEN - 1] = 0;
            g_pos_count[0]++;
        }
        g_parse_depth = 0;
        run_text(argv[2]);
        return g_status;
    }
    if (argc >= 2 && argv[1][0]) {
        strncpy(g_argv0, argv[1], POS_LEN - 1);
        g_argv0[POS_LEN - 1] = 0;
        g_pos_depth = 0;
        g_pos_count[0] = 0;
        for (int i = 2; i < argc && g_pos_count[0] < POS_MAX - 1; i++) {
            strncpy(g_pos[0][g_pos_count[0]], argv[i], POS_LEN - 1);
            g_pos[0][g_pos_count[0]][POS_LEN - 1] = 0;
            g_pos_count[0]++;
        }
        g_parse_depth = 0;
        return run_script(argv[1]);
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
