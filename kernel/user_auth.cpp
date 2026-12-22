#include "user_auth.h"
#include "fs.h"
#include "string.h"
#include "drivers/timer/pit.h"
#include "serial_log.h"
#include "crypto/sha256.h"
#include "crypto/rng.h"
#include <stddef.h>

#define PASSWD_PATH "/etc/passwd"
#define SHADOW_PATH "/etc/shadow"

static struct user_record g_users[UMAX_USERS];
static int g_user_count = 0;

static struct group_record g_groups[GMAX_GROUPS];
static int g_group_count = 0;
#define GROUP_PATH "/etc/group"

/* Теневая база: строки "name|salt_hex|iterations|hash_hex", линейно в памяти.
   Пароль хранится как PBKDF2-HMAC-SHA256 (32-байтный хеш, 128-битная соль).
   Встречающиеся строки старого формата "name|salt8|fnv8" ещё принимаются. */
#define SHADOW_BUF 8192
static char g_shadow[SHADOW_BUF];
static size_t g_shadow_len = 0;

#define PW_SALT_BYTES   16
#define PW_HASH_BYTES   32
#define PW_SALT_HEX     (PW_SALT_BYTES * 2)
#define PW_HASH_HEX     (PW_HASH_BYTES * 2)
#define PBKDF2_ITERS    60000u

/* ---- мелкие helper'ы ---- */

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void hex_encode(const uint8_t* in, size_t n, char* out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i]     = hx[in[i] >> 4];
        out[2 * i + 1] = hx[in[i] & 0x0F];
    }
    out[2 * n] = 0;
}

