/* mod_pdfrender.c - Lecteur PDF : dessin d'une page (opérateurs du flux de contenu, tracés lissés,
 * découpe, texte, images, dégradés, espaces de couleur, fonctions) et extraction du texte. */
#include "pdf.h"

unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *x, int *y, int *comp, int req);
void stbi_image_free(void *p);

typedef struct { float a, b, c, d, e, f; } mat;
static mat mmul(mat m, mat n) {                     /* m puis n */
    mat r = { m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d, m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
              m.e * n.a + m.f * n.c + n.e, m.e * n.b + m.f * n.d + n.f };
    return r;
}
static void mapp(mat m, float x, float y, float *ox, float *oy) { *ox = m.a * x + m.c * y + m.e; *oy = m.b * x + m.d * y + m.f; }
static int minv(mat m, mat *r) {
    float det = m.a * m.d - m.b * m.c;
    if (det > -1e-12f && det < 1e-12f) return 0;
    r->a = m.d / det; r->b = -m.b / det; r->c = -m.c / det; r->d = m.a / det;
    r->e = -(m.e * r->a + m.f * r->c); r->f = -(m.e * r->b + m.f * r->d);
    return 1;
}
static float mscale(mat m) { float det = m.a * m.d - m.b * m.c; return (float)lc_sqrt(det < 0 ? -det : det); }

/* ---------- couleurs ---------- */
enum { CS_GRAY, CS_RGB, CS_CMYK, CS_LAB, CS_IDX, CS_SEP, CS_PAT };
struct pcs { int kind, n, hival; struct pcs *base; u8 *lut; pobj *fn; float wp[3]; int none; };
static struct pcs cs_gray = { CS_GRAY, 1 }, cs_rgb = { CS_RGB, 3 }, cs_cmyk = { CS_CMYK, 4 }, cs_pat = { CS_PAT, 0 };

struct clip { int x0, y0, x1, y1, refs; u8 *mask; int mrefs_dummy; struct clip *mown; };
struct gs {
    mat ctm;
    struct pcs *fcs, *scs;
    float fc[32], sc[32];
    float fill[3], stroke[3];
    pobj *fpat, *spat;
    float fa, sa, lw, ml;
    int cap, join;
    float dash[16], dphase; int ndash;
    struct pfont *font; float fsize, tc, tw, th, tl, rise; int tmode;
    struct clip *clip;
};
struct rctx {
    struct pdoc *d;
    struct prender *out;
    u32 *px; int w, h;
    int pixels, text;
    mat base;
    struct gs gs[32]; int gsp;
    struct arena ar;                                /* objets du flux de contenu (vidé régulièrement) */
    struct arena keep;                              /* espaces de couleur de la page */
    float *acc; int *xs; int ncross_cap; float *cx; int *cw;
    /* tracé courant (coordonnées de l'appareil) */
    float *px_, *py_; u8 *pop; int pn, pcap; float curx, cury, startx, starty; int has;
    /* texte */
    mat tm, tlm; int in_text;
    float lastx, lasty, lastsize; int tsep;
    long ops; int depth;
};

static void text_add(struct rctx *R, const char *s, int n) {
    struct prender *o = R->out;
    if (!R->text) return;
    if (o->tlen + n + 1 > o->tcap) {
        int nc = MAX(o->tcap * 2, o->tlen + n + 4096);
        if (nc > (8 << 20)) return;
        char *nt = kalloc_try(nc);
        if (!nt) return;
        if (o->text) memcpy(nt, o->text, o->tlen);
        kfree(o->text); o->text = nt; o->tcap = nc;
    }
    memcpy(o->text + o->tlen, s, n); o->tlen += n; o->text[o->tlen] = 0;
}

/* ---------- fonctions (types 0, 2, 3, 4) ---------- */
static int fn_eval(struct pdoc *d, pobj *fn, const float *in, int nin, float *out, int depth);
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static int getarr(struct pdoc *d, pobj *dict, const char *k, float *v, int max) {
    pobj *a = pdf_get(d, dict, k);
    if (!a || a->t != PO_ARR) return 0;
    int n = 0;
    for (int i = 0; i < a->n && n < max; i++) if (pdf_num(pdf_resolve(d, a->u.a[i]), &v[n])) n++;
    return n;
}
/* langage de calcul PostScript (fonctions de type 4) */
static int ps_run(const u8 *s, int n, int *i, float *st, int *sp, int depth) {
    while (*i < n) {
        int c = s[*i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') { (*i)++; continue; }
        if (c == '{') {
            (*i)++;
            int b1 = *i, d1 = 1;
            while (*i < n && d1) { if (s[*i] == '{') d1++; else if (s[*i] == '}') d1--; (*i)++; }
            int e1 = *i - 1, b2 = -1, e2 = -1;
            int j = *i;
            while (j < n && (s[j] == ' ' || s[j] == '\n' || s[j] == '\r')) j++;
            if (j < n && s[j] == '{') {
                b2 = j + 1; int d2 = 1; j++;
                while (j < n && d2) { if (s[j] == '{') d2++; else if (s[j] == '}') d2--; j++; }
                e2 = j - 1;
            }
            int k = j;
            while (k < n && (s[k] == ' ' || s[k] == '\n' || s[k] == '\r')) k++;
            int ifelse = k + 6 <= n && !memcmp(s + k, "ifelse", 6);
            if (b2 >= 0 && ifelse) {
                *i = k + 6;
                if (*sp < 1 || depth > 8) return -1;
                int cond = st[--*sp] != 0, p = cond ? b1 : b2;
                if (ps_run(s, cond ? e1 : e2, &p, st, sp, depth + 1) < 0) return -1;
            } else {
                k = *i;
                while (k < n && (s[k] == ' ' || s[k] == '\n' || s[k] == '\r')) k++;
                if (k + 2 <= n && !memcmp(s + k, "if", 2)) {
                    *i = k + 2;
                    if (*sp < 1 || depth > 8) return -1;
                    if (st[--*sp] != 0) { int p = b1; if (ps_run(s, e1, &p, st, sp, depth + 1) < 0) return -1; }
                }
            }
            continue;
        }
        if (c == '}') { (*i)++; return 0; }
        int b = *i;
        while (*i < n && s[*i] != ' ' && s[*i] != '\n' && s[*i] != '\r' && s[*i] != '\t' && s[*i] != '{' && s[*i] != '}') (*i)++;
        int l = *i - b;
        char w[16]; if (l > 15) l = 15; memcpy(w, s + b, l); w[l] = 0;
        if ((w[0] >= '0' && w[0] <= '9') || w[0] == '-' || w[0] == '.') {
            float v = 0, f = 0.1f; int neg = 0, dot = 0, k = 0;
            if (w[0] == '-') { neg = 1; k = 1; }
            for (; w[k]; k++) { if (w[k] == '.') dot = 1; else if (w[k] >= '0' && w[k] <= '9') { if (dot) { v += (w[k] - '0') * f; f *= 0.1f; } else v = v * 10 + w[k] - '0'; } }
            if (*sp < 64) st[(*sp)++] = neg ? -v : v;
            continue;
        }
        float a, bb;
        int p = *sp;
#define NEED(k) if (p < (k)) return -1
        if (!strcmp(w, "add")) { NEED(2); st[p - 2] += st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "sub")) { NEED(2); st[p - 2] -= st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "mul")) { NEED(2); st[p - 2] *= st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "div")) { NEED(2); st[p - 2] = st[p - 1] ? st[p - 2] / st[p - 1] : 0; (*sp)--; }
        else if (!strcmp(w, "idiv")) { NEED(2); st[p - 2] = (int)st[p - 1] ? (int)st[p - 2] / (int)st[p - 1] : 0; (*sp)--; }
        else if (!strcmp(w, "mod")) { NEED(2); st[p - 2] = (int)st[p - 1] ? (int)st[p - 2] % (int)st[p - 1] : 0; (*sp)--; }
        else if (!strcmp(w, "neg")) { NEED(1); st[p - 1] = -st[p - 1]; }
        else if (!strcmp(w, "abs")) { NEED(1); if (st[p - 1] < 0) st[p - 1] = -st[p - 1]; }
        else if (!strcmp(w, "ceiling")) { NEED(1); st[p - 1] = lc_ceil(st[p - 1]); }
        else if (!strcmp(w, "floor")) { NEED(1); st[p - 1] = lc_floor(st[p - 1]); }
        else if (!strcmp(w, "round")) { NEED(1); st[p - 1] = lc_floor(st[p - 1] + 0.5); }
        else if (!strcmp(w, "truncate") || !strcmp(w, "cvi")) { NEED(1); st[p - 1] = (int)st[p - 1]; }
        else if (!strcmp(w, "cvr")) ;
        else if (!strcmp(w, "sqrt")) { NEED(1); st[p - 1] = st[p - 1] > 0 ? lc_sqrt(st[p - 1]) : 0; }
        else if (!strcmp(w, "sin")) { NEED(1); st[p - 1] = lc_sin(st[p - 1] * 3.14159265f / 180); }
        else if (!strcmp(w, "cos")) { NEED(1); st[p - 1] = lc_cos(st[p - 1] * 3.14159265f / 180); }
        else if (!strcmp(w, "atan")) { NEED(2); a = lc_atan2(st[p - 2], st[p - 1]) * 180 / 3.14159265f; if (a < 0) a += 360; st[p - 2] = a; (*sp)--; }
        else if (!strcmp(w, "exp")) { NEED(2); st[p - 2] = lc_pow(st[p - 2], st[p - 1]); (*sp)--; }
        else if (!strcmp(w, "ln")) { NEED(1); st[p - 1] = st[p - 1] > 0 ? lc_log(st[p - 1]) : 0; }
        else if (!strcmp(w, "log")) { NEED(1); st[p - 1] = st[p - 1] > 0 ? lc_log(st[p - 1]) / 2.302585f : 0; }
        else if (!strcmp(w, "dup")) { NEED(1); if (p < 64) st[(*sp)++] = st[p - 1]; }
        else if (!strcmp(w, "exch")) { NEED(2); a = st[p - 1]; st[p - 1] = st[p - 2]; st[p - 2] = a; }
        else if (!strcmp(w, "pop")) { NEED(1); (*sp)--; }
        else if (!strcmp(w, "copy")) { NEED(1); int k = (int)st[p - 1]; (*sp)--; p--; if (k < 0 || k > p || p + k > 64) return -1; for (int j = 0; j < k; j++) st[(*sp)++] = st[p - k + j]; }
        else if (!strcmp(w, "index")) { NEED(1); int k = (int)st[p - 1]; if (k < 0 || k > p - 2) return -1; st[p - 1] = st[p - 2 - k]; }
        else if (!strcmp(w, "roll")) {
            NEED(2); int j = (int)st[p - 1], k = (int)st[p - 2]; *sp -= 2; p -= 2;
            if (k <= 0 || k > p) continue;
            j = ((j % k) + k) % k;
            for (int r = 0; r < j; r++) { float t = st[p - 1]; for (int q = p - 1; q > p - k; q--) st[q] = st[q - 1]; st[p - k] = t; }
        }
        else if (!strcmp(w, "eq")) { NEED(2); st[p - 2] = st[p - 2] == st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "ne")) { NEED(2); st[p - 2] = st[p - 2] != st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "gt")) { NEED(2); st[p - 2] = st[p - 2] > st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "ge")) { NEED(2); st[p - 2] = st[p - 2] >= st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "lt")) { NEED(2); st[p - 2] = st[p - 2] < st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "le")) { NEED(2); st[p - 2] = st[p - 2] <= st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "and")) { NEED(2); st[p - 2] = (int)st[p - 2] & (int)st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "or")) { NEED(2); st[p - 2] = (int)st[p - 2] | (int)st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "xor")) { NEED(2); st[p - 2] = (int)st[p - 2] ^ (int)st[p - 1]; (*sp)--; }
        else if (!strcmp(w, "not")) { NEED(1); st[p - 1] = !st[p - 1]; }
        else if (!strcmp(w, "true")) { if (p < 64) st[(*sp)++] = 1; }
        else if (!strcmp(w, "false")) { if (p < 64) st[(*sp)++] = 0; }
        else if (!strcmp(w, "if") || !strcmp(w, "ifelse")) ;
        (void)bb;
