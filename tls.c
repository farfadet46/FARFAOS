/* tls.c - client TLS 1.3 (RFC 8446) : X25519 + TLS_AES_128_GCM_SHA256.
 * Le certificat du serveur n'est PAS vérifié (pas de magasin d'autorités) : la connexion est
 * chiffrée, mais l'identité du site n'est pas garantie. */
#include "net.h"
#include "crypto.h"

#define MAXREC (16384 + 256)
struct tls {
    int tcp;
    struct aes128 rk, wk;           /* clés de lecture / d'écriture */
    u8 riv[12], wiv[12];
    u32 rseq, wseq;                 /* numéros d'enregistrement (32 bits suffisent ici) */
    u8 rec[MAXREC + 5];             /* enregistrement reçu */
    u8 *app; int app_pos, app_len;  /* données d'application déchiffrées non lues */
    int eof;
};

static int tcp_read_full(int c, u8 *b, int n, int ms) {
    int got = 0;
    while (got < n) {
        int r = tcp_recv(c, b + got, n - got, ms);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}
/* lit un enregistrement : type, données (dans t->rec + 5), longueur */
static int read_record(struct tls *t, int *type) {
    if (tcp_read_full(t->tcp, t->rec, 5, 15000) < 0) return -1;
    int len = be16(t->rec + 3);
    if (len > MAXREC) return -1;
    if (tcp_read_full(t->tcp, t->rec + 5, len, 15000) < 0) return -1;
    *type = t->rec[0];
    return len;
}
static void nonce(const u8 *iv, u32 seq, u8 *n) {
    memcpy(n, iv, 12);
    n[8] ^= seq >> 24; n[9] ^= seq >> 16; n[10] ^= seq >> 8; n[11] ^= seq;
}
/* déchiffre l'enregistrement courant ; renvoie la longueur du contenu, *type = type intérieur */
static int decrypt_record(struct tls *t, int len, int *type) {
    if (len < 17) return -1;
    u8 n[12]; nonce(t->riv, t->rseq++, n);
    u8 *c = t->rec + 5;
    if (gcm_decrypt(&t->rk, n, t->rec, 5, c, len - 16, c + len - 16, c) < 0) return -1;
    int l = len - 16;
    while (l > 0 && !c[l - 1]) l--;                                 /* bourrage */
    if (!l) return -1;
    *type = c[--l];
    return l;
}
static int send_record(struct tls *t, int type, const u8 *d, int len) {
    static u8 out[5 + 16384 + 17];
    while (len >= 0) {
        int n = MIN(len, 16000);
        int clen = n + 1 + 16;
        out[0] = 23; out[1] = 3; out[2] = 3; wbe16(out + 3, clen);
        static u8 p[16001];
        memcpy(p, d, n); p[n] = type;
        u8 nn[12]; nonce(t->wiv, t->wseq++, nn);
        gcm_encrypt(&t->wk, nn, out, 5, p, n + 1, out + 5, out + 5 + n + 1);
        if (tcp_send(t->tcp, out, 5 + clen) < 0) return -1;
        d += n; len -= n;
        if (!len) break;
    }
    return 0;
}
static void set_keys(struct aes128 *k, u8 *iv, const u8 *secret) {
    u8 key[16];
    hkdf_expand_label(secret, "key", NULL, 0, key, 16);
    hkdf_expand_label(secret, "iv", NULL, 0, iv, 12);
    aes128_init(k, key);
}
static void derive(const u8 *secret, const char *label, const u8 *hash, u8 *out) { hkdf_expand_label(secret, label, hash, 32, out, 32); }
static void hash_now(struct sha256 *tr, u8 *out) { struct sha256 c = *tr; sha256_final(&c, out); }

void *tls_open(int tcp, const char *host, char *err, int errmax) {
    struct tls *t = kalloc_try(sizeof *t);
    if (!t) { strlcpy(err, "M\xc3\xa9moire insuffisante.", errmax); return NULL; }
    memset(t, 0, sizeof *t);
    t->tcp = tcp;
    u8 priv[32], pub[32];
    net_random(priv, 32);
    x25519_base(pub, priv);
    /* ---- ClientHello ---- */
    static u8 ch[512];
    int n = 0, hl = strlen(host);
    if (hl > 200) hl = 200;
    ch[n++] = 1; n += 3;                                            /* type, longueur (plus tard) */
    ch[n++] = 3; ch[n++] = 3;
    net_random(ch + n, 32); n += 32;
    ch[n++] = 32; net_random(ch + n, 32); n += 32;                  /* identifiant de session (compatibilité) */
    ch[n++] = 0; ch[n++] = 2; ch[n++] = 0x13; ch[n++] = 0x01;       /* TLS_AES_128_GCM_SHA256 */
    ch[n++] = 1; ch[n++] = 0;
    int ext = n; n += 2;
    /* nom du serveur */
    ch[n++] = 0; ch[n++] = 0; wbe16(ch + n, hl + 5); n += 2; wbe16(ch + n, hl + 3); n += 2;
    ch[n++] = 0; wbe16(ch + n, hl); n += 2; memcpy(ch + n, host, hl); n += hl;
    /* groupes : x25519 */
    static const u8 groups[] = { 0, 10, 0, 4, 0, 2, 0, 0x1d };
    memcpy(ch + n, groups, sizeof groups); n += sizeof groups;
    /* algorithmes de signature (annoncés ; non vérifiés) */
    static const u8 sigs[] = { 0, 13, 0, 20, 0, 18, 4, 3, 8, 4, 4, 1, 5, 3, 8, 5, 5, 1, 8, 6, 6, 1, 2, 1 };
    memcpy(ch + n, sigs, sizeof sigs); n += sizeof sigs;
    /* versions : TLS 1.3 */
    static const u8 vers[] = { 0, 43, 0, 3, 2, 3, 4 };
    memcpy(ch + n, vers, sizeof vers); n += sizeof vers;
    /* modes PSK (demandé par certains serveurs) */
    static const u8 psk[] = { 0, 45, 0, 2, 1, 1 };
    memcpy(ch + n, psk, sizeof psk); n += sizeof psk;
    /* ALPN : http/1.1 */
    static const u8 alpn[] = { 0, 16, 0, 11, 0, 9, 8, 'h', 't', 't', 'p', '/', '1', '.', '1' };
    memcpy(ch + n, alpn, sizeof alpn); n += sizeof alpn;
    /* partage de clé */
    ch[n++] = 0; ch[n++] = 51; wbe16(ch + n, 38); n += 2; wbe16(ch + n, 36); n += 2;
    ch[n++] = 0; ch[n++] = 0x1d; ch[n++] = 0; ch[n++] = 32; memcpy(ch + n, pub, 32); n += 32;
    wbe16(ch + ext, n - ext - 2);
    ch[1] = (n - 4) >> 16; ch[2] = (n - 4) >> 8; ch[3] = n - 4;
    struct sha256 tr; sha256_init(&tr); sha256_update(&tr, ch, n);
    static u8 rec[5 + 512];
    rec[0] = 22; rec[1] = 3; rec[2] = 1; wbe16(rec + 3, n); memcpy(rec + 5, ch, n);
    if (tcp_send(tcp, rec, 5 + n) < 0) goto io;
    /* ---- ServerHello ---- */
    int type, len;
    for (;;) {
        len = read_record(t, &type);
        if (len < 0) goto io;
        if (type == 20) continue;
        if (type == 21) { strlcpy(err, "Le serveur refuse la connexion chiffr\xc3\xa9""e (TLS 1.3 avec X25519 n\xc3\xa9""cessaire).", errmax); goto fail; }
        if (type != 22) goto proto;
        break;
    }
    u8 *sh = t->rec + 5;
    if (len < 4 || sh[0] != 2) goto proto;
    int shl = (sh[1] << 16 | sh[2] << 8 | sh[3]) + 4;
    if (shl > len) goto proto;
    static const u8 hrr[32] = { 0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11,0xBE,0x1D,0x8C,0x02,0x1E,0x65,0xB8,0x91,
                                0xC2,0xA2,0x11,0x16,0x7A,0xBB,0x8C,0x5E,0x07,0x9E,0x09,0xE2,0xC8,0xA8,0x33,0x9C };
    if (!memcmp(sh + 6, hrr, 32)) { strlcpy(err, "Le serveur demande un \xc3\xa9""change de cl\xc3\xa9s non pris en charge.", errmax); goto fail; }
    int p = 4 + 2 + 32;
    p += 1 + sh[p];
    if (p + 3 > shl || be16(sh + p) != 0x1301) { strlcpy(err, "Chiffrement propos\xc3\xa9 par le serveur non pris en charge.", errmax); goto fail; }
    p += 3;
    int el = be16(sh + p); p += 2;
    u8 spub[32]; int have_key = 0, v13 = 0;
    for (int e = p; e + 4 <= p + el && e + 4 <= shl; ) {
        int et = be16(sh + e), elen = be16(sh + e + 2);
        if (et == 43 && elen == 2 && be16(sh + e + 4) == 0x0304) v13 = 1;
        if (et == 51 && elen >= 36 && be16(sh + e + 4) == 0x1d && be16(sh + e + 6) == 32) { memcpy(spub, sh + e + 8, 32); have_key = 1; }
        e += 4 + elen;
    }
    if (!v13) { strlcpy(err, "Ce site n'accepte pas TLS 1.3.", errmax); goto fail; }
    if (!have_key) goto proto;
    sha256_update(&tr, sh, shl);
    /* ---- secrets de la poignée de main ---- */
    u8 shared[32], zero[32], es[32], dsec[32], hs[32], chs[32], shs[32], h[32], empty[32];
    x25519(shared, priv, spub);
    memset(zero, 0, 32);
    sha256("", 0, empty);
    hkdf_extract(zero, 32, zero, 32, es);
    derive(es, "derived", empty, dsec);
    hkdf_extract(dsec, 32, shared, 32, hs);
    hash_now(&tr, h);
    derive(hs, "c hs traffic", h, chs);
    derive(hs, "s hs traffic", h, shs);
    set_keys(&t->rk, t->riv, shs);
    set_keys(&t->wk, t->wiv, chs);
    /* ---- messages chiffrés du serveur, jusqu'à Finished ---- */
    static u8 hbuf[32768]; int hlen = 0, done = 0;
    while (!done) {
        len = read_record(t, &type);
        if (len < 0) goto io;
        if (type == 20) continue;
        if (type != 23) goto proto;
        int it, l = decrypt_record(t, len, &it);
        if (l < 0) goto proto;
        if (it == 21) { strlcpy(err, "Le serveur a interrompu la connexion chiffr\xc3\xa9""e.", errmax); goto fail; }
        if (it != 22) goto proto;
        if (hlen + l > (int)sizeof hbuf) goto proto;
        memcpy(hbuf + hlen, t->rec + 5, l); hlen += l;
        int q = 0;
        while (q + 4 <= hlen) {
            int mt = hbuf[q], ml = hbuf[q + 1] << 16 | hbuf[q + 2] << 8 | hbuf[q + 3];
            if (q + 4 + ml > hlen) break;
            if (mt == 20) {                                         /* Finished du serveur : vérification */
                u8 fk[32], expect[32];
                hkdf_expand_label(shs, "finished", NULL, 0, fk, 32);
                hash_now(&tr, h);
                hmac_sha256(fk, 32, h, 32, expect);
                if (ml != 32 || memcmp(expect, hbuf + q + 4, 32)) goto proto;
                sha256_update(&tr, hbuf + q, 4 + ml);
                done = 1; q += 4 + ml;
                break;
            }
            sha256_update(&tr, hbuf + q, 4 + ml);
            q += 4 + ml;
        }
        memmove(hbuf, hbuf + q, hlen - q); hlen -= q;
    }
    /* ---- secrets de l'application ---- */
    u8 th[32], ms[32], cap[32], sap[32];
    hash_now(&tr, th);                                              /* jusqu'au Finished du serveur */
    derive(hs, "derived", empty, dsec);
    hkdf_extract(dsec, 32, zero, 32, ms);
    derive(ms, "c ap traffic", th, cap);
    derive(ms, "s ap traffic", th, sap);
    /* ---- Finished du client ---- */
    static const u8 ccs[] = { 20, 3, 3, 0, 1, 1 };
    if (tcp_send(tcp, ccs, 6) < 0) goto io;
    u8 fk[32], fin[36];
    hkdf_expand_label(chs, "finished", NULL, 0, fk, 32);
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 32;
    hmac_sha256(fk, 32, th, 32, fin + 4);
    if (send_record(t, 22, fin, 36) < 0) goto io;
    t->rseq = 0; t->wseq = 0;
    set_keys(&t->rk, t->riv, sap);
    set_keys(&t->wk, t->wiv, cap);
    memset(priv, 0, 32);
    return t;
io:
    strlcpy(err, "La connexion chiffr\xc3\xa9""e a \xc3\xa9""chou\xc3\xa9 (r\xc3\xa9seau).", errmax);
    goto fail;
proto:
    strlcpy(err, "Erreur dans la poign\xc3\xa9""e de main TLS.", errmax);
fail:
    kfree(t);
    return NULL;
}

int tls_send(void *tv, const void *d, int len) { return send_record(tv, 23, d, len); }

int tls_recv(void *tv, void *buf, int max, int ms) {
    struct tls *t = tv;
    (void)ms;
    for (;;) {
        if (t->app_pos < t->app_len) {
            int n = MIN(max, t->app_len - t->app_pos);
            memcpy(buf, t->app + t->app_pos, n);
            t->app_pos += n;
            return n;
        }
        if (t->eof) return 0;
        int type, len = read_record(t, &type);
        if (len < 0) { t->eof = 1; return 0; }                      /* fermé sans alerte : fin quand même */
        if (type != 23) continue;
        int it, l = decrypt_record(t, len, &it);
        if (l < 0) return -1;
        if (it == 21) { t->eof = 1; return 0; }                     /* close_notify */
        if (it != 23) continue;                                     /* tickets de session, etc. */
        t->app = t->rec + 5; t->app_pos = 0; t->app_len = l;
    }
}

void tls_close(void *tv) {
    struct tls *t = tv;
    if (!t) return;
    static const u8 alert[2] = { 1, 0 };
    send_record(t, 21, alert, 2);
    kfree(t);
}