static int hex_decode(const char* in, size_t n, uint8_t* out, size_t out_cap) {
    if ((n & 1u) != 0 || n / 2 > out_cap) return -1;
    for (size_t i = 0; i < n / 2; i++) {
        int hi = hexval(in[2 * i]);
        int lo = hexval(in[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(n / 2);
}

/* Криптографически стойкая соль из CSPRNG ядра. */
static void gen_salt(char* out) {
    uint8_t s[PW_SALT_BYTES];
    rng_bytes(s, sizeof(s));
    hex_encode(s, sizeof(s), out);
}

static void hash_password(const char* salt_hex, const char* password,
                          uint32_t iters, char* out_hex) {
    uint8_t salt[PW_SALT_BYTES];
    uint8_t h[PW_HASH_BYTES];
    int sl = hex_decode(salt_hex, PW_SALT_HEX, salt, sizeof(salt));
    if (sl <= 0) sl = hex_decode(salt_hex, strlen(salt_hex), salt, sizeof(salt));
    if (sl < 0) { memset(salt, 0, sizeof(salt)); sl = 0; }
    pbkdf2_hmac_sha256(password, strlen(password), salt, (size_t)sl, iters, h);
    hex_encode(h, sizeof(h), out_hex);
}

/* Сравнение за постоянное время (не даём таймингам утечь совпадение). */
static bool ct_equal(const char* a, const char* b, size_t n) {
    unsigned char d = 0;
    for (size_t i = 0; i < n; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}

/* Устаревший FNV-1a 32 бита — только для чтения старых записей shadow. */
static uint32_t fnv_password(const char* salt, const char* password) {
    uint32_t h = 2166136261u;
    size_t i = 0;
    while (salt[i]) { h ^= (uint32_t)(uint8_t)salt[i++]; h *= 16777619u; }
    i = 0;
    while (password[i]) { h ^= (uint32_t)(uint8_t)password[i++]; h *= 16777619u; }
    return h;
}

/* Соберём строку: name|salt_hex|iterations|hash_hex */
static size_t shadow_line(const char* name, const char* salt_hex, uint32_t iters,
                          const char* hash_hex, char* out, size_t cap) {
    size_t o = 0;
    char its[12];
    int it = 0;
    uint32_t v = iters ? iters : 1;
    while (v && it < 11) { its[it++] = (char)('0' + v % 10); v /= 10; }
    char its_rev[12];
    for (int k = 0; k < it; k++) its_rev[k] = its[it - 1 - k];
    its_rev[it] = 0;
    const char* parts[4] = { name, salt_hex, its_rev, hash_hex };
    for (int p = 0; p < 4; p++) {
        if (p) { if (o + 1 < cap) out[o++] = '|'; }
        for (size_t i = 0; parts[p][i] && o + 1 < cap; i++) out[o++] = parts[p][i];
    }
    if (o < cap) out[o] = 0;
    return o;
}

static void clear_users(void) {
    for (int i = 0; i < UMAX_USERS; i++) {
        memset(&g_users[i], 0, sizeof(struct user_record));
        g_users[i].valid = false;
    }
    g_user_count = 0;
    g_shadow[0] = 0;
    g_shadow_len = 0;
}

static const char* shadow_for(const char* name) {
    /* Ищем строку "name|..." в g_shadow. */
    size_t r = 0;
    while (r < g_shadow_len) {
        size_t line_start = r;
        while (r < g_shadow_len && g_shadow[r] != '\n') r++;
        size_t line_len = r - line_start;
        if (line_len && g_shadow[line_start] != '#') {
            /* name до '|' */
            size_t sep = 0;
            while (sep < line_len && g_shadow[line_start + sep] != '|') sep++;
            if (sep == strlen(name) &&
                strncmp(g_shadow + line_start, name, sep) == 0) {
                g_shadow[r] = 0; /* временно терминируем строку */
                const char* line = g_shadow + line_start;
                g_shadow[r] = '\n'; /* вернуть обратно */
                return line;
            }
        }
        if (r < g_shadow_len) r++;
    }
    return 0;
}

int users_count(void) { return g_user_count; }
const struct user_record* users_get(int i) {
    if (i < 0 || i >= g_user_count) return 0;
    return &g_users[i];
}
const struct user_record* user_by_name(const char* name) {
    if (!name) return 0;
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && strcmp(g_users[i].name, name) == 0)
            return &g_users[i];
    return 0;
}
const struct user_record* user_by_uid(uint16_t uid) {
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && g_users[i].uid == uid)
            return &g_users[i];
    return 0;
}
int user_find(const char* name, struct user_record* out) {
    const struct user_record* u = user_by_name(name);
    if (!u || !out) return -1;
    *out = *u;
    return 0;
}

uint16_t users_next_uid(void) {
    uint16_t best = 1000;
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && g_users[i].uid >= best && g_users[i].uid < 65000)
            best = (uint16_t)(g_users[i].uid + 1);
    return best;
}

static int write_passwd_db(void) {
    static char newpw[SHADOW_BUF];
    size_t total = 0;
    for (int i = 0; i < g_user_count; i++) {
        const struct user_record* pu = &g_users[i];
        if (!pu->valid) continue;
        size_t o = total;
        size_t k;
        for (k = 0; pu->name[k] && o + k + 1 < sizeof(newpw) - 1; k++) newpw[o++] = pu->name[k];
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        if (o + 1 < sizeof(newpw)) newpw[o++] = 'x';
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        { char t[8]; int tt = 0; uint32_t v = pu->uid; if (v==0) t[tt++]='0'; else { char tb[8]; int tc=0; while(v>0){tb[tc++]='0'+(v%10);v/=10;} while(tc>0)t[tt++]=tb[--tc]; } if (o+tt<sizeof(newpw)){ memcpy(newpw+o,t,tt); o+=tt; } }
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        { char t[8]; int tt = 0; uint32_t v = pu->gid; if (v==0) t[tt++]='0'; else { char tb[8]; int tc=0; while(v>0){tb[tc++]='0'+(v%10);v/=10;} while(tc>0)t[tt++]=tb[--tc]; } if (o+tt<sizeof(newpw)){ memcpy(newpw+o,t,tt); o+=tt; } }
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        for (k = 0; pu->name[k] && o + k + 1 < sizeof(newpw) - 1; k++) newpw[o++] = pu->name[k]; /* comment поля */
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        for (k = 0; pu->home[k] && o + k + 1 < sizeof(newpw) - 1; k++) newpw[o++] = pu->home[k];
        if (o + 1 < sizeof(newpw)) newpw[o++] = ':';
        for (k = 0; pu->shell[k] && o + k + 1 < sizeof(newpw) - 1; k++) newpw[o++] = pu->shell[k];
        if (o + k + 1 < sizeof(newpw)) newpw[o++] = '\n';
        total = o;
    }
    if (total < sizeof(newpw)) newpw[total] = 0;
    return fs_write(PASSWD_PATH, newpw, total);
}

int user_add(const char* name, uint16_t uid, uint16_t gid, const char* home) {
    if (!name || !name[0] || g_user_count >= UMAX_USERS) return -1;
    if (user_by_name(name)) return -1;
    int slot = g_user_count;
    struct user_record* u = &g_users[slot];
    memset(u, 0, sizeof(*u));
    strncpy(u->name, name, UNAME_MAX - 1);
    u->uid = uid ? uid : users_next_uid();
    u->gid = gid ? gid : u->uid;
    strncpy(u->home, home && home[0] ? home : "/home/", UHOME_MAX - 1);
    strncpy(u->shell, "/bin/sh", USHELL_MAX - 1);
    u->valid = true;
    u->shadow = false;

    g_user_count++;
    if (write_passwd_db() != 0) {
        g_user_count--;
        return -1;
    }
    return (int)u->uid;
}

int user_del(const char* name) {
    if (!name || !name[0]) return -1;
    if (strcmp(name, "root") == 0) return -1; /* root нельзя удалить */
    int slot = -1;
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && strcmp(g_users[i].name, name) == 0) { slot = i; break; }
    if (slot < 0) return -1;
    /* убрать запись из shadow */
    {
        static char tmp[SHADOW_BUF];
        size_t tn = 0;
        size_t r = 0;
        while (r < g_shadow_len) {
            size_t ls = r;
            while (r < g_shadow_len && g_shadow[r] != '\n') r++;
            size_t ln = r - ls;
            size_t sep = 0;
            while (sep < ln && g_shadow[ls + sep] != '|') sep++;
            bool target = (sep == strlen(name) && strncmp(g_shadow + ls, name, sep) == 0);
            if (!target && tn + ln + 1 < sizeof(tmp)) {
                memcpy(tmp + tn, g_shadow + ls, ln); tn += ln;
                if (tn < sizeof(tmp)) tmp[tn++] = '\n';
            }
            if (r < g_shadow_len) r++;
        }
        if (tn < sizeof(tmp)) tmp[tn] = 0;
        memcpy(g_shadow, tmp, tn);
        g_shadow_len = tn;
        fs_write(SHADOW_PATH, g_shadow, g_shadow_len);
    }
    /* сдвинуть массив */
    for (int i = slot; i < g_user_count - 1; i++) g_users[i] = g_users[i + 1];
    g_user_count--;
    return write_passwd_db();
}

