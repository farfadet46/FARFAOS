/* mod_pdffont.c - Lecteur PDF : polices (TrueType, CFF, Type 1, Type 3, polices composites) :
 * codes -> glyphes, largeurs, contours, et texte Unicode (ToUnicode) pour copier le texte.
 * Une police absente du fichier est remplacée par Liberation (Sans, Serif, Mono : mêmes largeurs
 * qu'Arial / Helvetica, Times et Courier). */
#include "pdf.h"

char *stbi_zlib_decode_malloc_guesssize_headerflag(const char *buffer, int len, int initial_size, int *outlen, int parse_header);
void free(void *p);
extern const unsigned char *const pdf_subfont_z[];
extern const unsigned pdf_subfont_zlen[];
extern const int pdf_nsubfonts;

/* ---------- noms de glyphes ---------- */
int pdf_name_uni(const char *n) {
    if (!n || !*n) return 0;
    char b[64]; int k = 0;
    while (n[k] && n[k] != '.' && k < 63) { b[k] = n[k]; k++; }   /* « a.sc » -> « a » */
    b[k] = 0;
    if (!k) return 0;
    int lo = 0, hi = pdf_agl_n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(b, pdf_agl_name[m]);
        if (!c) return pdf_agl_uv[m];
        if (c < 0) hi = m - 1; else lo = m + 1;
    }
    int v = 0, i = 0;
    if (b[0] == 'u' && b[1] == 'n' && b[2] == 'i') i = 3;
    else if (b[0] == 'u' && k >= 5 && k <= 7) i = 1;
    if (i) {
        for (; b[i]; i++) { int h = b[i] >= '0' && b[i] <= '9' ? b[i] - '0' : b[i] >= 'A' && b[i] <= 'F' ? b[i] - 'A' + 10 : -1; if (h < 0) return 0; v = v * 16 + h; if (i == 6) break; }
        return v < 0x110000 ? v : 0;
    }
    if (k == 1) return (u8)b[0];
    return 0;
}
static u16 rb16(const u8 *p) { return p[0] << 8 | p[1]; }
static u32 rb32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* ---------- table « cmap » d'une police TrueType ---------- */
static int cmap_sub(const u8 *d, int len, int plat, int enc) {
    if (len < 12) return -1;
    int nt = rb16(d + 4), cm = -1, cl = 0;
    for (int k = 0; k < nt && 12 + k * 16 + 16 <= len; k++)
        if (!memcmp(d + 12 + k * 16, "cmap", 4)) { cm = rb32(d + 12 + k * 16 + 8); cl = rb32(d + 12 + k * 16 + 12); }
    if (cm < 0 || cm + 4 > len || cl < 4 || cm + cl > len) return -1;
    int n = rb16(d + cm + 2);
    for (int k = 0; k < n && cm + 4 + k * 8 + 8 <= len; k++) {
        const u8 *r = d + cm + 4 + k * 8;
        if (rb16(r) == plat && (enc < 0 || rb16(r + 2) == enc)) {
            u32 o = cm + rb32(r + 4);
            if (o + 4 <= (u32)len) return o;
        }
    }
    return -1;
}
static int cmap_get(const u8 *d, int len, int sub, u32 c) {
    if (sub < 0) return 0;
    const u8 *s = d + sub;
    int f = rb16(s);
    if (f == 0) return sub + 6 + 256 <= len && c < 256 ? s[6 + c] : 0;
    if (f == 6) {
        if (sub + 10 > len) return 0;
        u32 first = rb16(s + 6), n = rb16(s + 8);
        return c >= first && c < first + n && sub + 10 + (c - first + 1) * 2 <= (u32)len ? rb16(s + 10 + (c - first) * 2) : 0;
    }
    if (f == 4) {
        if (sub + 14 > len || c > 0xFFFF) return 0;
        int segs = rb16(s + 6) / 2;
        if (sub + 16 + segs * 8 > len) return 0;
        const u8 *ends = s + 14, *starts = ends + segs * 2 + 2, *delta = starts + segs * 2, *ro = delta + segs * 2;
        for (int k = 0; k < segs; k++) {
            if (c > rb16(ends + k * 2)) continue;
            u32 st = rb16(starts + k * 2);
            if (c < st) return 0;
            u32 r = rb16(ro + k * 2);
            if (!r) return (c + rb16(delta + k * 2)) & 0xFFFF;
            u32 at = (ro + k * 2 - d) + r + (c - st) * 2;
            if (at + 2 > (u32)len) return 0;
            u32 g = rb16(d + at);
            return g ? (g + rb16(delta + k * 2)) & 0xFFFF : 0;
        }
        return 0;
    }
    if (f == 12) {
        if (sub + 16 > len) return 0;
        u32 n = rb32(s + 12);
        for (u32 k = 0; k < n && sub + 16 + (k + 1) * 12 <= (u32)len; k++) {
            const u8 *g = s + 16 + k * 12;
            if (c >= rb32(g) && c <= rb32(g + 4)) return rb32(g + 8) + c - rb32(g);
        }
    }
    return 0;
}

/* ---------- reconstruction d'un fichier sfnt pour stb_truetype ---------- */
struct ttab { char tag[4]; const u8 *p; int len; };
static u8 *sfnt_build(const u8 *data, int len, int bare_cff, int *outlen) {
    struct ttab t[32]; int n = 0, has[4] = { 0, 0, 0, 0 };   /* head, hhea, hmtx, maxp */
    static const u8 cmap0[] = { 0, 0, 0, 1, 0, 0, 0, 3, 0, 0, 0, 12, 0, 4, 0, 24, 0, 0, 0, 2, 0, 2, 0, 0, 0, 0,
                                0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 1, 0, 0 };
    static u8 head0[54], hhea0[36], hmtx0[4] = { 3, 0xE8, 0, 0 };
    head0[0] = 0; head0[1] = 1; head0[18] = 0x03; head0[19] = 0xE8;          /* 1000 unités */
    hhea0[0] = 0; hhea0[1] = 1; hhea0[35] = 1;
    if (bare_cff) { memcpy(t[n].tag, "CFF ", 4); t[n].p = data; t[n].len = len; n++; }
    else {
        if (len < 12) return NULL;
        int nt = rb16(data + 4);
        for (int k = 0; k < nt && n < 28 && 12 + k * 16 + 16 <= len; k++) {
            const u8 *r = data + 12 + k * 16;
            u32 o = rb32(r + 8), l = rb32(r + 12);
            if (o > (u32)len || l > (u32)len - o) continue;
            if (!memcmp(r, "cmap", 4)) continue;
            memcpy(t[n].tag, r, 4); t[n].p = data + o; t[n].len = l;
            if (!memcmp(r, "head", 4)) { if (l < 54) continue; has[0] = 1; }
            if (!memcmp(r, "hhea", 4)) { if (l < 36) continue; has[1] = 1; }
            if (!memcmp(r, "hmtx", 4)) has[2] = 1;
            if (!memcmp(r, "maxp", 4)) { if (l < 6) continue; has[3] = 1; }
            n++;
        }
    }
    memcpy(t[n].tag, "cmap", 4); t[n].p = cmap0; t[n].len = sizeof cmap0; n++;
    if (!has[0]) { memcpy(t[n].tag, "head", 4); t[n].p = head0; t[n].len = 54; n++; }
    if (!has[1]) { memcpy(t[n].tag, "hhea", 4); t[n].p = hhea0; t[n].len = 36; n++; }
    if (!has[2]) { memcpy(t[n].tag, "hmtx", 4); t[n].p = hmtx0; t[n].len = 4; n++; }
    int total = 12 + n * 16;
    for (int k = 0; k < n; k++) total += (t[k].len + 3) & ~3;
    u8 *o = kalloc_try(total + 65536);              /* marge : stb_truetype ne vérifie pas toutes ses lectures */
    if (!o) return NULL;
    o[1] = 1; o[4] = n >> 8; o[5] = n;
    int at = 12 + n * 16;
    for (int k = 0; k < n; k++) {
        u8 *r = o + 12 + k * 16;
        memcpy(r, t[k].tag, 4);
        r[8] = at >> 24; r[9] = at >> 16; r[10] = at >> 8; r[11] = at;
        r[12] = t[k].len >> 24; r[13] = t[k].len >> 16; r[14] = t[k].len >> 8; r[15] = t[k].len;
        memcpy(o + at, t[k].p, t[k].len);
        at += (t[k].len + 3) & ~3;
    }
    *outlen = total;
    return o;
}
/* vérifie qu'un glyphe TrueType ne déborde pas de sa table (police mal formée) */
static int tt_glyph_ok(const u8 *d, int len, int gid) {
    int nt = rb16(d + 4); u32 lo = 0, ll = 0, go = 0, gl = 0, ho = 0;
    for (int k = 0; k < nt && 12 + k * 16 + 16 <= len; k++) {
        const u8 *r = d + 12 + k * 16;
        if (!memcmp(r, "loca", 4)) { lo = rb32(r + 8); ll = rb32(r + 12); }
        if (!memcmp(r, "glyf", 4)) { go = rb32(r + 8); gl = rb32(r + 12); }
        if (!memcmp(r, "head", 4)) ho = rb32(r + 8);
    }
    if (!go) return 1;                              /* CFF */
    if (!lo || !ho) return 0;
    int lf = rb16(d + ho + 50);
    u32 need = (gid + 2) * (lf ? 4 : 2);
    if (need > ll) return 0;
    u32 a = lf ? rb32(d + lo + gid * 4) : rb16(d + lo + gid * 2) * 2u, b = lf ? rb32(d + lo + gid * 4 + 4) : rb16(d + lo + gid * 2 + 2) * 2u;
    return a <= b && b <= gl;
}