#undef NEED
    }
    return 0;
}
static int fn_eval(struct pdoc *d, pobj *fn, const float *in, int nin, float *out, int depth) {
    fn = pdf_resolve(d, fn);
    if (!fn || depth > 6) return 0;
    if (fn->t == PO_ARR) {                          /* tableau de fonctions à une sortie */
        int n = 0;
        for (int k = 0; k < fn->n && n < 32; k++) { float o[32]; if (fn_eval(d, fn->u.a[k], in, nin, o, depth + 1)) out[n++] = o[0]; }
        return n;
    }
    pobj *dict = pdf_dict_of(d, fn);
    int type = pdf_int(d, dict, "FunctionType", -1);
    float dom[8], rng[64];
    int nd = getarr(d, dict, "Domain", dom, 8), nr = getarr(d, dict, "Range", rng, 64) / 2;
    float x[4];
    for (int k = 0; k < nin && k < 4; k++) x[k] = nd >= 2 * k + 2 ? clampf(in[k], dom[2 * k], dom[2 * k + 1]) : in[k];
    int no = 0;
    if (type == 2) {
        float c0[32], c1[32], n = pdf_fnum(d, dict, "N", 1);
        int a = getarr(d, dict, "C0", c0, 32), b = getarr(d, dict, "C1", c1, 32);
        if (!a) { c0[0] = 0; a = 1; }
        if (!b) { c1[0] = 1; b = 1; }
        float t = n == 1 ? x[0] : (float)lc_pow(x[0] < 0 ? 0 : x[0], n);
        no = MIN(a, b);
        for (int k = 0; k < no; k++) out[k] = c0[k] + t * (c1[k] - c0[k]);
    } else if (type == 3) {
        pobj *fs = pdf_get(d, dict, "Functions");
        float bounds[64], enc[128];
        int nb = getarr(d, dict, "Bounds", bounds, 64), ne = getarr(d, dict, "Encode", enc, 128);
        if (!fs || fs->t != PO_ARR || !fs->n) return 0;
        float lo = nd >= 2 ? dom[0] : 0, hi = nd >= 2 ? dom[1] : 1;
        int k = 0;
        while (k < nb && k < fs->n - 1 && x[0] >= bounds[k]) k++;
        float b0 = k ? bounds[k - 1] : lo, b1 = k < nb ? bounds[k] : hi;
        float e0 = ne > 2 * k + 1 ? enc[2 * k] : 0, e1 = ne > 2 * k + 1 ? enc[2 * k + 1] : 1;
        float t = b1 != b0 ? e0 + (x[0] - b0) * (e1 - e0) / (b1 - b0) : e0;
        no = fn_eval(d, fs->u.a[MIN(k, fs->n - 1)], &t, 1, out, depth + 1);
    } else if (type == 0 && fn->t == PO_STREAM) {
        float size[4], enc[8], dec[64];
        int ns = getarr(d, dict, "Size", size, 4), bps = pdf_int(d, dict, "BitsPerSample", 8);
        int ne = getarr(d, dict, "Encode", enc, 8), ndc = getarr(d, dict, "Decode", dec, 64);
        if (ns < 1 || nr < 1 || bps < 1 || bps > 32 || size[0] < 1) return 0;
        int len; u8 *b = pdf_stream(d, fn, &len, NULL);
        if (!b) return 0;
        float lo = nd >= 2 ? dom[0] : 0, hi = nd >= 2 ? dom[1] : 1;
        float e0 = ne >= 2 ? enc[0] : 0, e1 = ne >= 2 ? enc[1] : size[0] - 1;
        float e = hi != lo ? e0 + (x[0] - lo) * (e1 - e0) / (hi - lo) : e0;
        int i0 = (int)clampf(e, 0, size[0] - 1), stride = 1;
        int sz2 = ns >= 2 ? (int)size[1] : 1;
        if (nin >= 2 && ns >= 2) {
            float f0 = ne >= 4 ? enc[2] : 0, f1 = ne >= 4 ? enc[3] : size[1] - 1;
            float lo2 = nd >= 4 ? dom[2] : 0, hi2 = nd >= 4 ? dom[3] : 1;
            int j = (int)clampf(hi2 != lo2 ? f0 + (x[1] - lo2) * (f1 - f0) / (hi2 - lo2) : f0, 0, size[1] - 1);
            i0 += j * (int)size[0];
        }
        (void)sz2; (void)stride;
        u32 maxv = bps >= 32 ? 0xFFFFFFFF : (1u << bps) - 1;
        for (int k = 0; k < nr && k < 32; k++) {
            long bit = (long)(i0 * nr + k) * bps;
            u32 v = 0;
            for (int j = 0; j < bps; j++) { long bi = bit + j; if (bi / 8 >= len) break; v = v << 1 | (b[bi / 8] >> (7 - bi % 8) & 1); }
            float dl = ndc >= 2 * k + 2 ? dec[2 * k] : rng[2 * k], dh = ndc >= 2 * k + 2 ? dec[2 * k + 1] : rng[2 * k + 1];
            out[k] = dl + v * (dh - dl) / maxv;
        }
        no = MIN(nr, 32);
        kfree(b);
    } else if (type == 4 && fn->t == PO_STREAM) {
        int len; u8 *b = pdf_stream(d, fn, &len, NULL);
        if (!b) return 0;
        float st[64]; int sp = 0;
        for (int k = 0; k < nin && k < 4; k++) st[sp++] = x[k];
        int i = 0;
        while (i < len && b[i] != '{') i++;
        if (i < len) i++;
        int r = ps_run(b, len, &i, st, &sp, 0);
        kfree(b);
        if (r < 0) return 0;
        no = MIN(sp, 32);
        for (int k = 0; k < no; k++) out[k] = st[k];
    }
    for (int k = 0; k < no && k < nr; k++) out[k] = clampf(out[k], rng[2 * k], rng[2 * k + 1]);
    return no;
}

