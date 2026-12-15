/* mod_pdfdoc.c - Lecteur PDF : lecture du fichier (objets, table des références, flux d'objets,
 * filtres de décompression, chiffrement standard avec mot de passe vide, arbre des pages) */
#include "pdf.h"

char *stbi_zlib_decode_malloc_guesssize_headerflag(const char *buffer, int len, int initial_size, int *outlen, int parse_header);
void free(void *p);

pobj pdf_null = { PO_NULL, 0, { 0 } };
#define MAXOBJ (1 << 22)
static int iabs(int x) { return x < 0 ? -x : x; }
#define MAXOUT (128u << 20)                         /* flux décodé : 128 Mo au plus */

/* ---------- mémoire par blocs ---------- */
struct ablock { struct ablock *next; };
void *ar_alloc(struct arena *a, u32 n) {
    n = (n + 7) & ~7u;
    if (a->limit && a->total + n > a->limit) return NULL;
    if (n > 16384) {                                /* gros morceau : bloc à lui seul */
        struct ablock *b = kalloc_try(sizeof(struct ablock) + 8 + n);
        if (!b) return NULL;
        b->next = a->blocks; a->blocks = b; a->total += n;
        return (u8 *)b + 8;
    }
    if (a->left < n) {
        struct ablock *b = kalloc_try(65536);
        if (!b) return NULL;
        b->next = a->blocks; a->blocks = b;
        a->cur = (u8 *)b + 8; a->left = 65536 - 8;
    }
    void *p = a->cur;
    a->cur += n; a->left -= n; a->total += n;
    memset(p, 0, n);
    return p;
}
void ar_free(struct arena *a) {
    while (a->blocks) { struct ablock *b = a->blocks; a->blocks = b->next; kfree(b); }
    a->cur = NULL; a->left = 0; a->total = 0;
}

/* ---------- analyse lexicale ---------- */
static int is_ws(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
static int is_delim(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
void pdf_skip_ws(struct plex *l) {
    while (l->p < l->end) {
        if (is_ws(*l->p)) l->p++;
        else if (*l->p == '%') { while (l->p < l->end && *l->p != '\n' && *l->p != '\r') l->p++; }
        else break;
    }
}
static pobj *mk(struct plex *l, int t) {
    pobj *o = ar_alloc(l->ar, sizeof *o);
    if (o) o->t = t;
    return o;
}
static pobj *mkstr(struct plex *l, int t, const u8 *s, int n) {
    pobj *o = mk(l, t);
    if (!o) return NULL;
    o->u.s = ar_alloc(l->ar, n + 1);
    if (!o->u.s) return NULL;
    memcpy(o->u.s, s, n); o->u.s[n] = 0; o->n = n;
    return o;
}
/* nombre : renvoie 1 et la valeur ; isint vrai si entier */
static int lex_num(struct plex *l, double *v, int *isint) {
    const u8 *p = l->p;
    int neg = 0, any = 0, dot = 0; double r = 0, f = 0.1;
    if (p < l->end && (*p == '+' || *p == '-')) { neg = *p == '-'; p++; }
    for (; p < l->end; p++) {
        if (*p >= '0' && *p <= '9') { any = 1; if (dot) { r += (*p - '0') * f; f *= 0.1; } else r = r * 10 + (*p - '0'); }
        else if (*p == '.' && !dot) dot = 1;
        else if (*p == '-' && any) continue;        /* « 1-2 » mal formé : ignoré comme les lecteurs courants */
        else break;
    }
    if (!any && !dot) return 0;
    if (p < l->end && !is_ws(*p) && !is_delim(*p)) return 0;
    l->p = p;
    *v = neg ? -r : r; *isint = !dot;
    return 1;
}
static pobj *parse_string(struct plex *l) {
    const u8 *p = l->p + 1;
    int cap = 64, n = 0, depth = 1;
    u8 tmp[256]; u8 *b = tmp; cap = sizeof tmp;
    u8 *big = NULL;
    for (; p < l->end; p++) {
        int c = *p;
        if (c == '\\' && p + 1 < l->end) {
            c = *++p;
            switch (c) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case '\r': if (p + 1 < l->end && p[1] == '\n') p++; continue;
            case '\n': continue;
            default:
                if (c >= '0' && c <= '7') {
                    int v = c - '0', k = 0;
                    while (k < 2 && p + 1 < l->end && p[1] >= '0' && p[1] <= '7') { v = v * 8 + *++p - '0'; k++; }
                    c = v & 255;
                }
            }
        } else if (c == '(') depth++;
        else if (c == ')') { if (--depth == 0) { p++; break; } }
        if (n == cap) {
            int nc = cap * 2;
            u8 *nb = kalloc_try(nc);
            if (!nb) break;
            memcpy(nb, b, n);
            kfree(big); big = b = nb; cap = nc;
        }
        b[n++] = c;
    }
    l->p = p;
    pobj *o = mkstr(l, PO_STR, b, n);
    kfree(big);
    return o;
}
static pobj *parse_hex(struct plex *l) {
    const u8 *p = l->p + 1, *s = p;
    while (p < l->end && *p != '>') p++;
    int n = 0, half = -1;
    pobj *o = mk(l, PO_STR);
    if (!o) return NULL;
    o->u.s = ar_alloc(l->ar, (p - s) / 2 + 2);
    if (!o->u.s) return NULL;
    for (; s < p; s++) {
        int v = hexv(*s);
        if (v < 0) continue;
        if (half < 0) half = v; else { o->u.s[n++] = half << 4 | v; half = -1; }
    }
    if (half >= 0) o->u.s[n++] = half << 4;
    o->n = n;
    l->p = p < l->end ? p + 1 : p;
    return o;
}
static pobj *parse_name(struct plex *l) {
    const u8 *p = l->p + 1;
    u8 b[128]; int n = 0;
    while (p < l->end && !is_ws(*p) && !is_delim(*p)) {
        int c = *p++;
        if (c == '#' && p + 1 < l->end && hexv(p[0]) >= 0 && hexv(p[1]) >= 0) { c = hexv(p[0]) << 4 | hexv(p[1]); p += 2; }
        if (n < 127) b[n++] = c;
    }
    l->p = p;
    return mkstr(l, PO_NAME, b, n);
}
#define MAXITEMS 65536
pobj *pdf_parse(struct plex *l, int depth) {
    pdf_skip_ws(l);
    if (l->p >= l->end || depth > 48) return NULL;
    int c = *l->p;
    if (c == '/') return parse_name(l);
    if (c == '(') return parse_string(l);
    if (c == '<') {
        if (l->p + 1 < l->end && l->p[1] == '<') {
            l->p += 2;
            int cap = 16, n = 0;
            struct pkv *kv = kalloc_try(cap * sizeof *kv);
            if (!kv) return NULL;
            for (;;) {
                pdf_skip_ws(l);
                if (l->p >= l->end) break;
                if (*l->p == '>') { l->p += l->p + 1 < l->end && l->p[1] == '>' ? 2 : 1; break; }
                pobj *k = pdf_parse(l, depth + 1);
                if (!k) break;
                if (k->t != PO_NAME) { if (k->t == PO_OP && (!strcmp(k->u.s, "endobj") || !strcmp(k->u.s, "stream"))) break; continue; }
                pobj *v = pdf_parse(l, depth + 1);
                if (!v) break;
                if (v->t == PO_OP) { if (!strcmp(v->u.s, "endobj") || !strcmp(v->u.s, "stream")) break; continue; }
                if (n == cap) {
                    if (cap >= MAXITEMS) break;
                    struct pkv *nk = kalloc_try(cap * 2 * sizeof *kv);
                    if (!nk) break;
                    memcpy(nk, kv, n * sizeof *kv); kfree(kv); kv = nk; cap *= 2;
                }
                kv[n].k = k->u.s; kv[n].v = v; n++;
            }
            pobj *o = mk(l, PO_DICT);
            if (o) { o->u.d = ar_alloc(l->ar, n * sizeof *kv + 8); if (o->u.d) { memcpy(o->u.d, kv, n * sizeof *kv); o->n = n; } }
            kfree(kv);
            return o;
        }
        return parse_hex(l);
    }
    if (c == '[') {
        l->p++;
        int cap = 16, n = 0;
        pobj **it = kalloc_try(cap * sizeof *it);
        if (!it) return NULL;
        for (;;) {
            pdf_skip_ws(l);
            if (l->p >= l->end) break;
            if (*l->p == ']') { l->p++; break; }
            pobj *v = pdf_parse(l, depth + 1);
            if (!v) break;
            if (v->t == PO_OP && (!strcmp(v->u.s, "endobj") || !strcmp(v->u.s, "stream"))) break;
            if (n == cap) {
                if (cap >= MAXITEMS * 4) break;
                pobj **ni = kalloc_try(cap * 2 * sizeof *it);
                if (!ni) break;
                memcpy(ni, it, n * sizeof *it); kfree(it); it = ni; cap *= 2;
            }
            it[n++] = v;
        }
        pobj *o = mk(l, PO_ARR);
        if (o) { o->u.a = ar_alloc(l->ar, n * sizeof *it + 8); if (o->u.a) { memcpy(o->u.a, it, n * sizeof *it); o->n = n; } }
        kfree(it);
        return o;
    }
    if (c == ']' || c == '>' || c == ')' || c == '{' || c == '}') { l->p++; pobj *o = mkstr(l, PO_OP, (const u8 *)l->p - 1, 1); return o; }
    double v; int isint;
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
        const u8 *save = l->p;
        if (lex_num(l, &v, &isint)) {
            if (isint && l->refs && v >= 0) {       /* « 12 0 R » */
                const u8 *s2 = l->p;
                pdf_skip_ws(l);
                double g; int gi;
                if (l->p < l->end && *l->p >= '0' && *l->p <= '9' && lex_num(l, &g, &gi) && gi) {
                    pdf_skip_ws(l);
                    if (l->p < l->end && *l->p == 'R' && (l->p + 1 >= l->end || is_ws(l->p[1]) || is_delim(l->p[1]))) {
                        l->p++;
                        pobj *o = mk(l, PO_REF);
                        if (o) { o->u.ref.num = (int)v; o->u.ref.gen = (int)g; }
                        return o;
                    }
                }
                l->p = s2;
            }
            pobj *o = mk(l, isint && v > -2147483647.0 && v < 2147483647.0 ? PO_INT : PO_REAL);
            if (o) { if (o->t == PO_INT) o->u.i = (int)v; else o->u.r = (float)v; }
            return o;
        }
        l->p = save;
    }
    const u8 *s = l->p;
    while (l->p < l->end && !is_ws(*l->p) && !is_delim(*l->p)) l->p++;
    if (l->p == s) { l->p++; return mkstr(l, PO_OP, s, 1); }
    int n = l->p - s;
    if (n == 4 && !memcmp(s, "true", 4)) { pobj *o = mk(l, PO_BOOL); if (o) o->u.i = 1; return o; }
    if (n == 5 && !memcmp(s, "false", 5)) return mk(l, PO_BOOL);
    if (n == 4 && !memcmp(s, "null", 4)) return mk(l, PO_NULL);
    return mkstr(l, PO_OP, s, MIN(n, 63));
}

