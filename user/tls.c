// Minimal TLS 1.3 server (RFC 8446) for KnitOS httpd.
// Suite TLS_CHACHA20_POLY1305_SHA256 (0x1303); X25519 key share (0x001d);
// Ed25519 certificate (0x0807), self-signed in tls_cert.h.
#include "lib/libk.h"
#include "tls.h"
#include "tls_cert.h"

#define MAX_REC 16640
#define MAX_APP 16384

static unsigned char g_c_hs_key[32], g_c_hs_iv[12];
static unsigned char g_s_hs_key[32], g_s_hs_iv[12];
static unsigned char g_c_app_key[32], g_c_app_iv[12];
static unsigned char g_s_app_key[32], g_s_app_iv[12];
static unsigned char g_c_finished_key[32];
static unsigned long g_c_hs_seq, g_s_hs_seq;
static unsigned long g_c_app_seq, g_s_app_seq;
static int g_have_app;

static unsigned char g_transcript[8192];
static int g_tr_len;

static unsigned char g_record[MAX_REC];
static unsigned char g_plain[MAX_APP + 80];
static unsigned char g_dec[MAX_REC];
static unsigned char g_app_buf[MAX_APP];
static int g_app_off, g_app_len;

static int recv_n(int fd, unsigned char* p, int n) {

    int got = 0;
    while (got < n) {
        long r = sys_recv(fd, p + got, (unsigned long)(n - got), 10000);
        if (r <= 0) return -1;
        got += (int)r;
    }
    return 0;
}

static int send_n(int fd, const unsigned char* p, int n) {
    int sent = 0;
    int waits = 0;
    while (sent < n) {
        long r = sys_send(fd, p + sent, (unsigned long)(n - sent));
        if (r == 0) {
            if (++waits > 5000) return -1;
            sys_sleep(1);
            continue;
        }
        if (r < 0) return -1;
        sent += (int)r;
    }
    return 0;
}

static int read_record(int fd, unsigned char* type, int* len) {
    unsigned char h[5];
    if (recv_n(fd, h, 5) != 0) return -1;
    if (h[0] < 20 || h[0] > 23) return -1;
    int n = (h[3] << 8) | h[4];
    if (n > MAX_REC) return -1;
    if (recv_n(fd, g_record, n) != 0) return -1;
    *type = h[0];
    *len = n;
    return 0;
}

static void put16(unsigned char* p, int v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static void put24(unsigned char* p, int v) { p[0] = (unsigned char)(v >> 16); p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)v; }
static int get16(const unsigned char* p) { return (p[0] << 8) | p[1]; }
static int get24(const unsigned char* p) { return (p[0] << 16) | (p[1] << 8) | p[2]; }

static void transcript_add(const unsigned char* p, int n) {
    if (g_tr_len + n <= (int)sizeof(g_transcript)) {
        memcpy(g_transcript + g_tr_len, p, (size_t)n);
        g_tr_len += n;
    }
}
static void transcript_hash(unsigned char out[32]) {
    kc_sha256(g_transcript, (size_t)g_tr_len, out);
}

static void hmac256(const unsigned char* key, int klen,
                    const unsigned char* msg, int mlen, unsigned char out[32]) {
    kc_hmac_sha256(key, (size_t)klen, msg, (size_t)mlen, out);
}

static void hkdf_expand(const unsigned char prk[32], const unsigned char* info,
                        int ilen, unsigned char* out, int olen) {
    unsigned char t[32];
    unsigned char buf[256];
    int tlen = 0, pos = 0;
    unsigned char ctr = 1;
    while (pos < olen) {
        int bl = 0;
        if (tlen) { memcpy(buf, t, (size_t)tlen); bl += tlen; }
        memcpy(buf + bl, info, (size_t)ilen); bl += ilen;
        buf[bl++] = ctr++;
        hmac256(prk, 32, buf, bl, t);
        tlen = 32;
        int take = olen - pos;
        if (take > 32) take = 32;
        memcpy(out + pos, t, (size_t)take);
        pos += take;
    }
}

