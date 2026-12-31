// M6: SSHv2 server (RFC 4253 transport, 4252 userauth, 4254 connection).
//
// Algorithms: kex=curve25519-sha256 (+ strict-kex), hostkey=ssh-ed25519,
//             cipher=chacha20-poly1305@openssh.com, compression=none.
//
// Auth: "password" verified against /etc/shadow (PBKDF2-HMAC-SHA256) in the
//       kernel, and "publickey" (ssh-ed25519) against
//       <home>/.ssh/authorized_keys (see docs/SSH.md).
//       "none" is not accepted. Runs a PTY-backed shell or `sh -c <cmd>`.
//
// Host key: random Ed25519 seed persisted in /etc/ssh_host_ed25519_key.
//
// Limits: one client at a time, 6 auth attempts, 120 s for handshake/auth.
#include "lib/libk.h"

#define SSH_PORT 22
#define SSHV     "SSH-2.0-KnitOS_1.0"

#define SSH_MAX_PKT      33000u  /* max SSH packet_length we accept          */
#define SSH_KEXINIT_MAX  8192u   /* max cleartext KEXINIT we accept          */
#define SSH_MAX_SEND     4096u   /* max plaintext payload we send            */
#define SSH_CHAN_MAXPKT  32768u  /* RFC 4254 minimum we advertise            */
#define SSH_WINDOW_INIT  (1u << 30)
#define SSH_AUTH_TRIES   6
#define SSH_IDLE_CHUNKS  16      /* ~120 s of silence during handshake/auth:
                                    kernel sys_recv(30 s) returns after ~7.5 s */
#define SSH_RECV_TIMEOUT 30000

#define MSG_DISCONNECT      1
#define MSG_IGNORE          2
#define MSG_UNIMPLEMENTED   3
#define MSG_DEBUG           4
#define MSG_SERVICE_REQUEST 5
#define MSG_SERVICE_ACCEPT  6
#define MSG_KEXINIT         20
#define MSG_NEWKEYS         21
#define MSG_KEX_ECDH_INIT   30
#define MSG_KEX_ECDH_REPLY  31
#define MSG_USERAUTH_REQUEST 50
#define MSG_USERAUTH_FAILURE 51
#define MSG_USERAUTH_SUCCESS 52
#define MSG_USERAUTH_BANNER 53
#define MSG_USERAUTH_PK_OK  60
#define MSG_GLOBAL_REQUEST  80
#define MSG_REQUEST_SUCCESS 81
#define MSG_REQUEST_FAILURE 82
#define MSG_CHANNEL_OPEN    90
#define MSG_CHANNEL_OPEN_CONFIRMATION 91
#define MSG_CHANNEL_OPEN_FAILURE 92
#define MSG_CHANNEL_WINDOW_ADJUST 93
#define MSG_CHANNEL_DATA    94
#define MSG_CHANNEL_EOF     96
#define MSG_CHANNEL_CLOSE   97
#define MSG_CHANNEL_REQUEST 98
#define MSG_CHANNEL_SUCCESS 99
#define MSG_CHANNEL_FAILURE 100

/* ---------------- /etc/ssh/sshd.conf ---------------- */
#define SSH_CONF_PATH "/etc/ssh/sshd.conf"

struct ssh_cfg {
    int port;
    int password_auth;
    int pubkey_auth;
    int permit_root;
    int max_sessions;
    char banner[160];
};
static struct ssh_cfg g_cfg;
static char g_methods[40];

static char lc_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}
static int ci_eq(const char* a, const char* b) {
    while (*a && *b) {
        if (lc_ascii(*a) != lc_ascii(*b)) return 0;
        a++; b++;
    }
    return lc_ascii(*a) == lc_ascii(*b);
}
static int cfg_yesno(const char* v) {
    return ci_eq(v, "yes") || ci_eq(v, "on") || ci_eq(v, "true") || strcmp(v, "1") == 0;
}
static int cfg_uint(const char* s, int defval) {
    int v = 0, any = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; any = 1; if (v > 1000000) break; }
    return any ? v : defval;
}
static void cfg_defaults(void) {
    g_cfg.port = SSH_PORT;
    g_cfg.password_auth = 1;
    g_cfg.pubkey_auth = 1;
    g_cfg.permit_root = 1;
    g_cfg.max_sessions = 4;
    g_cfg.banner[0] = 0;
}
static void cfg_apply(const char* key, const char* val) {
    if (ci_eq(key, "Port")) {
        int p = cfg_uint(val, 0);
        if (p >= 1 && p <= 65535) g_cfg.port = p;
    } else if (ci_eq(key, "PasswordAuthentication")) {
        g_cfg.password_auth = cfg_yesno(val);
    } else if (ci_eq(key, "PubkeyAuthentication")) {
        g_cfg.pubkey_auth = cfg_yesno(val);
    } else if (ci_eq(key, "PermitRootLogin")) {
        g_cfg.permit_root = cfg_yesno(val);
    } else if (ci_eq(key, "MaxSessions")) {
        int n = cfg_uint(val, 0);
        if (n < 1) n = 1;
        if (n > 6) n = 6;   /* KPTY_MAX=8 и TASK_MAX=32 */
        g_cfg.max_sessions = n;
    } else if (ci_eq(key, "Banner")) {
        int i = 0;
        while (val[i] && i + 1 < (int)sizeof(g_cfg.banner)) { g_cfg.banner[i] = val[i]; i++; }
        g_cfg.banner[i] = 0;
    }
}
static void load_config(void) {
    cfg_defaults();
    int fd = (int)sys_open(SSH_CONF_PATH, O_RDONLY, 0);
    if (fd < 0) return;
    static char buf[2048];
    long n = sys_read(fd, buf, sizeof(buf) - 1);
    sys_close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    char* p = buf;
    while (*p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') { *p = 0; p++; }
        int len = (int)strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
            line[--len] = 0;
        char* s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#' || *s == ';') continue;
        char* sep = s;
        while (*sep && *sep != ' ' && *sep != '\t' && *sep != '=') sep++;
        char* val = sep;
        if (*sep == '=') { *sep = 0; val = sep + 1; }
        else if (*sep) { *sep = 0; val = sep + 1; }
        while (*val == ' ' || *val == '\t') val++;
        cfg_apply(s, val);
    }
}

static const char* auth_methods(void) {
    g_methods[0] = 0;
    if (g_cfg.password_auth) strcpy(g_methods, "password");
    if (g_cfg.pubkey_auth) {
        if (g_methods[0]) strcat(g_methods, ",");
        strcat(g_methods, "publickey");
    }
    return g_methods;
}

static int eq_token(const uint8_t* p, uint32_t n, const char* s) {
    size_t l = strlen(s);
    return n == l && memcmp(p, s, l) == 0;
}

/* ---------------- byte buffer ---------------- */
struct buf { uint8_t* p; uint32_t len; uint32_t cap; };
static void bw_u8(struct buf* b, uint8_t v) { if (b->len < b->cap) b->p[b->len++] = v; }
static void bw_u32(struct buf* b, uint32_t v) {
    bw_u8(b, (uint8_t)(v >> 24)); bw_u8(b, (uint8_t)(v >> 16));
    bw_u8(b, (uint8_t)(v >> 8));  bw_u8(b, (uint8_t)v);
}
static void bw_raw(struct buf* b, const void* d, uint32_t n) {
    if (b->len + n > b->cap) n = b->cap - b->len;
    memcpy(b->p + b->len, d, n); b->len += n;
}
static void bw_str(struct buf* b, const void* d, uint32_t n) { bw_u32(b, n); bw_raw(b, d, n); }
static void bw_mpint(struct buf* b, const uint8_t* d, uint32_t n) {
    uint32_t i = 0;
    while (i < n && d[i] == 0) i++;
    uint32_t m = n - i;
    if (m == 0) { bw_u32(b, 0); return; }
    int pad = (d[i] & 0x80) ? 1 : 0;
    bw_u32(b, m + (uint32_t)pad);
    if (pad) bw_u8(b, 0);
    bw_raw(b, d + i, m);
}