/* ---------- accès ---------- */
int pdf_num(pobj *o, float *v) {
    if (!o) return 0;
    if (o->t == PO_INT) { *v = o->u.i; return 1; }
    if (o->t == PO_REAL) { *v = o->u.r; return 1; }
    return 0;
}
int pdf_is_name(pobj *o, const char *n) { return o && o->t == PO_NAME && !strcmp(o->u.s, n); }
static pobj *load_obj(struct pdoc *d, int num);
pobj *pdf_resolve(struct pdoc *d, pobj *o) {
    for (int k = 0; o && o->t == PO_REF && k < 8; k++) o = load_obj(d, o->u.ref.num);
    return o && o->t != PO_REF ? o : NULL;
}
pobj *pdf_dict_of(struct pdoc *d, pobj *o) {
    o = pdf_resolve(d, o);
    if (o && o->t == PO_STREAM) return o->u.st.dict;
    return o && o->t == PO_DICT ? o : NULL;
}
pobj *pdf_get(struct pdoc *d, pobj *dict, const char *key) {
    dict = pdf_dict_of(d, dict);
    if (!dict || !dict->u.d) return NULL;
    for (int k = 0; k < dict->n; k++) if (!strcmp(dict->u.d[k].k, key)) return pdf_resolve(d, dict->u.d[k].v);
    return NULL;
}
float pdf_fnum(struct pdoc *d, pobj *dict, const char *key, float def) { float v; return pdf_num(pdf_get(d, dict, key), &v) ? v : def; }
int pdf_int(struct pdoc *d, pobj *dict, const char *key, int def) { float v; return pdf_num(pdf_get(d, dict, key), &v) ? (int)v : def; }