/* ---------- espaces de couleur ---------- */
static struct pcs *cs_parse(struct rctx *R, pobj *o, pobj *res, int depth) {
    struct pdoc *d = R->d;
    o = pdf_resolve(d, o);
    if (!o || depth > 6) return &cs_gray;
    if (o->t == PO_NAME) {
        const char *n = o->u.s;
        if (!strcmp(n, "DeviceGray") || !strcmp(n, "G") || !strcmp(n, "CalGray")) return &cs_gray;
        if (!strcmp(n, "DeviceRGB") || !strcmp(n, "RGB") || !strcmp(n, "CalRGB")) return &cs_rgb;
        if (!strcmp(n, "DeviceCMYK") || !strcmp(n, "CMYK")) return &cs_cmyk;
        if (!strcmp(n, "Pattern")) return &cs_pat;
        pobj *r = pdf_get(d, pdf_get(d, res, "ColorSpace"), n);
        return r ? cs_parse(R, r, res, depth + 1) : &cs_gray;
    }
    if (o->t != PO_ARR || !o->n) return &cs_gray;
    pobj *k = pdf_resolve(d, o->u.a[0]);
    if (!k || k->t != PO_NAME) return &cs_gray;
    const char *n = k->u.s;
    if (!strcmp(n, "CalGray")) return &cs_gray;
    if (!strcmp(n, "CalRGB")) return &cs_rgb;
    if (!strcmp(n, "Pattern")) return &cs_pat;
    struct pcs *c = ar_alloc(&R->keep, sizeof *c);
    if (!c) return &cs_gray;
    if (!strcmp(n, "ICCBased") && o->n >= 2) {
        pobj *s = pdf_resolve(d, o->u.a[1]);
        int nn = pdf_int(d, s, "N", 3);
        pobj *alt = pdf_get(d, s, "Alternate");
        if (alt) { struct pcs *a = cs_parse(R, alt, res, depth + 1); if (a->n == nn) return a; }
        return nn == 1 ? &cs_gray : nn == 4 ? &cs_cmyk : &cs_rgb;
    }
    if (!strcmp(n, "Lab")) {
        c->kind = CS_LAB; c->n = 3;
        pobj *dict = o->n >= 2 ? pdf_resolve(d, o->u.a[1]) : NULL;
        if (getarr(d, dict, "WhitePoint", c->wp, 3) < 3) { c->wp[0] = 0.9505f; c->wp[1] = 1; c->wp[2] = 1.089f; }
        return c;
    }
    if ((!strcmp(n, "Indexed") || !strcmp(n, "I")) && o->n >= 4) {
        c->kind = CS_IDX; c->n = 1;
        c->base = cs_parse(R, o->u.a[1], res, depth + 1);
        float hv; c->hival = pdf_num(pdf_resolve(d, o->u.a[2]), &hv) ? CLAMP((int)hv, 0, 255) : 255;
        pobj *l = pdf_resolve(d, o->u.a[3]);
        int need = (c->hival + 1) * MAX(1, c->base->n);
        c->lut = ar_alloc(&R->keep, need + 4);
        if (!c->lut) return &cs_gray;
        if (l && l->t == PO_STR) memcpy(c->lut, l->u.s, MIN(need, l->n));
        else if (l && l->t == PO_STREAM) { int len; u8 *b = pdf_stream(d, l, &len, NULL); if (b) { memcpy(c->lut, b, MIN(need, len)); kfree(b); } }
        return c;
    }
    if ((!strcmp(n, "Separation") || !strcmp(n, "DeviceN")) && o->n >= 4) {
        c->kind = CS_SEP;
        pobj *nm = pdf_resolve(d, o->u.a[1]);
        c->n = nm && nm->t == PO_ARR ? MAX(1, nm->n) : 1;
        if (pdf_is_name(nm, "None")) c->none = 1;
        if (pdf_is_name(nm, "All")) { c->base = &cs_gray; c->fn = NULL; return c; }
        c->base = cs_parse(R, o->u.a[2], res, depth + 1);
        c->fn = o->u.a[3];
        return c;
    }
    return &cs_gray;
}
static float lab_f(float t) { return t > 0.206893f ? t * t * t : (t - 16.0f / 116) / 7.787f; }
static float srgb(float v) { v = clampf(v, 0, 1); return v <= 0.0031308f ? v * 12.92f : 1.055f * (float)lc_pow(v, 1 / 2.4) - 0.055f; }
static void to_rgb(struct rctx *R, struct pcs *c, const float *v, float *rgb) {
    switch (c->kind) {
    case CS_GRAY: rgb[0] = rgb[1] = rgb[2] = clampf(v[0], 0, 1); return;
    case CS_RGB: for (int k = 0; k < 3; k++) rgb[k] = clampf(v[k], 0, 1); return;
    case CS_CMYK: {
        float cc = clampf(v[0], 0, 1), m = clampf(v[1], 0, 1), y = clampf(v[2], 0, 1), k = clampf(v[3], 0, 1);
        rgb[0] = (1 - cc) * (1 - k); rgb[1] = (1 - m) * (1 - k); rgb[2] = (1 - y) * (1 - k);
        return;
    }
    case CS_LAB: {
        float l = v[0], a = v[1], b = v[2];
        float fy = (l + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
        float X = c->wp[0] * lab_f(fx), Y = c->wp[1] * lab_f(fy), Z = c->wp[2] * lab_f(fz);
        rgb[0] = srgb(3.2406f * X - 1.5372f * Y - 0.4986f * Z);
        rgb[1] = srgb(-0.9689f * X + 1.8758f * Y + 0.0415f * Z);
        rgb[2] = srgb(0.0557f * X - 0.2040f * Y + 1.0570f * Z);
        return;
    }
    case CS_IDX: {
        int i = CLAMP((int)(v[0] + 0.5f), 0, c->hival), bn = c->base->n;
        float bv[4];
        for (int k = 0; k < bn && k < 4; k++) bv[k] = c->lut[i * bn + k] / 255.0f;
        if (c->base->kind == CS_LAB) { bv[0] *= 100; bv[1] = bv[1] * 255 - 128; bv[2] = bv[2] * 255 - 128; }
        to_rgb(R, c->base, bv, rgb);
        return;
    }
    case CS_SEP: {
        float o[32];
        int n = c->fn ? fn_eval(R->d, c->fn, v, c->n, o, 0) : 0;
        if (c->fn && n >= c->base->n) { to_rgb(R, c->base, o, rgb); return; }
        float t = 0; for (int k = 0; k < c->n; k++) t = MAX(t, v[k]);
        rgb[0] = rgb[1] = rgb[2] = 1 - clampf(t, 0, 1);
        return;
    }
    default: rgb[0] = rgb[1] = rgb[2] = 0.5f;
    }
}
static u32 pack(const float *rgb) { return 0xFF000000u | (u32)(clampf(rgb[0], 0, 1) * 255 + 0.5f) << 16 | (u32)(clampf(rgb[1], 0, 1) * 255 + 0.5f) << 8 | (u32)(clampf(rgb[2], 0, 1) * 255 + 0.5f); }

/* ---------- découpe ---------- */
static struct clip *clip_new(struct rctx *R, int x0, int y0, int x1, int y1, u8 *mask) {
    struct clip *c = kalloc_try(sizeof *c);
    if (!c) return NULL;
    c->x0 = MAX(0, x0); c->y0 = MAX(0, y0); c->x1 = MIN(R->w, x1); c->y1 = MIN(R->h, y1);
    c->refs = 1; c->mask = mask;
    return c;
}
static void clip_ref(struct clip *c) { if (c) c->refs++; }
static void clip_unref(struct clip *c) {
    if (!c || --c->refs > 0) return;
    if (c->mown) clip_unref(c->mown);
    else kfree(c->mask);
    kfree(c);
}

/* ---------- remplissage lissé (4 sous-lignes par pixel) ---------- */
struct edge { float x0, y0, x1, y1, dxdy; int dir; };
struct paint {                                      /* couleur unie, ou couleur calculée pour chaque pixel */
    u32 color; float alpha;
    void (*at)(void *ctx, int x, int y, u32 *c, float *a); void *ctx;
    const u8 *amask; int amw;                       /* (images : non utilisé ici) */
};
#define SS 4
static int edge_cmp_y(const void *a, const void *b) { float d = ((const struct edge *)a)->y0 - ((const struct edge *)b)->y0; return d < 0 ? -1 : d > 0; }
static void sort_edges(struct edge *e, int n) {     /* tri par insertion, puis fusion par blocs (simple et sûr) */
    for (int w = 1; w < n; w *= 2) ;
    /* tri en tas : O(n log n) sans mémoire en plus */
    for (int start = n / 2 - 1; start >= 0; start--) {
        int r = start;
        for (;;) { int c = 2 * r + 1; if (c >= n) break; if (c + 1 < n && edge_cmp_y(&e[c], &e[c + 1]) < 0) c++; if (edge_cmp_y(&e[r], &e[c]) >= 0) break; struct edge t = e[r]; e[r] = e[c]; e[c] = t; r = c; }
    }
    for (int end = n - 1; end > 0; end--) {
        struct edge t = e[0]; e[0] = e[end]; e[end] = t;
        int r = 0;
        for (;;) { int c = 2 * r + 1; if (c >= end) break; if (c + 1 < end && edge_cmp_y(&e[c], &e[c + 1]) < 0) c++; if (edge_cmp_y(&e[r], &e[c]) >= 0) break; struct edge t2 = e[r]; e[r] = e[c]; e[c] = t2; r = c; }
    }
}
static void acc_span(float *acc, float xa, float xb, int w) {
    if (xa < 0) xa = 0;
    if (xb > w) xb = w;
    if (xb <= xa) return;
    int ia = (int)xa, ib = (int)xb;
    const float k = 1.0f / SS;
    if (ia == ib) { acc[ia] += (xb - xa) * k; return; }
    acc[ia] += (ia + 1 - xa) * k;
    for (int i = ia + 1; i < ib; i++) acc[i] += k;
    if (ib < w) acc[ib] += (xb - ib) * k;
}
/* remplit les contours (coordonnées de l'appareil) ; outmask : écrit la couverture au lieu de peindre */
static void raster(struct rctx *R, const float *xs, const float *ys, const u8 *ops, int n, int eo, struct paint *pt, struct clip *cl, u8 *outmask) {
    if (n < 2 || n > 4000000) return;
    struct edge *e = kalloc_try((n + 64) * sizeof *e);
    if (!e) return;
    int ne = 0;
    float sx = 0, sy = 0, px = 0, py = 0;
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    for (int i = 0; i <= n; i++) {
        int op = i < n ? ops[i] : 0;
        float x = i < n ? xs[i] : sx, y = i < n ? ys[i] : sy;
        if (op == 0 || op == 2) {                   /* fermeture du contour précédent */
            if (i > 0 && (px != sx || py != sy) && ne < n + 63) {
                struct edge *g = &e[ne];
                if (py != sy) { g->dir = sy > py ? 1 : -1; if (sy > py) { g->x0 = px; g->y0 = py; g->x1 = sx; g->y1 = sy; } else { g->x0 = sx; g->y0 = sy; g->x1 = px; g->y1 = py; } ne++; }
            }
            if (op == 2) { px = sx; py = sy; continue; }
            sx = px = x; sy = py = y;
        } else {
            if (py != y && ne < n + 63) {
                struct edge *g = &e[ne];
                g->dir = y > py ? 1 : -1;
                if (y > py) { g->x0 = px; g->y0 = py; g->x1 = x; g->y1 = y; } else { g->x0 = x; g->y0 = y; g->x1 = px; g->y1 = py; }
                ne++;
            }
            px = x; py = y;
        }
        if (i < n) { bx0 = MIN(bx0, x); bx1 = MAX(bx1, x); by0 = MIN(by0, y); by1 = MAX(by1, y); }
    }
    int cx0 = cl ? cl->x0 : 0, cy0 = cl ? cl->y0 : 0, cx1 = cl ? cl->x1 : R->w, cy1 = cl ? cl->y1 : R->h;
    int x0 = MAX(cx0, (int)lc_floor(bx0)), x1 = MIN(cx1, (int)lc_ceil(bx1) + 1);
    int y0 = MAX(cy0, (int)lc_floor(by0)), y1 = MIN(cy1, (int)lc_ceil(by1) + 1);
    if (!ne || x0 >= x1 || y0 >= y1) { kfree(e); return; }
    for (int k = 0; k < ne; k++) e[k].dxdy = (e[k].x1 - e[k].x0) / (e[k].y1 - e[k].y0);
    sort_edges(e, ne);
    int *act = kalloc_try(ne * sizeof(int) + 4);
    struct { float x; int d; } *cr = kalloc_try(ne * sizeof *cr + 8);
    float *acc = R->acc;
    if (!act || !cr) { kfree(act); kfree(cr); kfree(e); return; }
    int na = 0, next = 0;
    for (int y = y0; y < y1; y++) {
        for (int s = 0; s < SS; s++) {
            float fy = y + (s + 0.5f) / SS;
            while (next < ne && e[next].y0 <= fy) act[na++] = next++;
            int nc = 0;
            for (int k = 0; k < na;) {
                struct edge *g = &e[act[k]];
                if (g->y1 <= fy) { act[k] = act[--na]; continue; }
                if (g->y0 <= fy) { cr[nc].x = g->x0 + (fy - g->y0) * g->dxdy; cr[nc].d = g->dir; nc++; }
                k++;
            }
            for (int gap = nc > 32 ? nc / 3 : 1; gap >= 1; gap = gap > 1 && gap < 4 ? 1 : gap / 3)   /* tri de Shell */
                for (int i = gap; i < nc; i++) {
                    float x = cr[i].x; int dd = cr[i].d, j = i - gap;
                    while (j >= 0 && cr[j].x > x) { cr[j + gap] = cr[j]; j -= gap; }
                    cr[j + gap].x = x; cr[j + gap].d = dd;
                    if (gap == 1 && i == nc - 1) break;
                }
            int wind = 0; float xa = 0;
            for (int i = 0; i < nc; i++) {
                int was = eo ? (wind & 1) : wind != 0;
                wind += eo ? 1 : cr[i].d;
                int is = eo ? (wind & 1) : wind != 0;
                if (!was && is) xa = cr[i].x;
                else if (was && !is) acc_span(acc, MAX(xa, (float)x0), MIN(cr[i].x, (float)x1), R->w);
            }
        }
        u32 *row = R->px + y * R->w;
        const u8 *mrow = cl && cl->mask ? cl->mask + y * R->w : NULL;
        for (int x = x0; x < x1; x++) {
            float c = acc[x];
            acc[x] = 0;
            if (c <= 0.002f) { if (outmask) outmask[y * R->w + x] = 0; continue; }
            if (c > 1) c = 1;
            if (mrow) c = c * mrow[x] / 255;
            if (outmask) { outmask[y * R->w + x] = (u8)(c * 255 + 0.5f); continue; }
            u32 col = pt->color; float a = pt->alpha;
            if (pt->at) pt->at(pt->ctx, x, y, &col, &a);
            a *= c;
            if (a <= 0.002f) continue;
            u32 dst = row[x];
            if (a >= 0.998f) { row[x] = col; continue; }
            int ia = (int)(a * 256);
            u32 rb = ((dst & 0xFF00FF) * (256 - ia) + (col & 0xFF00FF) * ia) >> 8 & 0xFF00FF;
            u32 g = ((dst & 0xFF00) * (256 - ia) + (col & 0xFF00) * ia) >> 8 & 0xFF00;
            row[x] = 0xFF000000u | rb | g;
        }
    }
    kfree(act); kfree(cr); kfree(e);
}

/* ---------- tracé courant ---------- */
static void p_add(struct rctx *R, float x, float y, int op) {
    if (R->pn >= R->pcap) {
        int nc = R->pcap ? R->pcap * 2 : 1024;
        if (nc > (4 << 20)) return;
        float *nx = kalloc_try(nc * 4), *ny = kalloc_try(nc * 4); u8 *no = kalloc_try(nc);
        if (!nx || !ny || !no) { kfree(nx); kfree(ny); kfree(no); return; }
        if (R->pn) { memcpy(nx, R->px_, R->pn * 4); memcpy(ny, R->py_, R->pn * 4); memcpy(no, R->pop, R->pn); }
        kfree(R->px_); kfree(R->py_); kfree(R->pop);
        R->px_ = nx; R->py_ = ny; R->pop = no; R->pcap = nc;
    }
    R->px_[R->pn] = x; R->py_[R->pn] = y; R->pop[R->pn] = op; R->pn++;
}
static void p_cubic(struct rctx *R, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) {
    float l = lc_fabs(x1 - x0) + lc_fabs(y1 - y0) + lc_fabs(x2 - x1) + lc_fabs(y2 - y1) + lc_fabs(x3 - x2) + lc_fabs(y3 - y2);
    int n = l < 1 ? 1 : MIN(64, (int)(lc_sqrt(l) * 1.4f) + 1);
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, u = 1 - t;
        float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, dd = t * t * t;
        p_add(R, a * x0 + b * x1 + c * x2 + dd * x3, a * y0 + b * y1 + c * y2 + dd * y3, 1);
    }
}
static struct gs *G(struct rctx *R) { return &R->gs[R->gsp]; }
static void dev(struct rctx *R, float x, float y, float *ox, float *oy) { mapp(G(R)->ctm, x, y, ox, oy); }