/* ---------- CFF : jeu de caractères et codage (polices Type1C) ---------- */
struct cffidx { int count, offsz, base, end; const u8 *d; int len; };
static int cff_index(const u8 *d, int len, int pos, struct cffidx *x) {
    memset(x, 0, sizeof *x); x->d = d; x->len = len;
    if (pos + 2 > len) return -1;
    x->count = rb16(d + pos);
    if (!x->count) { x->end = pos + 2; return 0; }
    if (pos + 3 > len) return -1;
    x->offsz = d[pos + 2];
    if (x->offsz < 1 || x->offsz > 4) return -1;
    int ot = pos + 3, last = ot + x->count * x->offsz;
    if (last + x->offsz > len) return -1;
    x->base = last + x->offsz - 1;
    u32 v = 0; for (int k = 0; k < x->offsz; k++) v = v << 8 | d[last + k];
    x->end = x->base + v;
    if (x->end > len || x->end < x->base) return -1;
    return 0;
}
static int cff_item(struct cffidx *x, int i, const u8 **p) {
    if (i < 0 || i >= x->count) return -1;
    int ot = x->base + 1 - (x->count + 1) * x->offsz;
    u32 a = 0, b = 0;
    for (int k = 0; k < x->offsz; k++) { a = a << 8 | x->d[ot + i * x->offsz + k]; b = b << 8 | x->d[ot + (i + 1) * x->offsz + k]; }
    if (a < 1 || b < a || x->base + b > (u32)x->end) return -1;
    *p = x->d + x->base + a;
    return b - a;
}
static void cff_dict(const u8 *p, int n, int *charset, int *encoding, int *cid) {
    int ops[48], no = 0;
    for (int i = 0; i < n;) {
        int b = p[i];
        if (b <= 21) {
            int op = b; i++;
            if (b == 12 && i < n) op = 0x100 | p[i++];
            if (op == 15 && no) *charset = ops[no - 1];
            if (op == 16 && no) *encoding = ops[no - 1];
            if (op == 0x11E) *cid = 1;
            no = 0;
        } else {
            int v = 0;
            if (b == 28 && i + 2 < n) { v = (short)(p[i + 1] << 8 | p[i + 2]); i += 3; }
            else if (b == 29 && i + 4 < n) { v = (int)rb32(p + i + 1); i += 5; }
            else if (b == 30) { i++; while (i < n) { int x = p[i++]; if ((x & 15) == 15 || (x >> 4) == 15) break; } }
            else if (b >= 32 && b <= 246) { v = b - 139; i++; }
            else if (b >= 247 && b <= 250 && i + 1 < n) { v = (b - 247) * 256 + p[i + 1] + 108; i += 2; }
            else if (b >= 251 && b <= 254 && i + 1 < n) { v = -(b - 251) * 256 - p[i + 1] - 108; i += 2; }
            else i++;
            if (no < 48) ops[no++] = v;
        }
    }
}
struct cffinfo { int nglyphs, cid; u16 *gsid; struct cffidx strs; int enc[256]; };
static int cff_parse(const u8 *d, int len, struct cffinfo *c) {
    memset(c, 0, sizeof *c);
    for (int k = 0; k < 256; k++) c->enc[k] = -1;
    if (len < 4) return -1;
    struct cffidx names, top, gsub;
    const u8 *tp;
    if (cff_index(d, len, d[2], &names) || cff_index(d, len, names.end, &top) || cff_index(d, len, top.end, &c->strs)
        || cff_index(d, len, c->strs.end, &gsub)) return -1;
    int tl = cff_item(&top, 0, &tp);
    if (tl < 0) return -1;
    int cs = 0, en = 0, chs = 0;
    cff_dict(tp, tl, &cs, &en, &c->cid);
    /* nombre de glyphes : index CharStrings (opérateur 17) */
    {
        int ops[48], no = 0;
        for (int i = 0; i < tl;) {
            int b = tp[i];
            if (b <= 21) { int op = b; i++; if (b == 12 && i < tl) op = 0x100 | tp[i++]; if (op == 17 && no) chs = ops[no - 1]; no = 0; }
            else {
                int v = 0;
                if (b == 28 && i + 2 < tl) { v = (short)(tp[i + 1] << 8 | tp[i + 2]); i += 3; }
                else if (b == 29 && i + 4 < tl) { v = (int)rb32(tp + i + 1); i += 5; }
                else if (b == 30) { i++; while (i < tl) { int x = tp[i++]; if ((x & 15) == 15 || (x >> 4) == 15) break; } }
                else if (b >= 32 && b <= 246) { v = b - 139; i++; }
                else if (b >= 247 && b <= 250 && i + 1 < tl) { v = (b - 247) * 256 + tp[i + 1] + 108; i += 2; }
                else if (b >= 251 && b <= 254 && i + 1 < tl) { v = -(b - 251) * 256 - tp[i + 1] - 108; i += 2; }
                else i++;
                if (no < 48) ops[no++] = v;
            }
        }
    }
    struct cffidx cst;
    if (chs <= 0 || cff_index(d, len, chs, &cst)) return -1;
    c->nglyphs = cst.count;
    if (c->nglyphs <= 0) return -1;
    c->gsid = kalloc_try(c->nglyphs * 2 + 2);
    if (!c->gsid) return -1;
    if (cs <= 2) { for (int g = 0; g < c->nglyphs; g++) c->gsid[g] = cs == 0 ? g : 0; }
    else if (cs < len) {
        int f = d[cs], p = cs + 1, g = 1;
        if (f == 0) for (; g < c->nglyphs && p + 2 <= len; g++, p += 2) c->gsid[g] = rb16(d + p);
        else if (f == 1 || f == 2)
            while (g < c->nglyphs && p + (f == 1 ? 3 : 4) <= len) {
                int first = rb16(d + p), nl = f == 1 ? d[p + 2] : rb16(d + p + 2);
                p += f == 1 ? 3 : 4;
                for (int k = 0; k <= nl && g < c->nglyphs; k++) c->gsid[g++] = first + k;
            }
    }
    if (!c->cid && en > 1 && en < len) {            /* codage propre à la police */
        int f = d[en], p = en + 1;
        if ((f & 0x7F) == 0 && p < len) {
            int n = d[p++];
            for (int k = 0; k < n && p < len; k++) c->enc[d[p++]] = k + 1;
        } else if ((f & 0x7F) == 1 && p < len) {
            int n = d[p++], g = 1;
            for (int r = 0; r < n && p + 2 <= len; r++, p += 2)
                for (int k = 0; k <= d[p + 1]; k++) if (d[p] + k < 256) c->enc[d[p] + k] = g++;
        }
        if (f & 0x80 && p < len) {
            int n = d[p++];
            for (int k = 0; k < n && p + 3 <= len; k++, p += 3) {
                int sid = rb16(d + p + 1);
                for (int g = 0; g < c->nglyphs; g++) if (c->gsid[g] == sid) { c->enc[d[p]] = g; break; }
            }
        }
    } else if (!c->cid && en == 0) c->enc[0] = -2;   /* codage standard */
    return 0;
}
static int cff_sid_name(struct cffinfo *c, int sid, char *out, int max) {
    if (sid < pdf_cff_nstd) { strlcpy(out, pdf_cff_std[sid], max); return 1; }
    const u8 *p; int n = cff_item(&c->strs, sid - pdf_cff_nstd, &p);
    if (n < 0) return 0;
    n = MIN(n, max - 1); memcpy(out, p, n); out[n] = 0;
    return 1;
}