struct br { const uint8_t* p; uint32_t len; uint32_t pos; };
static uint8_t br_u8(struct br* r) { return r->pos < r->len ? r->p[r->pos++] : 0; }
static uint32_t br_u32(struct br* r) { uint32_t v = 0; for (int i = 0; i < 4; i++) v = (v << 8) | br_u8(r); return v; }
/* Строка SSH (u32 длина + байты) с проверкой границ. */
static const uint8_t* br_string(struct br* r, uint32_t* outn) {
    if (r->pos + 4 > r->len) { r->pos = r->len; *outn = 0; return r->p + r->len; }
    uint32_t n = br_u32(r);
    if (n > r->len - r->pos) { r->pos = r->len; *outn = 0; return r->p + r->len; }
    const uint8_t* d = r->p + r->pos; r->pos += n; *outn = n; return d;
}

/* ---------------- SHA-256 accumulator ---------------- */
struct shactx { uint8_t buf[24576]; uint32_t len; int overflow; };
static void sha_init(struct shactx* s) { s->len = 0; s->overflow = 0; }
static void sha_add(struct shactx* s, const void* d, uint32_t n) {
    if (n > sizeof(s->buf) - s->len) { s->overflow = 1; return; }
    memcpy(s->buf + s->len, d, n); s->len += n;
}
static void sha_add_mpint(struct shactx* s, const uint8_t* d, uint32_t n) {
    uint8_t tmp[300]; struct buf b; b.p = tmp; b.len = 0; b.cap = sizeof(tmp);
    bw_mpint(&b, d, n);
    sha_add(s, tmp, b.len);
}
static void sha_add_str(struct shactx* s, const uint8_t* d, uint32_t n) {
    uint8_t hdr[4] = { (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
    sha_add(s, hdr, 4);
    sha_add(s, d, n);
}
static int sha_final(struct shactx* s, uint8_t out[32]) {
    if (s->overflow) return -1;
    return kc_sha256(s->buf, s->len, out) == 32 ? 0 : -1;
}

/* ---------------- socket I/O ---------------- */
static int send_all(int fd, const void* buf, int n) {
    const uint8_t* p = (const uint8_t*)buf;
    int sent = 0, stalls = 0;
    while (sent < n) {
        long r = sys_send(fd, p + sent, (unsigned long)(n - sent));
        if (r < 0) return -1;
        if (r == 0) {
            /* Окно получателя закрыто: ждём, но не бесконечно. */
            if (++stalls > 30000) return -1;
            sys_sleep(2);
            continue;
        }
        stalls = 0;
        sent += (int)r;
    }
    return 0;
}

/* g_idle_chunks < 0 — ждать бесконечно; иначе N таймаутов по 30 с. */
static int g_idle_chunks = SSH_IDLE_CHUNKS;
static int recv_all(int fd, void* buf, int n) {
    uint8_t* p = (uint8_t*)buf;
    int got = 0, timeouts = 0;
    while (got < n) {
        long r = sys_recv(fd, p + got, (unsigned long)(n - got), SSH_RECV_TIMEOUT);
        if (r < 0) return -1;                  /* закрыто/ошибка */
        if (r == 0) {                           /* таймаут */
            if (g_idle_chunks < 0) continue;
            if (++timeouts > g_idle_chunks) return -1;
            continue;
        }
        timeouts = 0;
        got += (int)r;
    }
    return got;
}

/* ---------------- connection state ---------------- */
static int g_fd = -1;
static uint32_t g_seq_in, g_seq_out;
static int g_encrypted;
static uint8_t g_key_c2s[64], g_key_s2c[64];
static uint32_t g_chan; /* client channel id */
static uint32_t g_maxpkt = 32768;
static uint8_t g_pending[SSH_KEXINIT_MAX];
static uint32_t g_pending_len;
static int g_has_pending;
static char g_user[64];
static char g_home[160];
static uint16_t g_shell_uid;
static uint16_t g_shell_gid;
static int g_strict_kex;
static uint8_t g_host_pk[32], g_host_sk[64];
static uint8_t g_sid[32];
static uint8_t g_k[32];
static uint8_t g_ic[SSH_KEXINIT_MAX], g_is[SSH_KEXINIT_MAX];
static uint32_t g_ic_len, g_is_len;
static char g_vc[64], g_vs[64];

/* chacha20-poly1305@openssh.com.
   OpenSSH: key[0..31] = K_2 (payload + poly key), key[32..63] = K_1 (length).
   Nonce = 64-bit big-endian sequence number. */
static void ossh_nonce(uint8_t nonce[12], uint32_t seq) {
    for (int i = 0; i < 12; i++) nonce[i] = 0;
    nonce[8]  = (uint8_t)(seq >> 24);
    nonce[9]  = (uint8_t)(seq >> 16);
    nonce[10] = (uint8_t)(seq >> 8);
    nonce[11] = (uint8_t)(seq);
}

static int ossh_encrypt(uint8_t* out, const uint8_t* payload, uint32_t plen,
                        const uint8_t* key, uint32_t seq) {
    if (plen > SSH_MAX_SEND) return -1;
    const uint8_t* k_len = key + 32;  /* header key: packet length */
    const uint8_t* k_pl = key;        /* main key: payload AEAD */
    static uint8_t zero[64];
    uint8_t nonce[12];
    ossh_nonce(nonce, seq);
    uint8_t lenb[4] = { (uint8_t)(plen >> 24), (uint8_t)(plen >> 16),
                        (uint8_t)(plen >> 8), (uint8_t)plen };
    uint8_t enc_len[4];
    kc_chacha20(enc_len, lenb, 4, k_len, nonce, 0);
    uint8_t polykey[64];
    kc_chacha20(polykey, zero, 64, k_pl, nonce, 0);
    static uint8_t enc_pl[SSH_MAX_SEND];
    kc_chacha20(enc_pl, payload, plen, k_pl, nonce, 1);
    static uint8_t macbuf[4 + SSH_MAX_SEND];
    memcpy(macbuf, enc_len, 4);
    memcpy(macbuf + 4, enc_pl, plen);
    uint8_t tag[16];
    kc_poly1305(tag, macbuf, 4 + plen, polykey);
    memcpy(out, enc_len, 4);
    memcpy(out + 4, enc_pl, plen);
    memcpy(out + 4 + plen, tag, 16);
    return 0;
}

static int ossh_decrypt(uint8_t* out, const uint8_t* enclen, const uint8_t* in,
                        uint32_t plen, const uint8_t* key, uint32_t seq) {
    if (plen > SSH_MAX_PKT) return -1;
    const uint8_t* k_pl = key;
    static uint8_t zero[64];
    uint8_t nonce[12];
    ossh_nonce(nonce, seq);
    uint8_t polykey[64];
    kc_chacha20(polykey, zero, 64, k_pl, nonce, 0);
    static uint8_t macbuf[4 + SSH_MAX_PKT];
    memcpy(macbuf, enclen, 4);
    memcpy(macbuf + 4, in, plen);
    uint8_t tag[16];
    kc_poly1305(tag, macbuf, 4 + plen, polykey);
    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= tag[i] ^ in[plen + i];
    if (diff != 0) return -1;
    kc_chacha20(out, in, plen, k_pl, nonce, 1);
    return 0;
}

static int ssh_send(const uint8_t* payload, uint32_t plen) {
    if (plen > SSH_MAX_SEND - 5) return -1;
    static uint8_t pkt[4 + SSH_MAX_SEND + 16];
    uint32_t pad;
    if (!g_encrypted) {
        /* cleartext: (4 + packet_length) % 8 == 0 */
        pad = 8 - ((plen + 5) % 8);
    } else {
        /* chacha20-poly1305: the encrypted part is packet_length bytes,
           so OpenSSH requires packet_length % 8 == 0. */
        pad = 8 - ((plen + 1) % 8);
    }
    if (pad < 4) pad += 8;
    uint32_t packet_len = 1 + plen + pad;
    if (packet_len > SSH_MAX_SEND) return -1;
    static uint8_t body[SSH_MAX_SEND];
    body[0] = (uint8_t)pad;
    memcpy(body + 1, payload, plen);
    uint8_t rnd[256];
    kc_random(rnd, pad);
    memcpy(body + 1 + plen, rnd, pad);
    if (!g_encrypted) {
        uint8_t hdr[4] = { (uint8_t)(packet_len >> 24), (uint8_t)(packet_len >> 16),
                           (uint8_t)(packet_len >> 8), (uint8_t)packet_len };
        memcpy(pkt, hdr, 4);
        memcpy(pkt + 4, body, packet_len);
        if (send_all(g_fd, pkt, 4 + (int)packet_len) < 0) return -1;
    } else {
        if (ossh_encrypt(pkt, body, packet_len, g_key_s2c, g_seq_out) < 0) return -1;
        if (send_all(g_fd, pkt, 4 + (int)packet_len + 16) < 0) return -1;
    }
    g_seq_out++;
    return 0;
}

static int ssh_recv(uint8_t* out, uint32_t outcap, uint32_t* outlen) {
    uint8_t lenbuf[4];
    if (recv_all(g_fd, lenbuf, 4) < 0) return -1;
    uint32_t packet_len;
    if (!g_encrypted) {
        packet_len = ((uint32_t)lenbuf[0] << 24) | ((uint32_t)lenbuf[1] << 16) |
                     ((uint32_t)lenbuf[2] << 8) | lenbuf[3];
    } else {
        uint8_t dec[4], nonce[12];
        ossh_nonce(nonce, g_seq_in);
        kc_chacha20(dec, lenbuf, 4, g_key_c2s + 32, nonce, 0);
        packet_len = ((uint32_t)dec[0] << 24) | ((uint32_t)dec[1] << 16) |
                     ((uint32_t)dec[2] << 8) | dec[3];
    }
    if (packet_len < 5 || packet_len > SSH_MAX_PKT) return -1;
    static uint8_t body[SSH_MAX_PKT + 16];
    if (recv_all(g_fd, body, (int)(packet_len + (g_encrypted ? 16 : 0))) < 0) return -1;
    static uint8_t plain[SSH_MAX_PKT];
    if (!g_encrypted) memcpy(plain, body, packet_len);
    else if (ossh_decrypt(plain, lenbuf, body, packet_len, g_key_c2s, g_seq_in) < 0) return -1;
    g_seq_in++;
    uint8_t pad = plain[0];
    if (pad < 4 || (uint32_t)pad + 1 > packet_len) return -1;
    uint32_t paylen = packet_len - 1 - pad;
    if (paylen == 0 || paylen > outcap) return -1;
    memcpy(out, plain + 1, paylen);
    *outlen = paylen;
    return 0;
}

static void send_disconnect(uint32_t reason, const char* desc) {
    uint8_t p[160]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
    bw_u8(&b, MSG_DISCONNECT);
    bw_u32(&b, reason);
    bw_str(&b, desc, (uint32_t)strlen(desc));
    bw_str(&b, "", 0);
    ssh_send(p, b.len);
}

/* ---------------- host key ---------------- */
static int host_key_init(void) {
    const char* path = "/etc/ssh_host_ed25519_key";
    uint8_t seed[32];
    int have = 0;
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd >= 0) {
        long n = sys_read(fd, seed, sizeof(seed));
        sys_close(fd);
        if (n == (long)sizeof(seed)) have = 1;
    }
    if (!have) {
        if (kc_random(seed, sizeof(seed)) != (int)sizeof(seed)) return -1;
        int w = (int)sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (w >= 0) {
            sys_write(w, seed, sizeof(seed));
            sys_close(w);
        }
    }
    if (kc_ed25519_keygen(seed, g_host_pk) != 32) return -1;
    memcpy(g_host_sk, seed, 32);
    memcpy(g_host_sk + 32, g_host_pk, 32);
    return 0;
}

/* ---------------- KEX ---------------- */
static int list_has(const uint8_t* list, uint32_t len, const char* name) {
    size_t nl = strlen(name);
    uint32_t i = 0;
    while (i < len) {
        uint32_t j = i;
        while (j < len && list[j] != ',') j++;
        if (j - i == nl && memcmp(list + i, name, nl) == 0) return 1;
        i = j + 1;
    }
    return 0;
}

static void build_kexinit(uint8_t* out, uint32_t* outlen) {
    static const char kex[] = "curve25519-sha256,kex-strict-s-v00@openssh.com";
    static const char hk[] = "ssh-ed25519";
    static const char enc[] = "chacha20-poly1305@openssh.com";
    static const char mac[] = "hmac-sha2-256";
    static const char comp[] = "none";
    struct buf b; b.p = out; b.len = 0; b.cap = 1024;
    bw_u8(&b, MSG_KEXINIT);
    uint8_t cookie[16]; kc_random(cookie, 16);
    bw_raw(&b, cookie, 16);
    bw_str(&b, kex, (uint32_t)strlen(kex));
    bw_str(&b, hk, (uint32_t)strlen(hk));
    bw_str(&b, enc, (uint32_t)strlen(enc)); bw_str(&b, enc, (uint32_t)strlen(enc));
    bw_str(&b, mac, (uint32_t)strlen(mac)); bw_str(&b, mac, (uint32_t)strlen(mac));
    bw_str(&b, comp, (uint32_t)strlen(comp)); bw_str(&b, comp, (uint32_t)strlen(comp));
    bw_str(&b, "", 0);   bw_str(&b, "", 0);
    bw_u8(&b, 0); bw_u32(&b, 0);
    *outlen = b.len;
}

static int parse_client_kexinit(const uint8_t* pkt, uint32_t plen, int* strict,
                                int* first_follows, int* first_is_curve) {
    if (plen < 1 + 16 + 4) return -1;
    struct br r; r.p = pkt; r.len = plen; r.pos = 1 + 16;
    uint32_t kl;
    const uint8_t* kex = br_string(&r, &kl);
    if (r.pos > plen) return -1;
    *strict = list_has(kex, kl, "kex-strict-c-v00@openssh.com");
    *first_is_curve = 0;
    if (kl >= 17 && memcmp(kex, "curve25519-sha256", 17) == 0 &&
        (kl == 17 || kex[17] == ','))
        *first_is_curve = 1;
    for (int i = 0; i < 9; i++) { uint32_t n; br_string(&r, &n); }
    if (r.pos + 5 > plen) return -1;
    *first_follows = br_u8(&r) != 0;
    return 0;
}

static int derive_key(uint8_t out[64], const uint8_t* H, char letter) {
    uint8_t k1[32];
    struct shactx s; sha_init(&s);
    sha_add_mpint(&s, g_k, 32);
    sha_add(&s, H, 32);
    sha_add(&s, &letter, 1);
    sha_add(&s, g_sid, 32);
    if (sha_final(&s, k1) != 0) return -1;
    struct shactx s2; sha_init(&s2);
    sha_add_mpint(&s2, g_k, 32);
    sha_add(&s2, H, 32);
    sha_add(&s2, k1, 32);
    if (sha_final(&s2, out + 32) != 0) return -1;
    memcpy(out, k1, 32);
    return 0;
}

static int recv_kex_packet(uint8_t* out, uint32_t cap, uint32_t* plen) {
    for (int i = 0; i < 8; i++) {
        if (ssh_recv(out, cap, plen) < 0) return -1;
        uint8_t t = out[0];
        if (t == MSG_IGNORE || t == MSG_DEBUG || t == MSG_UNIMPLEMENTED) {
            if (g_strict_kex) return -1;   /* strict KEX: только KEX-пакеты */
            continue;
        }
        return 0;
    }
    return -1;
}

static int do_kex(void) {
    static uint8_t pkt[SSH_KEXINIT_MAX];
    uint32_t plen;
    g_strict_kex = 0;
    if (recv_kex_packet(pkt, sizeof(pkt), &plen) < 0) return -1;
    if (pkt[0] != MSG_KEXINIT) return -1;
    memcpy(g_ic, pkt, plen); g_ic_len = plen;
    int strict = 0, first_follows = 0, first_is_curve = 0;
    if (parse_client_kexinit(pkt, plen, &strict, &first_follows, &first_is_curve) != 0)
        return -1;
    g_strict_kex = strict;

    uint8_t myk[1024]; uint32_t myklen;
    build_kexinit(myk, &myklen);
    memcpy(g_is, myk, myklen); g_is_len = myklen;
    if (ssh_send(myk, myklen) < 0) return -1;

    /* Если клиент угадал не тот kex-пакет, по RFC его нужно пропустить. */
    if (first_follows && !first_is_curve) {
        if (ssh_recv(pkt, sizeof(pkt), &plen) < 0) return -1;
    }

    if (recv_kex_packet(pkt, sizeof(pkt), &plen) < 0) return -1;
    if (pkt[0] != MSG_KEX_ECDH_INIT) return -1;
    struct br r; r.p = pkt; r.len = plen; r.pos = 1;
    uint32_t qclen;
    const uint8_t* qc = br_string(&r, &qclen);
    if (qclen != 32 || r.pos > plen) return -1;

    uint8_t spriv[32], spub[32], base[32] = {9};
    kc_random(spriv, 32);
    spriv[0] &= 248; spriv[31] &= 127; spriv[31] |= 64;
    if (kc_x25519(spriv, base, spub) != 32) return -1;
    if (kc_x25519(spriv, qc, g_k) != 32) return -1;
    {
        uint8_t acc = 0;
        for (int i = 0; i < 32; i++) acc |= g_k[i];
        if (acc == 0) return -1;   /* низкопорядковая точка */
    }

    uint8_t ksb[128]; struct buf kb; kb.p = ksb; kb.len = 0; kb.cap = sizeof(ksb);
    static const char alg[] = "ssh-ed25519";
    bw_str(&kb, alg, 11);
    bw_str(&kb, g_host_pk, 32);

    struct shactx s; sha_init(&s);
    sha_add_str(&s, (const uint8_t*)g_vc, (uint32_t)strlen(g_vc));
    sha_add_str(&s, (const uint8_t*)g_vs, (uint32_t)strlen(g_vs));
    sha_add_str(&s, g_ic, g_ic_len);
    sha_add_str(&s, g_is, g_is_len);
    sha_add_str(&s, ksb, kb.len);
    sha_add_str(&s, qc, 32);
    sha_add_str(&s, spub, 32);
    sha_add_mpint(&s, g_k, 32);
    uint8_t H[32];
    if (sha_final(&s, H) != 0) return -1;
    memcpy(g_sid, H, 32);

    uint8_t sig[64];
    if (kc_ed25519_sign(sig, H, 32, g_host_sk) != 64) return -1;
    uint8_t sigblob[128]; struct buf sb; sb.p = sigblob; sb.len = 0; sb.cap = sizeof(sigblob);
    bw_str(&sb, alg, 11);
    bw_str(&sb, sig, 64);

    uint8_t rep[256]; struct buf rb; rb.p = rep; rb.len = 0; rb.cap = sizeof(rep);
    bw_u8(&rb, MSG_KEX_ECDH_REPLY);
    bw_str(&rb, ksb, kb.len);
    bw_str(&rb, spub, 32);
    bw_str(&rb, sigblob, sb.len);
    if (ssh_send(rep, rb.len) < 0) return -1;

    uint8_t nk[1] = { MSG_NEWKEYS };
    if (ssh_send(nk, 1) < 0) return -1;
    if (recv_kex_packet(pkt, sizeof(pkt), &plen) < 0) return -1;
    if (pkt[0] != MSG_NEWKEYS) return -1;

    if (derive_key(g_key_c2s, H, 'C') != 0) return -1;
    if (derive_key(g_key_s2c, H, 'D') != 0) return -1;
    g_encrypted = 1;
    if (g_strict_kex) { g_seq_in = 0; g_seq_out = 0; }
    return 0;
}

/* ---------------- userauth ---------------- */
static int service_accept(const char* name) {
    uint8_t p[128]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
    bw_u8(&b, MSG_SERVICE_ACCEPT);
    bw_str(&b, name, (uint32_t)strlen(name));
    return ssh_send(p, b.len);
}

/* Проверка пароля целиком в ядре (PBKDF2-HMAC-SHA256 по /etc/shadow). */
static int verify_password(const char* user, const char* pass) {
    if (!pass || !pass[0]) return 0;   /* пустой пароль по сети не принимаем */
    return sys_auth_check(user, pass) == 1;
}

static int auth_failure(void) {
    uint8_t f[80]; struct buf b; b.p = f; b.len = 0; b.cap = sizeof(f);
    const char* m = auth_methods();
    bw_u8(&b, MSG_USERAUTH_FAILURE);
    bw_str(&b, m, (uint32_t)strlen(m));
    bw_u8(&b, 0);
    return ssh_send(f, b.len);
}

/* uid/gid/home пользователя из /etc/passwd. */
static int lookup_user(const char* name, int* uid_out, int* gid_out,
                       char* home_out, int homecap) {
    int fd = (int)sys_open("/etc/passwd", O_RDONLY, 0);
    if (fd < 0) return -1;
    static char pbuf[4096];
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
        char* f[8]; int nf = 0;
        char* q = line;
        while (nf < 8) {
            f[nf++] = q;
            char* c = strchr(q, ':');
            if (!c) break;
            *c = 0;
            q = c + 1;
        }
        if (nf < 4 || strcmp(f[0], name) != 0) continue;
        int uid = 0, gid = 0;
        for (char* t = f[2]; *t >= '0' && *t <= '9'; t++) uid = uid * 10 + (*t - '0');
        for (char* t = f[3]; *t >= '0' && *t <= '9'; t++) gid = gid * 10 + (*t - '0');
        *uid_out = uid; *gid_out = gid;
        const char* home = "/";
        if (nf >= 7) home = f[5];
        else if (nf == 6) home = f[4];
        if (home_out && homecap > 0) {
            int i = 0;
            while (home[i] && i + 1 < homecap) { home_out[i] = home[i]; i++; }
            home_out[i] = 0;
        }
        return 0;
    }
    return -1;
}