/* contour épais : quadrilatère par segment, disques aux jonctions et aux bouts arrondis */
struct sbuf { float *x, *y; u8 *op; int n, cap; };
static void sb_add(struct sbuf *b, float x, float y, int op) {
    if (b->n >= b->cap) {
        int nc = b->cap ? b->cap * 2 : 1024;
        if (nc > (8 << 20)) return;
        float *nx = kalloc_try(nc * 4), *ny = kalloc_try(nc * 4); u8 *no = kalloc_try(nc);
        if (!nx || !ny || !no) { kfree(nx); kfree(ny); kfree(no); return; }
        if (b->n) { memcpy(nx, b->x, b->n * 4); memcpy(ny, b->y, b->n * 4); memcpy(no, b->op, b->n); }
        kfree(b->x); kfree(b->y); kfree(b->op);
        b->x = nx; b->y = ny; b->op = no; b->cap = nc;
    }
    b->x[b->n] = x; b->y[b->n] = y; b->op[b->n] = op; b->n++;
}
static void sb_disc(struct sbuf *b, float cx, float cy, float r) {
    int n = r < 2 ? 8 : r < 8 ? 12 : 20;
    for (int i = 0; i < n; i++) {
        float a = -6.2831853f * i / n;              /* même sens que les quadrilatères */
        sb_add(b, cx + r * (float)lc_cos(a), cy + r * (float)lc_sin(a), i ? 1 : 0);
    }
}
static void sb_seg(struct sbuf *b, float x0, float y0, float x1, float y1, float hw, int cap) {
    float dx = x1 - x0, dy = y1 - y0, l = lc_sqrt(dx * dx + dy * dy);
    if (l < 1e-4f) { if (cap == 1) sb_disc(b, x0, y0, hw); return; }
    float nx = -dy / l * hw, ny = dx / l * hw;
    if (cap == 2) { float ex = dx / l * hw, ey = dy / l * hw; x0 -= ex; y0 -= ey; x1 += ex; y1 += ey; }
    sb_add(b, x0 + nx, y0 + ny, 0); sb_add(b, x1 + nx, y1 + ny, 1); sb_add(b, x1 - nx, y1 - ny, 1); sb_add(b, x0 - nx, y0 - ny, 1);
}
static void stroke_path(struct rctx *R, struct paint *pt) {
    struct gs *g = G(R);
    float hw = g->lw * mscale(g->ctm) / 2;
    if (hw < 0.35f) hw = 0.35f;                      /* traits très fins : un pixel environ */
    struct sbuf b = { 0 };
    float dashlen = 0;
    for (int k = 0; k < g->ndash; k++) dashlen += g->dash[k];
    float dscale = mscale(g->ctm);
    int i = 0;
    while (i < R->pn) {
        int s = i, e = i + 1;
        while (e < R->pn && R->pop[e] == 1) e++;
        int closed = e < R->pn && R->pop[e] == 2;
        int np = e - s;
        float sx = R->px_[s], sy = R->py_[s];
        if (np == 1 && g->cap == 1) sb_disc(&b, sx, sy, hw);
        int segs = np - 1 + (closed ? 1 : 0);
        float dpos = 0; int didx = 0, on = 1;
        if (g->ndash && dashlen > 0) {               /* phase */
            float ph = g->dphase * dscale; float dl = dashlen * dscale;
            if (dl > 0) { while (ph >= dl) ph -= dl; while (ph > 0) { float seg = g->dash[didx] * dscale; if (ph < seg) { dpos = ph; break; } ph -= seg; didx = (didx + 1) % g->ndash; on = !on; } }
        }
        for (int k = 0; k < segs; k++) {
            int a = s + k, bb = k + 1 < np ? s + k + 1 : s;
            float x0 = R->px_[a], y0 = R->py_[a], x1 = R->px_[bb], y1 = R->py_[bb];
            if (g->ndash && dashlen > 0 && dashlen * dscale > 0.5f) {
                float dx = x1 - x0, dy = y1 - y0, l = lc_sqrt(dx * dx + dy * dy), t = 0;
                int guard = 0;
                while (t < l && guard++ < 10000) {
                    float seg = g->dash[didx] * dscale - dpos, step = MIN(seg, l - t);
                    if (on && step > 0) sb_seg(&b, x0 + dx * t / l, y0 + dy * t / l, x0 + dx * (t + step) / l, y0 + dy * (t + step) / l, hw, g->cap);
                    t += step; dpos += step;
                    if (dpos >= g->dash[didx] * dscale - 1e-4f) { dpos = 0; didx = (didx + 1) % g->ndash; on = !on; }
                }
            } else {
                int cap = (k == 0 && !closed) || (k == segs - 1 && !closed) ? g->cap : 0;
                sb_seg(&b, x0, y0, x1, y1, hw, cap == 2 ? 2 : 0);
                if (hw > 1.2f && (k > 0 || closed)) sb_disc(&b, x0, y0, hw);
                if (cap == 1) { if (k == 0) sb_disc(&b, x0, y0, hw); if (k == segs - 1) sb_disc(&b, x1, y1, hw); }
            }
        }
        i = e + (closed ? 1 : 0);
    }
    if (b.n) raster(R, b.x, b.y, b.op, b.n, 0, pt, g->clip, NULL);
    kfree(b.x); kfree(b.y); kfree(b.op);
}

/* ---------- dégradés ---------- */
struct shade { struct rctx *R; int type; float coords[6], t0, t1; int ext0, ext1; mat inv; u32 lut[256]; float alpha; int ok; };
static void shade_at(void *ctx, int x, int y, u32 *c, float *a) {
    struct shade *s = ctx;
    float u, v; mapp(s->inv, x + 0.5f, y + 0.5f, &u, &v);
    float t;
    if (s->type == 2) {
        float dx = s->coords[2] - s->coords[0], dy = s->coords[3] - s->coords[1], l2 = dx * dx + dy * dy;
        t = l2 > 0 ? ((u - s->coords[0]) * dx + (v - s->coords[1]) * dy) / l2 : 0;
    } else {
        float x0 = s->coords[0], y0 = s->coords[1], r0 = s->coords[2], x1 = s->coords[3], y1 = s->coords[4], r1 = s->coords[5];
        float cdx = x1 - x0, cdy = y1 - y0, dr = r1 - r0, pdx = u - x0, pdy = v - y0;
        float A = cdx * cdx + cdy * cdy - dr * dr, B = pdx * cdx + pdy * cdy + r0 * dr, C = pdx * pdx + pdy * pdy - r0 * r0;
        if (lc_fabs(A) < 1e-6f) { if (B == 0) { *a = 0; return; } t = C / (2 * B); }
        else {
            float disc = B * B - A * C;
            if (disc < 0) { *a = 0; return; }
            float sq = lc_sqrt(disc), ta = (B + sq) / A, tb = (B - sq) / A;
            t = ta;
            if (r0 + ta * dr < 0) t = tb;
            if (r0 + t * dr < 0) { *a = 0; return; }
        }
    }
    if (t < 0) { if (!s->ext0) { *a = 0; return; } t = 0; }
    if (t > 1) { if (!s->ext1) { *a = 0; return; } t = 1; }
    *c = s->lut[(int)(t * 255 + 0.5f)];
    *a = s->alpha;
}
static int shade_setup(struct rctx *R, pobj *sh, mat m, float alpha, struct shade *s, pobj *res) {
    struct pdoc *d = R->d;
    memset(s, 0, sizeof *s);
    s->R = R; s->alpha = alpha;
    pobj *dict = pdf_dict_of(d, sh);
    s->type = pdf_int(d, dict, "ShadingType", 0);
    struct pcs *cs = cs_parse(R, pdf_get(d, dict, "ColorSpace"), res, 0);
    pobj *fn = pdf_get(d, dict, "Function");
    if (s->type != 2 && s->type != 3) {             /* autres dégradés : couleur moyenne ou fond */
        float bg[32], rgb[3];
        int nb = getarr(d, dict, "Background", bg, 32);
        if (nb < cs->n) {
            float mid = 0.5f, o[32]; int n = fn ? fn_eval(d, fn, &mid, 1, o, 0) : 0;
            if (n >= cs->n) { to_rgb(R, cs, o, rgb); for (int k = 0; k < 256; k++) s->lut[k] = pack(rgb); s->type = 2; s->ext0 = s->ext1 = 1; s->ok = 1; return 1; }
            return 0;
        }
        to_rgb(R, cs, bg, rgb);
        for (int k = 0; k < 256; k++) s->lut[k] = pack(rgb);
        s->type = 2; s->ext0 = s->ext1 = 1; s->ok = 1;
        return 1;
    }
    if (getarr(d, dict, "Coords", s->coords, 6) < (s->type == 2 ? 4 : 6) || !fn) return 0;
    float dom[2] = { 0, 1 }; getarr(d, dict, "Domain", dom, 2);
    pobj *ext = pdf_get(d, dict, "Extend");
    if (ext && ext->t == PO_ARR && ext->n == 2) {
        pobj *a = pdf_resolve(d, ext->u.a[0]), *b = pdf_resolve(d, ext->u.a[1]);
        s->ext0 = a && a->t == PO_BOOL && a->u.i; s->ext1 = b && b->t == PO_BOOL && b->u.i;
    }
    for (int k = 0; k < 256; k++) {
        float t = dom[0] + (dom[1] - dom[0]) * k / 255, o[32], rgb[3];
        int n = fn_eval(d, fn, &t, 1, o, 0);
        if (n < cs->n) for (int j = n; j < 32; j++) o[j] = 0;
        to_rgb(R, cs, o, rgb);
        s->lut[k] = pack(rgb);
    }
    if (!minv(m, &s->inv)) return 0;
    s->ok = 1;
    return 1;
}