/* ---------- chiffrement : MD5, RC4, AES-128 (déchiffrement) ---------- */
struct md5 { u32 h[4]; u8 b[64]; u32 n, lo; };
static const u32 md5k[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,
    0x6b901122,0xfd987193,0xa679438e,0x49b40821,0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
    0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,
    0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,
    0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
static const u8 md5r[64] = { 7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
    4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
static void md5_block(struct md5 *m) {
    u32 w[16], a = m->h[0], b = m->h[1], c = m->h[2], dd = m->h[3];
    for (int i = 0; i < 16; i++) w[i] = m->b[i * 4] | m->b[i * 4 + 1] << 8 | m->b[i * 4 + 2] << 16 | (u32)m->b[i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
        u32 f; int g;
        if (i < 16) { f = (b & c) | (~b & dd); g = i; }
        else if (i < 32) { f = (dd & b) | (~dd & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ dd; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~dd); g = (7 * i) & 15; }
        u32 t = dd; dd = c; c = b;
        u32 x = a + f + md5k[i] + w[g];
        b = b + (x << md5r[i] | x >> (32 - md5r[i]));
        a = t;
    }
    m->h[0] += a; m->h[1] += b; m->h[2] += c; m->h[3] += dd;
}
static void md5_init(struct md5 *m) { m->h[0] = 0x67452301; m->h[1] = 0xefcdab89; m->h[2] = 0x98badcfe; m->h[3] = 0x10325476; m->n = 0; m->lo = 0; }
static void md5_add(struct md5 *m, const void *p, u32 n) {
    const u8 *s = p;
    m->lo += n;
    while (n--) { m->b[m->n++] = *s++; if (m->n == 64) { md5_block(m); m->n = 0; } }
}
static void md5_end(struct md5 *m, u8 *out) {
    u32 bits = m->lo * 8, hi = m->lo >> 29;
    u8 z = 0x80; md5_add(m, &z, 1); m->lo -= 1;
    z = 0;
    while (m->n != 56) { md5_add(m, &z, 1); m->lo -= 1; }
    u8 l[8] = { bits, bits >> 8, bits >> 16, bits >> 24, hi, hi >> 8, hi >> 16, hi >> 24 };
    md5_add(m, l, 8);
    for (int i = 0; i < 16; i++) out[i] = m->h[i / 4] >> (8 * (i % 4));
}
static void rc4(const u8 *key, int kl, u8 *data, int n) {
    u8 s[256]; int i, j = 0;
    for (i = 0; i < 256; i++) s[i] = i;
    for (i = 0; i < 256; i++) { j = (j + s[i] + key[i % kl]) & 255; u8 t = s[i]; s[i] = s[j]; s[j] = t; }
    i = j = 0;
    for (int k = 0; k < n; k++) {
        i = (i + 1) & 255; j = (j + s[i]) & 255;
        u8 t = s[i]; s[i] = s[j]; s[j] = t;
        data[k] ^= s[(s[i] + s[j]) & 255];
    }
}
static u8 sbox[256], isbox[256];
static void aes_tab(void) {
    if (sbox[1]) return;
    u8 p = 1, q = 1;
    do {
        p = p ^ (p << 1) ^ (p & 0x80 ? 0x1B : 0);
        q ^= q << 1; q ^= q << 2; q ^= q << 4; if (q & 0x80) q ^= 0x09;
        u8 x = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4);
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) isbox[sbox[i]] = i;
}
static u8 xt(u8 x) { return x << 1 ^ (x & 0x80 ? 0x1B : 0); }
static u8 gm(u8 a, u8 b) { u8 r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }
static void aes_dec_block(const u8 *rk, const u8 *in, u8 *out) {     /* rk : 176 octets (clé étendue) */
    u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
    for (int r = 9; r >= 0; r--) {
        u8 t[16];
        for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) t[c * 4 + k] = s[((c - k + 4) % 4) * 4 + k];   /* InvShiftRows */
        for (int i = 0; i < 16; i++) s[i] = isbox[t[i]] ^ rk[r * 16 + i];
        if (r) for (int c = 0; c < 4; c++) {                                                        /* InvMixColumns */
            u8 *v = s + c * 4, a0 = v[0], a1 = v[1], a2 = v[2], a3 = v[3];
            v[0] = gm(a0, 14) ^ gm(a1, 11) ^ gm(a2, 13) ^ gm(a3, 9);
            v[1] = gm(a0, 9) ^ gm(a1, 14) ^ gm(a2, 11) ^ gm(a3, 13);
            v[2] = gm(a0, 13) ^ gm(a1, 9) ^ gm(a2, 14) ^ gm(a3, 11);
            v[3] = gm(a0, 11) ^ gm(a1, 13) ^ gm(a2, 9) ^ gm(a3, 14);
        }
    }
    memcpy(out, s, 16);
}
static void aes_expand(const u8 *key, u8 *rk) {
    aes_tab();
    memcpy(rk, key, 16);
    u8 rc = 1;
    for (int i = 16; i < 176; i += 4) {
        u8 t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
        if (i % 16 == 0) { u8 x = t[0]; t[0] = sbox[t[1]] ^ rc; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[x]; rc = xt(rc); }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}
static int aes_cbc_dec(const u8 *key, u8 *data, int n) {      /* 16 premiers octets : vecteur ; renvoie la longueur claire */
    if (n < 32 || n % 16) return n >= 16 ? 0 : -1;
    u8 rk[176], prev[16], cur[16];
    aes_expand(key, rk);
    memcpy(prev, data, 16);
    for (int o = 16; o < n; o += 16) {
        memcpy(cur, data + o, 16);
        aes_dec_block(rk, cur, data + o - 16);
        for (int k = 0; k < 16; k++) data[o - 16 + k] ^= prev[k];
        memcpy(prev, cur, 16);
    }
    int m = n - 16, pad = data[m - 1];
    if (pad >= 1 && pad <= 16 && pad <= m) m -= pad;
    return m;
}
static const u8 pdfpad[32] = { 0x28,0xBF,0x4E,0x5E,0x4E,0x75,0x8A,0x41,0x64,0x00,0x4E,0x56,0xFF,0xFA,0x01,0x08,
                               0x2E,0x2E,0x00,0xB6,0xD0,0x68,0x3E,0x80,0x2F,0x0C,0xA9,0xFE,0x64,0x53,0x69,0x7A };
static int setup_crypt(struct pdoc *d, pobj *enc, char *err) {
    if (!pdf_is_name(pdf_get(d, enc, "Filter"), "Standard")) { strcpy(err, "Ce PDF est chiffr\xc3\xa9 d'une fa\xc3\xa7on non prise en charge."); return -1; }
    int v = pdf_int(d, enc, "V", 0), r = pdf_int(d, enc, "R", 2);
    if (v >= 5 || r >= 5) { strcpy(err, "Ce PDF est chiffr\xc3\xa9 en AES-256 : ce n'est pas encore pris en charge."); return -1; }
    int len = pdf_int(d, enc, "Length", 40) / 8;
    if (r == 2) len = 5;
    if (len < 5 || len > 16) len = 16;
    d->aes = 0;
    if (v == 4) {
        pobj *cf = pdf_get(d, enc, "CF"), *stm = pdf_get(d, enc, "StmF");
        pobj *f = stm && stm->t == PO_NAME ? pdf_get(d, cf, stm->u.s) : NULL;
        pobj *cfm = f ? pdf_get(d, f, "CFM") : NULL;
        if (pdf_is_name(stm, "Identity")) { d->crypt = 0; return 0; }
        if (pdf_is_name(cfm, "AESV2")) d->aes = 1;
        else if (cfm && !pdf_is_name(cfm, "V2")) { strcpy(err, "Ce PDF est chiffr\xc3\xa9 d'une fa\xc3\xa7on non prise en charge."); return -1; }
        len = 16;
    }
    pobj *o = pdf_get(d, enc, "O"), *u = pdf_get(d, enc, "U"), *id = pdf_get(d, d->trailer, "ID");
    pobj *id0 = id && id->t == PO_ARR && id->n ? pdf_resolve(d, id->u.a[0]) : NULL;
    if (!o || o->t != PO_STR || o->n < 32 || !u || u->t != PO_STR || u->n < 16) { strcpy(err, "Chiffrement du PDF illisible."); return -1; }
    int p = pdf_int(d, enc, "P", 0);
    struct md5 m; u8 h[16];
    md5_init(&m);
    md5_add(&m, pdfpad, 32); md5_add(&m, o->u.s, 32);
    u8 pb[4] = { p, p >> 8, p >> 16, p >> 24 }; md5_add(&m, pb, 4);
    if (id0 && id0->t == PO_STR) md5_add(&m, id0->u.s, id0->n);
    pobj *em = pdf_get(d, enc, "EncryptMetadata");
    if (r >= 4 && em && em->t == PO_BOOL && !em->u.i) { u8 ff[4] = { 255, 255, 255, 255 }; md5_add(&m, ff, 4); }
    md5_end(&m, h);
    if (r >= 3) for (int k = 0; k < 50; k++) { md5_init(&m); md5_add(&m, h, len); md5_end(&m, h); }
    memcpy(d->key, h, len); d->keylen = len;
    u8 chk[32];
    if (r == 2) { memcpy(chk, pdfpad, 32); rc4(d->key, len, chk, 32); if (memcmp(chk, u->u.s, 32)) goto pw; }
    else {
        md5_init(&m); md5_add(&m, pdfpad, 32);
        if (id0 && id0->t == PO_STR) md5_add(&m, id0->u.s, id0->n);
        md5_end(&m, chk);
        for (int k = 0; k < 20; k++) { u8 kk[16]; for (int i = 0; i < len; i++) kk[i] = d->key[i] ^ k; rc4(kk, len, chk, 16); }
        if (memcmp(chk, u->u.s, 16)) goto pw;
    }
    d->crypt = 1;
    return 0;
pw:
    strcpy(err, "Ce PDF est prot\xc3\xa9g\xc3\xa9 par un mot de passe : il ne peut pas \xc3\xaatre ouvert ici.");
    return -1;
}
static int decrypt(struct pdoc *d, int num, int gen, u8 *data, int n) {
    u8 b[32], h[16];
    memcpy(b, d->key, d->keylen);
    b[d->keylen] = num; b[d->keylen + 1] = num >> 8; b[d->keylen + 2] = num >> 16;
    b[d->keylen + 3] = gen; b[d->keylen + 4] = gen >> 8;
    int bl = d->keylen + 5;
    if (d->aes) { memcpy(b + bl, "sAlT", 4); bl += 4; }
    struct md5 m; md5_init(&m); md5_add(&m, b, bl); md5_end(&m, h);
    int kl = MIN(d->keylen + 5, 16);
    if (d->aes) return aes_cbc_dec(h, data, n);
    rc4(h, kl, data, n);
    return n;
}

/* ---------- filtres ---------- */
static u8 *flate(const u8 *s, int n, int *out) {
    char *r = stbi_zlib_decode_malloc_guesssize_headerflag((const char *)s, n, n * 4 + 1024, out, 1);
    if (!r) r = stbi_zlib_decode_malloc_guesssize_headerflag((const char *)s, n, n * 4 + 1024, out, 0);
    if (!r) return NULL;
    u8 *k = kalloc_try(*out + 1);                   /* (rendu au tas du noyau sous la même forme) */
    if (k) memcpy(k, r, *out);
    free(r);
    return k;
}
static u8 *predict(struct pdoc *d, pobj *parm, u8 *in, int *n) {
    int pr = pdf_int(d, parm, "Predictor", 1);
    if (pr < 2) return in;
    int colors = pdf_int(d, parm, "Colors", 1), bpc = pdf_int(d, parm, "BitsPerComponent", 8), cols = pdf_int(d, parm, "Columns", 1);
    if (colors < 1 || colors > 32 || bpc < 1 || bpc > 16 || cols < 1 || cols > 1 << 20) return in;
    int rowb = (colors * bpc * cols + 7) / 8, bpp = MAX(1, colors * bpc / 8);
    if (pr == 2) {                                  /* TIFF, 8 bits */
        if (bpc == 8) for (int r = 0; r + rowb <= *n; r += rowb) for (int i = bpp; i < rowb; i++) in[r + i] += in[r + i - bpp];
        return in;
    }
    int rows = *n / (rowb + 1);
    u8 *o = kalloc_try(rows * rowb + 1);
    if (!o) return in;
    for (int r = 0; r < rows; r++) {
        int t = in[r * (rowb + 1)];
        const u8 *s = in + r * (rowb + 1) + 1;
        u8 *c = o + r * rowb, *p = r ? c - rowb : NULL;
        for (int i = 0; i < rowb; i++) {
            int a = i >= bpp ? c[i - bpp] : 0, b = p ? p[i] : 0, cc = p && i >= bpp ? p[i - bpp] : 0, v = s[i];
            switch (t) {
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: { int pa = iabs(b - cc), pb = iabs(a - cc), pc = iabs(a + b - 2 * cc); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : cc; break; }
            }
            c[i] = v;
        }
    }
    kfree(in);
    *n = rows * rowb;
    return o;
}
static u8 *lzw(const u8 *s, int n, int early, int *out) {
    int cap = n * 3 + 1024, len = 0;
    u8 *o = kalloc_try(cap);
    u16 *pre = kalloc_try(4096 * 2); u8 *suf = kalloc_try(4096), *first = kalloc_try(4096); u16 *ln = kalloc_try(4096 * 2);
    if (!o || !pre || !suf || !first || !ln) { kfree(o); o = NULL; goto end; }
    u32 bits = 0; int nb = 0, cw = 9, next = 258, old = -1, pos = 0;
    for (int i = 0; i < 256; i++) { suf[i] = first[i] = i; ln[i] = 1; pre[i] = 0xFFFF; }
    for (;;) {
        while (nb < cw && pos < n) { bits = bits << 8 | s[pos++]; nb += 8; }
        if (nb < cw) break;
        int code = (bits >> (nb - cw)) & ((1 << cw) - 1);
        nb -= cw;
        if (code == 256) { next = 258; cw = 9; old = -1; continue; }
        if (code == 257) break;
        int c = code;
        if (code >= next) { if (old < 0) break; c = old; }
        if (c >= next && code < next) break;
        int l = ln[c] + (code >= next ? 1 : 0);
        if (len + l > cap) {
            if ((u32)cap * 2 > MAXOUT) break;
            u8 *no = kalloc_try(cap * 2); if (!no) break;
            memcpy(no, o, len); kfree(o); o = no; cap *= 2;
        }
        int e = c;
        for (int k = ln[c] - 1; k >= 0; k--) { o[len + k] = suf[e]; e = pre[e]; }
        if (code >= next) o[len + l - 1] = first[old];
        if (old >= 0 && next < 4096) {
            pre[next] = old; suf[next] = code >= next ? first[old] : first[c];
            first[next] = first[old]; ln[next] = ln[old] + 1; next++;
        }
        len += l;
        old = code;
        if (next + early >= (1 << cw) && cw < 12) cw++;
    }
    *out = len;
end:
    kfree(pre); kfree(suf); kfree(first); kfree(ln);
    return o;
}
static u8 *ahex(const u8 *s, int n, int *out) {
    u8 *o = kalloc_try(n / 2 + 2); int k = 0, h = -1;
    if (!o) return NULL;
    for (int i = 0; i < n && s[i] != '>'; i++) {
        int v = hexv(s[i]);
        if (v < 0) continue;
        if (h < 0) h = v; else { o[k++] = h << 4 | v; h = -1; }
    }
    if (h >= 0) o[k++] = h << 4;
    *out = k;
    return o;
}
static u8 *a85(const u8 *s, int n, int *out) {
    u8 *o = kalloc_try(n + 8); int k = 0, c = 0; u32 v = 0;
    if (!o) return NULL;
    int i = 0;
    if (n >= 2 && s[0] == '<' && s[1] == '~') i = 2;
    for (; i < n; i++) {
        int ch = s[i];
        if (ch == '~') break;
        if (is_ws(ch)) continue;
        if (ch == 'z' && c == 0) { memset(o + k, 0, 4); k += 4; continue; }
        if (ch < '!' || ch > 'u') continue;
        v = v * 85 + (ch - '!');
        if (++c == 5) { o[k++] = v >> 24; o[k++] = v >> 16; o[k++] = v >> 8; o[k++] = v; c = 0; v = 0; }
    }
    if (c > 1) {
        for (int j = c; j < 5; j++) v = v * 85 + 84;
        for (int j = 0; j < c - 1; j++) o[k++] = v >> (24 - 8 * j);
    }
    *out = k;
    return o;
}
static u8 *runlen(const u8 *s, int n, int *out) {
    int cap = n * 4 + 256, k = 0;
    u8 *o = kalloc_try(cap);
    if (!o) return NULL;
    for (int i = 0; i < n;) {
        int l = s[i++];
        if (l == 128) break;
        int cnt = l < 128 ? l + 1 : 257 - l;
        if (k + cnt > cap) {
            if ((u32)cap * 2 > MAXOUT) break;
            u8 *no = kalloc_try(cap * 2); if (!no) break;
            memcpy(no, o, k); kfree(o); o = no; cap *= 2;
        }
        if (l < 128) { if (i + cnt > n) cnt = n - i; memcpy(o + k, s + i, cnt); i += cnt; }
        else { if (i >= n) break; memset(o + k, s[i++], cnt); }
        k += cnt;
    }
    *out = k;
    return o;
}
u8 *pdf_stream(struct pdoc *d, pobj *st, int *len, int *dct) {
    st = pdf_resolve(d, st);
    if (dct) *dct = 0;
    if (!st || st->t != PO_STREAM || st->u.st.len < 0) return NULL;
    int n = st->u.st.len;
    u8 *cur = kalloc_try(n + 1);
    if (!cur) return NULL;
    memcpy(cur, st->u.st.data, n);
    pobj *dict = st->u.st.dict;
    if (d->crypt && st->u.st.num > 0 && !pdf_is_name(pdf_get(d, dict, "Type"), "XRef")) {
        n = decrypt(d, st->u.st.num, st->u.st.gen, cur, n);
        if (n < 0) n = 0;
    }
    pobj *f = pdf_get(d, dict, "Filter"), *pa = pdf_get(d, dict, "DecodeParms");
    if (!f) f = pdf_get(d, dict, "F");
    if (!pa) pa = pdf_get(d, dict, "DP");
    int nf = !f ? 0 : f->t == PO_ARR ? f->n : 1;
    for (int k = 0; k < nf && k < 8; k++) {
        pobj *fn = f->t == PO_ARR ? pdf_resolve(d, f->u.a[k]) : f;
        pobj *pm = pa && pa->t == PO_ARR ? (k < pa->n ? pdf_resolve(d, pa->u.a[k]) : NULL) : pa;
        if (!fn || fn->t != PO_NAME) break;
        const char *s = fn->u.s;
        u8 *o = NULL; int on = 0;
        if (!strcmp(s, "FlateDecode") || !strcmp(s, "Fl")) { o = flate(cur, n, &on); if (o) o = predict(d, pm, o, &on); }
        else if (!strcmp(s, "LZWDecode") || !strcmp(s, "LZW")) {
            o = lzw(cur, n, pdf_int(d, pm, "EarlyChange", 1), &on);
            if (o) o = predict(d, pm, o, &on);
        }
        else if (!strcmp(s, "ASCIIHexDecode") || !strcmp(s, "AHx")) o = ahex(cur, n, &on);
        else if (!strcmp(s, "ASCII85Decode") || !strcmp(s, "A85")) o = a85(cur, n, &on);
        else if (!strcmp(s, "RunLengthDecode") || !strcmp(s, "RL")) o = runlen(cur, n, &on);
        else if ((!strcmp(s, "DCTDecode") || !strcmp(s, "DCT")) && dct && k == nf - 1) { *dct = 1; break; }
        else if (!strcmp(s, "Crypt")) continue;
        else { kfree(cur); return NULL; }        /* JBIG2, CCITT, JPX... : non pris en charge */
        kfree(cur);
        if (!o) return NULL;
        cur = o; n = on;
    }
    *len = n;
    return cur;
}

/* ---------- objets indirects ---------- */
static pobj *parse_at(struct pdoc *d, int off, int num, int *gotnum) {
    if (off < 0 || off >= d->len) return NULL;
    struct plex l = { d->buf + off, d->buf + d->len, d, &d->ar, 1 };
    double a, b; int ia, ib;
    pdf_skip_ws(&l);
    if (!lex_num(&l, &a, &ia)) return NULL;
    pdf_skip_ws(&l);
    if (!lex_num(&l, &b, &ib)) return NULL;
    pdf_skip_ws(&l);
    if (l.end - l.p < 3 || memcmp(l.p, "obj", 3)) return NULL;
    l.p += 3;
    if (gotnum) *gotnum = (int)a;
    if (num >= 0 && (int)a != num) return NULL;
    pobj *o = pdf_parse(&l, 0);
    if (!o) return NULL;
    if (o->t == PO_DICT) {
        pdf_skip_ws(&l);
        if (l.end - l.p >= 6 && !memcmp(l.p, "stream", 6)) {
            l.p += 6;
            if (l.p < l.end && *l.p == '\r') l.p++;
            if (l.p < l.end && *l.p == '\n') l.p++;
            const u8 *data = l.p;
            float lv;
            pobj *lo = NULL;
            for (int k = 0; k < o->n; k++) if (!strcmp(o->u.d[k].k, "Length")) lo = o->u.d[k].v;
            if (lo && lo->t == PO_REF && lo->u.ref.num == (int)a) lo = NULL;
            lo = pdf_resolve(d, lo);
            int len = pdf_num(lo, &lv) ? (int)lv : -1;
            int ok = len >= 0 && data + len <= l.end;
            if (ok) {                               /* « endstream » doit suivre */
                const u8 *e = data + len;
                while (e < l.end && is_ws(*e)) e++;
                ok = l.end - e >= 9 && !memcmp(e, "endstream", 9);
            }
            if (!ok) {
                const u8 *e = data;
                while (e + 9 <= l.end && memcmp(e, "endstream", 9)) e++;
                len = e - data;
                while (len > 0 && (data[len - 1] == '\n' || data[len - 1] == '\r')) len--;
            }
            pobj *s = ar_alloc(&d->ar, sizeof *s);
            if (!s) return NULL;
            s->t = PO_STREAM; s->u.st.dict = o; s->u.st.data = data; s->u.st.len = len;
            s->u.st.num = (int)a; s->u.st.gen = (int)b;
            return s;
        }
    }
    return o;
}
static struct objstm *get_ostm(struct pdoc *d, int num) {
    for (int k = 0; k < d->nostm; k++) if (d->ostm[k].num == num) return &d->ostm[k];
    pobj *st = load_obj(d, num);
    if (!st || st->t != PO_STREAM) return NULL;
    int n = pdf_int(d, st->u.st.dict, "N", 0), first = pdf_int(d, st->u.st.dict, "First", 0), len;
    if (n <= 0 || n > 1000000 || first < 0) return NULL;
    u8 *data = pdf_stream(d, st, &len, NULL);
    if (!data) return NULL;
    int slot = d->nostm < 8 ? d->nostm++ : (num & 7);
    struct objstm *s = &d->ostm[slot];
    if (s->data) { kfree(s->data); kfree(s->offs); }
    s->num = num; s->data = data; s->len = len; s->n = n; s->first = first;
    s->offs = kalloc_try(n * 2 * sizeof(int));
    if (!s->offs) { s->n = 0; return s; }
    struct plex l = { data, data + MIN(first, len), d, &d->ar, 0 };
    for (int k = 0; k < n; k++) {
        double a, b; int ia;
        pdf_skip_ws(&l); if (!lex_num(&l, &a, &ia)) { s->n = k; break; }
        pdf_skip_ws(&l); if (!lex_num(&l, &b, &ia)) { s->n = k; break; }
        s->offs[k * 2] = (int)a; s->offs[k * 2 + 1] = (int)b;
    }
    return s;
}
static pobj *load_obj(struct pdoc *d, int num) {
    if (num <= 0 || num >= d->nx) return NULL;
    if (d->cache[num]) return d->cache[num];
    if (d->busy[num]) return NULL;                  /* référence circulaire */
    d->busy[num] = 1;
    pobj *o = NULL;
    struct xent *e = &d->x[num];
    if (e->type == 1) o = parse_at(d, e->off, num, NULL);
    else if (e->type == 2) {
        struct objstm *s = get_ostm(d, e->off);
        if (s && s->offs) {
            int k = e->gen;
            if (k < 0 || k >= s->n || s->offs[k * 2] != num) for (k = 0; k < s->n && s->offs[k * 2] != num; k++);
            if (k < s->n) {
                int at = s->first + s->offs[k * 2 + 1];
                if (at >= 0 && at < s->len) {
                    struct plex l = { s->data + at, s->data + s->len, d, &d->ar, 1 };
                    o = pdf_parse(&l, 0);
                    if (o && o->t == PO_OP) o = NULL;
                    if (o && (o->t == PO_STR || o->t == PO_NAME)) {     /* la mémoire du flux sera libérée : copie */
                        pobj *c = ar_alloc(&d->ar, sizeof *c);
                        if (c) *c = *o;
                        o = c;
                    }
                }
            }
        }
    }
    d->busy[num] = 0;
    if (!o) o = &pdf_null;
    d->cache[num] = o;
    return o;
}

/* ---------- table des références ---------- */
static int grow_x(struct pdoc *d, int n) {
    if (n <= d->nx) return 1;
    if (n > MAXOBJ) return 0;
    struct xent *x = kalloc_try(n * sizeof *x);
    pobj **c = kalloc_try(n * sizeof *c);
    u8 *b = kalloc_try(n);
    if (!x || !c || !b) { kfree(x); kfree(c); kfree(b); return 0; }
    if (d->x) { memcpy(x, d->x, d->nx * sizeof *x); memcpy(c, d->cache, d->nx * sizeof *c); memcpy(b, d->busy, d->nx); }
    kfree(d->x); kfree(d->cache); kfree(d->busy);
    d->x = x; d->cache = c; d->busy = b; d->nx = n;
    return 1;
}
static void set_x(struct pdoc *d, int num, int type, int off, int gen) {
    if (num < 0 || num >= MAXOBJ) return;
    if (num >= d->nx && !grow_x(d, MAX(num + 1, d->nx * 2))) return;
    if (d->x[num].type) return;                     /* la section la plus récente l'emporte */
    d->x[num].type = type; d->x[num].off = off; d->x[num].gen = gen;
    if (!type) d->x[num].type = 3;                  /* libre : marqué pour ne plus être remplacé */
}
static pobj *xref_stream(struct pdoc *d, int off) {
    int num;
    pobj *st = parse_at(d, off, -1, &num);
    if (!st || st->t != PO_STREAM) return NULL;
    pobj *dict = st->u.st.dict, *w = pdf_get(d, dict, "W"), *idx = pdf_get(d, dict, "Index");
    if (!w || w->t != PO_ARR || w->n < 3) return NULL;
    int ws[3];
    for (int k = 0; k < 3; k++) { float v; ws[k] = pdf_num(w->u.a[k], &v) ? (int)v : 0; if (ws[k] < 0 || ws[k] > 8) return NULL; }
    int len; u8 *data = pdf_stream(d, st, &len, NULL);
    if (!data) return dict;
    int row = ws[0] + ws[1] + ws[2], size = pdf_int(d, dict, "Size", 0), pos = 0;
    if (!row) { kfree(data); return dict; }
    int nsec = idx && idx->t == PO_ARR ? idx->n / 2 : 1;
    for (int s = 0; s < nsec; s++) {
        float a = 0, c = size;
        if (idx && idx->t == PO_ARR) { pdf_num(idx->u.a[s * 2], &a); pdf_num(idx->u.a[s * 2 + 1], &c); }
        for (int k = 0; k < (int)c && pos + row <= len; k++, pos += row) {
            u32 f[3]; const u8 *p = data + pos;
            for (int j = 0; j < 3; j++) { f[j] = 0; for (int b = 0; b < ws[j]; b++) f[j] = f[j] << 8 | *p++; }
            if (!ws[0]) f[0] = 1;
            if (f[0] <= 2) set_x(d, (int)a + k, f[0], f[1], f[2]);
        }
    }
    kfree(data);
    return dict;
}
static int read_xref(struct pdoc *d, int off) {
    int seen[64], ns = 0;
    while (off > 0 && off < d->len && ns < 64) {
        for (int k = 0; k < ns; k++) if (seen[k] == off) return d->trailer != NULL;
        seen[ns++] = off;
        struct plex l = { d->buf + off, d->buf + d->len, d, &d->ar, 1 };
        pdf_skip_ws(&l);
        pobj *tr;
        if (l.end - l.p >= 4 && !memcmp(l.p, "xref", 4)) {
            l.p += 4;
            for (;;) {
                double a, c; int ia;
                pdf_skip_ws(&l);
                if (!lex_num(&l, &a, &ia)) break;
                pdf_skip_ws(&l);
                if (!lex_num(&l, &c, &ia)) break;
                for (int k = 0; k < (int)c && k < MAXOBJ; k++) {
                    double o2, g; int i2;
                    pdf_skip_ws(&l);
                    if (!lex_num(&l, &o2, &i2)) break;
                    pdf_skip_ws(&l);
                    if (!lex_num(&l, &g, &i2)) break;
                    pdf_skip_ws(&l);
                    if (l.p >= l.end) break;
                    int t = *l.p == 'n' ? 1 : 0;
                    l.p++;
                    set_x(d, (int)a + k, t, (int)o2, (int)g);
                }
            }
            pdf_skip_ws(&l);
            if (l.end - l.p < 7 || memcmp(l.p, "trailer", 7)) return d->trailer != NULL;
            l.p += 7;
            tr = pdf_parse(&l, 0);
            if (!tr || tr->t != PO_DICT) return d->trailer != NULL;
            float xs;
            if (pdf_num(pdf_get(d, tr, "XRefStm"), &xs)) xref_stream(d, (int)xs);
        } else {
            tr = xref_stream(d, off);
            if (!tr) return d->trailer != NULL;
        }
        if (!d->trailer) d->trailer = tr;
        float prev;
        if (!pdf_num(pdf_get(d, tr, "Prev"), &prev)) break;
        off = (int)prev;
    }
    return d->trailer != NULL;
}
/* fichier abîmé : on retrouve les objets en parcourant tout le fichier */
static int rebuild(struct pdoc *d) {
    for (int k = 0; k < d->nx; k++) { d->x[k].type = 0; d->cache[k] = NULL; }
    d->trailer = NULL;
    const u8 *b = d->buf;
    int last_trailer = -1;
    for (int i = 0; i + 3 < d->len; i++) {
        if (b[i] == 'o' && b[i + 1] == 'b' && b[i + 2] == 'j' && i > 3) {
            int j = i - 1;
            while (j > 0 && is_ws(b[j])) j--;
            int e2 = j; while (j > 0 && b[j] >= '0' && b[j] <= '9') j--;
            if (j == e2) continue;
            while (j > 0 && is_ws(b[j])) j--;
            int e1 = j; while (j >= 0 && b[j] >= '0' && b[j] <= '9') j--;
            if (j == e1) continue;
            int num = 0;
            for (int k = j + 1; k <= e1; k++) num = num * 10 + b[k] - '0';
            if (num <= 0 || num >= MAXOBJ) continue;
            if (num >= d->nx && !grow_x(d, MAX(num + 1, d->nx * 2))) continue;
            d->x[num].type = 1; d->x[num].off = j + 1; d->x[num].gen = 0;   /* le dernier l'emporte */
        } else if (b[i] == 't' && i + 7 < d->len && !memcmp(b + i, "trailer", 7)) last_trailer = i;
    }
    if (last_trailer >= 0) {
        struct plex l = { b + last_trailer + 7, b + d->len, d, &d->ar, 1 };
        pobj *t = pdf_parse(&l, 0);
        if (t && t->t == PO_DICT && pdf_get(d, t, "Root")) d->trailer = t;
    }
    /* flux de références (PDF 1.5) qui donnent la racine */
    for (int k = 1; !d->trailer && k < d->nx; k++) {
        pobj *o = d->x[k].type == 1 ? load_obj(d, k) : NULL;
        if (o && o->t == PO_STREAM && pdf_is_name(pdf_get(d, o->u.st.dict, "Type"), "XRef") && pdf_get(d, o->u.st.dict, "Root")) {
            d->trailer = o->u.st.dict;
            xref_stream(d, d->x[k].off);
        }
    }
    if (!d->trailer) {                              /* dernier recours : le catalogue */
        for (int k = 1; k < d->nx; k++) {
            pobj *o = d->x[k].type ? load_obj(d, k) : NULL;
            if (o && o->t == PO_DICT && pdf_is_name(pdf_get(d, o, "Type"), "Catalog")) {
                pobj *t = ar_alloc(&d->ar, sizeof *t), *r = ar_alloc(&d->ar, sizeof *r);
                if (!t || !r) return 0;
                r->t = PO_REF; r->u.ref.num = k;
                t->t = PO_DICT; t->n = 1; t->u.d = ar_alloc(&d->ar, sizeof(struct pkv));
                if (!t->u.d) return 0;
                t->u.d[0].k = "Root"; t->u.d[0].v = r;
                d->trailer = t;
                break;
            }
        }
    }
    return d->trailer != NULL;
}

/* ---------- pages ---------- */
static void walk(struct pdoc *d, pobj *node, pobj *res, float *box, int rot, int depth) {
    node = pdf_resolve(d, node);
    if (!node || node->t != PO_DICT || depth > 40 || d->npages >= 20000) return;
    pobj *r = pdf_get(d, node, "Resources");
    if (r) res = r;
    float b[4]; memcpy(b, box, sizeof b);
    pobj *mb = pdf_get(d, node, "MediaBox"), *cb = pdf_get(d, node, "CropBox");
    for (int pass = 0; pass < 2; pass++) {
        pobj *x = pass ? cb : mb;
        if (x && x->t == PO_ARR && x->n == 4) {
            float v[4]; int ok = 1;
            for (int k = 0; k < 4; k++) ok &= pdf_num(pdf_resolve(d, x->u.a[k]), &v[k]);
            if (ok && v[0] != v[2] && v[1] != v[3]) {
                b[0] = MIN(v[0], v[2]); b[2] = MAX(v[0], v[2]); b[1] = MIN(v[1], v[3]); b[3] = MAX(v[1], v[3]);
            }
        }
    }
    float rv;
    if (pdf_num(pdf_get(d, node, "Rotate"), &rv)) rot = (((int)rv % 360) + 360) % 360 / 90 * 90;
    pobj *kids = pdf_get(d, node, "Kids");
    if (kids && kids->t == PO_ARR) {
        for (int k = 0; k < kids->n; k++) walk(d, kids->u.a[k], res, b, rot, depth + 1);
        return;
    }
    if (d->npages % 256 == 0) {
        struct ppage *np = kalloc_try((d->npages + 256) * sizeof *np);
        if (!np) return;
        if (d->pages) memcpy(np, d->pages, d->npages * sizeof *np);
        kfree(d->pages); d->pages = np;
    }
    struct ppage *p = &d->pages[d->npages++];
    p->dict = node; p->res = res; memcpy(p->box, b, sizeof b); p->rot = rot;
}
static void title_of(struct pdoc *d) {
    pobj *info = pdf_get(d, d->trailer, "Info"), *t = pdf_get(d, info, "Title");
    d->title[0] = 0;
    if (!t || t->t != PO_STR || d->crypt) return;
    const u8 *s = (const u8 *)t->u.s; int n = t->n, k = 0;
    char *o = d->title;
    if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) {
        for (int i = 2; i + 1 < n && k < (int)sizeof d->title - 4; i += 2) {
            u32 c = s[i] << 8 | s[i + 1];
            if (c >= 0xD800 && c < 0xE000) continue;
            if (c < 0x80) o[k++] = c;
            else if (c < 0x800) { o[k++] = 0xC0 | c >> 6; o[k++] = 0x80 | (c & 63); }
            else { o[k++] = 0xE0 | c >> 12; o[k++] = 0x80 | (c >> 6 & 63); o[k++] = 0x80 | (c & 63); }
        }
    } else
        for (int i = 0; i < n && k < (int)sizeof d->title - 3; i++) {
            u8 c = s[i];
            if (c < 32) continue;
            if (c < 0x80) o[k++] = c; else { o[k++] = 0xC0 | c >> 6; o[k++] = 0x80 | (c & 63); }
        }
    o[k] = 0;
    while (k > 0 && o[k - 1] == ' ') o[--k] = 0;
}
struct pdoc *pdf_open(u8 *buf, int len, char *err) {
    struct pdoc *d = kalloc_try(sizeof *d);
    if (!d) { kfree(buf); strcpy(err, "M\xc3\xa9moire insuffisante."); return NULL; }
    d->buf = buf; d->len = len;
    d->ar.limit = 256u << 20;
    int hdr = -1;
    for (int i = 0; i + 5 <= len && i < 1024; i++) if (!memcmp(buf + i, "%PDF-", 5)) { hdr = i; break; }
    if (hdr < 0) { strcpy(err, "Ce fichier n'est pas un document PDF."); pdf_close(d); return NULL; }
    if (!grow_x(d, 1024)) { strcpy(err, "M\xc3\xa9moire insuffisante."); pdf_close(d); return NULL; }
    int sx = -1;
    for (int i = len - 9; i >= 0 && i > len - 4096; i--) if (!memcmp(buf + i, "startxref", 9)) { sx = i; break; }
    int ok = 0;
    if (sx >= 0) {
        struct plex l = { buf + sx + 9, buf + len, d, &d->ar, 0 };
        double off; int ii;
        pdf_skip_ws(&l);
        if (lex_num(&l, &off, &ii)) {
            ok = read_xref(d, (int)off + 0);
            if (!ok && hdr > 0) ok = read_xref(d, (int)off + hdr);
        }
    }
    if (ok) d->root = pdf_get(d, d->trailer, "Root");
    if (!ok || !d->root || d->root->t != PO_DICT) { if (!rebuild(d)) { strcpy(err, "Ce document PDF est trop ab\xc3\xae""m\xc3\xa9 pour \xc3\xaatre lu."); pdf_close(d); return NULL; } d->root = pdf_get(d, d->trailer, "Root"); }
    pobj *enc = pdf_get(d, d->trailer, "Encrypt");
    if (enc) {
        d->crypt_dict = enc;
        if (setup_crypt(d, enc, err) < 0) { pdf_close(d); return NULL; }
        for (int k = 0; k < d->nx; k++) if (d->cache[k] && d->cache[k]->t == PO_STREAM && d->nostm) ;  /* (flux d'objets relus déchiffrés) */
        for (int k = 0; k < d->nostm; k++) { kfree(d->ostm[k].data); kfree(d->ostm[k].offs); }
        d->nostm = 0;
        memset(d->ostm, 0, sizeof d->ostm);
        for (int k = 0; k < d->nx; k++) if (d->x[k].type == 2) d->cache[k] = NULL;
    }
    float box[4] = { 0, 0, 612, 792 };
    walk(d, pdf_get(d, d->root, "Pages"), NULL, box, 0, 0);
    if (!d->npages) {                               /* arbre des pages cassé : toutes les pages du fichier */
        for (int k = 1; k < d->nx && d->npages < 20000; k++) {
            pobj *o = d->x[k].type ? load_obj(d, k) : NULL;
            if (o && o->t == PO_DICT && pdf_is_name(pdf_get(d, o, "Type"), "Page")) walk(d, o, NULL, box, 0, 0);
        }
    }
    if (!d->npages) { strcpy(err, "Ce document PDF ne contient aucune page lisible."); pdf_close(d); return NULL; }
    title_of(d);
    return d;
}
void pdf_close(struct pdoc *d) {
    if (!d) return;
    pdf_fonts_free(d);
    for (int k = 0; k < d->nostm; k++) { kfree(d->ostm[k].data); kfree(d->ostm[k].offs); }
    ar_free(&d->ar);
    kfree(d->x); kfree(d->cache); kfree(d->busy); kfree(d->pages); kfree(d->buf);
    kfree(d);
}
int pdf_npages(struct pdoc *d) { return d ? d->npages : 0; }