int user_mod(const char* name, const char* newname, uint16_t uid, uint16_t gid, const char* home) {
    if (!name || !name[0]) return -1;
    struct user_record* u = 0;
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && strcmp(g_users[i].name, name) == 0) { u = &g_users[i]; break; }
    if (!u) return -1;
    if (newname && newname[0]) {
        if (user_by_name(newname)) return -1;
        strncpy(u->name, newname, UNAME_MAX - 1);
    }
    if (uid) u->uid = uid;
    if (gid) u->gid = gid;
    if (home && home[0]) strncpy(u->home, home, UHOME_MAX - 1);
    return write_passwd_db();
}

static void write_shadow_file(void) {
    fs_write(SHADOW_PATH, g_shadow, g_shadow_len);
}

int user_set_password(const char* name, const char* password) {
    const struct user_record* u = user_by_name(name);
    if (!u) return -1;
    char salt[PW_SALT_HEX + 1];
    gen_salt(salt);
    char hash[PW_HASH_HEX + 1];
    hash_password(salt, password, PBKDF2_ITERS, hash);
    char line[UHASH_LEN];
    size_t ll = shadow_line(name, salt, PBKDF2_ITERS, hash, line, sizeof(line));

    /* Заменить или дописать строку в g_shadow. */
    static char tmp[SHADOW_BUF];
    size_t tn = 0;
    size_t r = 0;
    while (r < g_shadow_len) {
        size_t ls = r;
        while (r < g_shadow_len && g_shadow[r] != '\n') r++;
        size_t ln = r - ls;
        bool is_target = true;
        size_t sep = 0;
        while (sep < ln && g_shadow[ls + sep] != '|') sep++;
        if (sep != strlen(name) || strncmp(g_shadow + ls, name, sep) != 0) is_target = false;
        if (is_target) {
            /* пропускаем старую, вставим новую ниже */
            if (r < g_shadow_len) r++;
            continue;
        }
        if (tn + ln + 1 < sizeof(tmp)) { memcpy(tmp + tn, g_shadow + ls, ln); tn += ln; if (tn < sizeof(tmp)) tmp[tn++] = '\n'; }
        if (r < g_shadow_len) r++;
    }
    if (tn + ll + 1 < sizeof(tmp)) { memcpy(tmp + tn, line, ll); tn += ll; if (tn < sizeof(tmp)) tmp[tn++] = '\n'; }
    if (tn >= sizeof(tmp)) tn = sizeof(tmp) - 1;
    tmp[tn] = 0;
    memcpy(g_shadow, tmp, tn);
    g_shadow_len = tn;
    write_shadow_file();

    /* отметим в памяти */
    for (int i = 0; i < g_user_count; i++)
        if (g_users[i].valid && strcmp(g_users[i].name, name) == 0)
            g_users[i].shadow = true;
    return 0;
}