/* ---------- peinture ---------- */
static int setup_paint(struct rctx *R, int stroke, struct paint *pt, struct shade *sh, pobj *res) {
    struct gs *g = G(R);
    memset(pt, 0, sizeof *pt);
    pt->alpha = stroke ? g->sa : g->fa;
    struct pcs *cs = stroke ? g->scs : g->fcs;
    if (cs->kind == CS_PAT) {
        pobj *pat = stroke ? g->spat : g->fpat;
        if (!pat) return 0;
        int ptype = pdf_int(R->d, pat, "PatternType", 1);
        if (ptype == 2) {
            float mm[6] = { 1, 0, 0, 1, 0, 0 };
            getarr(R->d, pat, "Matrix", mm, 6);
            mat m = { mm[0], mm[1], mm[2], mm[3], mm[4], mm[5] };
            if (!shade_setup(R, pdf_get(R->d, pat, "Shading"), mmul(m, R->base), pt->alpha, sh, res)) return 0;
            pt->at = shade_at; pt->ctx = sh;
            return 1;
        }
        /* motif répété : gris moyen (ou la couleur donnée pour un motif sans couleur) */
        float rgb[3] = { 0.75f, 0.75f, 0.75f };
        if (pdf_int(R->d, pat, "PaintType", 1) == 2) memcpy(rgb, stroke ? g->stroke : g->fill, sizeof rgb);
        pt->color = pack(rgb);
        return 1;
    }
    if (cs->kind == CS_SEP && cs->none) return 0;
    pt->color = pack(stroke ? g->stroke : g->fill);
    return 1;
}
static void do_fill(struct rctx *R, int eo, pobj *res) {
    if (!R->pixels || !R->pn) return;
    struct paint pt; struct shade sh;
    if (setup_paint(R, 0, &pt, &sh, res)) raster(R, R->px_, R->py_, R->pop, R->pn, eo, &pt, G(R)->clip, NULL);
}
static void do_stroke(struct rctx *R, pobj *res) {
    if (!R->pixels || !R->pn) return;
    struct paint pt; struct shade sh;
    if (setup_paint(R, 1, &pt, &sh, res)) stroke_path(R, &pt);
}
/* W / W* : nouvelle découpe = découpe actuelle ∩ tracé */
static void do_clip(struct rctx *R, int eo) {
    struct gs *g = G(R);
    if (!R->pn || !R->pixels) return;
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    for (int i = 0; i < R->pn; i++) { bx0 = MIN(bx0, R->px_[i]); bx1 = MAX(bx1, R->px_[i]); by0 = MIN(by0, R->py_[i]); by1 = MAX(by1, R->py_[i]); }
    /* rectangle droit : pas de masque */
    int rect = 0;
    if (R->pn >= 4 && R->pn <= 6) {
        rect = 1;
        for (int i = 0; i < R->pn && rect; i++) {
            float x = R->px_[i], y = R->py_[i];
            if (!((lc_fabs(x - bx0) < 0.01f || lc_fabs(x - bx1) < 0.01f) && (lc_fabs(y - by0) < 0.01f || lc_fabs(y - by1) < 0.01f))) rect = 0;
        }
        if (rect && (R->pop[0] != 0 || R->pop[1] != 1 || R->pop[2] != 1 || R->pop[3] != 1)) rect = 0;
    }
    struct clip *old = g->clip, *c;
    if (rect) {
        int x0 = (int)lc_floor(bx0 + 0.5f), y0 = (int)lc_floor(by0 + 0.5f), x1 = (int)lc_floor(bx1 + 0.5f), y1 = (int)lc_floor(by1 + 0.5f);
        if (x1 == x0) x1++;
        if (y1 == y0) y1++;
        c = clip_new(R, MAX(x0, old ? old->x0 : 0), MAX(y0, old ? old->y0 : 0), MIN(x1, old ? old->x1 : R->w), MIN(y1, old ? old->y1 : R->h), NULL);
        if (!c) return;
        if (old && old->mask) { c->mask = old->mask; c->mown = old->mown ? old->mown : old; clip_ref(c->mown); }
    } else {
        u8 *m = kalloc_try(R->w * R->h);
        if (!m) return;
        c = clip_new(R, MAX((int)lc_floor(bx0), old ? old->x0 : 0), MAX((int)lc_floor(by0), old ? old->y0 : 0),
                     MIN((int)lc_ceil(bx1) + 1, old ? old->x1 : R->w), MIN((int)lc_ceil(by1) + 1, old ? old->y1 : R->h), m);
        if (!c) { kfree(m); return; }
        if (c->x0 < c->x1 && c->y0 < c->y1) raster(R, R->px_, R->py_, R->pop, R->pn, eo, NULL, old, m);
    }
    if (c->x1 < c->x0) c->x1 = c->x0;
    if (c->y1 < c->y0) c->y1 = c->y0;
    clip_unref(old);
    g->clip = c;
}

/* ---------- images ---------- */
struct pimg { int w, h; u32 *px; int stencil; };   /* px : 0xAARRGGBB */
static int img_bits(const u8 *b, int len, long bit, int bpc) {
    if (bpc == 8) return bit / 8 < len ? b[bit / 8] : 0;
    if (bpc == 16) return bit / 8 + 1 < len ? b[bit / 8] : 0;
    long byte = bit / 8;
    if (byte >= len) return 0;
    return b[byte] >> (8 - bpc - bit % 8) & ((1 << bpc) - 1);
}
static int load_image(struct rctx *R, pobj *dict, const u8 *data, int dlen, int dct, pobj *res, struct pimg *im, int depth) {
    struct pdoc *d = R->d;
    memset(im, 0, sizeof *im);
    int w = pdf_int(d, dict, "Width", pdf_int(d, dict, "W", 0)), h = pdf_int(d, dict, "Height", pdf_int(d, dict, "H", 0));
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || (long)w * h > 40000000) return 0;
    pobj *imo = pdf_get(d, dict, "ImageMask"); if (!imo) imo = pdf_get(d, dict, "IM");
    int stencil = imo && imo->t == PO_BOOL && imo->u.i;
    int bpc = stencil ? 1 : pdf_int(d, dict, "BitsPerComponent", pdf_int(d, dict, "BPC", 8));
    pobj *cso = pdf_get(d, dict, "ColorSpace"); if (!cso) cso = pdf_get(d, dict, "CS");
    struct pcs *cs = stencil ? &cs_gray : cs_parse(R, cso, res, 0);
    float dec[64]; int nd = getarr(d, dict, "Decode", dec, 64); if (!nd) nd = getarr(d, dict, "D", dec, 64);
    im->px = kalloc_try(w * h * 4);
    if (!im->px) return 0;
    im->w = w; im->h = h; im->stencil = stencil;
    if (dct) {
        int iw, ih, comp;
        u8 *p = stbi_load_from_memory(data, dlen, &iw, &ih, &comp, 3);
        if (!p) { kfree(im->px); im->px = NULL; return 0; }
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int sx = x * iw / w, sy = y * ih / h;
            const u8 *q = p + (sy * iw + sx) * 3;
            im->px[y * w + x] = 0xFF000000u | q[0] << 16 | q[1] << 8 | q[2];
        }
        stbi_image_free(p);
    } else {
        int nc = cs->n ? cs->n : 1;
        if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16) { kfree(im->px); im->px = NULL; return 0; }
        long rowbits = ((long)w * nc * bpc + 7) / 8 * 8;
        int maxv = (1 << MIN(bpc, 8)) - 1;
        if (bpc == 16) maxv = 255;
        float lut_rgb[3];
        int gray8 = cs->kind == CS_GRAY && bpc == 8 && !nd;
        int rgb8 = cs->kind == CS_RGB && bpc == 8 && !nd;
        for (int y = 0; y < h; y++) {
            long base = rowbits * y;
            for (int x = 0; x < w; x++) {
                long bit = base + (long)x * nc * bpc;
                if (stencil) {
                    int v = img_bits(data, dlen, bit, 1);
                    if (nd >= 2 && dec[0] > dec[1]) v = !v;
                    im->px[y * w + x] = v ? 0 : 0xFF000000u;
                    continue;
                }
                if (gray8) { int v = bit / 8 < dlen ? data[bit / 8] : 0; im->px[y * w + x] = 0xFF000000u | v << 16 | v << 8 | v; continue; }
                if (rgb8) { long o = bit / 8; im->px[y * w + x] = o + 2 < dlen ? 0xFF000000u | data[o] << 16 | data[o + 1] << 8 | data[o + 2] : 0xFF000000u; continue; }
                float v[32];
                for (int k = 0; k < nc && k < 32; k++) {
                    int s = img_bits(data, dlen, bit + k * bpc, bpc);
                    if (cs->kind == CS_IDX) v[k] = nd >= 2 ? dec[0] + s * (dec[1] - dec[0]) / maxv : s;
                    else {
                        float dl = nd >= 2 * k + 2 ? dec[2 * k] : 0, dh = nd >= 2 * k + 2 ? dec[2 * k + 1] : 1;
                        if (cs->kind == CS_LAB && nd < 2 * k + 2) { dl = k ? -128 : 0; dh = k ? 127 : 100; }
                        v[k] = dl + s * (dh - dl) / maxv;
                    }
                }
                to_rgb(R, cs, v, lut_rgb);
                im->px[y * w + x] = pack(lut_rgb);
            }
        }
    }
    /* masque doux (transparence) */
    pobj *sm = pdf_get(d, dict, "SMask");
    if (!sm) { pobj *mk = pdf_get(d, dict, "Mask"); if (mk && mk->t == PO_STREAM) sm = mk; }
    if (sm && sm->t == PO_STREAM && depth < 2) {
        int ml, mdct;
        u8 *md = pdf_stream(d, sm, &ml, &mdct);
        if (md) {
            struct pimg m;
            if (load_image(R, sm->u.st.dict, md, ml, mdct, res, &m, depth + 1)) {
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                    u32 mp = m.px[(y * m.h / h) * m.w + x * m.w / w];
                    int a = m.stencil ? (mp >> 24) : (mp & 255);
                    if (m.stencil) a = 255 - a;
                    im->px[y * w + x] = (im->px[y * w + x] & 0xFFFFFF) | (u32)(a * (im->px[y * w + x] >> 24) / 255) << 24;
                }
                kfree(m.px);
            }
            kfree(md);
        }
    }
    return 1;
}
static void draw_image(struct rctx *R, struct pimg *im) {
    struct gs *g = G(R);
    mat m = g->ctm, inv;
    if (!minv(m, &inv)) return;
    float xs[4], ys[4];
    mapp(m, 0, 0, &xs[0], &ys[0]); mapp(m, 1, 0, &xs[1], &ys[1]); mapp(m, 1, 1, &xs[2], &ys[2]); mapp(m, 0, 1, &xs[3], &ys[3]);
    float bx0 = MIN(MIN(xs[0], xs[1]), MIN(xs[2], xs[3])), bx1 = MAX(MAX(xs[0], xs[1]), MAX(xs[2], xs[3]));
    float by0 = MIN(MIN(ys[0], ys[1]), MIN(ys[2], ys[3])), by1 = MAX(MAX(ys[0], ys[1]), MAX(ys[2], ys[3]));
    struct clip *cl = g->clip;
    int x0 = MAX((int)lc_floor(bx0), cl ? cl->x0 : 0), x1 = MIN((int)lc_ceil(bx1), cl ? cl->x1 : R->w);
    int y0 = MAX((int)lc_floor(by0), cl ? cl->y0 : 0), y1 = MIN((int)lc_ceil(by1), cl ? cl->y1 : R->h);
    if (x0 >= x1 || y0 >= y1) return;
    /* image beaucoup plus grande qu'à l'écran : réduite d'abord (moyenne) */
    float dw = lc_sqrt((xs[1] - xs[0]) * (xs[1] - xs[0]) + (ys[1] - ys[0]) * (ys[1] - ys[0]));
    float dh = lc_sqrt((xs[3] - xs[0]) * (xs[3] - xs[0]) + (ys[3] - ys[0]) * (ys[3] - ys[0]));
    int f = 1;
    while (im->w / (f * 2) >= dw * 1.5f && im->h / (f * 2) >= dh * 1.5f && f < 64) f *= 2;
    u32 *src = im->px; int sw = im->w, sh = im->h;
    if (f > 1) {
        int nw = MAX(1, im->w / f), nh = MAX(1, im->h / f);
        u32 *s2 = kalloc_try(nw * nh * 4);
        if (s2) {
            for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) {
                u32 a = 0, r = 0, gg = 0, b = 0;
                for (int j = 0; j < f; j++) for (int i = 0; i < f; i++) {
                    u32 p = im->px[(y * f + j) * im->w + x * f + i];
                    u32 pa = p >> 24;
                    a += pa; r += (p >> 16 & 255) * pa; gg += (p >> 8 & 255) * pa; b += (p & 255) * pa;
                }
                u32 n2 = f * f;
                s2[y * nw + x] = a ? (a / n2) << 24 | (r / a) << 16 | (gg / a) << 8 | (b / a) : 0;
            }
            src = s2; sw = nw; sh = nh;
        }
    }
    int bil = dw > sw * 1.5f && dh > sh * 1.5f;
    u32 fillc = pack(g->fill);
    float alpha = g->fa;
    for (int y = y0; y < y1; y++) {
        u32 *row = R->px + y * R->w;
        const u8 *mrow = cl && cl->mask ? cl->mask + y * R->w : NULL;
        for (int x = x0; x < x1; x++) {
            float u, v; mapp(inv, x + 0.5f, y + 0.5f, &u, &v);
            if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
            float fx = u * sw, fy = (1 - v) * sh;
            u32 p;
            if (bil) {
                fx -= 0.5f; fy -= 0.5f;
                int ix = (int)lc_floor(fx), iy = (int)lc_floor(fy);
                float tx = fx - ix, ty = fy - iy;
                int ax = CLAMP(ix, 0, sw - 1), bx = CLAMP(ix + 1, 0, sw - 1), ay = CLAMP(iy, 0, sh - 1), by = CLAMP(iy + 1, 0, sh - 1);
                u32 q[4] = { src[ay * sw + ax], src[ay * sw + bx], src[by * sw + ax], src[by * sw + bx] };
                float wq[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
                float ch[4] = { 0, 0, 0, 0 };
                for (int k = 0; k < 4; k++) for (int c = 0; c < 4; c++) ch[c] += wq[k] * (q[k] >> (24 - 8 * c) & 255);
                p = (u32)ch[0] << 24 | (u32)ch[1] << 16 | (u32)ch[2] << 8 | (u32)ch[3];
            } else p = src[CLAMP((int)fy, 0, sh - 1) * sw + CLAMP((int)fx, 0, sw - 1)];
            float a = (p >> 24) / 255.0f * alpha;
            if (im->stencil) p = fillc;
            if (mrow) a = a * mrow[x] / 255;
            if (a <= 0.004f) continue;
            if (a >= 0.996f) { row[x] = 0xFF000000u | p; continue; }
            int ia = (int)(a * 256);
            u32 dst = row[x];
            u32 rb = ((dst & 0xFF00FF) * (256 - ia) + (p & 0xFF00FF) * ia) >> 8 & 0xFF00FF;
            u32 gg = ((dst & 0xFF00) * (256 - ia) + (p & 0xFF00) * ia) >> 8 & 0xFF00;
            row[x] = 0xFF000000u | rb | gg;
        }
    }
    if (src != im->px) kfree(src);
}