static void expand_label(const unsigned char secret[32], const char* label,
                         const unsigned char* ctx, int clen,
                         unsigned char* out, int olen) {
    unsigned char info[256];
    int n = 0;
    const char* prefix = "tls13 ";
    int pl = (int)strlen(prefix);
    int ll = (int)strlen(label);
    info[n++] = (unsigned char)(olen >> 8);
    info[n++] = (unsigned char)olen;
    info[n++] = (unsigned char)(pl + ll);
    memcpy(info + n, prefix, (size_t)pl); n += pl;
    memcpy(info + n, label, (size_t)ll); n += ll;
    info[n++] = (unsigned char)clen;
    if (clen) { memcpy(info + n, ctx, (size_t)clen); n += clen; }
    hkdf_expand(secret, info, n, out, olen);
}

static void derive_secret(const unsigned char secret[32], const char* label,
                          const unsigned char hash[32], unsigned char out[32]) {
    expand_label(secret, label, hash, 32, out, 32);
}

static void make_nonce(const unsigned char iv[12], unsigned long long seq,
                       unsigned char nonce[12]) {
    memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; i++)
        nonce[4 + i] ^= (unsigned char)((seq >> (8 * (7 - i))) & 0xff);
}

static unsigned char g_tx[MAX_APP + 96];

static int send_record_plain(int fd, unsigned char type, const void* data, int n) {
    if (n < 0 || 5 + n > (int)sizeof(g_tx)) return -1;
    g_tx[0] = type; g_tx[1] = 3; g_tx[2] = 3;
    put16(g_tx + 3, n);
    memcpy(g_tx + 5, data, (size_t)n);
    return send_n(fd, g_tx, 5 + n);
}

static int send_record_aead(int fd, const unsigned char key[32],
                            const unsigned char iv[12], unsigned long* seq,
                            unsigned char inner_type,
                            const unsigned char* data, int n) {
    if (n + 1 > MAX_APP) return -1;
    memcpy(g_plain, data, (size_t)n);
    g_plain[n] = inner_type;
    int plen = n + 1;
    unsigned char aad[5];
    aad[0] = 0x17; aad[1] = 3; aad[2] = 3;
    put16(aad + 3, plen + 16);
    unsigned char nonce[12];
    make_nonce(iv, *seq, nonce);
    memcpy(g_tx, aad, 5);
    int ar = kc_aead_encrypt(key, nonce, aad, 5, g_plain, (size_t)plen, g_tx + 5);
    if (ar != plen + 16) return -1;
    if (send_n(fd, g_tx, 5 + plen + 16) != 0) return -1;
    (*seq)++;
    return 0;
}

/* Decrypts a record; returns plaintext length including the inner content type. */
static int decrypt_record(const unsigned char key[32], const unsigned char iv[12],
                          unsigned long* seq, const unsigned char* payload, int plen,
                          unsigned char* out, int cap) {
    if (plen < 17) return -1;
    unsigned char aad[5];
    aad[0] = 0x17; aad[1] = 3; aad[2] = 3;
    put16(aad + 3, plen);
    unsigned char nonce[12];
    make_nonce(iv, *seq, nonce);
    int r = kc_aead_decrypt(key, nonce, aad, 5, payload, (size_t)plen, out);
    if (r < 0) return -1;
    (*seq)++;
    if (r > cap) return -1;
    return r;
}

static int parse_client_hello(const unsigned char* p, int len,
                              unsigned char client_random[32],
                              unsigned char session_id[32], int* sid_len,
                              unsigned char client_pub[32], int* offered_suite,
                              int* offered_versions, int* offered_sig) {
    if (len < 4 || p[0] != 1) return -1;
    int mlen = get24(p + 1);
    if (4 + mlen > len) return -1;
    const unsigned char* b = p + 4;
    int bl = mlen;
    int pos = 0;
    if (bl < 2 + 32 + 1) return -1;
    pos += 2;
    memcpy(client_random, b + pos, 32); pos += 32;
    int sl = b[pos++];
    if (sl > 32 || pos + sl + 2 > bl) return -1;
    *sid_len = sl;
    memcpy(session_id, b + pos, (size_t)sl); pos += sl;
    int cs = get16(b + pos); pos += 2;
    if (pos + cs + 1 > bl) return -1;
    for (int i = 0; i + 1 < cs; i += 2)
        if (b[pos + i] == 0x13 && b[pos + i + 1] == 0x03) *offered_suite = 1;
    pos += cs;
    int comp = b[pos++];
    if (pos + comp + 2 > bl) return -1;
    pos += comp;
    int extlen = get16(b + pos); pos += 2;
    if (pos + extlen > bl) return -1;
    int end = pos + extlen;
    *offered_versions = 0;
    *offered_sig = 0;
    memset(client_pub, 0, 32);
    while (pos + 4 <= end) {
        int type = get16(b + pos), el = get16(b + pos + 2);
        pos += 4;
        if (pos + el > end) return -1;
        const unsigned char* e = b + pos;
        if (type == 0x002b && el >= 3) {
            int vl = e[0];
            if (vl + 1 <= el) {
                for (int i = 0; i + 1 < vl; i += 2)
                    if (e[1 + i] == 0x03 && e[2 + i] == 0x04) *offered_versions = 1;
            }
        } else if (type == 0x0033 && el >= 2) {
            int list = get16(e);
            int q = 2;
            while (q + 4 <= 2 + list && q + 4 <= el) {
                int grp = get16(e + q), kl = get16(e + q + 2);
                q += 4;
                if (q + kl > el) break;
                if (grp == 0x001d && kl == 32) memcpy(client_pub, e + q, 32);
                q += kl;
            }
        } else if (type == 0x000d && el >= 2) {
            int list = get16(e);
            for (int i = 0; i + 1 < list && 2 + i + 1 < el; i += 2)
                if (e[2 + i] == 0x08 && e[2 + i + 1] == 0x07) *offered_sig = 1;
        }
        pos += el;
    }
    return 0;
}