bool user_check_password(const char* name, const char* password) {
    const struct user_record* u = user_by_name(name);
    if (!u) return false;
    const char* line = shadow_for(name);
    if (!line) {
        /* Нет записи в shadow → разрешён только ПУСТОЙ пароль (dev/root),
           иначе это обход авторизации любым паролем. */
        return (password == 0 || password[0] == 0);
    }
    if (!password) password = "";
    /* line = name|salt|iterations|hash (новый) или name|salt|hash (старый) */
    size_t p = 0;
    while (line[p] && line[p] != '|') p++;
    if (line[p] != '|') return false;
    p++;

    size_t s0 = p;
    while (line[p] && line[p] != '|' && line[p] != '\n') p++;
    size_t sl = p - s0;
    if (line[p] != '|' || sl == 0 || sl > 64) return false;
    char salt[65];
    for (size_t i = 0; i < sl; i++) salt[i] = line[s0 + i];
    salt[sl] = 0;
    p++;

    size_t f0 = p;
    while (line[p] && line[p] != '|' && line[p] != '\n') p++;
    size_t fl = p - f0;
    char field[80];
    if (fl == 0 || fl >= sizeof(field)) return false;
    for (size_t i = 0; i < fl; i++) field[i] = line[f0 + i];
    field[fl] = 0;

    if (line[p] == '|') {
        /* Новый формат: iterations | PBKDF2-хеш (64 hex). */
        uint32_t iters = 0;
        for (size_t i = 0; i < fl; i++) {
            if (field[i] < '0' || field[i] > '9') return false;
            iters = iters * 10u + (uint32_t)(field[i] - '0');
            if (iters > 10000000u) return false;
        }
        if (iters < 1000u) return false;
        p++;
        size_t h0 = p;
        while (line[p] && line[p] != '\n' && line[p] != '|') p++;
        size_t hl = p - h0;
        if (hl != PW_HASH_HEX) return false;
        char want[PW_HASH_HEX + 1];
        for (size_t i = 0; i < hl; i++) want[i] = line[h0 + i];
        want[hl] = 0;
        char got[PW_HASH_HEX + 1];
        hash_password(salt, password, iters, got);
        return ct_equal(got, want, PW_HASH_HEX);
    }

    /* Старый формат: 8-hex FNV-1a. Только проверка, новые пароли — PBKDF2. */
    if (fl != 8) return false;
    uint32_t want = 0;
    for (size_t i = 0; i < 8; i++) {
        int hv = hexval(field[i]);
        if (hv < 0) return false;
        want = (want << 4) | (uint32_t)hv;
    }
    if (fnv_password(salt, password) != want) return false;
    /* Успешный вход по старому FNV-1a-хэшу: сразу перехешируем пароль в
       PBKDF2-HMAC-SHA256 и сохраняем /etc/shadow (одноразовая миграция). */
    user_set_password(name, password);
    return true;
}

