#include "lib/util.h"

struct sha_ctx {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    uint32_t used;
};

static const uint32_t K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(struct sha_ctx* c, const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], d = c->h[3], e = c->h[4];
    uint32_t f = c->h[5], g = c->h[6], hh = c->h[7];
    uint32_t cc = c->h[2];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += hh;
}

static void sha_init(struct sha_ctx* c) {
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u;
    c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->bits = 0;
    c->used = 0;
}

static void sha_update(struct sha_ctx* c, const uint8_t* p, size_t n) {
    c->bits += (uint64_t)n * 8u;
    while (n > 0) {
        uint32_t take = 64u - c->used;
        if (take > n) take = (uint32_t)n;
        memcpy(c->buf + c->used, p, take);
        c->used += take;
        p += take;
        n -= take;
        if (c->used == 64) {
            sha_block(c, c->buf);
            c->used = 0;
        }
    }
}

static void sha_final(struct sha_ctx* c, uint8_t out[32]) {
    uint64_t bits = c->bits;
    uint32_t need = (c->used < 56) ? (56 - c->used) : (120 - c->used);
    uint8_t pad[64];
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    /* Feed 0x80 + zero padding; the block function will consume complete
       64-byte blocks and leave c->used == 56. */
    uint32_t left = need;
    while (left > 0) {
        uint32_t take = left > sizeof(pad) ? sizeof(pad) : left;
        sha_update(c, pad, take);
        left -= take;
    }
    uint8_t lenbuf[8];
    for (int i = 0; i < 8; i++) lenbuf[i] = (uint8_t)(bits >> (56 - i * 8));
    sha_update(c, lenbuf, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->h[i];
    }
}

int main(int argc, char** argv) {
    char* files[32];
    int nfiles = 0;
    for (int i = 1; i < argc; i++) {
        if (nfiles < (int)(sizeof(files) / sizeof(files[0]))) files[nfiles++] = argv[i];
    }
    if (nfiles == 0) files[nfiles++] = "-";
    static const char hex[] = "0123456789abcdef";
    int rc = 0;
    for (int f = 0; f < nfiles; f++) {
        int fd = u_open_input(files[f]);
        if (fd < 0) {
            printf("sha256sum: %s: cannot open\n", files[f]);
            rc = 1;
            continue;
        }
        struct sha_ctx c;
        sha_init(&c);
        uint8_t buf[4096];
        for (;;) {
            long r = sys_read(fd, buf, sizeof(buf));
            if (r < 0) {
                printf("sha256sum: %s: read error\n", files[f]);
                rc = 1;
                break;
            }
            if (r == 0) break;
            sha_update(&c, buf, (size_t)r);
        }
        if (fd > 0) sys_close(fd);
        uint8_t d[32];
        sha_final(&c, d);
        char out[65];
        for (int i = 0; i < 32; i++) {
            out[i * 2] = hex[d[i] >> 4];
            out[i * 2 + 1] = hex[d[i] & 15];
        }
        out[64] = 0;
        printf("%s  %s\n", out, files[f]);
    }
    return rc;
}