/* ---------- texte ---------- */
static void run(struct rctx *R, const u8 *s, int n, pobj *res);
static void put_char_text(struct rctx *R, int uni, float x, float y, float size, float adv) {
    if (!R->text) return;
    if (R->tsep) {
        if (lc_fabs(y - R->lasty) > size * 0.6f) text_add(R, "\n", 1);
        else if (x - R->lastx > size * 0.25f || x < R->lastx - size * 2) text_add(R, " ", 1);
    }
    R->tsep = 1;
    R->lastx = x + adv; R->lasty = y; R->lastsize = size;
    if (!uni) return;
    char c;
    switch (uni) {
    case 0xFB01: text_add(R, "fi", 2); return;
    case 0xFB02: text_add(R, "fl", 2); return;
    case 0xFB00: text_add(R, "ff", 2); return;
    case 0xFB03: text_add(R, "ffi", 3); return;
    case 0xFB04: text_add(R, "ffl", 3); return;
    case 0x2026: text_add(R, "...", 3); return;
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: c = '\''; break;
    case 0x201C: case 0x201D: case 0x201E: c = '"'; break;
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: c = '-'; break;
    case 0x2022: case 0x25CF: c = '*'; break;
    case 0x20AC: c = (char)0x80; break;
    case 0xA0: c = ' '; break;
    default: c = uni < 256 && uni >= 32 ? (char)uni : uni == 9 ? ' ' : '?';
    }
    if (uni == 32 && R->out->tlen && R->out->text[R->out->tlen - 1] == ' ') return;
    text_add(R, &c, 1);
}
static void show_text(struct rctx *R, pobj *str, pobj *res) {
    struct gs *g = G(R);
    struct pfont *f = g->font;
    if (!f || !str || str->t != PO_STR) return;
    const u8 *s = (const u8 *)str->u.s; int n = str->n;
    for (int i = 0; i < n;) {
        int code, used = pdf_font_next(f, s + i, n - i, &code);
        if (used <= 0) break;
        int single = used == 1 && s[i] == 32;
        i += used;
        mat tsm = { g->fsize * g->th / 100, 0, 0, g->fsize, 0, g->rise };
        mat trm = mmul(mmul(tsm, R->tm), g->ctm);
        float w = pdf_font_width(f, code);
        float adv;
        if (f->kind == PF_T3) adv = w * f->fm[0];
        else adv = w / 1000;
        float ox, oy; mapp(trm, 0, 0, &ox, &oy);
        float size = mscale(trm);
        float tx = (adv * g->fsize + g->tc + (single ? g->tw : 0)) * g->th / 100;
        float ax, ay; mapp(mmul(R->tm, g->ctm), tx, 0, &ax, &ay);
        float bx, by; mapp(mmul(R->tm, g->ctm), 0, 0, &bx, &by);
        put_char_text(R, pdf_font_unicode(f, code), ox, oy, size, lc_sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by)));
        int visible = g->tmode != 3 && g->tmode != 7 && R->pixels && size > 0.3f;
        if (visible && f->kind == PF_T3) {
            const char **names = f->t1;
            const char *nm = names && code >= 0 && code < 256 ? names[code] : NULL;
            pobj *proc = nm ? pdf_get(R->d, f->procs, nm) : NULL;
            if (proc && proc->t == PO_STREAM && R->depth < 6 && R->gsp < 30) {
                int len; u8 *b = pdf_stream(R->d, proc, &len, NULL);
                if (b) {
                    R->gsp++; R->gs[R->gsp] = R->gs[R->gsp - 1]; clip_ref(G(R)->clip);
                    mat fm = { f->fm[0], f->fm[1], f->fm[2], f->fm[3], f->fm[4], f->fm[5] };
                    mat stm = R->tm, slm = R->tlm; int sin = R->in_text, spn = R->pn;
                    G(R)->ctm = mmul(fm, trm);
                    R->in_text = 0; R->pn = 0;
                    R->depth++;
                    run(R, b, len, f->res3 ? f->res3 : res);
                    R->depth--;
                    R->tm = stm; R->tlm = slm; R->in_text = sin; R->pn = spn;
                    clip_unref(G(R)->clip); R->gsp--;
                    kfree(b);
                }
            }
        } else if (visible) {
            struct pglyph *gl = pdf_font_glyph(R->d, f, code);
            if (gl && gl->n > 0 && gl->n < 30000) {
                mat fm = { f->fm[0], f->fm[1], f->fm[2], f->fm[3], f->fm[4], f->fm[5] };
                mat gm = mmul(fm, trm);
                float *xs = kalloc_try(gl->n * 3 * 4 + 64), *ys = kalloc_try(gl->n * 3 * 4 + 64);
                u8 *op = kalloc_try(gl->n * 3 + 16);
                if (xs && ys && op) {
                    /* courbes aplaties ici (petites tailles : peu de segments) */
                    int k = 0; float lx = 0, ly = 0;
                    int cap = gl->n * 3;
                    for (int j = 0; j < gl->n && k < cap - 8; j++) {
                        struct pvtx *v = &gl->v[j];
                        float x, y; mapp(gm, v->x, v->y, &x, &y);
                        if (v->op == 3 && j + 2 < gl->n && gl->v[j + 1].op == 3) {
                            float x2, y2, x3, y3;
                            mapp(gm, gl->v[j + 1].x, gl->v[j + 1].y, &x2, &y2);
                            mapp(gm, gl->v[j + 2].x, gl->v[j + 2].y, &x3, &y3);
                            float l = lc_fabs(x - lx) + lc_fabs(y - ly) + lc_fabs(x2 - x) + lc_fabs(y2 - y) + lc_fabs(x3 - x2) + lc_fabs(y3 - y2);
                            int ns = l < 2 ? 1 : l < 8 ? 2 : l < 24 ? 3 : l < 60 ? 5 : 8;
                            if (k + ns >= cap) break;
                            for (int q = 1; q <= ns; q++) {
                                float t = (float)q / ns, u = 1 - t;
                                xs[k] = u * u * u * lx + 3 * u * u * t * x + 3 * u * t * t * x2 + t * t * t * x3;
                                ys[k] = u * u * u * ly + 3 * u * u * t * y + 3 * u * t * t * y2 + t * t * t * y3;
                                op[k++] = 1;
                            }
                            lx = x3; ly = y3; j += 2;
                            continue;
                        }
                        xs[k] = x; ys[k] = y; op[k++] = v->op == 0 ? 0 : 1;
                        lx = x; ly = y;
                    }
                    struct paint pt; struct shade sh;
                    if (setup_paint(R, g->tmode == 1 || g->tmode == 5 ? 1 : 0, &pt, &sh, res)) raster(R, xs, ys, op, k, 0, &pt, g->clip, NULL);
                }
                kfree(xs); kfree(ys); kfree(op);
            }
        }
        if (f->wmode) { mat t = { 1, 0, 0, 1, 0, -(g->fsize + g->tc) }; R->tm = mmul(t, R->tm); }
        else { mat t = { 1, 0, 0, 1, tx, 0 }; R->tm = mmul(t, R->tm); }
    }
}