/* ---------- Type 1 ---------- */
struct t1font {
    u8 *priv; int plen;                             /* partie privée déchiffrée */
    struct { int off, len; } *subrs; int nsubrs;
    struct { char name[32]; int off, len; } *cs; int ncs;
    int leniv;
    const char *enc[256]; char encbuf[256][24];
    int std_enc;
    float fm[6];
};
static int t1_tok(const u8 *p, int n, int i, int *s, int *e) {     /* mot suivant */
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) i++;
    *s = i;
    if (i < n && (p[i] == '[' || p[i] == ']' || p[i] == '{' || p[i] == '}')) { *e = i + 1; return i + 1; }
    if (i < n && p[i] == '/') i++;
    while (i < n && p[i] != ' ' && p[i] != '\t' && p[i] != '\r' && p[i] != '\n' && p[i] != '/' && p[i] != '[' && p[i] != ']' && p[i] != '{' && p[i] != '}') i++;
    *e = i;
    return i;
}
static int tok_is(const u8 *p, int s, int e, const char *w) { int n = strlen(w); return e - s == n && !memcmp(p + s, w, n); }
static int tok_int(const u8 *p, int s, int e) { int v = 0, neg = 0; if (s < e && p[s] == '-') { neg = 1; s++; } for (; s < e && p[s] >= '0' && p[s] <= '9'; s++) v = v * 10 + p[s] - '0'; return neg ? -v : v; }
static void t1_free(struct t1font *t) { if (!t) return; kfree(t->priv); kfree(t->subrs); kfree(t->cs); kfree(t); }
static struct t1font *t1_load(const u8 *d, int len, int l1) {
    struct t1font *t = kalloc_try(sizeof *t);
    if (!t) return NULL;
    t->leniv = 4; t->fm[0] = t->fm[3] = 0.001f;
    if (len >= 6 && d[0] == 0x80 && d[1] == 1) {    /* format PFB */
        int a = d[2] | d[3] << 8 | d[4] << 16 | d[5] << 24;
        if (a > 0 && 6 + a + 6 <= len) {
            l1 = a;
            u8 *c = kalloc_try(len);
            if (c) {
                int b = d[6 + a + 2] | d[6 + a + 3] << 8 | d[6 + a + 4] << 16 | d[6 + a + 5] << 24;
                if (b < 0 || 6 + a + 6 + b > len) b = len - (6 + a + 6);
                memcpy(c, d + 6, a); memcpy(c + a, d + 6 + a + 6, b);
                struct t1font *r = t1_load(c, a + b, a);
                kfree(c); kfree(t);
                return r;
            }
        }
    }
    if (l1 <= 0 || l1 > len) { for (l1 = 0; l1 + 11 < len && memcmp(d + l1, "eexec", 5); l1++); l1 += 5; while (l1 < len && (d[l1] == '\r' || d[l1] == '\n' || d[l1] == ' ')) l1++; }
    /* partie en clair : codage, matrice */
    int i = 0, s, e;
    for (; i < l1;) {
        i = t1_tok(d, l1, i, &s, &e);
        if (s >= l1) break;
        if (tok_is(d, s, e, "/Encoding")) {
            i = t1_tok(d, l1, i, &s, &e);
            if (tok_is(d, s, e, "StandardEncoding")) t->std_enc = 1;
        } else if (tok_is(d, s, e, "dup")) {
            int s2, e2, s3, e3, s4, e4;
            int j = t1_tok(d, l1, i, &s2, &e2); j = t1_tok(d, l1, j, &s3, &e3); j = t1_tok(d, l1, j, &s4, &e4);
            if (s3 < l1 && d[s3] == '/' && tok_is(d, s4, e4, "put")) {
                int c = tok_int(d, s2, e2);
                if (c >= 0 && c < 256) {
                    int n = MIN(e3 - s3 - 1, 23);
                    memcpy(t->encbuf[c], d + s3 + 1, n); t->encbuf[c][n] = 0; t->enc[c] = t->encbuf[c];
                }
                i = j;
            }
        } else if (tok_is(d, s, e, "/FontMatrix")) {
            struct plex l = { d + e, d + l1, NULL, NULL, 0 };
            struct arena ar = { 0 }; l.ar = &ar;
            pobj *a = pdf_parse(&l, 0);
            if (a && a->t == PO_ARR && a->n == 6) for (int k = 0; k < 6; k++) pdf_num(a->u.a[k], &t->fm[k]);
            ar_free(&ar);
        }
    }
    /* partie chiffrée (eexec) */
    const u8 *c = d + l1; int cl = len - l1;
    if (cl <= 4) { t1_free(t); return NULL; }
    int hex = 1;
    for (int k = 0; k < 4; k++) if (!(c[k] >= '0' && c[k] <= '9') && !((c[k] | 32) >= 'a' && (c[k] | 32) <= 'f')) hex = 0;
    u8 *pv = kalloc_try(cl + 1);
    if (!pv) { t1_free(t); return NULL; }
    int pn = 0;
    if (hex) {
        int h = -1;
        for (int k = 0; k < cl; k++) {
            int v = c[k] >= '0' && c[k] <= '9' ? c[k] - '0' : (c[k] | 32) >= 'a' && (c[k] | 32) <= 'f' ? (c[k] | 32) - 'a' + 10 : -1;
            if (v < 0) continue;
            if (h < 0) h = v; else { pv[pn++] = h << 4 | v; h = -1; }
        }
    } else { memcpy(pv, c, cl); pn = cl; }
    u16 r = 55665;
    for (int k = 0; k < pn; k++) { u8 x = pv[k]; pv[k] = x ^ (r >> 8); r = (x + r) * 52845 + 22719; }
    t->priv = pv; t->plen = pn;
    /* Subrs et CharStrings */
    int ncap = 0;
    for (i = 4; i < pn;) {
        i = t1_tok(pv, pn, i, &s, &e);
        if (s >= pn) break;
        if (tok_is(pv, s, e, "/lenIV")) { i = t1_tok(pv, pn, i, &s, &e); t->leniv = tok_int(pv, s, e); if (t->leniv < -1 || t->leniv > 16) t->leniv = 4; }
        else if (tok_is(pv, s, e, "/Subrs")) {
            i = t1_tok(pv, pn, i, &s, &e);
            int n = tok_int(pv, s, e);
            if (n > 0 && n < 65536 && !t->subrs) { t->subrs = kalloc_try(n * sizeof *t->subrs); if (t->subrs) t->nsubrs = n; }
        } else if (tok_is(pv, s, e, "dup") && t->subrs && !t->cs) {
            int s2, e2, s3, e3, s4, e4;
            int j = t1_tok(pv, pn, i, &s2, &e2); j = t1_tok(pv, pn, j, &s3, &e3); j = t1_tok(pv, pn, j, &s4, &e4);
            if (tok_is(pv, s4, e4, "RD") || tok_is(pv, s4, e4, "-|")) {
                int idx = tok_int(pv, s2, e2), l = tok_int(pv, s3, e3);
                if (l >= 0 && j + 1 + l <= pn && idx >= 0 && idx < t->nsubrs) { t->subrs[idx].off = j + 1; t->subrs[idx].len = l; }
                i = j + 1 + MAX(l, 0);
            }
        } else if (tok_is(pv, s, e, "/CharStrings")) {
            i = t1_tok(pv, pn, i, &s, &e);
            ncap = tok_int(pv, s, e);
            if (ncap <= 0 || ncap > 65536) ncap = 512;
            t->cs = kalloc_try(ncap * sizeof *t->cs);
            if (!t->cs) break;
        } else if (t->cs && pv[s] == '/' && t->ncs < ncap) {
            int s3, e3, s4, e4;
            int j = t1_tok(pv, pn, i, &s3, &e3); j = t1_tok(pv, pn, j, &s4, &e4);
            if (tok_is(pv, s4, e4, "RD") || tok_is(pv, s4, e4, "-|")) {
                int l = tok_int(pv, s3, e3);
                if (l >= 0 && j + 1 + l <= pn) {
                    int nl = MIN(e - s - 1, 31);
                    memcpy(t->cs[t->ncs].name, pv + s + 1, nl); t->cs[t->ncs].name[nl] = 0;
                    t->cs[t->ncs].off = j + 1; t->cs[t->ncs].len = l; t->ncs++;
                }
                i = j + 1 + MAX(l, 0);
            }
        }
    }
    if (!t->ncs) { t1_free(t); return NULL; }
    return t;
}
struct t1run {
    struct t1font *t; struct pvtx *v; int n, cap;
    float x, y, sbx, ox, oy, st[48]; int sp;
    float ps[16]; int psp;
    int flex; float fx[8], fy[8]; int nf;
    int depth, open;
};
static void t1_emit(struct t1run *r, float x, float y, int op) {
    if (r->n >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 128;
        if (nc > 65536) return;
        struct pvtx *nv = kalloc_try(nc * sizeof *nv);
        if (!nv) return;
        if (r->v) memcpy(nv, r->v, r->n * sizeof *nv);
        kfree(r->v); r->v = nv; r->cap = nc;
    }
    r->v[r->n].x = x; r->v[r->n].y = y; r->v[r->n].op = op; r->n++;
}
static void t1_curve(struct t1run *r, float x1, float y1, float x2, float y2, float x3, float y3) {
    if (!r->open) { t1_emit(r, r->x, r->y, 0); r->open = 1; }
    t1_emit(r, x1, y1, 3); t1_emit(r, x2, y2, 3); t1_emit(r, x3, y3, 2);
    r->x = x3; r->y = y3;
}
static void t1_line(struct t1run *r, float x, float y) {
    if (!r->open) { t1_emit(r, r->x, r->y, 0); r->open = 1; }
    t1_emit(r, x, y, 1);
    r->x = x; r->y = y;
}
static void t1_move(struct t1run *r, float x, float y) { r->x = x; r->y = y; r->open = 0; }
static int t1_find(struct t1font *t, const char *name) {
    for (int k = 0; k < t->ncs; k++) if (!strcmp(t->cs[k].name, name)) return k;
    return -1;
}
static int t1_exec(struct t1run *r, const u8 *p, int n);
static int t1_char(struct t1run *r, int idx, float dx, float dy) {
    struct t1font *t = r->t;
    if (idx < 0 || idx >= t->ncs || r->depth > 4) return -1;
    int n = t->cs[idx].len;
    u8 *b = kalloc_try(n + 1);
    if (!b) return -1;
    u16 key = 4330;
    for (int k = 0; k < n; k++) { u8 x = t->priv[t->cs[idx].off + k]; b[k] = x ^ (key >> 8); key = (x + key) * 52845 + 22719; }
    r->x = r->ox = dx; r->y = r->oy = dy; r->sp = 0; r->sbx = dx; r->open = 0;
    r->depth++;
    int skip = t->leniv < 0 ? 0 : t->leniv;
    int res = skip < n ? t1_exec(r, b + skip, n - skip) : 0;
    r->depth--;
    kfree(b);
    return res;
}
static int t1_exec(struct t1run *r, const u8 *p, int n) {
    for (int i = 0; i < n;) {
        int b = p[i++];
        if (b >= 32) {
            float v;
            if (b <= 246) v = b - 139;
            else if (b <= 250) { if (i >= n) return -1; v = (b - 247) * 256 + p[i++] + 108; }
            else if (b <= 254) { if (i >= n) return -1; v = -(b - 251) * 256 - p[i++] - 108; }
            else { if (i + 4 > n) return -1; v = (int)rb32(p + i); i += 4; }
            if (r->sp < 48) r->st[r->sp++] = v;
            continue;
        }
        float *s = r->st; int c = r->sp;
        switch (b) {
        case 13: if (c >= 2) { r->sbx = r->ox + s[c - 2]; r->x = r->sbx; r->y = r->oy; } r->sp = 0; break;   /* hsbw */
        case 21: if (c >= 2) { if (r->flex) { r->x += s[c - 2]; r->y += s[c - 1]; if (r->nf < 8) { r->fx[r->nf] = r->x; r->fy[r->nf++] = r->y; } } else t1_move(r, r->x + s[c - 2], r->y + s[c - 1]); } r->sp = 0; break;
        case 22: if (c >= 1) { if (r->flex) { r->x += s[c - 1]; if (r->nf < 8) { r->fx[r->nf] = r->x; r->fy[r->nf++] = r->y; } } else t1_move(r, r->x + s[c - 1], r->y); } r->sp = 0; break;
        case 4: if (c >= 1) { if (r->flex) { r->y += s[c - 1]; if (r->nf < 8) { r->fx[r->nf] = r->x; r->fy[r->nf++] = r->y; } } else t1_move(r, r->x, r->y + s[c - 1]); } r->sp = 0; break;
        case 5: if (c >= 2) t1_line(r, r->x + s[c - 2], r->y + s[c - 1]); r->sp = 0; break;
        case 6: if (c >= 1) t1_line(r, r->x + s[c - 1], r->y); r->sp = 0; break;
        case 7: if (c >= 1) t1_line(r, r->x, r->y + s[c - 1]); r->sp = 0; break;
        case 8: if (c >= 6) { float x1 = r->x + s[c - 6], y1 = r->y + s[c - 5], x2 = x1 + s[c - 4], y2 = y1 + s[c - 3]; t1_curve(r, x1, y1, x2, y2, x2 + s[c - 2], y2 + s[c - 1]); } r->sp = 0; break;
        case 30: if (c >= 4) { float x1 = r->x, y1 = r->y + s[c - 4], x2 = x1 + s[c - 3], y2 = y1 + s[c - 2]; t1_curve(r, x1, y1, x2, y2, x2 + s[c - 1], y2); } r->sp = 0; break;
        case 31: if (c >= 4) { float x1 = r->x + s[c - 4], y1 = r->y, x2 = x1 + s[c - 3], y2 = y1 + s[c - 2]; t1_curve(r, x1, y1, x2, y2, x2, y2 + s[c - 1]); } r->sp = 0; break;
        case 9: r->open = 0; r->sp = 0; break;     /* (les contours sont fermés au remplissage) */
        case 1: case 3: r->sp = 0; break;
        case 10: {
            if (c < 1) return -1;
            int k = (int)s[--r->sp];
            if (k < 0 || k >= r->t->nsubrs || !r->t->subrs[k].len || r->depth > 12) break;
            int l = r->t->subrs[k].len;
            u8 *bb = kalloc_try(l + 1);
            if (!bb) return -1;
            u16 key = 4330;
            for (int j = 0; j < l; j++) { u8 x = r->t->priv[r->t->subrs[k].off + j]; bb[j] = x ^ (key >> 8); key = (x + key) * 52845 + 22719; }
            int skip = r->t->leniv < 0 ? 0 : r->t->leniv;
            r->depth++;
            int res = skip < l ? t1_exec(r, bb + skip, l - skip) : 0;
            r->depth--;
            kfree(bb);
            if (res == 1) return 1;
            break;
        }
        case 11: return 0;
        case 14: return 1;                          /* endchar */
        case 12: {
            if (i >= n) return -1;
            int e = p[i++];
            if (e == 7) { if (c >= 4) { r->sbx = r->ox + s[0]; r->x = r->sbx; r->y = r->oy + s[1]; } r->sp = 0; }   /* sbw */
            else if (e == 6 && c >= 5) {            /* seac : lettre accentuée */
                float asb = s[0], adx = s[1], ady = s[2]; int bc = (int)s[3], ac = (int)s[4];
                const char *bn = bc >= 0 && bc < 256 ? pdf_enc_standard[bc] : NULL, *an = ac >= 0 && ac < 256 ? pdf_enc_standard[ac] : NULL;
                float ax = r->sbx - r->ox + adx - asb;  /* origine de l'accent */
                if (bn) t1_char(r, t1_find(r->t, bn), 0, 0);
                if (an) t1_char(r, t1_find(r->t, an), ax, ady);
                return 1;
            } else if (e == 12 && c >= 2) { s[c - 2] = s[c - 1] ? s[c - 2] / s[c - 1] : 0; r->sp--; }
            else if (e == 16 && c >= 2) {           /* callothersubr */
                int oth = (int)s[c - 1], na = (int)s[c - 2];
                r->sp -= 2;
                if (na < 0 || na > r->sp) na = r->sp;
                r->psp = 0;
                for (int k = 0; k < na && r->psp < 16; k++) r->ps[r->psp++] = r->st[--r->sp];
                if (oth == 1) { r->flex = 1; r->nf = 0; }
                else if (oth == 0 && r->flex) {
                    r->flex = 0;
                    if (r->nf >= 7) {
                        t1_curve(r, r->fx[1], r->fy[1], r->fx[2], r->fy[2], r->fx[3], r->fy[3]);
                        t1_curve(r, r->fx[4], r->fy[4], r->fx[5], r->fy[5], r->fx[6], r->fy[6]);
                    }
                    r->psp = 0; r->ps[r->psp++] = r->y; r->ps[r->psp++] = r->x;
                } else if (oth == 3) { r->psp = 0; r->ps[r->psp++] = 3; }
            } else if (e == 17) { if (r->sp < 48) r->st[r->sp++] = r->psp ? r->ps[--r->psp] : 0; }
            else if (e == 33) r->sp = 0;            /* setcurrentpoint : déjà à jour */
            else r->sp = 0;
            break;
        }
        default: r->sp = 0;
        }
    }
    return 0;
}