static int build_server_hello(unsigned char* out, int cap,
                              const unsigned char server_random[32],
                              const unsigned char* sid, int sid_len,
                              const unsigned char server_pub[32]) {
    int n = 4;
    if (n + 2 + 32 + 1 + sid_len + 2 + 1 + 2 + 6 + 40 > cap) return -1;
    out[0] = 2;
    out[n++] = 3; out[n++] = 3;
    memcpy(out + n, server_random, 32); n += 32;
    out[n++] = (unsigned char)sid_len;
    if (sid_len) { memcpy(out + n, sid, (size_t)sid_len); n += sid_len; }
    out[n++] = 0x13; out[n++] = 0x03;
    out[n++] = 0;
    int extpos = n;
    n += 2;
    out[n++] = 0x00; out[n++] = 0x2b; out[n++] = 0x00; out[n++] = 0x02;
    out[n++] = 0x03; out[n++] = 0x04;
    out[n++] = 0x00; out[n++] = 0x33; out[n++] = 0x00; out[n++] = 0x24;
    out[n++] = 0x00; out[n++] = 0x1d; out[n++] = 0x00; out[n++] = 0x20;
    memcpy(out + n, server_pub, 32); n += 32;
    put16(out + extpos, n - extpos - 2);
    put24(out + 1, n - 4);
    return n;
}

/* Builds EncryptedExtensions...Finished, derives all traffic keys.
   On success, *shlen is ServerHello length and return is flight length. */