static void create_default_users(void) {
    /* root: uid 0, без пароля (dev-режим) */
    static char pw[SHADOW_BUF];
    size_t n = 0;
    const char* rootline =
        "root:x:0:0:root:/root:/bin/sh\n"
        "demo:x:1000:1000:demo:/home/demo:/bin/sh\n";
    size_t rl = strlen(rootline);
    memcpy(pw, rootline, rl);
    n = rl;

    fs_write(PASSWD_PATH, pw, n);

    /* demo с паролем "demo" */
    char salt[PW_SALT_HEX + 1];
    gen_salt(salt);
    char hash[PW_HASH_HEX + 1];
    hash_password(salt, "demo", PBKDF2_ITERS, hash);
    char line[UHASH_LEN];
    size_t ll = shadow_line("demo", salt, PBKDF2_ITERS, hash, line, sizeof(line));
    static char sh[SHADOW_BUF];
    size_t sn = 0;
    memcpy(sh + sn, line, ll); sn += ll;
    sh[sn++] = '\n';
    sh[sn] = 0;
    fs_write(SHADOW_PATH, sh, sn);
}

int users_init(void) {
    clear_users();
    /* Также загружаем группы. */
    for (int i = 0; i < GMAX_GROUPS; i++) memset(&g_groups[i], 0, sizeof(struct group_record));
    g_group_count = 0;

    static char pw[SHADOW_BUF];
    int pr = fs_read(PASSWD_PATH, pw, sizeof(pw) - 1);
    if (pr <= 0) {
        create_default_users();
        pr = fs_read(PASSWD_PATH, pw, sizeof(pw) - 1);
        if (pr <= 0) return -1;
    }
    pw[pr < (int)sizeof(pw) ? pr : (int)sizeof(pw) - 1] = 0;

    /* parse passwd — токенизация по ':' */
    size_t pos = 0;
    while (pos < (size_t)pr && g_user_count < UMAX_USERS) {
        size_t ls = pos;
        while (pos < (size_t)pr && pw[pos] != '\n') pos++;
        size_t ln = pos - ls;
        if (ln && pw[ls] != '#') {
            char fline[256];
            size_t fl = ln;
            if (fl >= sizeof(fline)) fl = sizeof(fline) - 1;
            memcpy(fline, pw + ls, fl);
            fline[fl] = 0;
            /* разбиваем по ':' */
            char* f[7];
            int nf = 0;
            char* p = fline;
            f[nf++] = p;
            while (*p && nf < 7) {
                if (*p == ':') { *p = 0; f[nf++] = p + 1; }
                p++;
            }
            if (nf >= 4) {
                char f2[UNAME_MAX], f4[UHOME_MAX], f5[USHELL_MAX];
                strncpy(f2, f[0], UNAME_MAX - 1); f2[UNAME_MAX - 1] = 0;
                /* Поддержка 7-полевого (name:x:uid:gid:comment:home:shell)
                   и 6-полевого (name:x:uid:gid:home:shell) формата. */
                int home_idx = 5, shell_idx = 6;
                if (nf == 6)      { home_idx = 4; shell_idx = 5; }
                else if (nf == 5) { home_idx = 4; shell_idx = -1; }
                strncpy(f4, (home_idx >= 0 && home_idx < nf) ? f[home_idx] : "/home/", UHOME_MAX - 1);
                f4[UHOME_MAX - 1] = 0;
                strncpy(f5, (shell_idx >= 0 && shell_idx < nf) ? f[shell_idx] : "/bin/sh", USHELL_MAX - 1);
                f5[USHELL_MAX - 1] = 0;
                uint16_t uid = 0, gid = 0;
                const char* us = f[2];
                while (*us >= '0' && *us <= '9') { uid = (uint16_t)(uid * 10 + (*us - '0')); us++; }
                us = f[3];
                while (*us >= '0' && *us <= '9') { gid = (uint16_t)(gid * 10 + (*us - '0')); us++; }
                struct user_record* u = &g_users[g_user_count];
                memset(u, 0, sizeof(*u));
                strncpy(u->name, f2, UNAME_MAX - 1);
                u->uid = uid; u->gid = gid;
                strncpy(u->home, f4, UHOME_MAX - 1);
                strncpy(u->shell, f5, USHELL_MAX - 1);
                u->valid = true;
                g_user_count++;
            }
        }
        if (pos < (size_t)pr) pos++;
    }

    /* load shadow */
    int sr = fs_read(SHADOW_PATH, g_shadow, sizeof(g_shadow) - 1);
    if (sr > 0) {
        g_shadow[sr < (int)sizeof(g_shadow) ? sr : (int)sizeof(g_shadow) - 1] = 0;
        g_shadow_len = (size_t)sr;
    } else {
        g_shadow[0] = 0;
        g_shadow_len = 0;
    }

    /* отметить наличие пароля */
    for (int i = 0; i < g_user_count; i++) {
        if (shadow_for(g_users[i].name)) g_users[i].shadow = true;
    }

    /* Создаём домашние каталоги пользователей (если ещё нет) и отдаём их владельцу. */
    for (int i = 0; i < g_user_count; i++) {
        if (g_users[i].home[0]) {
            struct fs_stat st;
            if (fs_stat(g_users[i].home, &st) != 0) {
                fs_create_dir(g_users[i].home);
            }
            /* владелец home — сам пользователь (root может chown) */
            fs_chown(g_users[i].home, g_users[i].uid, g_users[i].gid);
        }
    }

    return g_user_count;
}