/* ---------- polices de remplacement (Liberation) ---------- */
static u8 *subdata[8]; static int sublen[8]; static void *subtt[8];
static void *sub_font(int k) {
    if (k < 0 || k >= pdf_nsubfonts) return NULL;
    if (subtt[k]) return subtt[k];
    int n;
    char *z = stbi_zlib_decode_malloc_guesssize_headerflag((const char *)pdf_subfont_z[k], pdf_subfont_zlen[k], 65536, &n, 1);
    if (!z) return NULL;
    subdata[k] = kalloc_try(n + 4096);
    if (subdata[k]) memcpy(subdata[k], z, n);
    free(z);
    if (!subdata[k]) return NULL;
    sublen[k] = n;
    subtt[k] = pdf_tt_open(subdata[k], n);
    return subtt[k];
}

void *pdf_sub_font(int k) { return sub_font(k); }   /* aussi pour le grand texte des applications */

/* ---------- CMap (ToUnicode et codages des polices composites) ---------- */
static u32 strval(pobj *o, int *nb) { u32 v = 0; for (int k = 0; k < o->n && k < 4; k++) v = v << 8 | (u8)o->u.s[k]; if (nb) *nb = o->n; return v; }
static u32 utf16v(pobj *o) {
    if (o->n >= 4) { u32 a = (u8)o->u.s[0] << 8 | (u8)o->u.s[1], b = (u8)o->u.s[2] << 8 | (u8)o->u.s[3];
        if (a >= 0xD800 && a < 0xDC00 && b >= 0xDC00 && b < 0xE000) return 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00); }
    if (o->n >= 2) return (u8)o->u.s[0] << 8 | (u8)o->u.s[1];
    return o->n ? (u8)o->u.s[0] : 0;
}
static void cmap_parse(struct pdoc *d, struct pfont *f, pobj *st, int uni) {
    int len; u8 *b = pdf_stream(d, st, &len, NULL);
    if (!b) return;
    struct arena ar = { 0 }; ar.limit = 32u << 20;
    struct plex l = { b, b + len, d, &ar, 0 };
    pobj *stack[8]; int sp = 0, mode = 0, cap = 0, n = 0;
    void *tab = NULL; int esz = uni ? sizeof *f->tu : sizeof *f->cmap;
    for (;;) {
        pobj *o = pdf_parse(&l, 0);
        if (!o) break;
        if (o->t == PO_OP) {
            const char *s = o->u.s;
            if (!strcmp(s, "beginbfchar")) mode = 1;
            else if (!strcmp(s, "beginbfrange")) mode = 2;
            else if (!strcmp(s, "begincidchar")) mode = 3;
            else if (!strcmp(s, "begincidrange")) mode = 4;
            else if (!strcmp(s, "begincodespacerange")) mode = 5;
            else if (!strncmp(s, "end", 3)) mode = 0;
            sp = 0;
            continue;
        }
        if (!mode) continue;
        if (sp < 8) stack[sp++] = o;
        int need = mode == 1 || mode == 3 || mode == 5 ? 2 : 3;
        if (sp < need) continue;
        sp = 0;
        if (mode == 5) {
            if (stack[0]->t == PO_STR && stack[0]->n >= 1 && stack[0]->n <= 4) f->cmap_bytes[stack[0]->n - 1] = 1;
            continue;
        }
        if (stack[0]->t != PO_STR) continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 64;
            if (nc > 200000) continue;
            void *nt = kalloc_try(nc * esz);
            if (!nt) continue;
            if (tab) memcpy(nt, tab, n * esz);
            kfree(tab); tab = nt; cap = nc;
        }
        u32 lo = strval(stack[0], NULL), hi = lo;
        if (need == 3) { if (stack[1]->t != PO_STR) continue; hi = strval(stack[1], NULL); }
        pobj *dst = stack[need - 1];
        if (uni) {
            if (mode != 1 && mode != 2) continue;
            if (dst->t == PO_STR) { f->tu = tab; f->tu[n].lo = lo; f->tu[n].hi = hi; f->tu[n].uni = utf16v(dst); n++; }
            else if (dst->t == PO_ARR) {
                for (u32 c = lo; c <= hi && c - lo < (u32)dst->n && n < cap; c++) {
                    pobj *x = dst->u.a[c - lo];
                    if (x->t != PO_STR) continue;
                    f->tu = tab; f->tu[n].lo = f->tu[n].hi = c; f->tu[n].uni = utf16v(x); n++;
                }
            }
        } else {
            float cid;
            if ((mode != 3 && mode != 4) || !pdf_num(dst, &cid)) continue;
            f->cmap = tab; f->cmap[n].lo = lo; f->cmap[n].hi = hi; f->cmap[n].cid = (int)cid; n++;
        }
    }
    if (uni) { f->tu = tab; f->ntu = n; } else { f->cmap = tab; f->ncmap = n; }
    ar_free(&ar);
    kfree(b);
}