/* ---------------- publickey: base64 + authorized_keys ---------------- */
static int b64val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int b64_decode(const char* s, uint8_t* out, int cap) {
    int val = 0, valb = -8, n = 0;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c == '=') break;
        int d = b64val(c);
        if (d < 0) return -1;
        val = (val << 6) | d;
        valb += 6;
        if (valb >= 0) {
            if (n >= cap) return -1;
            out[n++] = (uint8_t)((val >> valb) & 0xFF);
            valb -= 8;
        }
    }
    return n;
}

static int pk_from_blob(const uint8_t* b, uint32_t len, uint8_t pk[32]) {
    if (len != 51) return -1;
    if (b[0] || b[1] || b[2] || b[3] != 11) return -1;
    if (memcmp(b + 4, "ssh-ed25519", 11) != 0) return -1;
    if (b[15] || b[16] || b[17] || b[18] != 32) return -1;
    memcpy(pk, b + 19, 32);
    return 0;
}

static int sig_from_blob(const uint8_t* b, uint32_t len, uint8_t sig[64]) {
    if (len != 83) return -1;
    if (b[0] || b[1] || b[2] || b[3] != 11) return -1;
    if (memcmp(b + 4, "ssh-ed25519", 11) != 0) return -1;
    if (b[15] || b[16] || b[17] || b[18] != 64) return -1;
    memcpy(sig, b + 19, 64);
    return 0;
}