static int make_server_flight(const unsigned char server_random[32],
                              const unsigned char server_priv[32],
                              const unsigned char server_pub[32],
                              const unsigned char client_pub[32],
                              const unsigned char* sid, int sid_len,
                              unsigned char* sh, int shcap,
                              unsigned char* out, int cap, int* shlen) {
    static const unsigned char zero[32] = { 0 };
    unsigned char shared[32], empty_hash[32], early[32], derived[32], hs[32];
    unsigned char c_hs[32], s_hs[32], master[32];
    unsigned char trh[32], finished_key[32], finished[32], sig[64];
    unsigned char seed[32], pk[32], sk[64];
    unsigned char cv_content[64 + 33 + 1 + 32];
    int n = 0;

    if (kc_x25519(server_priv, client_pub, shared) != 32) return -1;
    int sl = build_server_hello(sh, shcap, server_random, sid, sid_len, server_pub);
    if (sl < 0) return -1;
    *shlen = sl;
    transcript_add(sh, sl);

    kc_sha256("", 0, empty_hash);
    hmac256(zero, 32, zero, 32, early);
    expand_label(early, "derived", empty_hash, 32, derived, 32);
    hmac256(derived, 32, shared, 32, hs);
    transcript_hash(trh);
    derive_secret(hs, "c hs traffic", trh, c_hs);
    derive_secret(hs, "s hs traffic", trh, s_hs);
    expand_label(c_hs, "key", 0, 0, g_c_hs_key, 32);
    expand_label(c_hs, "iv", 0, 0, g_c_hs_iv, 12);
    expand_label(s_hs, "key", 0, 0, g_s_hs_key, 32);
    expand_label(s_hs, "iv", 0, 0, g_s_hs_iv, 12);
    expand_label(c_hs, "finished", 0, 0, g_c_finished_key, 32);
    expand_label(hs, "derived", empty_hash, 32, derived, 32);
    hmac256(derived, 32, zero, 32, master);

    /* EncryptedExtensions (empty). */
    if (n + 6 > cap) return -1;
    out[n++] = 8; out[n++] = 0; out[n++] = 0; out[n++] = 2;
    out[n++] = 0; out[n++] = 0;
    transcript_add(out + n - 6, 6);

    /* Certificate. */
    int cert_start = n;
    out[n++] = 11;
    int cert_len_pos = n;
    n += 3;
    out[n++] = 0;
    int list_pos = n;
    n += 3;
    if (n + 3 + TLS_CERT_DER_LEN + 2 > cap) return -1;
    put24(out + n, TLS_CERT_DER_LEN); n += 3;
    memcpy(out + n, tls_cert_der, TLS_CERT_DER_LEN); n += TLS_CERT_DER_LEN;
    out[n++] = 0; out[n++] = 0;
    put24(out + list_pos, n - list_pos - 3);
    put24(out + cert_len_pos, n - cert_start - 4);
    transcript_add(out + cert_start, n - cert_start);

    /* CertificateVerify. */
    memset(cv_content, ' ', 64);
    memcpy(cv_content + 64, "TLS 1.3, server CertificateVerify", 33);
    cv_content[64 + 33] = 0;
    transcript_hash(trh);
    memcpy(cv_content + 64 + 33 + 1, trh, 32);
    kc_ed25519_keygen(tls_server_seed, pk);
    memcpy(seed, tls_server_seed, 32);
    memcpy(sk, seed, 32);
    memcpy(sk + 32, pk, 32);
    if (kc_ed25519_sign(sig, cv_content, sizeof(cv_content), sk) != 64) return -1;
    int cv_start = n;
    if (n + 4 + 2 + 2 + 64 > cap) return -1;
    out[n++] = 15; n += 3;
    out[n++] = 0x08; out[n++] = 0x07;
    out[n++] = 0x00; out[n++] = 0x40;
    memcpy(out + n, sig, 64); n += 64;
    put24(out + cv_start + 1, n - cv_start - 4);
    transcript_add(out + cv_start, n - cv_start);

    /* Finished. */
    expand_label(s_hs, "finished", 0, 0, finished_key, 32);
    transcript_hash(trh);
    hmac256(finished_key, 32, trh, 32, finished);
    int fin_start = n;
    if (n + 4 + 32 > cap) return -1;
    out[n++] = 20; n += 3;
    memcpy(out + n, finished, 32); n += 32;
    put24(out + fin_start + 1, n - fin_start - 4);
    transcript_add(out + fin_start, n - fin_start);

    /* Application traffic secrets: transcript through server Finished. */
    transcript_hash(trh);
    unsigned char c_ap[32], s_ap[32];
    derive_secret(master, "c ap traffic", trh, c_ap);
    derive_secret(master, "s ap traffic", trh, s_ap);
    expand_label(c_ap, "key", 0, 0, g_c_app_key, 32);
    expand_label(c_ap, "iv", 0, 0, g_c_app_iv, 12);
    expand_label(s_ap, "key", 0, 0, g_s_app_key, 32);
    expand_label(s_ap, "iv", 0, 0, g_s_app_iv, 12);
    return n;
}