void user_auth_dump(void) {
    extern void terminal_writestring(const char*);
    extern void terminal_putchar(char);
    char num[12];
    int n;
    terminal_writestring("\n[USERS] count=");
    n = g_user_count;
    int np = 0;
    if (n == 0) num[np++] = '0';
    else { char tmp[12]; int t = 0; while (n > 0 && t < 11) { tmp[t++] = '0' + (n % 10); n /= 10; } while (t > 0) num[np++] = tmp[--t]; }
    num[np] = 0;
    terminal_writestring(num);
    for (int i = 0; i < g_user_count; i++) {
        terminal_writestring("\n  ");
        terminal_writestring(g_users[i].name);
        terminal_writestring(" uid=");
        int v = g_users[i].uid;
        np = 0;
        if (v == 0) num[np++] = '0';
        else { char tmp[12]; int t = 0; while (v > 0 && t < 11) { tmp[t++] = '0' + (v % 10); v /= 10; } while (t > 0) num[np++] = tmp[--t]; }
        num[np] = 0;
        terminal_writestring(num);
        terminal_writestring(" home=");
        terminal_writestring(g_users[i].home);
        terminal_writestring(g_users[i].shadow ? " [pw]" : " [nopw]");
    }
    (void)terminal_putchar;
}

/* ---- Группы (/etc/group = name:gid:members) ---- */

static int write_group_db(void) {
    static char out[SHADOW_BUF];
    size_t total = 0;
    for (int i = 0; i < g_group_count; i++) {
        const struct group_record* g = &g_groups[i];
        if (!g->valid) continue;
        size_t o = total, k;
        for (k = 0; g->name[k] && o + k + 1 < sizeof(out) - 1; k++) out[o++] = g->name[k];
        if (o + 1 < sizeof(out)) out[o++] = ':';
        { char t[8]; int tt = 0; uint32_t v = g->gid; if (v==0) t[tt++]='0'; else { char tb[8]; int tc=0; while(v>0){tb[tc++]='0'+(v%10);v/=10;} while(tc>0)t[tt++]=tb[--tc]; } if (o+tt<sizeof(out)){ memcpy(out+o,t,tt); o+=tt; } }
        if (o + 1 < sizeof(out)) out[o++] = ':';
        for (k = 0; g->members[k] && o + k + 1 < sizeof(out) - 1; k++) out[o++] = g->members[k];
        if (o + k + 1 < sizeof(out)) out[o++] = '\n';
        total = o;
    }
    if (total < sizeof(out)) out[total] = 0;
    return fs_write(GROUP_PATH, out, total);
}