/* Строка authorized_keys: [type] ssh-ed25519 <base64-blob> [comment] */
static int auth_key_allowed(const char* home, const uint8_t* keyblob, uint32_t klen) {
    char path[300];
    const char* h = (home && home[0]) ? home : "/";
    int pn = 0;
    while (h[pn] && pn < 200) { path[pn] = h[pn]; pn++; }
    static const char suffix[] = "/.ssh/authorized_keys";
    for (int i = 0; suffix[i] && pn < (int)sizeof(path) - 1; i++) path[pn++] = suffix[i];
    path[pn] = 0;
    int fd = (int)sys_open(path, O_RDONLY, 0);
    if (fd < 0) return 0;
    static char buf[4096];
    long sz = sys_read(fd, buf, sizeof(buf) - 1);
    sys_close(fd);
    if (sz <= 0) return 0;
    buf[sz] = 0;
    char* p = buf;
    while (*p) {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') { *p = 0; p++; }
        char* s = line;
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (!*s || *s == '#') continue;
        /* опциональные options в кавычках пропускаем */
        if (*s == '"') {
            s++;
            while (*s && *s != '"') s++;
            if (*s) s++;
            while (*s == ' ' || *s == '\t') s++;
        } else {
            /* если первый токен не ssh-ed25519 — это options */
            char* t = s;
            while (*t && *t != ' ' && *t != '\t' && *t != '\r') t++;
            if (!(eq_token((const uint8_t*)s, (uint32_t)(t - s), "ssh-ed25519"))) {
                s = t;
                while (*s == ' ' || *s == '\t') s++;
                if (!*s || *s == '#') continue;
                t = s;
                while (*t && *t != ' ' && *t != '\t' && *t != '\r') t++;
                if (!(eq_token((const uint8_t*)s, (uint32_t)(t - s), "ssh-ed25519"))) continue;
            }
        }
        /* s указывает на "ssh-ed25519" */
        while (*s && *s != ' ' && *s != '\t' && *s != '\r') s++;
        while (*s == ' ' || *s == '\t') s++;
        char* key = s;
        while (*s && *s != ' ' && *s != '\t' && *s != '\r') s++;
        *s = 0;
        static uint8_t dec[160];
        int dl = b64_decode(key, dec, sizeof(dec));
        if (dl == (int)klen && memcmp(dec, keyblob, klen) == 0) return 1;
    }
    return 0;
}