/* ---------- chargement d'une police ---------- */
static const char *const *base_enc(pobj *e) {
    if (pdf_is_name(e, "WinAnsiEncoding")) return pdf_enc_winansi;
    if (pdf_is_name(e, "MacRomanEncoding")) return pdf_enc_macroman;
    if (pdf_is_name(e, "StandardEncoding")) return pdf_enc_standard;
    return NULL;
}
static int sub_choice(const char *bf, int flags, int weight, int *oblique) {
    int mono = 0, serif = 0, bold = 0;
    if (bf) {
        if (strstr(bf, "Courier") || strstr(bf, "Mono") || strstr(bf, "Consol") || strstr(bf, "Code")) mono = 1;
        else if (strstr(bf, "Times") || strstr(bf, "Serif") || strstr(bf, "Roman") || strstr(bf, "Georgia") || strstr(bf, "Cambria")
                 || strstr(bf, "Garamond") || strstr(bf, "Book") || strstr(bf, "Palat") || strstr(bf, "Minion") || strstr(bf, "Cent")) serif = 1;
        if (strstr(bf, "Bold") || strstr(bf, "Black") || strstr(bf, "Heavy") || strstr(bf, "Semibold") || strstr(bf, "Demi")) bold = 1;
        if (strstr(bf, "Italic") || strstr(bf, "Oblique")) *oblique = 1;
    }
    if (flags & 2) serif = 1;
    if (flags & 1) mono = 1;
    if (flags & 64) *oblique = 1;
    if (flags & (1 << 18) || weight >= 600) bold = 1;
    if (mono) return 4;
    return (serif ? 2 : 0) + bold;
}
static void enc_names(struct pdoc *d, pobj *enc, const char **names, const char *const *base) {
    const char *const *b = base;
    if (enc && enc->t == PO_DICT) { const char *const *x = base_enc(pdf_get(d, enc, "BaseEncoding")); if (x) b = x; }
    else { const char *const *x = base_enc(enc); if (x) b = x; }
    for (int k = 0; k < 256; k++) names[k] = b ? b[k] : NULL;
    pobj *diff = enc && enc->t == PO_DICT ? pdf_get(d, enc, "Differences") : NULL;
    if (diff && diff->t == PO_ARR) {
        int c = 0;
        for (int k = 0; k < diff->n; k++) {
            pobj *x = pdf_resolve(d, diff->u.a[k]); float v;
            if (pdf_num(x, &v)) c = (int)v;
            else if (x && x->t == PO_NAME) { if (c >= 0 && c < 256) names[c] = x->u.s; c++; }
        }
    }
}
struct pfont *pdf_font(struct pdoc *d, pobj *ref) {
    pobj *fd = pdf_dict_of(d, ref);
    if (!fd) return NULL;
    for (struct pfont *f = d->fonts; f; f = f->next) if (f->ref == fd) return f;
    struct pfont *f = kalloc_try(sizeof *f);
    if (!f) return NULL;
    f->ref = fd; f->next = d->fonts; d->fonts = f;
    f->fm[0] = f->fm[3] = 0.001f; f->dw = 1000;
    pobj *st = pdf_get(d, fd, "Subtype"), *desc = pdf_get(d, fd, "FontDescriptor"), *cfont = fd;
    pobj *bfo = pdf_get(d, fd, "BaseFont");
    const char *bf = bfo && bfo->t == PO_NAME ? bfo->u.s : "";
    pobj *tu = pdf_get(d, fd, "ToUnicode");
    if (tu && tu->t == PO_STREAM) cmap_parse(d, f, tu, 1);
    if (pdf_is_name(st, "Type0")) {
        f->cid = 1; f->two = 1;
        pobj *df = pdf_get(d, fd, "DescendantFonts");
        cfont = df && df->t == PO_ARR && df->n ? pdf_dict_of(d, df->u.a[0]) : NULL;
        if (!cfont) cfont = fd;
        desc = pdf_get(d, cfont, "FontDescriptor");
        pobj *e = pdf_get(d, fd, "Encoding");
        if (e && e->t == PO_STREAM) { cmap_parse(d, f, e, 0); f->two = 0; }
        else if (e && e->t == PO_NAME && strstr(e->u.s, "-V")) f->wmode = 1;
        f->dw = pdf_fnum(d, cfont, "DW", 1000);
        pobj *w = pdf_get(d, cfont, "W");
        if (w && w->t == PO_ARR) {
            int cap = 0;
            for (int k = 0; k < w->n;) {
                float c0, c1, wv;
                if (!pdf_num(pdf_resolve(d, w->u.a[k]), &c0)) break;
                pobj *nx = k + 1 < w->n ? pdf_resolve(d, w->u.a[k + 1]) : NULL;
                if (!nx) break;
                int add = nx->t == PO_ARR ? nx->n : 1;
                if (f->ncw + add > cap) {
                    int nc = MAX(cap * 2, f->ncw + add + 64);
                    if (nc > 200000) break;
                    void *nt = kalloc_try(nc * sizeof *f->cw);
                    if (!nt) break;
                    if (f->cw) memcpy(nt, f->cw, f->ncw * sizeof *f->cw);
                    kfree(f->cw); f->cw = nt; cap = nc;
                }
                if (nx->t == PO_ARR) {
                    for (int j = 0; j < nx->n; j++) if (pdf_num(pdf_resolve(d, nx->u.a[j]), &wv)) { f->cw[f->ncw].c0 = f->cw[f->ncw].c1 = (int)c0 + j; f->cw[f->ncw].w = wv; f->ncw++; }
                    k += 2;
                } else if (k + 2 < w->n && pdf_num(nx, &c1) && pdf_num(pdf_resolve(d, w->u.a[k + 2]), &wv)) {
                    f->cw[f->ncw].c0 = (int)c0; f->cw[f->ncw].c1 = (int)c1; f->cw[f->ncw].w = wv; f->ncw++;
                    k += 3;
                } else break;
            }
        }
        pobj *cg = pdf_get(d, cfont, "CIDToGIDMap");
        if (cg && cg->t == PO_STREAM) {
            int len; u8 *b = pdf_stream(d, cg, &len, NULL);
            if (b) {
                f->ncid2gid = len / 2;
                f->cid2gid = kalloc_try(f->ncid2gid * 2 + 2);
                if (f->cid2gid) for (int k = 0; k < f->ncid2gid; k++) f->cid2gid[k] = b[k * 2] << 8 | b[k * 2 + 1];
                kfree(b);
            }
        }
    } else {
        f->fc = pdf_int(d, fd, "FirstChar", 0);
        f->lc = pdf_int(d, fd, "LastChar", -1);
        pobj *w = pdf_get(d, fd, "Widths");
        float mw = pdf_fnum(d, desc, "MissingWidth", -1);
        for (int k = 0; k < 256; k++) f->widths[k] = mw;
        if (w && w->t == PO_ARR) for (int k = 0; k < w->n && f->fc + k < 256; k++) { float v; if (f->fc + k >= 0 && pdf_num(pdf_resolve(d, w->u.a[k]), &v)) f->widths[f->fc + k] = v; }
    }
    int flags = pdf_int(d, desc, "Flags", 0), weight = pdf_int(d, desc, "FontWeight", 400);
    f->symbolic = (flags & 4) && !(flags & 32);
    pobj *ff1 = pdf_get(d, desc, "FontFile"), *ff2 = pdf_get(d, desc, "FontFile2"), *ff3 = pdf_get(d, desc, "FontFile3");
    pobj *enc = pdf_get(d, fd, "Encoding");
    const char *names[256];
    int is_tt = pdf_is_name(st, "TrueType");
    enc_names(d, f->cid ? NULL : enc, names, f->cid ? NULL : (is_tt || f->symbolic) && !enc ? NULL : pdf_enc_standard);
    if (!f->cid && !enc && !f->symbolic && !ff1 && !ff3 && !is_tt) for (int k = 0; k < 256; k++) names[k] = pdf_enc_standard[k];
    if (!f->cid && !enc && is_tt && !f->symbolic) for (int k = 0; k < 256; k++) names[k] = pdf_enc_winansi[k];
    for (int k = 0; k < 256; k++) f->code2uni[k] = names[k] ? pdf_name_uni(names[k]) : 0;