int tls_handshake(int fd) {
    unsigned char type;
    int len;
    unsigned char client_random[32], sid[32], client_pub[32];
    int sid_len = 0, suite = 0, versions = 0, sigalg = 0;
    unsigned char server_random[32], server_priv[32], server_pub[32];
    static const unsigned char basepoint[32] = { 9 };
    unsigned char sh[256], flight[2048];
    int shlen = 0, flen;

    g_tr_len = 0;
    g_c_hs_seq = g_s_hs_seq = 0;
    g_c_app_seq = g_s_app_seq = 0;
    g_have_app = 0;
    g_app_off = g_app_len = 0;

    if (read_record(fd, &type, &len) != 0 || type != 0x16) return -1;
    if (parse_client_hello(g_record, len, client_random, sid, &sid_len,
                           client_pub, &suite, &versions, &sigalg) != 0)
        return -1;
    if (!suite || !versions || !sigalg) {
        unsigned char alert[2] = { 2, 40 };
        send_record_plain(fd, 0x15, alert, 2);
        return -1;
    }
    int chlen = 4 + get24(g_record + 1);
    if (chlen > len) chlen = len;
    transcript_add(g_record, chlen);

    kc_random(server_random, 32);
    kc_random(server_priv, 32);
    if (kc_x25519(server_priv, basepoint, server_pub) != 32) return -1;
    flen = make_server_flight(server_random, server_priv, server_pub,
                              client_pub, sid, sid_len, sh, sizeof(sh),
                              flight, sizeof(flight), &shlen);
    if (flen < 0) return -1;

    if (send_record_plain(fd, 0x16, sh, shlen) != 0) return -1;
    unsigned char ccs = 1;
    send_record_plain(fd, 0x14, &ccs, 1);
    if (send_record_aead(fd, g_s_hs_key, g_s_hs_iv, &g_s_hs_seq,
                         0x16, flight, flen) != 0)
        return -1;

    /* Read client ChangeCipherSpec and encrypted Finished. */
    for (int tries = 0; tries < 4; tries++) {
        if (read_record(fd, &type, &len) != 0) return -1;
        if (type == 0x14) continue;
        if (type != 0x17) return -1;
        int dn = decrypt_record(g_c_hs_key, g_c_hs_iv, &g_c_hs_seq,
                                g_record, len, g_dec, sizeof(g_dec));
        if (dn < 5) return -1;
        unsigned char inner = g_dec[dn - 1];
        dn--;
        if (inner == 0x15) return -1;
        if (inner != 0x16 || dn < 36) return -1;
        if (g_dec[0] != 20 || get24(g_dec + 1) != 32) return -1;
        unsigned char trh[32], expected[32];
        transcript_hash(trh);
        hmac256(g_c_finished_key, 32, trh, 32, expected);
        unsigned char diff = 0;
        for (int i = 0; i < 32; i++) diff |= (unsigned char)(expected[i] ^ g_dec[4 + i]);
        if (diff) return -1;
        transcript_add(g_dec, 36);
        g_have_app = 1;
        return 0;
    }
    return -1;
}

long tls_read(int fd, void* buf, unsigned long cap) {
    if (!g_have_app) return -1;
    if (g_app_off < g_app_len) {
        unsigned long take = (unsigned long)(g_app_len - g_app_off);
        if (take > cap) take = cap;
        memcpy(buf, g_app_buf + g_app_off, take);
        g_app_off += (int)take;
        if (g_app_off >= g_app_len) g_app_off = g_app_len = 0;
        return (long)take;
    }
    for (;;) {
        unsigned char type;
        int len;
        if (read_record(fd, &type, &len) != 0) return -1;
        if (type == 0x14) continue;
        if (type == 0x15) return 0;
        if (type != 0x17) return -1;
        int dn = decrypt_record(g_c_app_key, g_c_app_iv, &g_c_app_seq,
                                g_record, len, g_dec, sizeof(g_dec));
        if (dn < 1) return -1;
        unsigned char inner = g_dec[dn - 1];
        dn--;
        if (inner == 0x15) return 0;
        if (inner == 0x16) continue; /* post-handshake message */
        if (inner != 0x17) return -1;
        if (dn == 0) continue;
        unsigned long take = (unsigned long)dn;
        if (take > cap) take = cap;
        memcpy(buf, g_dec, take);
        if (take < (unsigned long)dn) {
            memcpy(g_app_buf, g_dec + take, (size_t)(dn - (int)take));
            g_app_off = 0;
            g_app_len = dn - (int)take;
        }
        return (long)take;
    }
}

int tls_write(int fd, const void* data, unsigned long n) {
    if (!g_have_app) return -1;
    const unsigned char* p = (const unsigned char*)data;
    unsigned long off = 0;
    while (off < n) {
        int chunk = (int)(n - off);
        if (chunk > MAX_APP - 1) chunk = MAX_APP - 1;
        if (send_record_aead(fd, g_s_app_key, g_s_app_iv, &g_s_app_seq,
                             0x17, p + off, chunk) != 0)
            return -1;
        off += (unsigned long)chunk;
    }
    return 0;
}

void tls_close(int fd) {
    if (!g_have_app) return;
    unsigned char alert[2] = { 1, 0 };
    send_record_aead(fd, g_s_app_key, g_s_app_iv, &g_s_app_seq, 0x15, alert, 2);
    g_have_app = 0;
}