static int handle_publickey(struct br* ur, const char* home, int have_user,
                            int* ok, int* pk_ok, const uint8_t** keyblob_out,
                            uint32_t* klen_out) {
    (void)have_user;
    uint8_t has_sig = br_u8(ur);
    uint32_t an;
    const uint8_t* alg = br_string(ur, &an);
    uint32_t kn;
    const uint8_t* keyblob = br_string(ur, &kn);
    uint32_t sigpos = ur->pos;
    *keyblob_out = keyblob; *klen_out = kn;
    uint8_t pk[32];
    if (!eq_token(alg, an, "ssh-ed25519")) return 0;
    if (pk_from_blob(keyblob, kn, pk) != 0) return 0;
    if (!auth_key_allowed(home, keyblob, kn)) return 0;
    if (!has_sig) { *pk_ok = 1; return 0; }
    uint32_t sn;
    const uint8_t* sigblob = br_string(ur, &sn);
    if (ur->pos > ur->len) return 0;
    uint8_t sig[64];
    if (sig_from_blob(sigblob, sn, sig) != 0) return 0;
    /* message = string(session_id) || USERAUTH_REQUEST up to signature */
    static uint8_t msg[SSH_KEXINIT_MAX];
    if (sigpos + 36 > sizeof(msg)) return 0;
    struct buf mb; mb.p = msg; mb.len = 0; mb.cap = sizeof(msg);
    bw_str(&mb, g_sid, 32);
    bw_raw(&mb, ur->p, sigpos);
    if (mb.len != sigpos + 36) return 0;
    if (kc_ed25519_verify(pk, sig, msg, mb.len) == 1) *ok = 1;
    return 0;
}