    if (pdf_is_name(st, "Type3")) {
        f->kind = PF_T3;
        pobj *m = pdf_get(d, fd, "FontMatrix");
        if (m && m->t == PO_ARR && m->n == 6) for (int k = 0; k < 6; k++) pdf_num(pdf_resolve(d, m->u.a[k]), &f->fm[k]);
        f->procs = pdf_get(d, fd, "CharProcs");
        f->res3 = pdf_get(d, fd, "Resources");
        enc_names(d, enc, names, NULL);
        /* nom de chaque code : gardé dans code2gid comme rang dans un tableau de noms */
        f->t1 = kalloc_try(256 * sizeof(char *));
        if (f->t1) memcpy(f->t1, names, 256 * sizeof(char *));
        return f;
    }
    /* programme de la police */
    pobj *prog = ff2 ? ff2 : ff3 ? ff3 : ff1;
    int len = 0;
    u8 *raw = prog ? pdf_stream(d, prog, &len, NULL) : NULL;
    if (raw && ff1 && !ff2 && !ff3) {
        struct t1font *t = t1_load(raw, len, pdf_int(d, prog, "Length1", 0));
        kfree(raw); raw = NULL;
        if (t) {
            f->kind = PF_T1; f->t1 = t;
            memcpy(f->fm, t->fm, sizeof f->fm);
            if (!enc && !t->std_enc) for (int k = 0; k < 256; k++) if (t->enc[k]) { names[k] = t->enc[k]; f->code2uni[k] = pdf_name_uni(t->enc[k]); }
            for (int k = 0; k < 256; k++) {
                int g = names[k] ? t1_find(t, names[k]) : -1;
                f->code2gid[k] = g < 0 ? 0xFFFF : g;
            }
            return f;
        }
    }
    if (raw) {
        int bare = ff3 && !pdf_is_name(pdf_get(d, ff3, "Subtype"), "OpenType") && !(len >= 4 && (rb32(raw) == 0x00010000 || !memcmp(raw, "OTTO", 4) || !memcmp(raw, "true", 4)));
        int sl;
        u8 *sf = sfnt_build(raw, len, bare, &sl);
        if (sf) {
            f->tt = pdf_tt_open(sf, sl);
            if (f->tt) {
                f->ttdata = sf;
                int cffinfo_ok = 0; struct cffinfo ci;
                const u8 *cff = bare ? raw : NULL; int cl = len;
                if (!bare) {                         /* OpenType CFF : table « CFF » */
                    int nt = len >= 12 ? rb16(raw + 4) : 0;
                    for (int k = 0; k < nt && 12 + k * 16 + 16 <= len; k++)
                        if (!memcmp(raw + 12 + k * 16, "CFF ", 4)) { u32 o = rb32(raw + 12 + k * 16 + 8), l = rb32(raw + 12 + k * 16 + 12); if (o < (u32)len && l <= (u32)len - o) { cff = raw + o; cl = l; } }
                }
                if (cff && !cff_parse(cff, cl, &ci)) cffinfo_ok = 1;
                f->kind = cff ? PF_CFF : PF_TT;
                if (f->cid) {
                    if (cffinfo_ok && ci.cid) {      /* CFF à CID : CID -> glyphe par le jeu de caractères */
                        int mx = 0;
                        for (int g = 0; g < ci.nglyphs; g++) mx = MAX(mx, ci.gsid[g]);
                        f->ncid2gid = mx + 1;
                        f->cid2gid = kalloc_try(f->ncid2gid * 2 + 2);
                        if (f->cid2gid) for (int g = ci.nglyphs - 1; g >= 0; g--) f->cid2gid[ci.gsid[g]] = g;
                    }
                } else if (cff) {
                    for (int k = 0; k < 256; k++) f->code2gid[k] = 0xFFFF;
                    if (cffinfo_ok) {
                        int stdenc = ci.enc[0] == -2;
                        for (int k = 0; k < 256; k++) {
                            const char *nm = enc || stdenc ? names[k] : NULL;
                            if (!enc && stdenc) nm = pdf_enc_standard[k];
                            if (nm) {
                                char gn[64];
                                for (int g = 0; g < ci.nglyphs; g++)
                                    if (cff_sid_name(&ci, ci.gsid[g], gn, sizeof gn) && !strcmp(gn, nm)) { f->code2gid[k] = g; break; }
                            }
                            if (f->code2gid[k] == 0xFFFF && ci.enc[k] >= 0 && !(enc && names[k])) f->code2gid[k] = ci.enc[k];
                            if (f->code2gid[k] == 0xFFFF && ci.enc[k] >= 0) f->code2gid[k] = ci.enc[k];
                            if (!f->code2uni[k] && f->code2gid[k] != 0xFFFF && f->code2gid[k] < ci.nglyphs) {
                                char gn[64];
                                if (cff_sid_name(&ci, ci.gsid[f->code2gid[k]], gn, sizeof gn)) f->code2uni[k] = pdf_name_uni(gn);
                            }
                        }
                    } else for (int k = 0; k < 256; k++) f->code2gid[k] = k;
                } else {                            /* TrueType simple */
                    int s31 = cmap_sub(raw, len, 3, 1), s30 = cmap_sub(raw, len, 3, 0), s10 = cmap_sub(raw, len, 1, 0);
                    for (int k = 0; k < 256; k++) {
                        int g = 0;
                        if (s31 >= 0 && f->code2uni[k] && (!f->symbolic || enc)) g = cmap_get(raw, len, s31, f->code2uni[k]);
                        if (!g && s30 >= 0) { g = cmap_get(raw, len, s30, 0xF000 + k); if (!g) g = cmap_get(raw, len, s30, k); if (!g) g = cmap_get(raw, len, s30, 0xF100 + k); }
                        if (!g && s10 >= 0) g = cmap_get(raw, len, s10, k);
                        if (!g && s31 >= 0 && f->symbolic) g = cmap_get(raw, len, s31, k);
                        if (!g && s31 < 0 && s30 < 0 && s10 < 0) g = k;
                        f->code2gid[k] = g;
                    }
                }
                if (cffinfo_ok) kfree(ci.gsid);
                int u = pdf_tt_upem(f->tt);
                if (f->kind == PF_TT) { f->fm[0] = f->fm[3] = 1.0f / u; }
            } else kfree(sf);
        }
        kfree(raw);
        if (f->tt) return f;
    }
    /* police absente (ou illisible) : remplacement */
    int obl = 0, k = sub_choice(bf, flags, weight, &obl);
    f->kind = PF_SUB;
    f->oblique = obl ? 0.2f : 0;
    f->tt = sub_font(k);
    if (!f->tt) f->tt = sub_font(0);
    if (!f->tt) return f;
    f->fm[0] = f->fm[3] = 1.0f / pdf_tt_upem(f->tt);
    int symbol = strstr(bf, "Symbol") != NULL, dings = strstr(bf, "Dingbats") != NULL;
    for (int c = 0; c < 256 && !f->cid; c++) {
        int u = f->code2uni[c];
        if (symbol || dings) {
            static const char gr[] = "abgdezhqiklmnxoprstufcyw";
            static const u16 gu[] = { 0x3B1, 0x3B2, 0x3B3, 0x3B4, 0x3B5, 0x3B6, 0x3B7, 0x3B8, 0x3B9, 0x3BA, 0x3BB, 0x3BC, 0x3BD, 0x3BE, 0x3BF, 0x3C0, 0x3C1, 0x3C3, 0x3C4, 0x3C5, 0x3C6, 0x3C7, 0x3C8, 0x3C9 };
            u = 0;
            if (dings) u = c > 32 ? 0x2022 : 0;
            else {
                for (int j = 0; gr[j]; j++) { if (c == gr[j]) u = gu[j]; if (c == gr[j] - 32) u = gu[j] - 32; }
                if (!u && c < 128 && c >= 32 && !(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z')) u = c;
                if (c == 0xB7) u = 0x2022;
            }
            f->code2uni[c] = u;
        }
        if (!u && c >= 32 && c < 127 && !names[c]) u = c;
        f->code2gid[c] = u ? pdf_tt_index(f->tt, u) : 0;
    }
    return f;
}

/* ---------- utilisation ---------- */
int pdf_font_next(struct pfont *f, const u8 *s, int n, int *code) {
    if (n <= 0) return 0;
    if (!f || !f->cid) { *code = s[0]; return 1; }
    if (!f->ncmap) {                                /* Identity-H / Identity-V : deux octets */
        if (n < 2) { *code = s[0]; return 1; }
        *code = s[0] << 8 | s[1];
        return 2;
    }
    int any = f->cmap_bytes[0] || f->cmap_bytes[1] || f->cmap_bytes[2] || f->cmap_bytes[3], first = 0;
    for (int l = 1; l <= 4 && l <= n; l++) {
        if (any ? !f->cmap_bytes[l - 1] : l != 2) continue;
        if (!first) first = l;
        u32 v = 0;
        for (int k = 0; k < l; k++) v = v << 8 | s[k];
        for (int k = 0; k < f->ncmap; k++) if (v >= f->cmap[k].lo && v <= f->cmap[k].hi) { *code = f->cmap[k].cid + (v - f->cmap[k].lo); return l; }
    }
    *code = 0;
    return MIN(first ? first : 2, n);
}
float pdf_font_width(struct pfont *f, int code) {
    if (!f) return 500;
    if (f->cid) {
        int lo = 0, hi = f->ncw - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            if (code < f->cw[m].c0) hi = m - 1; else if (code > f->cw[m].c1) lo = m + 1; else return f->cw[m].w;
        }
        for (int k = 0; k < f->ncw; k++) if (code >= f->cw[k].c0 && code <= f->cw[k].c1) return f->cw[k].w;
        return f->dw;
    }
    if (code < 0 || code > 255) return 0;
    if (f->widths[code] >= 0 && (code >= f->fc && code <= f->lc)) return f->widths[code];
    if (f->kind == PF_T3) return 0;
    if (f->tt && f->code2gid[code] && f->code2gid[code] != 0xFFFF && f->kind == PF_SUB)
        return pdf_tt_advance(f->tt, f->code2gid[code]) * f->fm[0] * 1000;
    if (f->widths[code] >= 0) return f->widths[code];
    return f->kind == PF_SUB ? 500 : 0;
}
int pdf_font_unicode(struct pfont *f, int code) {
    if (!f) return 0;
    for (int k = 0; k < f->ntu; k++) if ((u32)code >= f->tu[k].lo && (u32)code <= f->tu[k].hi) return f->tu[k].uni + code - f->tu[k].lo;
    if (!f->cid && code >= 0 && code < 256) return f->code2uni[code] ? f->code2uni[code] : code >= 32 && code < 127 ? code : 0;
    return 0;
}
static void glyph_cache_clear(struct pfont *f) {
    for (int k = 0; k < 256; k++) while (f->gc[k]) { struct pglyph *g = f->gc[k]; f->gc[k] = g->next; kfree(g->v); kfree(g); }
    f->ngc = 0;
}
struct pglyph *pdf_font_glyph(struct pdoc *d, struct pfont *f, int code) {
    (void)d;
    if (!f || f->kind == PF_T3) return NULL;
    int h = (code * 31) & 255;
    for (struct pglyph *g = f->gc[h]; g; g = g->next) if (g->code == code) return g;
    if (f->ngc > 3000) glyph_cache_clear(f);
    struct pglyph *g = kalloc_try(sizeof *g);
    if (!g) return NULL;
    g->code = code;
    if (f->kind == PF_T1) {
        struct t1font *t = f->t1;
        int idx = code >= 0 && code < 256 ? f->code2gid[code] : 0xFFFF;
        if (idx != 0xFFFF) {
            struct t1run r; memset(&r, 0, sizeof r); r.t = t;
            t1_char(&r, idx, 0, 0);
            g->v = r.v; g->n = r.n;
        }
    } else if (f->tt) {
        int gid;
        if (f->cid) {
            gid = code;
            if (f->cid2gid) gid = code < f->ncid2gid ? f->cid2gid[code] : 0;
            if (f->kind == PF_SUB) { int u = pdf_font_unicode(f, code); gid = u ? pdf_tt_index(f->tt, u) : 0; }
        } else gid = code >= 0 && code < 256 ? f->code2gid[code] : 0;
        if (gid && gid != 0xFFFF && (f->kind != PF_TT || tt_glyph_ok(f->ttdata, 1 << 30, gid))) {
            g->n = pdf_tt_shape(f->tt, gid, &g->v);
            if (f->kind == PF_SUB && g->n) {         /* largeur du PDF respectée, italique simulée */
                float want = pdf_font_width(f, code), have = pdf_tt_advance(f->tt, gid) * f->fm[0] * 1000;
                float sx = want > 0 && have > 0 ? want / have : 1;
                if (sx < 0.6f || sx > 1.6f) sx = 1;
                for (int k = 0; k < g->n; k++) { g->v[k].x = g->v[k].x * sx + g->v[k].y * f->oblique; }
            }
        }
    }
    g->next = f->gc[h]; f->gc[h] = g; f->ngc++;
    return g;
}
void pdf_fonts_free(struct pdoc *d) {
    while (d->fonts) {
        struct pfont *f = d->fonts; d->fonts = f->next;
        glyph_cache_clear(f);
        if (f->kind == PF_T1) t1_free(f->t1); else kfree(f->t1);
        if (f->kind != PF_SUB && f->tt) pdf_tt_close(f->tt);
        kfree(f->ttdata); kfree(f->cw); kfree(f->cid2gid); kfree(f->tu); kfree(f->cmap);
        kfree(f);
    }
}