/* ---------- interpréteur ---------- */
static float num(pobj *o) { float v; return pdf_num(o, &v) ? v : 0; }
static void set_color(struct rctx *R, int stroke, pobj **st, int n, pobj *res) {
    struct gs *g = G(R);
    struct pcs *cs = stroke ? g->scs : g->fcs;
    float *c = stroke ? g->sc : g->fc;
    if (cs->kind == CS_PAT) {
        if (n && st[n - 1]->t == PO_NAME) {
            pobj *p = pdf_get(R->d, pdf_get(R->d, res, "Pattern"), st[n - 1]->u.s);
            if (stroke) g->spat = pdf_dict_of(R->d, p); else g->fpat = pdf_dict_of(R->d, p);
            for (int k = 0; k < n - 1 && k < 32; k++) c[k] = num(st[k]);
            float rgb[3] = { 0, 0, 0 };
            if (n - 1 >= 1) { struct pcs *b = n - 1 == 1 ? &cs_gray : n - 1 == 3 ? &cs_rgb : &cs_cmyk; to_rgb(R, b, c, rgb); }
            memcpy(stroke ? g->stroke : g->fill, rgb, sizeof rgb);
        }
        return;
    }
    for (int k = 0; k < n && k < 32; k++) c[k] = num(st[k]);
    to_rgb(R, cs, c, stroke ? g->stroke : g->fill);
}
static void set_cs(struct rctx *R, int stroke, struct pcs *cs) {
    struct gs *g = G(R);
    float *c = stroke ? g->sc : g->fc;
    memset(c, 0, 32 * sizeof(float));
    if (cs->kind == CS_CMYK) c[3] = 1;
    if (cs->kind == CS_SEP) for (int k = 0; k < cs->n; k++) c[k] = 1;
    if (stroke) g->scs = cs; else g->fcs = cs;
    if (cs->kind != CS_PAT) to_rgb(R, cs, c, stroke ? g->stroke : g->fill);
}
static void ext_gstate(struct rctx *R, pobj *gsd) {
    struct pdoc *d = R->d;
    struct gs *g = G(R);
    float v;
    if (pdf_num(pdf_get(d, gsd, "ca"), &v)) g->fa = clampf(v, 0, 1);
    if (pdf_num(pdf_get(d, gsd, "CA"), &v)) g->sa = clampf(v, 0, 1);
    if (pdf_num(pdf_get(d, gsd, "LW"), &v)) g->lw = v;
    if (pdf_num(pdf_get(d, gsd, "LC"), &v)) g->cap = (int)v;
    if (pdf_num(pdf_get(d, gsd, "LJ"), &v)) g->join = (int)v;
    pobj *fo = pdf_get(d, gsd, "Font");
    if (fo && fo->t == PO_ARR && fo->n == 2) { g->font = pdf_font(d, fo->u.a[0]); g->fsize = num(pdf_resolve(d, fo->u.a[1])); }
    pobj *ds = pdf_get(d, gsd, "D");
    if (ds && ds->t == PO_ARR && ds->n == 2) {
        pobj *a = pdf_resolve(d, ds->u.a[0]);
        g->ndash = 0;
        if (a && a->t == PO_ARR) for (int k = 0; k < a->n && k < 16; k++) g->dash[g->ndash++] = num(pdf_resolve(d, a->u.a[k]));
        g->dphase = num(pdf_resolve(d, ds->u.a[1]));
    }
}
static void do_xobject(struct rctx *R, pobj *name, pobj *res) {
    struct pdoc *d = R->d;
    if (!name || name->t != PO_NAME) return;
    pobj *x = pdf_get(d, pdf_get(d, res, "XObject"), name->u.s);
    if (!x || x->t != PO_STREAM) return;
    pobj *dict = x->u.st.dict, *st = pdf_get(d, dict, "Subtype");
    if (pdf_is_name(st, "Image")) {
        if (!R->pixels) return;
        int len, dct;
        u8 *b = pdf_stream(d, x, &len, &dct);
        struct pimg im;
        if (b && load_image(R, dict, b, len, dct, res, &im, 0)) { draw_image(R, &im); kfree(im.px); }
        else if (!b) {                              /* format d'image non pris en charge : cadre gris */
            float xs[4], ys[4]; u8 op[4] = { 0, 1, 1, 1 };
            dev(R, 0, 0, &xs[0], &ys[0]); dev(R, 1, 0, &xs[1], &ys[1]); dev(R, 1, 1, &xs[2], &ys[2]); dev(R, 0, 1, &xs[3], &ys[3]);
            struct paint pt = { 0xFFD0D4DA, 1, NULL, NULL, NULL, 0 };
            raster(R, xs, ys, op, 4, 0, &pt, G(R)->clip, NULL);
        }
        kfree(b);
        return;
    }
    if (!pdf_is_name(st, "Form") || R->depth > 12 || R->gsp >= 30) return;
    int len; u8 *b = pdf_stream(d, x, &len, NULL);
    if (!b) return;
    R->gsp++; R->gs[R->gsp] = R->gs[R->gsp - 1]; clip_ref(G(R)->clip);
    float mm[6] = { 1, 0, 0, 1, 0, 0 };
    getarr(d, dict, "Matrix", mm, 6);
    mat m = { mm[0], mm[1], mm[2], mm[3], mm[4], mm[5] };
    G(R)->ctm = mmul(m, G(R)->ctm);
    float bb[4];
    if (getarr(d, dict, "BBox", bb, 4) == 4) {
        int spn = R->pn; R->pn = 0;
        float x0, y0;
        dev(R, bb[0], bb[1], &x0, &y0); p_add(R, x0, y0, 0);
        dev(R, bb[2], bb[1], &x0, &y0); p_add(R, x0, y0, 1);
        dev(R, bb[2], bb[3], &x0, &y0); p_add(R, x0, y0, 1);
        dev(R, bb[0], bb[3], &x0, &y0); p_add(R, x0, y0, 1);
        do_clip(R, 0);
        R->pn = spn;
    }
    pobj *fr = pdf_get(d, dict, "Resources");
    mat stm = R->tm, slm = R->tlm; int spn = R->pn;
    R->pn = 0;
    R->depth++;
    run(R, b, len, fr ? fr : res);
    R->depth--;
    R->tm = stm; R->tlm = slm; R->pn = spn;
    clip_unref(G(R)->clip); R->gsp--;
    kfree(b);
}
/* image en ligne BI ... ID données EI */
static void inline_image(struct rctx *R, struct plex *l, pobj *res) {
    struct pdoc *d = R->d;
    int cap = 16, n = 0;
    struct pkv kv[32];
    for (;;) {
        pobj *k = pdf_parse(l, 0);
        if (!k) return;
        if (k->t == PO_OP && !strcmp(k->u.s, "ID")) break;
        pobj *v = pdf_parse(l, 0);
        if (!v) return;
        if (k->t == PO_NAME && n < 32) { kv[n].k = k->u.s; kv[n].v = v; n++; }
    }
    (void)cap;
    if (l->p < l->end) l->p++;                      /* une espace après ID */
    const u8 *data = l->p, *e = data;
    while (e + 2 < l->end && !((e[0] == 'E' && e[1] == 'I') && (e == data || e[-1] == ' ' || e[-1] == '\n' || e[-1] == '\r') && (e + 2 >= l->end || e[2] == ' ' || e[2] == '\n' || e[2] == '\r'))) e++;
    l->p = e + 2 <= l->end ? e + 2 : l->end;
    if (!R->pixels) return;
    pobj dict; dict.t = PO_DICT; dict.n = n;
    struct pkv *kd = ar_alloc(&R->ar, sizeof kv);
    if (!kd) return;
    memcpy(kd, kv, sizeof kv); dict.u.d = kd;
    /* abréviations des filtres et espaces de couleur */
    for (int k = 0; k < n; k++) {
        pobj *v = kd[k].v;
        if (v->t == PO_NAME) {
            static const char *const ab[][2] = { { "G", "DeviceGray" }, { "RGB", "DeviceRGB" }, { "CMYK", "DeviceCMYK" }, { "I", "Indexed" },
                { "AHx", "ASCIIHexDecode" }, { "A85", "ASCII85Decode" }, { "LZW", "LZWDecode" }, { "Fl", "FlateDecode" }, { "RL", "RunLengthDecode" }, { "DCT", "DCTDecode" } };
            for (unsigned j = 0; j < sizeof ab / sizeof ab[0]; j++) if (!strcmp(v->u.s, ab[j][0])) v->u.s = (char *)ab[j][1];
        }
    }
    pobj st; st.t = PO_STREAM; st.u.st.dict = &dict; st.u.st.data = data; st.u.st.len = e - data; st.u.st.num = 0; st.u.st.gen = 0;
    int crypt = d->crypt; d->crypt = 0;
    int len, dct;
    u8 *b = pdf_stream(d, &st, &len, &dct);
    d->crypt = crypt;
    if (!b) return;
    struct pimg im;
    if (load_image(R, &dict, b, len, dct, res, &im, 0)) { draw_image(R, &im); kfree(im.px); }
    kfree(b);
}
static void ar_reset(struct arena *a) { ar_free(a); }
static void run(struct rctx *R, const u8 *s, int n, pobj *res) {
    struct pdoc *d = R->d;
    struct plex l = { s, s + n, d, &R->ar, 0 };
    pobj *st[64]; int sp = 0, count = 0, base = R->gsp;
    for (;;) {
        if (++R->ops > 4000000) return;             /* page déraisonnable : on s'arrête */
        pobj *o = pdf_parse(&l, 0);
        if (!o) break;
        if (o->t != PO_OP) { if (sp < 64) st[sp++] = o; else sp = 0; continue; }
        const char *op = o->u.s;
        struct gs *g = G(R);
        float x, y;
#define A(i) (sp > (i) ? num(st[i]) : 0)
        switch (op[0]) {
        case 'q': if (!op[1] && R->gsp < 31) { R->gsp++; R->gs[R->gsp] = R->gs[R->gsp - 1]; clip_ref(G(R)->clip); } break;
        case 'Q': if (!op[1] && R->gsp > base) { clip_unref(G(R)->clip); R->gsp--; } break;
        case 'c':
            if (!strcmp(op, "cm") && sp >= 6) { mat m = { A(0), A(1), A(2), A(3), A(4), A(5) }; g->ctm = mmul(m, g->ctm); }
            else if (!op[1] && sp >= 6) { float x1, y1, x2, y2, x3, y3; dev(R, A(0), A(1), &x1, &y1); dev(R, A(2), A(3), &x2, &y2); dev(R, A(4), A(5), &x3, &y3); if (!R->has) { p_add(R, x3, y3, 0); R->has = 1; } else p_cubic(R, R->curx, R->cury, x1, y1, x2, y2, x3, y3); R->curx = x3; R->cury = y3; }
            else if (!strcmp(op, "cs") && sp >= 1) set_cs(R, 0, cs_parse(R, st[sp - 1], res, 0));
            break;
        case 'm': if (!op[1] && sp >= 2) { dev(R, A(0), A(1), &x, &y); p_add(R, x, y, 0); R->curx = R->startx = x; R->cury = R->starty = y; R->has = 1; } break;
        case 'l': if (!op[1] && sp >= 2) { dev(R, A(0), A(1), &x, &y); if (!R->has) { p_add(R, x, y, 0); R->startx = x; R->starty = y; } else p_add(R, x, y, 1); R->curx = x; R->cury = y; R->has = 1; } break;
        case 'v': if (!op[1] && sp >= 4 && R->has) { float x2, y2, x3, y3; dev(R, A(0), A(1), &x2, &y2); dev(R, A(2), A(3), &x3, &y3); p_cubic(R, R->curx, R->cury, R->curx, R->cury, x2, y2, x3, y3); R->curx = x3; R->cury = y3; } break;
        case 'y': if (!op[1] && sp >= 4 && R->has) { float x1, y1, x3, y3; dev(R, A(0), A(1), &x1, &y1); dev(R, A(2), A(3), &x3, &y3); p_cubic(R, R->curx, R->cury, x1, y1, x3, y3, x3, y3); R->curx = x3; R->cury = y3; } break;
        case 'h': if (!op[1] && R->has) { p_add(R, R->startx, R->starty, 2); R->curx = R->startx; R->cury = R->starty; } break;
        case 'r':
            if (!strcmp(op, "re") && sp >= 4) {
                float a = A(0), b = A(1), w = A(2), h = A(3), xx[4], yy[4];
                dev(R, a, b, &xx[0], &yy[0]); dev(R, a + w, b, &xx[1], &yy[1]); dev(R, a + w, b + h, &xx[2], &yy[2]); dev(R, a, b + h, &xx[3], &yy[3]);
                p_add(R, xx[0], yy[0], 0); p_add(R, xx[1], yy[1], 1); p_add(R, xx[2], yy[2], 1); p_add(R, xx[3], yy[3], 1); p_add(R, xx[0], yy[0], 2);
                R->curx = R->startx = xx[0]; R->cury = R->starty = yy[0]; R->has = 1;
            } else if (!strcmp(op, "rg") && sp >= 3) { set_cs(R, 0, &cs_rgb); set_color(R, 0, st + sp - 3, 3, res); }
            else if (!strcmp(op, "re") || !strcmp(op, "ri")) ;
            break;
        case 'R': if (!strcmp(op, "RG") && sp >= 3) { set_cs(R, 1, &cs_rgb); set_color(R, 1, st + sp - 3, 3, res); } break;
        case 'g':
            if (!op[1] && sp >= 1) { set_cs(R, 0, &cs_gray); set_color(R, 0, st + sp - 1, 1, res); }
            else if (!strcmp(op, "gs") && sp >= 1 && st[sp - 1]->t == PO_NAME) ext_gstate(R, pdf_get(d, pdf_get(d, res, "ExtGState"), st[sp - 1]->u.s));
            break;
        case 'G': if (!op[1] && sp >= 1) { set_cs(R, 1, &cs_gray); set_color(R, 1, st + sp - 1, 1, res); } break;
        case 'k': if (!op[1] && sp >= 4) { set_cs(R, 0, &cs_cmyk); set_color(R, 0, st + sp - 4, 4, res); } break;
        case 'K': if (!op[1] && sp >= 4) { set_cs(R, 1, &cs_cmyk); set_color(R, 1, st + sp - 4, 4, res); } break;
        case 's':
            if (!strcmp(op, "sc") || !strcmp(op, "scn")) set_color(R, 0, st, sp, res);
            else if (!op[1]) { if (R->has) p_add(R, R->startx, R->starty, 2); do_stroke(R, res); R->pn = 0; R->has = 0; }
            else if (!strcmp(op, "sh") && sp >= 1 && st[0]->t == PO_NAME && R->pixels) {
                pobj *shp = pdf_get(d, pdf_get(d, res, "Shading"), st[0]->u.s);
                struct shade sh;
                if (shp && shade_setup(R, shp, g->ctm, g->fa, &sh, res)) {
                    struct clip *c = g->clip;
                    float xs[4] = { c ? c->x0 : 0, c ? c->x1 : R->w, c ? c->x1 : R->w, c ? c->x0 : 0 };
                    float ys[4] = { c ? c->y0 : 0, c ? c->y0 : 0, c ? c->y1 : R->h, c ? c->y1 : R->h };
                    u8 ops[4] = { 0, 1, 1, 1 };
                    struct paint pt = { 0, 1, shade_at, &sh, NULL, 0 };
                    raster(R, xs, ys, ops, 4, 0, &pt, c, NULL);
                }
            }
            break;
        case 'S':
            if (!op[1]) { do_stroke(R, res); R->pn = 0; R->has = 0; }
            else if (!strcmp(op, "SC") || !strcmp(op, "SCN")) set_color(R, 1, st, sp, res);
            break;
        case 'C': if (!strcmp(op, "CS") && sp >= 1) set_cs(R, 1, cs_parse(R, st[sp - 1], res, 0)); break;
        case 'f': if (!op[1] || !strcmp(op, "f*")) { do_fill(R, op[1] == '*', res); R->pn = 0; R->has = 0; } break;
        case 'F': if (!op[1]) { do_fill(R, 0, res); R->pn = 0; R->has = 0; } break;
        case 'B':
            if (!op[1] || !strcmp(op, "B*")) { do_fill(R, op[1] == '*', res); do_stroke(R, res); R->pn = 0; R->has = 0; }
            else if (!strcmp(op, "BT")) { R->tm.a = R->tm.d = 1; R->tm.b = R->tm.c = R->tm.e = R->tm.f = 0; R->tlm = R->tm; R->in_text = 1; }
            else if (!strcmp(op, "BI")) { inline_image(R, &l, res); }
            break;
        case 'b': if (!op[1] || !strcmp(op, "b*")) { if (R->has) p_add(R, R->startx, R->starty, 2); do_fill(R, op[1] == '*', res); do_stroke(R, res); R->pn = 0; R->has = 0; } break;
        case 'n': if (!op[1]) { R->pn = 0; R->has = 0; } break;
        case 'W': if (!op[1] || !strcmp(op, "W*")) do_clip(R, op[1] == '*'); break;
        case 'w': if (!op[1] && sp >= 1) g->lw = A(0); break;
        case 'J': if (!op[1] && sp >= 1) g->cap = (int)A(0); break;
        case 'j': if (!op[1] && sp >= 1) g->join = (int)A(0); break;
        case 'M': if (!op[1] && sp >= 1) g->ml = A(0); break;
        case 'd':
            if (!op[1] && sp >= 2 && st[0]->t == PO_ARR) {
                g->ndash = 0;
                float tot = 0;
                for (int k = 0; k < st[0]->n && k < 16; k++) { g->dash[g->ndash] = num(st[0]->u.a[k]); tot += g->dash[g->ndash++]; }
                if (tot <= 0) g->ndash = 0;
                g->dphase = A(1);
            }
            break;
        case 'E': if (!strcmp(op, "ET")) R->in_text = 0; break;
        case 'T':
            switch (op[1]) {
            case 'c': if (sp >= 1) g->tc = A(0); break;
            case 'w': if (sp >= 1) g->tw = A(0); break;
            case 'z': if (sp >= 1) g->th = A(0); break;
            case 'L': if (sp >= 1) g->tl = A(0); break;
            case 'r': if (sp >= 1) g->tmode = (int)A(0); break;
            case 's': if (sp >= 1) g->rise = A(0); break;
            case 'f': if (sp >= 2 && st[0]->t == PO_NAME) { g->font = pdf_font(d, pdf_get(d, pdf_get(d, res, "Font"), st[0]->u.s)); g->fsize = A(1); } break;
            case 'd': if (sp >= 2) { mat t = { 1, 0, 0, 1, A(0), A(1) }; R->tlm = mmul(t, R->tlm); R->tm = R->tlm; } break;
            case 'D': if (sp >= 2) { g->tl = -A(1); mat t = { 1, 0, 0, 1, A(0), A(1) }; R->tlm = mmul(t, R->tlm); R->tm = R->tlm; } break;
            case 'm': if (sp >= 6) { mat m = { A(0), A(1), A(2), A(3), A(4), A(5) }; R->tm = R->tlm = m; } break;
            case '*': { mat t = { 1, 0, 0, 1, 0, -g->tl }; R->tlm = mmul(t, R->tlm); R->tm = R->tlm; break; }
            case 'j': if (sp >= 1) show_text(R, st[sp - 1], res); break;
            case 'J':
                if (sp >= 1 && st[sp - 1]->t == PO_ARR) {
                    pobj *a = st[sp - 1];
                    for (int k = 0; k < a->n; k++) {
                        pobj *e = a->u.a[k];
                        if (e->t == PO_STR) show_text(R, e, res);
                        else { float v = num(e), tx = -v / 1000 * g->fsize * g->th / 100;
                            if (G(R)->font && G(R)->font->wmode) { mat t = { 1, 0, 0, 1, 0, -v / 1000 * g->fsize }; R->tm = mmul(t, R->tm); }
                            else { mat t = { 1, 0, 0, 1, tx, 0 }; R->tm = mmul(t, R->tm); }
                            if (v < -250 && R->text) { R->lastx -= 1e6f; } }
                    }
                }
                break;
            }
            break;
        case '\'': if (sp >= 1) { mat t = { 1, 0, 0, 1, 0, -g->tl }; R->tlm = mmul(t, R->tlm); R->tm = R->tlm; show_text(R, st[sp - 1], res); } break;
        case '"': if (sp >= 3) { g->tw = A(0); g->tc = A(1); mat t = { 1, 0, 0, 1, 0, -g->tl }; R->tlm = mmul(t, R->tlm); R->tm = R->tlm; show_text(R, st[sp - 1], res); } break;
        case 'D': if (!strcmp(op, "Do") && sp >= 1) do_xobject(R, st[sp - 1], res); break;
        }
#undef A
        sp = 0;
        if (++count >= 512 && R->depth == 0) {     /* objets du flux déjà utilisés : mémoire rendue */
            count = 0;
            ar_reset(&R->ar);
        }
    }
    while (R->gsp > base) { clip_unref(G(R)->clip); R->gsp--; }   /* « q » sans « Q » */
}