static int do_userauth(void) {
    static uint8_t pkt[SSH_MAX_PKT];
    uint32_t plen;
    int rr;
    for (;;) {
        rr = ssh_recv(pkt, sizeof(pkt), &plen);
        if (rr < 0) return -1;
        if (pkt[0] == MSG_IGNORE || pkt[0] == MSG_DEBUG || pkt[0] == MSG_UNIMPLEMENTED) continue;
        break;
    }
    if (pkt[0] != MSG_SERVICE_REQUEST) return -1;
    struct br r; r.p = pkt; r.len = plen; r.pos = 1;
    uint32_t n;
    const uint8_t* svc = br_string(&r, &n);
    if (!eq_token(svc, n, "ssh-userauth")) return -1;
    if (service_accept("ssh-userauth") < 0) return -1;
    if (g_cfg.banner[0]) {
        uint8_t bn[220]; struct buf bb; bb.p = bn; bb.len = 0; bb.cap = sizeof(bn);
        bw_u8(&bb, MSG_USERAUTH_BANNER);
        bw_str(&bb, g_cfg.banner, (uint32_t)strlen(g_cfg.banner));
        bw_str(&bb, "", 0);
        if (ssh_send(bn, bb.len) < 0) return -1;
    }
    if (!g_cfg.password_auth && !g_cfg.pubkey_auth) {
        send_disconnect(14, "no authentication methods enabled");
        return -1;
    }

    int tries = 0;
    for (;;) {
        rr = ssh_recv(pkt, sizeof(pkt), &plen);
        if (rr < 0) return -1;
        if (pkt[0] == MSG_IGNORE || pkt[0] == MSG_DEBUG) continue;
        if (pkt[0] != MSG_USERAUTH_REQUEST) return -1;
        struct br ur; ur.p = pkt; ur.len = plen; ur.pos = 1;
        uint32_t un;
        const uint8_t* user = br_string(&ur, &un);
        uint32_t ul = un < sizeof(g_user) - 1 ? un : (uint32_t)sizeof(g_user) - 1;
        memcpy(g_user, user, ul);
        g_user[ul] = 0;
        uint32_t sn;
        const uint8_t* service = br_string(&ur, &sn);
        uint32_t mn;
        const uint8_t* method = br_string(&ur, &mn);
        if (ur.pos > plen) return -1;

        char home[160]; int u = 0, g = 0;
        int have_user = lookup_user(g_user, &u, &g, home, sizeof(home)) == 0;
        if (have_user) { g_shell_uid = (uint16_t)u; g_shell_gid = (uint16_t)g; }
        else {
            g_shell_uid = (strcmp(g_user, "root") == 0) ? 0 : 1000;
            g_shell_gid = g_shell_uid;
            home[0] = 0;
        }

        int ok = 0, pk_ok = 0;
        const uint8_t* pk_blob = 0; uint32_t pk_len = 0;
        int root_ok = !(strcmp(g_user, "root") == 0) || g_cfg.permit_root;
        if (eq_token(service, sn, "ssh-connection")) {
            if (eq_token(method, mn, "password")) {
                if (g_cfg.password_auth && root_ok) {
                    uint8_t chg = br_u8(&ur);
                    uint32_t pn;
                    const uint8_t* pass = br_string(&ur, &pn);
                    if (!chg && pn < 128 && ur.pos <= plen) {
                        char pw[128];
                        memcpy(pw, pass, pn); pw[pn] = 0;
                        ok = verify_password(g_user, pw);
                    }
                }
            } else if (eq_token(method, mn, "publickey")) {
                if (g_cfg.pubkey_auth && root_ok && have_user)
                    handle_publickey(&ur, home, have_user, &ok, &pk_ok, &pk_blob, &pk_len);
            }
        }

        if (ok) {
            if (have_user && home[0]) {
                strncpy(g_home, home, sizeof(g_home) - 1);
                g_home[sizeof(g_home) - 1] = 0;
            } else {
                strcpy(g_home, "/");
            }
            uint8_t succ[1] = { MSG_USERAUTH_SUCCESS };
            if (ssh_send(succ, 1) < 0) return -1;
            break;
        }
        if (pk_ok && pk_blob) {
            uint8_t p[96]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
            bw_u8(&b, MSG_USERAUTH_PK_OK);
            bw_str(&b, "ssh-ed25519", 11);
            bw_str(&b, pk_blob, pk_len);
            if (ssh_send(p, b.len) < 0) return -1;
            continue;
        }
        if (auth_failure() < 0) return -1;
        if (++tries >= SSH_AUTH_TRIES) {
            send_disconnect(14, "too many authentication failures");
            return -1;
        }
        sys_sleep(200);
    }

    /* Optional SERVICE_REQUEST "ssh-connection"; otherwise the client
       proceeds straight to CHANNEL_OPEN, which we hand to do_connection. */
    for (;;) {
        rr = ssh_recv(pkt, sizeof(pkt), &plen);
        if (rr < 0) return -1;
        if (pkt[0] == MSG_IGNORE || pkt[0] == MSG_DEBUG) continue;
        break;
    }
    if (pkt[0] == MSG_SERVICE_REQUEST) {
        r.p = pkt; r.len = plen; r.pos = 1;
        svc = br_string(&r, &n);
        if (!eq_token(svc, n, "ssh-connection")) return -1;
        if (service_accept("ssh-connection") < 0) return -1;
    } else {
        if (plen > sizeof(g_pending)) return -1;
        memcpy(g_pending, pkt, plen);
        g_pending_len = plen;
        g_has_pending = 1;
    }
    return 0;
}

/* ---------------- connection + PTY session ---------------- */
static int run_session(const char* initial_cmd) {
    int pfd[2];
    if (sys_pty_open(pfd) < 0) return -1;
    int master = pfd[0], slave = pfd[1];
    long sh = sys_fork();
    if (sh < 0) { sys_close(master); sys_close(slave); return -1; }
    if (sh == 0) {
        sys_dup2(slave, 0);
        sys_dup2(slave, 1);
        sys_dup2(slave, 2);
        if (slave > 2) sys_close(slave);
        if (master > 2) sys_close(master);
        /* The session shell must not keep the SSH transport socket open:
           otherwise every child inherits it and a leaking descendant can
           hold the connection in CLOSE_WAIT after the worker exits. */
        if (g_fd > 2) sys_close(g_fd);
        if (g_shell_uid != 0) {
            sys_setgid(g_shell_gid);
            sys_setuid(g_shell_uid);
        }
        sys_chdir(g_home[0] ? g_home : "/");
        char* av[4];
        av[0] = (char*)"/tmp/sh.elf";
        if (initial_cmd) {
            av[1] = (char*)"-c";
            av[2] = (char*)initial_cmd;
            av[3] = 0;
        } else {
            av[1] = 0;
        }
        sys_execve("/tmp/sh.elf", av, 0);
        sys_exit(127);
    }
    sys_close(slave);

    /* Интерактивная сессия не должна обрываться по простою. */
    g_idle_chunks = -1;

    /* Child: client -> master (forward stdin, watch for disconnect). */
    long relay = sys_fork();
    if (relay == 0) {
        static uint8_t rpkt[SSH_MAX_PKT];
        uint32_t rlen;
        for (;;) {
            if (ssh_recv(rpkt, sizeof(rpkt), &rlen) < 0) break;   /* client gone */
            uint8_t t = rpkt[0];
            struct br r; r.p = rpkt; r.len = rlen; r.pos = 1;
            if (t == MSG_CHANNEL_DATA) {
                uint32_t ch = br_u32(&r);
                (void)ch;
                uint32_t dn;
                const uint8_t* d = br_string(&r, &dn);
                /* ядро ждёт места в PTY-кольце, данные не теряются */
                if (dn) sys_write(master, d, dn);
            } else if (t == MSG_CHANNEL_EOF) {
                char eof = 4;
                sys_write(master, &eof, 1);
            } else if (t == MSG_CHANNEL_CLOSE || t == MSG_DISCONNECT) {
                break;
            } else if (t == MSG_GLOBAL_REQUEST) {
                /* want_reply? name? — отвечать нечем, игнорируем */
            } else if (t == MSG_CHANNEL_WINDOW_ADJUST || t == MSG_IGNORE ||
                       t == MSG_DEBUG || t == MSG_UNIMPLEMENTED) {
                continue;
            }
        }
        sys_kill((int)sh, 0);   /* unblock the parent's master read */
        sys_exit(0);
    }
    if (relay < 0) {
        sys_kill((int)sh, 0);
        int st;
        sys_waitpid((int)sh, &st);
        sys_close(master);
        return -1;
    }

    /* Parent: master -> client (relay all output until the shell exits). */
    int send_failed = 0;
    for (;;) {
        char data[1024];
        uint32_t lim = sizeof(data);
        if (g_maxpkt > 16 && g_maxpkt - 16 < lim) lim = g_maxpkt - 16;
        if (lim == 0) lim = sizeof(data);
        long r = sys_read(master, data, lim);
        if (r <= 0) break;
        uint8_t p[1100]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
        bw_u8(&b, MSG_CHANNEL_DATA);
        bw_u32(&b, g_chan);
        bw_str(&b, data, (uint32_t)r);
        if (ssh_send(p, b.len) < 0) { send_failed = 1; break; }
    }
    {
        uint8_t es[64]; struct buf xb; xb.p = es; xb.len = 0; xb.cap = sizeof(es);
        bw_u8(&xb, MSG_CHANNEL_REQUEST);
        bw_u32(&xb, g_chan);
        bw_str(&xb, "exit-status", 11);
        bw_u8(&xb, 0);
        bw_u32(&xb, 0);
        ssh_send(es, xb.len);
    }
    {
        uint8_t e[5]; struct buf eb; eb.p = e; eb.len = 0; eb.cap = sizeof(e);
        bw_u8(&eb, MSG_CHANNEL_EOF); bw_u32(&eb, g_chan); ssh_send(e, eb.len);
        struct buf cb; cb.p = e; cb.len = 0; cb.cap = sizeof(e);
        bw_u8(&cb, MSG_CHANNEL_CLOSE); bw_u32(&cb, g_chan); ssh_send(e, cb.len);
    }
    /* The status and CHANNEL_CLOSE are already queued on the socket. Do not
       keep the worker blocked on the relay waiting for the client's closing
       packet: a slow or vanished client would hold a MaxSessions slot after
       the command has finished. Tear the relay down and let the worker exit
       promptly; the socket is still owned by this worker for the final FIN. */
    sys_kill((int)relay, 0);
    int st;
    sys_waitpid((int)relay, &st);
    /* Close the master side first: the shell may be blocked writing to it
       (pty ring full) and must observe EOF before we wait for it. */
    sys_close(master);
    sys_kill((int)sh, 0);
    sys_waitpid((int)sh, &st);
    return 0;
}