static void create_default_groups(void) {
    const char* data =
        "root:0:root\n"
        "demo:1000:demo\n";
    fs_write(GROUP_PATH, data, strlen(data));
}

int groups_init(void) {
    for (int i = 0; i < GMAX_GROUPS; i++) memset(&g_groups[i], 0, sizeof(struct group_record));
    g_group_count = 0;
    static char buf[SHADOW_BUF];
    int r = fs_read(GROUP_PATH, buf, sizeof(buf) - 1);
    if (r <= 0) {
        create_default_groups();
        r = fs_read(GROUP_PATH, buf, sizeof(buf) - 1);
        if (r <= 0) return -1;
    }
    buf[r < (int)sizeof(buf) ? r : (int)sizeof(buf) - 1] = 0;
    size_t pos = 0;
    while (pos < (size_t)r && g_group_count < GMAX_GROUPS) {
        size_t ls = pos;
        while (pos < (size_t)r && buf[pos] != '\n') pos++;
        size_t ln = pos - ls;
        if (ln && buf[ls] != '#') {
            char line[128];
            size_t fl = ln;
            if (fl >= sizeof(line)) fl = sizeof(line) - 1;
            memcpy(line, buf + ls, fl);
            line[fl] = 0;
            char* f[3];
            int nf = 0;
            char* p = line;
            f[nf++] = p;
            while (*p && nf < 3) { if (*p == ':') { *p = 0; f[nf++] = p + 1; } p++; }
            if (nf >= 2) {
                struct group_record* g = &g_groups[g_group_count];
                strncpy(g->name, f[0], GNAME_MAX - 1);
                uint16_t gid = 0;
                const char* us = f[1];
                while (*us >= '0' && *us <= '9') { gid = (uint16_t)(gid * 10 + (*us - '0')); us++; }
                g->gid = gid;
                if (nf >= 3) strncpy(g->members, f[2], sizeof(g->members) - 1);
                g->valid = true;
                g_group_count++;
            }
        }
        if (pos < (size_t)r) pos++;
    }
    return g_group_count;
}

int groups_count(void) { return g_group_count; }
const struct group_record* groups_get(int i) {
    if (i < 0 || i >= g_group_count) return 0;
    return &g_groups[i];
}
const struct group_record* group_by_gid(uint16_t gid) {
    for (int i = 0; i < g_group_count; i++)
        if (g_groups[i].valid && g_groups[i].gid == gid) return &g_groups[i];
    return 0;
}
const struct group_record* group_by_name(const char* name) {
    for (int i = 0; i < g_group_count; i++)
        if (g_groups[i].valid && strcmp(g_groups[i].name, name) == 0) return &g_groups[i];
    return 0;
}
uint16_t groups_next_gid(void) {
    uint16_t best = 1000;
    for (int i = 0; i < g_group_count; i++)
        if (g_groups[i].valid && g_groups[i].gid >= best && g_groups[i].gid < 65000)
            best = (uint16_t)(g_groups[i].gid + 1);
    return best;
}
const char* gid_to_group_name(uint16_t gid) {
    const struct group_record* g = group_by_gid(gid);
    return g ? g->name : 0;
}
int group_add(const char* name, uint16_t gid) {
    if (!name || !name[0] || g_group_count >= GMAX_GROUPS) return -1;
    if (group_by_name(name)) return -1;
    struct group_record* g = &g_groups[g_group_count];
    memset(g, 0, sizeof(*g));
    strncpy(g->name, name, GNAME_MAX - 1);
    g->gid = gid ? gid : groups_next_gid();
    g->valid = true;
    g_group_count++;
    return write_group_db();
}