/* ---------- page ---------- */
static mat page_base(struct ppage *p, float z, int rot, int *w, int *h) {
    float bx0 = p->box[0], by0 = p->box[1], bx1 = p->box[2], by1 = p->box[3];
    float pw = (bx1 - bx0) * z, ph = (by1 - by0) * z;
    mat m;
    switch (rot) {
    case 90: m = (mat){ 0, z, z, 0, -by0 * z, -bx0 * z }; *w = (int)(ph + 0.5f); *h = (int)(pw + 0.5f); break;
    case 180: m = (mat){ -z, 0, 0, z, bx1 * z, -by0 * z }; *w = (int)(pw + 0.5f); *h = (int)(ph + 0.5f); break;
    case 270: m = (mat){ 0, -z, -z, 0, by1 * z, bx1 * z }; *w = (int)(ph + 0.5f); *h = (int)(pw + 0.5f); break;
    default: m = (mat){ z, 0, 0, -z, -bx0 * z, by1 * z }; *w = (int)(pw + 0.5f); *h = (int)(ph + 0.5f);
    }
    return m;
}
void pdf_page_size(struct pdoc *d, int page, int rot, float *w, float *h) {
    struct ppage *p = &d->pages[CLAMP(page, 0, d->npages - 1)];
    int r = (p->rot + rot) % 360;
    float pw = p->box[2] - p->box[0], ph = p->box[3] - p->box[1];
    if (r == 90 || r == 270) { *w = ph; *h = pw; } else { *w = pw; *h = ph; }
}
int pdf_render(struct pdoc *d, int page, float zoom, int rot, struct prender *out, int want_text, int want_pixels) {
    if (page < 0 || page >= d->npages) return -1;
    struct ppage *p = &d->pages[page];
    struct rctx *R = kalloc_try(sizeof *R);
    if (!R) return -1;
    R->d = d; R->out = out; R->text = want_text; R->pixels = want_pixels;
    R->ar.limit = 64u << 20; R->keep.limit = 16u << 20;
    int w, h;
    R->base = page_base(p, zoom, (p->rot + rot) % 360, &w, &h);
    if (!want_pixels) { w = MIN(w, 64); h = MIN(h, 64); }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if ((long)w * h > 24000000) { kfree(R); return -1; }
    R->w = w; R->h = h;
    if (want_pixels) {
        R->px = kalloc_try(w * h * 4);
        R->acc = kalloc_try((w + 4) * sizeof(float));
        if (!R->px || !R->acc) { kfree(R->px); kfree(R->acc); kfree(R); return -1; }
        for (int k = 0; k < w * h; k++) R->px[k] = 0xFFFFFFFF;
    }
    struct gs *g = &R->gs[0];
    g->ctm = R->base; g->fcs = g->scs = &cs_gray; g->fa = g->sa = 1; g->lw = 1; g->th = 100; g->ml = 10;
    pobj *c = pdf_get(d, p->dict, "Contents");
    u8 *all = NULL; int alen = 0;
    if (c && c->t == PO_ARR) {
        for (int k = 0; k < c->n; k++) {
            int len; u8 *b = pdf_stream(d, c->u.a[k], &len, NULL);
            if (!b) continue;
            u8 *na = kalloc_try(alen + len + 2);
            if (na) { if (all) memcpy(na, all, alen); memcpy(na + alen, b, len); na[alen + len] = '\n'; kfree(all); all = na; alen += len + 1; }
            kfree(b);
        }
    } else if (c) all = pdf_stream(d, c, &alen, NULL);
    if (all) run(R, all, alen, p->res);
    kfree(all);
    while (R->gsp >= 0) { clip_unref(R->gs[R->gsp].clip); R->gs[R->gsp].clip = NULL; if (!R->gsp) break; R->gsp--; }
    ar_free(&R->ar); ar_free(&R->keep);
    kfree(R->px_); kfree(R->py_); kfree(R->pop); kfree(R->acc);
    out->px = R->px; out->w = want_pixels ? w : 0; out->h = want_pixels ? h : 0;
    kfree(R);
    return 0;
}