static int start_shell(void) { return run_session(0); }
static int start_exec(const char* cmd) { return run_session(cmd); }

/* ---------------- subsystem session (pipes, no PTY) ---------------- */
/* stdin/stdout дочернего процесса (sftp-server) подключены к pipe; relay
   перекачивает CHANNEL_DATA -> stdin, родитель читает stdout -> CHANNEL_DATA. */
static int run_pipe_session(const char* prog) {
    int pin[2], pout[2];
    if (sys_pipe(pin) < 0) return -1;
    if (sys_pipe(pout) < 0) { sys_close(pin[0]); sys_close(pin[1]); return -1; }
    long child = sys_fork();
    if (child < 0) {
        sys_close(pin[0]); sys_close(pin[1]);
        sys_close(pout[0]); sys_close(pout[1]);
        return -1;
    }
    if (child == 0) {
        sys_dup2(pin[0], 0);
        sys_dup2(pout[1], 1);
        sys_dup2(pout[1], 2);
        if (pin[0] > 2) sys_close(pin[0]);
        if (pin[1] > 2) sys_close(pin[1]);
        if (pout[0] > 2) sys_close(pout[0]);
        if (pout[1] > 2) sys_close(pout[1]);
        if (g_fd > 2) sys_close(g_fd);
        if (g_shell_uid != 0) {
            sys_setgid(g_shell_gid);
            sys_setuid(g_shell_uid);
        }
        sys_chdir(g_home[0] ? g_home : "/");
        char* av[2];
        av[0] = (char*)prog;
        av[1] = 0;
        sys_execve(prog, av, 0);
        sys_exit(127);
    }
    sys_close(pin[0]);
    sys_close(pout[1]);
    g_idle_chunks = -1;

    long relay = sys_fork();
    if (relay == 0) {
        if (pout[0] > 2) sys_close(pout[0]);
        static uint8_t rpkt[SSH_MAX_PKT];
        uint32_t rlen;
        int in_open = 1;
        for (;;) {
            if (ssh_recv(rpkt, sizeof(rpkt), &rlen) < 0) break;
            uint8_t t = rpkt[0];
            struct br r; r.p = rpkt; r.len = rlen; r.pos = 1;
            if (t == MSG_CHANNEL_DATA) {
                br_u32(&r);
                uint32_t dn;
                const uint8_t* d = br_string(&r, &dn);
                if (in_open && dn) {
                    uint32_t off = 0;
                    while (off < dn) {
                        long w = sys_write(pin[1], d + off, dn - off);
                        if (w <= 0) { in_open = 0; break; }
                        off += (uint32_t)w;
                    }
                }
            } else if (t == MSG_CHANNEL_EOF) {
                if (in_open) { sys_close(pin[1]); in_open = 0; }
            } else if (t == MSG_CHANNEL_CLOSE || t == MSG_DISCONNECT) {
                break;
            } else if (t == MSG_GLOBAL_REQUEST) {
                /* ignore */
            } else if (t == MSG_CHANNEL_WINDOW_ADJUST || t == MSG_IGNORE ||
                       t == MSG_DEBUG || t == MSG_UNIMPLEMENTED) {
                continue;
            }
        }
        if (in_open) sys_close(pin[1]);
        sys_kill((int)child, 0);
        sys_exit(0);
    }
    if (relay < 0) {
        sys_close(pin[1]);
        sys_close(pout[0]);
        sys_kill((int)child, 0);
        int st;
        sys_waitpid((int)child, &st);
        return -1;
    }
    sys_close(pin[1]);
    int send_failed = 0;
    for (;;) {
        char data[1024];
        uint32_t lim = sizeof(data);
        if (g_maxpkt > 16 && g_maxpkt - 16 < lim) lim = g_maxpkt - 16;
        if (lim == 0) lim = sizeof(data);
        long r = sys_read(pout[0], data, lim);
        if (r <= 0) break;
        uint8_t p[1100]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
        bw_u8(&b, MSG_CHANNEL_DATA);
        bw_u32(&b, g_chan);
        bw_str(&b, data, (uint32_t)r);
        if (ssh_send(p, b.len) < 0) { send_failed = 1; break; }
    }
    {
        uint8_t es[64]; struct buf xb; xb.p = es; xb.len = 0; xb.cap = sizeof(es);
        bw_u8(&xb, MSG_CHANNEL_REQUEST);
        bw_u32(&xb, g_chan);
        bw_str(&xb, "exit-status", 11);
        bw_u8(&xb, 0);
        bw_u32(&xb, 0);
        ssh_send(es, xb.len);
    }
    {
        uint8_t e[5]; struct buf eb; eb.p = e; eb.len = 0; eb.cap = sizeof(e);
        bw_u8(&eb, MSG_CHANNEL_EOF); bw_u32(&eb, g_chan); ssh_send(e, eb.len);
        struct buf cb; cb.p = e; cb.len = 0; cb.cap = sizeof(e);
        bw_u8(&cb, MSG_CHANNEL_CLOSE); bw_u32(&cb, g_chan); ssh_send(e, cb.len);
    }
    if (send_failed) sys_kill((int)relay, 0);
    int st;
    sys_waitpid((int)relay, &st);
    sys_close(pout[0]);
    sys_kill((int)child, 0);
    sys_waitpid((int)child, &st);
    return 0;
}

static int start_sftp(void) { return run_pipe_session("/tmp/sftp-server.elf"); }

