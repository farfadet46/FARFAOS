/* crypto.c - SHA-256, HMAC, HKDF, X25519 (d'après TweetNaCl, domaine public) et AES-128-GCM.
 * Écrit pour la clarté plus que pour la vitesse : suffisant pour des pages web. */
#include "kernel.h"
#include "crypto.h"

/* ---------- SHA-256 ---------- */
static const u32 K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
    0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
    0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(struct sha256 *s, const u8 *p) {
    u32 w[64];
    for (int i = 0; i < 16; i++) w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    u32 a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        u32 t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        u32 t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
void sha256_init(struct sha256 *s) {
    static const u32 iv[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    memcpy(s->h, iv, 32); s->n = 0; s->len = 0;
}
void sha256_update(struct sha256 *s, const void *data, u32 len) {
    const u8 *p = data;
    s->len += len;
    while (len) {
        u32 k = MIN(len, 64 - s->n);
        memcpy(s->buf + s->n, p, k); s->n += k; p += k; len -= k;
        if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
    }
}
void sha256_final(struct sha256 *s, u8 *out) {
    u32 bits_hi = (u32)(s->len >> 29), bits_lo = (u32)(s->len << 3);
    u8 pad = 0x80;
    sha256_update(s, &pad, 1);
    u8 z = 0;
    while (s->n != 56) sha256_update(s, &z, 1);
    u8 l[8] = { bits_hi >> 24, bits_hi >> 16, bits_hi >> 8, bits_hi, bits_lo >> 24, bits_lo >> 16, bits_lo >> 8, bits_lo };
    sha256_update(s, l, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = s->h[i] >> 24; out[4 * i + 1] = s->h[i] >> 16; out[4 * i + 2] = s->h[i] >> 8; out[4 * i + 3] = s->h[i]; }
}
void sha256(const void *d, u32 len, u8 *out) { struct sha256 s; sha256_init(&s); sha256_update(&s, d, len); sha256_final(&s, out); }

void hmac_sha256(const u8 *key, u32 klen, const void *d, u32 len, u8 *out) {
    u8 k[64], t[32];
    memset(k, 0, 64);
    if (klen > 64) sha256(key, klen, k); else memcpy(k, key, klen);
    struct sha256 s;
    for (int i = 0; i < 64; i++) k[i] ^= 0x36;
    sha256_init(&s); sha256_update(&s, k, 64); sha256_update(&s, d, len); sha256_final(&s, t);
    for (int i = 0; i < 64; i++) k[i] ^= 0x36 ^ 0x5c;
    sha256_init(&s); sha256_update(&s, k, 64); sha256_update(&s, t, 32); sha256_final(&s, out);
}
void hkdf_extract(const u8 *salt, u32 slen, const u8 *ikm, u32 ilen, u8 *prk) { hmac_sha256(salt, slen, ikm, ilen, prk); }
void hkdf_expand_label(const u8 *secret, const char *label, const u8 *ctx, int clen, u8 *out, int olen) {
    u8 info[100]; int n = 0, ll = strlen(label);
    info[n++] = olen >> 8; info[n++] = olen;
    info[n++] = 6 + ll; memcpy(info + n, "tls13 ", 6); n += 6; memcpy(info + n, label, ll); n += ll;
    info[n++] = clen; if (clen) memcpy(info + n, ctx, clen); n += clen;
    u8 t[32]; int done = 0; u8 cnt = 1;
    u8 m[32 + 100 + 1]; int ml = 0;
    while (done < olen) {
        ml = 0;
        if (cnt > 1) { memcpy(m, t, 32); ml = 32; }
        memcpy(m + ml, info, n); ml += n; m[ml++] = cnt++;
        hmac_sha256(secret, 32, m, ml, t);
        int k = MIN(32, olen - done);
        memcpy(out + done, t, k); done += k;
    }
}

/* ---------- X25519 (TweetNaCl) ---------- */
typedef long long i64;
typedef i64 gf[16];
static const gf _121665 = { 0xDB41, 1 };
static void car25519(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        i64 c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}
static void sel25519(gf p, gf q, int b) {
    i64 c = ~(b - 1);
    for (int i = 0; i < 16; i++) { i64 t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
static void pack25519(u8 *o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car25519(t); car25519(t); car25519(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2 * i] = t[i] & 0xff; o[2 * i + 1] = t[i] >> 8; }
}
static void unpack25519(gf o, const u8 *n) {
    for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((i64)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}
static void A(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void Z(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void M(gf o, const gf a, const gf b) {
    i64 t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car25519(o); car25519(o);
}
static void S(gf o, const gf a) { M(o, a, a); }
static void inv25519(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) { S(c, c); if (a != 2 && a != 4) M(c, c, i); }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}
void x25519(u8 *q, const u8 *n, const u8 *p) {
    u8 z[32];
    i64 r;
    gf x, a, b, c, d, e, f;
    for (int i = 0; i < 31; i++) z[i] = n[i];
    z[31] = (n[31] & 127) | 64;
    z[0] &= 248;
    unpack25519(x, p);
    for (int i = 0; i < 16; i++) { b[i] = x[i]; d[i] = a[i] = c[i] = 0; }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, r); sel25519(c, d, r);
        A(e, a, c); Z(a, a, c); A(c, b, d); Z(b, b, d);
        S(d, e); S(f, a); M(a, c, a); M(c, b, e);
        A(e, a, c); Z(a, a, c); S(b, a); Z(c, d, f);
        M(a, c, _121665); A(a, a, d); M(c, c, a); M(a, d, f); M(d, b, x); S(b, e);
        sel25519(a, b, r); sel25519(c, d, r);
    }
    inv25519(c, c);
    M(a, a, c);
    pack25519(q, a);
}
void x25519_base(u8 *q, const u8 *n) { static const u8 nine[32] = { 9 }; x25519(q, n, nine); }

/* ---------- AES-128 ---------- */
static u8 sbox[256];
static void aes_tables(void) {
    if (sbox[0] == 0x63) return;
    u8 p = 1, q = 1;
    do {                                                            /* génère la S-box (inverse dans GF(2^8) + affine) */
        p = p ^ (p << 1) ^ (p & 0x80 ? 0x1B : 0);
        q ^= q << 1; q ^= q << 2; q ^= q << 4; if (q & 0x80) q ^= 0x09;
        u8 x = q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4));
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
}
void aes128_init(struct aes128 *a, const u8 *key) {
    aes_tables();
    u8 *w = a->rk;
    memcpy(w, key, 16);
    u8 rc = 1;
    for (int i = 16; i < 176; i += 4) {
        u8 t[4] = { w[i - 4], w[i - 3], w[i - 2], w[i - 1] };
        if (i % 16 == 0) {
            u8 x = t[0];
            t[0] = sbox[t[1]] ^ rc; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[x];
            rc = (rc << 1) ^ (rc & 0x80 ? 0x1B : 0);
        }
        for (int k = 0; k < 4; k++) w[i + k] = w[i - 16 + k] ^ t[k];
    }
}
static u8 xt(u8 x) { return (x << 1) ^ (x & 0x80 ? 0x1B : 0); }
void aes128_encrypt(const struct aes128 *a, const u8 *in, u8 *out) {
    u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ a->rk[i];
    for (int r = 1; r <= 10; r++) {
        u8 t[16];
        for (int i = 0; i < 16; i++) t[i] = sbox[s[(i + 4 * (i % 4)) % 16]];   /* SubBytes + ShiftRows */
        if (r < 10)
            for (int c = 0; c < 4; c++) {                          /* MixColumns */
                u8 *col = t + 4 * c, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3], all = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= all ^ xt(a0 ^ a1); col[1] ^= all ^ xt(a1 ^ a2);
                col[2] ^= all ^ xt(a2 ^ a3); col[3] ^= all ^ xt(a3 ^ a0);
            }
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ a->rk[16 * r + i];
    }
    memcpy(out, s, 16);
}

/* ---------- GCM : GHASH par tables de 4 bits (méthode de Shoup) ---------- */
struct gtab { u64 hl[16], hh[16]; };
static void gtab_init(struct gtab *t, const u8 *h) {
    u64 vh = 0, vl = 0;
    for (int i = 0; i < 8; i++) { vh = (vh << 8) | h[i]; vl = (vl << 8) | h[8 + i]; }
    t->hl[8] = vl; t->hh[8] = vh; t->hl[0] = t->hh[0] = 0;
    for (int i = 4; i > 0; i >>= 1) {
        u32 T = (vl & 1) * 0xe1000000u;
        vl = (vh << 63) | (vl >> 1);
        vh = (vh >> 1) ^ ((u64)T << 32);
        t->hl[i] = vl; t->hh[i] = vh;
    }
    for (int i = 2; i <= 8; i *= 2)
        for (int j = 1; j < i; j++) { t->hh[i + j] = t->hh[i] ^ t->hh[j]; t->hl[i + j] = t->hl[i] ^ t->hl[j]; }
}
static const u16 last4[16] = { 0x0000, 0x1c20, 0x3840, 0x2460, 0x7080, 0x6ca0, 0x48c0, 0x54e0,
                               0xe100, 0xfd20, 0xd940, 0xc560, 0x9180, 0x8da0, 0xa9c0, 0xb5e0 };
static void gf_mul(u8 *x, const struct gtab *t) {
    u8 lo = x[15] & 0xf;
    u64 zh = t->hh[lo], zl = t->hl[lo];
    for (int i = 15; i >= 0; i--) {
        lo = x[i] & 0xf; u8 hi = x[i] >> 4, rem;
        if (i != 15) {
            rem = zl & 0xf;
            zl = (zh << 60) | (zl >> 4); zh >>= 4;
            zh ^= (u64)last4[rem] << 48;
            zh ^= t->hh[lo]; zl ^= t->hl[lo];
        }
        rem = zl & 0xf;
        zl = (zh << 60) | (zl >> 4); zh >>= 4;
        zh ^= (u64)last4[rem] << 48;
        zh ^= t->hh[hi]; zl ^= t->hl[hi];
    }
    for (int i = 0; i < 8; i++) { x[i] = zh >> (56 - 8 * i); x[8 + i] = zl >> (56 - 8 * i); }
}
static void ghash(const u8 *h, const u8 *aad, u32 alen, const u8 *c, u32 clen, u8 *out) {
    struct gtab t; gtab_init(&t, h);
    u8 y[16] = { 0 };
    for (u32 i = 0; i < alen; i += 16) { for (u32 k = 0; k < 16 && i + k < alen; k++) y[k] ^= aad[i + k]; gf_mul(y, &t); }
    for (u32 i = 0; i < clen; i += 16) { for (u32 k = 0; k < 16 && i + k < clen; k++) y[k] ^= c[i + k]; gf_mul(y, &t); }
    u8 l[16] = { 0 };
    u32 ab = alen * 8, cb = clen * 8;
    l[4] = ab >> 24; l[5] = ab >> 16; l[6] = ab >> 8; l[7] = ab;
    l[12] = cb >> 24; l[13] = cb >> 16; l[14] = cb >> 8; l[15] = cb;
    for (int k = 0; k < 16; k++) y[k] ^= l[k];
    gf_mul(y, &t);
    memcpy(out, y, 16);
}
static void ctr(const struct aes128 *a, const u8 *iv, u32 start, const u8 *in, u8 *out, u32 len) {
    u8 cb[16], ks[16];
    memcpy(cb, iv, 12);
    u32 n = start;
    for (u32 i = 0; i < len; i += 16) {
        cb[12] = n >> 24; cb[13] = n >> 16; cb[14] = n >> 8; cb[15] = n; n++;
        aes128_encrypt(a, cb, ks);
        for (u32 k = 0; k < 16 && i + k < len; k++) out[i + k] = in[i + k] ^ ks[k];
    }
}
void gcm_encrypt(const struct aes128 *a, const u8 *iv, const u8 *aad, u32 alen, const u8 *p, u32 len, u8 *c, u8 *tag) {
    u8 h[16] = { 0 }, j0[16], s[16];
    aes128_encrypt(a, h, h);
    ctr(a, iv, 2, p, c, len);
    ghash(h, aad, alen, c, len, s);
    memcpy(j0, iv, 12); j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    aes128_encrypt(a, j0, j0);
    for (int k = 0; k < 16; k++) tag[k] = s[k] ^ j0[k];
}
int gcm_decrypt(const struct aes128 *a, const u8 *iv, const u8 *aad, u32 alen, const u8 *c, u32 len, const u8 *tag, u8 *p) {
    u8 h[16] = { 0 }, j0[16], s[16];
    aes128_encrypt(a, h, h);
    ghash(h, aad, alen, c, len, s);
    memcpy(j0, iv, 12); j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    aes128_encrypt(a, j0, j0);
    u8 d = 0;
    for (int k = 0; k < 16; k++) d |= (s[k] ^ j0[k]) ^ tag[k];
    if (d) return -1;
    ctr(a, iv, 2, c, p, len);
    return 0;
}