static int do_connection(void) {
    static uint8_t pkt[SSH_MAX_PKT];
    uint32_t plen;
    for (;;) {
        if (g_has_pending) {
            memcpy(pkt, g_pending, g_pending_len);
            plen = g_pending_len;
            g_has_pending = 0;
        } else if (ssh_recv(pkt, sizeof(pkt), &plen) < 0) {
            return -1;
        }
        if (pkt[0] == MSG_IGNORE || pkt[0] == MSG_DEBUG) continue;
        break;
    }
    if (pkt[0] != MSG_CHANNEL_OPEN) return -1;
    struct br r; r.p = pkt; r.len = plen; r.pos = 1;
    uint32_t tn;
    const uint8_t* type = br_string(&r, &tn);
    g_chan = br_u32(&r);
    uint32_t win = br_u32(&r);
    uint32_t maxpkt = br_u32(&r);
    (void)win;
    if (!eq_token(type, tn, "session")) {
        uint8_t f[32]; struct buf fb; fb.p = f; fb.len = 0; fb.cap = sizeof(f);
        bw_u8(&fb, MSG_CHANNEL_OPEN_FAILURE);
        bw_u32(&fb, g_chan);
        bw_u32(&fb, 3); /* SSH_OPEN_UNKNOWN_CHANNEL_TYPE */
        bw_str(&fb, "unsupported", 11);
        bw_str(&fb, "", 0);
        ssh_send(f, fb.len);
        return -1;
    }
    if (maxpkt >= 1024 && maxpkt < g_maxpkt) g_maxpkt = maxpkt;

    uint8_t p[64]; struct buf b; b.p = p; b.len = 0; b.cap = sizeof(p);
    bw_u8(&b, MSG_CHANNEL_OPEN_CONFIRMATION);
    bw_u32(&b, g_chan);          /* recipient: client's channel */
    bw_u32(&b, 0);               /* sender: our channel 0 */
    bw_u32(&b, SSH_WINDOW_INIT); /* large receive window */
    bw_u32(&b, SSH_CHAN_MAXPKT); /* RFC 4254 minimum max packet */
    if (ssh_send(p, b.len) < 0) return -1;

    int got_shell = 0;
    int mode = 1; /* 1 = interactive shell, 2 = exec, 3 = sftp subsystem */
    static char exec_cmd[1024];
    while (!got_shell) {
        if (ssh_recv(pkt, sizeof(pkt), &plen) < 0) return -1;
        uint8_t t = pkt[0];
        r.p = pkt; r.len = plen; r.pos = 1;
        if (t == MSG_IGNORE || t == MSG_DEBUG || t == MSG_CHANNEL_WINDOW_ADJUST) {
            continue;
        } else if (t == MSG_GLOBAL_REQUEST) {
            uint32_t gn; br_string(&r, &gn);
            uint8_t want = br_u8(&r);
            if (want) {
                uint8_t s[1] = { MSG_REQUEST_FAILURE };
                ssh_send(s, 1);
            }
            continue;
        } else if (t == MSG_CHANNEL_REQUEST) {
            br_u32(&r); /* recipient */
            uint32_t rn;
            const uint8_t* req = br_string(&r, &rn);
            uint8_t want_reply = br_u8(&r);
            int okreq = 0;
            if (eq_token(req, rn, "pty-req")) {
                okreq = 1;
            } else if (eq_token(req, rn, "shell")) {
                okreq = 1; mode = 1; got_shell = 1;
            } else if (eq_token(req, rn, "exec")) {
                uint32_t cn;
                const uint8_t* cmd = br_string(&r, &cn);
                if (cn < sizeof(exec_cmd) && r.pos <= plen) {
                    memcpy(exec_cmd, cmd, cn); exec_cmd[cn] = 0;
                    okreq = 1; mode = 2; got_shell = 1;
                }
            } else if (eq_token(req, rn, "subsystem")) {
                uint32_t sn;
                const uint8_t* sub = br_string(&r, &sn);
                if (eq_token(sub, sn, "sftp")) {
                    okreq = 1; mode = 3; got_shell = 1;
                }
            } else if (eq_token(req, rn, "env") ||
                       eq_token(req, rn, "window-change") ||
                       eq_token(req, rn, "signal")) {
                okreq = 1;
            }
            if (want_reply) {
                uint8_t s[5]; struct buf sb; sb.p = s; sb.len = 0; sb.cap = sizeof(s);
                bw_u8(&sb, okreq ? MSG_CHANNEL_SUCCESS : MSG_CHANNEL_FAILURE);
                bw_u32(&sb, g_chan);
                ssh_send(s, sb.len);
            }
        } else if (t == MSG_CHANNEL_CLOSE) {
            return -1;
        }
    }
    if (mode == 2) return start_exec(exec_cmd);
    if (mode == 3) return start_sftp();
    return start_shell();
}

/* ---------------- session ---------------- */
static int read_version(int fd, char* out, int cap) {
    int n = 0;
    for (;;) {
        char c;
        if (recv_all(fd, &c, 1) < 0) return -1;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (n >= cap - 1) return -1;
        out[n++] = c;
    }
    out[n] = 0;
    return n;
}

/* Отказ до KEX: версия + SSH_MSG_DISCONNECT в открытом виде. */
static void reject_connection(int c, uint32_t reason, const char* desc) {
    g_fd = c;
    g_seq_in = g_seq_out = 0;
    g_encrypted = 0;
    g_idle_chunks = 1;
    if (send_all(c, SSHV "\r\n", (int)strlen(SSHV) + 2) < 0) return;
    char vc[64];
    if (read_version(c, vc, sizeof(vc)) < 0) return;
    if (strncmp(vc, "SSH-", 4) != 0) return;
    send_disconnect(reason, desc);
}

static void serve(int c) {
    g_fd = c;
    g_seq_in = g_seq_out = 0;
    g_encrypted = 0;
    g_chan = 0;
    g_maxpkt = 32768;
    g_has_pending = 0;
    g_pending_len = 0;
    g_strict_kex = 0;
    g_idle_chunks = SSH_IDLE_CHUNKS;
    g_user[0] = 0;
    g_home[0] = '/';
    g_home[1] = 0;
    g_shell_uid = 1000;
    g_shell_gid = 1000;

    /* version exchange */
    if (send_all(c, SSHV "\r\n", (int)strlen(SSHV) + 2) < 0) return;
    if (read_version(c, g_vc, sizeof(g_vc)) < 0) return;
    if (strncmp(g_vc, "SSH-", 4) != 0) return;
    strcpy(g_vs, SSHV);

    if (do_kex() < 0) return;
    if (do_userauth() < 0) return;
    if (do_connection() < 0) return;
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    load_config();
    if (host_key_init() != 0) return 1;

    int lfd = (int)sys_socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return 1;
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)g_cfg.port;
    addr.sin_addr = 0;
    if (sys_bind(lfd, &addr) < 0) return 1;
    if (sys_listen(lfd, 4) < 0) return 1;

    for (;;) {
        int c = (int)sys_accept(lfd, 10000);
        long rp;
        while ((rp = sys_reap()) > 0) { /* подчищаем зомби; учёт — по живым детям */ }
        if (c < 0) continue;
        /* Число активных сессий = число живых дочерних worker-процессов.
           Счётчик в переменной мог разойтись: зомби ребёнка может быть
           убран другим fork раньше, чем родитель сделает waitpid. */
        int active = (int)sys_child_count();
        if (active < 0) active = 0;
        if (active >= g_cfg.max_sessions) {
            reject_connection(c, 12, "too many sessions");
            sys_sock_close(c);
            continue;
        }
        long pid = sys_fork();
        if (pid == 0) {
            /* Ребёнок обслуживает одно соединение; слушающий сокет ему
               больше не нужен (refcount в ядре, родитель продолжает accept). */
            sys_sock_close(lfd);
            serve(c);
            sys_sock_close(c);
            sys_exit(0);
        }
        sys_sock_close(c);          /* родительская ссылка на принятый сокет */
    }
    return 0;
}
