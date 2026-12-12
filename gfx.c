/* gfx.c - primitives de dessin 32 bits avec transparence et lissage */
#include "gfx.h"

int scr_w = 800, scr_h = 600;
u32 *bb;
static struct rect clip = { 0, 0, 800, 600 };

static inline float fsqrt(float x) { return __builtin_sqrtf(x); }

/* ---------- découpage ---------- */
void gfx_clip(int x, int y, int w, int h) {
    clip.x = MAX(x, 0); clip.y = MAX(y, 0);
    int x1 = MIN(x + w, scr_w), y1 = MIN(y + h, scr_h);
    clip.w = MAX(x1 - clip.x, 0); clip.h = MAX(y1 - clip.y, 0);
}
void gfx_clip_rect(struct rect r) { gfx_clip(r.x, r.y, r.w, r.h); }
void gfx_noclip(void) { gfx_clip(0, 0, scr_w, scr_h); }
struct rect gfx_get_clip(void) { return clip; }
int rect_intersect(struct rect *a, struct rect b) {
    int x0 = MAX(a->x, b.x), y0 = MAX(a->y, b.y);
    int x1 = MIN(a->x + a->w, b.x + b.w), y1 = MIN(a->y + a->h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) { a->w = a->h = 0; return 0; }
    a->x = x0; a->y = y0; a->w = x1 - x0; a->h = y1 - y0;
    return 1;
}
struct rect rect_union(struct rect a, struct rect b) {
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    int x0 = MIN(a.x, b.x), y0 = MIN(a.y, b.y);
    int x1 = MAX(a.x + a.w, b.x + b.w), y1 = MAX(a.y + a.h, b.y + b.h);
    struct rect r = { x0, y0, x1 - x0, y1 - y0 };
    return r;
}
int pt_in(int px, int py, int x, int y, int w, int h) {
    return px >= x && py >= y && px < x + w && py < y + h;
}
/* zone (x,y,w,h) découpée -> 0 si vide */
static int cl(int *x, int *y, int *w, int *h) {
    int x0 = MAX(*x, clip.x), y0 = MAX(*y, clip.y);
    int x1 = MIN(*x + *w, clip.x + clip.w), y1 = MIN(*y + *h, clip.y + clip.h);
    if (x1 <= x0 || y1 <= y0) return 0;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
    return 1;
}
static inline void px_blend(int x, int y, color c, u32 a) {
    if (x < clip.x || y < clip.y || x >= clip.x + clip.w || y >= clip.y + clip.h || !a) return;
    u32 *p = bb + y * scr_w + x;
    *p = a >= 255 ? (c & 0xFFFFFF) : blend(*p, c, a);
}

color mix(color a, color b, int t) { return 0xFF000000 | blend(a, b, t); }

/* ---------- rectangles ---------- */
void gfx_fill(int x, int y, int w, int h, color c) {
    if (!cl(&x, &y, &w, &h)) return;
    u32 a = c >> 24;
    if (!a) return;
    for (int j = 0; j < h; j++) {
        u32 *p = bb + (y + j) * scr_w + x;
        if (a == 255) { u32 v = c & 0xFFFFFF; for (int i = 0; i < w; i++) p[i] = v; }
        else for (int i = 0; i < w; i++) p[i] = blend(p[i], c, a);
    }
}

/* couverture d'un pixel par un disque de rayon r centré en (cx, cy) */
static inline u32 disc_cov(float dx, float dy, float r) {
    float d = fsqrt(dx * dx + dy * dy);
    float v = r - d + 0.5f;
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    return (u32)(v * 255);
}

void gfx_round(int x, int y, int w, int h, int r, color c) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    u32 a = c >> 24;
    if (r <= 0) { gfx_fill(x, y, w, h, c); return; }
    gfx_fill(x, y + r, w, h - 2 * r, c);              /* milieu */
    gfx_fill(x + r, y, w - 2 * r, r, c);              /* haut et bas entre les coins */
    gfx_fill(x + r, y + h - r, w - 2 * r, r, c);
    for (int j = 0; j < r; j++)                       /* coins lissés */
        for (int i = 0; i < r; i++) {
            float dx = r - i - 0.5f, dy = r - j - 0.5f;
            u32 cv = disc_cov(dx, dy, r) * a / 255;
            if (!cv) continue;
            px_blend(x + i, y + j, c, cv);
            px_blend(x + w - 1 - i, y + j, c, cv);
            px_blend(x + i, y + h - 1 - j, c, cv);
            px_blend(x + w - 1 - i, y + h - 1 - j, c, cv);
        }
}

void gfx_round_ex(int x, int y, int w, int h, int r, color c, int corners) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0 || !corners) { gfx_fill(x, y, w, h, c); return; }
    u32 a = c >> 24;
    gfx_fill(x, y + r, w, h - 2 * r, c);
    gfx_fill(x + r, y, w - 2 * r, r, c);
    gfx_fill(x + r, y + h - r, w - 2 * r, r, c);
    if (!(corners & 1)) gfx_fill(x, y, r, r, c);
    if (!(corners & 2)) gfx_fill(x + w - r, y, r, r, c);
    if (!(corners & 4)) gfx_fill(x, y + h - r, r, r, c);
    if (!(corners & 8)) gfx_fill(x + w - r, y + h - r, r, r, c);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            float dx = r - i - 0.5f, dy = r - j - 0.5f;
            u32 cv = disc_cov(dx, dy, r) * a / 255;
            if (!cv) continue;
            if (corners & 1) px_blend(x + i, y + j, c, cv);
            if (corners & 2) px_blend(x + w - 1 - i, y + j, c, cv);
            if (corners & 4) px_blend(x + i, y + h - 1 - j, c, cv);
            if (corners & 8) px_blend(x + w - 1 - i, y + h - 1 - j, c, cv);
        }
}

void gfx_round_border(int x, int y, int w, int h, int r, color c) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    u32 a = c >> 24;
    gfx_fill(x + r, y, w - 2 * r, 1, c);
    gfx_fill(x + r, y + h - 1, w - 2 * r, 1, c);
    gfx_fill(x, y + r, 1, h - 2 * r, c);
    gfx_fill(x + w - 1, y + r, 1, h - 2 * r, c);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            float dx = r - i - 0.5f, dy = r - j - 0.5f;
            float d = fsqrt(dx * dx + dy * dy);
            float v = 1.0f - (d > r - 0.5f ? d - (r - 0.5f) : (r - 0.5f) - d);
            if (v <= 0) continue;
            u32 cv = (u32)(v * a);
            px_blend(x + i, y + j, c, cv);
            px_blend(x + w - 1 - i, y + j, c, cv);
            px_blend(x + i, y + h - 1 - j, c, cv);
            px_blend(x + w - 1 - i, y + h - 1 - j, c, cv);
        }
}

/* ombre douce autour d'un rectangle arrondi (distance au bord) */
static void shadow_slow(int x, int y, int w, int h, int r, int size, int alpha);
/* ombre portée : tables précalculées (coins et bords) au lieu d'une distance par pixel */
static void shade_span(int j, int i0, int i1, u32 a) {
    if (!a || j < clip.y || j >= clip.y + clip.h) return;
    if (i0 < clip.x) i0 = clip.x;
    if (i1 > clip.x + clip.w) i1 = clip.x + clip.w;
    u32 *p = bb + j * scr_w;
    for (int i = i0; i < i1; i++) p[i] = blend(p[i], 0, a);
}
void gfx_shadow(int x, int y, int w, int h, int r, int size, int alpha) {
    {   int cx = x - size, cy = y - size, cw = w + 2 * size, ch = h + 2 * size;
        if (!cl(&cx, &cy, &cw, &ch)) return; }
    int R = r + size;
    if (w < 2 * r || h < 2 * r || R > 96) { shadow_slow(x, y, w, h, r, size, alpha); return; }
    static struct { int r, size, alpha; u8 *t; } cache[6];
    static int next;
    u8 *t = NULL;
    for (int k = 0; k < 6; k++)
        if (cache[k].t && cache[k].r == r && cache[k].size == size && cache[k].alpha == alpha) { t = cache[k].t; break; }
    if (!t) {                                    /* coin : R x R valeurs, puis les bords (size valeurs) */
        int k = next; next = (next + 1) % 6;
        kfree(cache[k].t);
        t = cache[k].t = kalloc(R * R + size);
        cache[k].r = r; cache[k].size = size; cache[k].alpha = alpha;
        for (int v = 0; v < R; v++)
            for (int u = 0; u < R; u++) {
                float fu = u + 0.5f, fv = v + 0.5f;
                float d = fsqrt(fu * fu + fv * fv) - r;
                u32 a = 0;
                if (d > 0 && d < size) { float q = 1.0f - d / size; a = (u32)(alpha * q * q); }
                t[v * R + u] = a;
            }
        for (int k2 = 0; k2 < size; k2++) {
            float d = k2 + 0.5f, q = 1.0f - d / size;
            t[R * R + k2] = (u32)(alpha * q * q);
        }
    }
    const u8 *edge = t + R * R;
    /* bords droits : une seule valeur par ligne (haut, bas) ou par colonne (gauche, droite) */
    for (int k = 0; k < size; k++) {
        shade_span(y - 1 - k, x + r, x + w - r, edge[k]);
        shade_span(y + h + k, x + r, x + w - r, edge[k]);
    }
    int j0 = MAX(y + r, clip.y), j1 = MIN(y + h - r, clip.y + clip.h);
    for (int j = j0; j < j1; j++) {
        u32 *p = bb + j * scr_w;
        for (int k = 0; k < size; k++) {
            int il = x - 1 - k, ir = x + w + k;
            if (il >= clip.x && il < clip.x + clip.w) p[il] = blend(p[il], 0, edge[k]);
            if (ir >= clip.x && ir < clip.x + clip.w) p[ir] = blend(p[ir], 0, edge[k]);
        }
    }
    /* quatre coins : centre du quart de cercle en (x + r, y + r), etc. */
    for (int v = 0; v < R; v++) {
        int jt = y + r - 1 - v, jb = y + h - r + v;
        int tv = jt >= clip.y && jt < clip.y + clip.h, bv = jb >= clip.y && jb < clip.y + clip.h;
        if (!tv && !bv) continue;
        const u8 *row = t + v * R;
        for (int u = 0; u < R; u++) {
            u32 a = row[u];
            if (!a) continue;
            int il = x + r - 1 - u, ir = x + w - r + u;
            int lv = il >= clip.x && il < clip.x + clip.w, rv = ir >= clip.x && ir < clip.x + clip.w;
            if (tv && lv) { u32 *p = bb + jt * scr_w + il; *p = blend(*p, 0, a); }
            if (tv && rv) { u32 *p = bb + jt * scr_w + ir; *p = blend(*p, 0, a); }
            if (bv && lv) { u32 *p = bb + jb * scr_w + il; *p = blend(*p, 0, a); }
            if (bv && rv) { u32 *p = bb + jb * scr_w + ir; *p = blend(*p, 0, a); }
        }
    }
}

static void shadow_slow(int x, int y, int w, int h, int r, int size, int alpha) {
    int bx = x - size, by = y - size, bw = w + 2 * size, bh = h + 2 * size;
    int cx = bx, cy = by, cw = bw, ch = bh;
    if (!cl(&cx, &cy, &cw, &ch)) return;
    float fr = r;
    for (int j = cy; j < cy + ch; j++) {
        float py = j + 0.5f;
        int inside_row = (j >= y + r && j < y + h - r);
        for (int i = cx; i < cx + cw; i++) {
            if (inside_row && i >= x && i < x + w) { i = x + w - 1; continue; }   /* sous la fenêtre */
            float px = i + 0.5f;
            /* distance signée au rectangle arrondi */
            float qx = ABS(px - (x + w / 2.0f)) - (w / 2.0f - fr);
            float qy = ABS(py - (y + h / 2.0f)) - (h / 2.0f - fr);
            float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
            float d = (ox > 0 && oy > 0 ? fsqrt(ox * ox + oy * oy) : ox + oy) + MIN(MAX(qx, qy), 0.0f) - fr;
            if (d <= 0 || d >= size) continue;
            float t = 1.0f - d / size;
            u32 a = (u32)(alpha * t * t);
            if (a) { u32 *p = bb + j * scr_w + i; *p = blend(*p, 0, a); }
        }
    }
}

void gfx_circle(int cx, int cy, int r, color c) {
    u32 a = c >> 24;
    for (int j = -r - 1; j <= r; j++)
        for (int i = -r - 1; i <= r; i++) {
            u32 cv = disc_cov(i + 0.5f, j + 0.5f, r);
            if (cv) px_blend(cx + i, cy + j, c, cv * a / 255);
        }
}

void gfx_ring(int cx, int cy, int r, int th, color c) {
    u32 a = c >> 24;
    for (int j = -r - 1; j <= r; j++)
        for (int i = -r - 1; i <= r; i++) {
            float d = fsqrt((i + 0.5f) * (i + 0.5f) + (j + 0.5f) * (j + 0.5f));
            float v1 = r - d + 0.5f, v2 = d - (r - th) + 0.5f;
            float v = MIN(v1, v2);
            if (v <= 0) continue;
            if (v > 1) v = 1;
            px_blend(cx + i, cy + j, c, (u32)(v * a));
        }
}

/* segment lissé d'épaisseur width */
void gfx_line(float x0, float y0, float x1, float y1, float width, color c) {
    u32 a = c >> 24;
    float hw = width / 2;
    int minx = (int)(MIN(x0, x1) - hw - 1), maxx = (int)(MAX(x0, x1) + hw + 1);
    int miny = (int)(MIN(y0, y1) - hw - 1), maxy = (int)(MAX(y0, y1) + hw + 1);
    float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
    if (l2 < 0.0001f) l2 = 0.0001f;
    for (int j = miny; j <= maxy; j++)
        for (int i = minx; i <= maxx; i++) {
            float px = i + 0.5f, py = j + 0.5f;
            float t = ((px - x0) * dx + (py - y0) * dy) / l2;
            t = t < 0 ? 0 : (t > 1 ? 1 : t);
            float ex = x0 + t * dx - px, ey = y0 + t * dy - py;
            float d = fsqrt(ex * ex + ey * ey);
            float v = hw - d + 0.5f;
            if (v <= 0) continue;
            if (v > 1) v = 1;
            px_blend(i, j, c, (u32)(v * a));
        }
}

void gfx_blit(const u32 *img, int w, int h, int x, int y, int alpha) {
    int cx = x, cy = y, cw = w, ch = h;
    if (!cl(&cx, &cy, &cw, &ch)) return;
    for (int j = cy; j < cy + ch; j++) {
        const u32 *s = img + (j - y) * w + (cx - x);
        u32 *d = bb + j * scr_w + cx;
        for (int i = 0; i < cw; i++) {
            u32 a = (s[i] >> 24) * alpha / 255;
            if (a) d[i] = a >= 255 ? (s[i] & 0xFFFFFF) : blend(d[i], s[i], a);
        }
    }
}

void gfx_copy_from(const u32 *src, int x, int y, int w, int h) {
    if (!cl(&x, &y, &w, &h)) return;
    for (int j = y; j < y + h; j++) memcpy(bb + j * scr_w + x, src + j * scr_w + x, w * 4);
}

/* flou rapide (deux passes de moyenne glissante, trois fois) */
void gfx_blur(int x, int y, int w, int h, int radius) {
    if (!cl(&x, &y, &w, &h) || radius < 1) return;
    static u32 line[4096];
    int n = MAX(w, h);
    if (n > 4096) return;
    for (int pass = 0; pass < 2; pass++) {
        int horiz = pass == 0;
        int cnt = horiz ? h : w, len = horiz ? w : h;
        for (int k = 0; k < cnt; k++) {
            u32 *base = horiz ? bb + (y + k) * scr_w + x : bb + y * scr_w + x + k;
            int step = horiz ? 1 : scr_w;
            for (int it = 0; it < 2; it++) {
                for (int i = 0; i < len; i++) line[i] = base[i * step];
                u32 sr = 0, sg = 0, sb = 0;
                int win = 2 * radius + 1;
                for (int i = -radius; i <= radius; i++) {
                    u32 p = line[CLAMP(i, 0, len - 1)];
                    sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
                }
                for (int i = 0; i < len; i++) {
                    base[i * step] = ((sr / win) << 16) | ((sg / win) << 8) | (sb / win);
                    u32 po = line[CLAMP(i - radius, 0, len - 1)], pn = line[CLAMP(i + radius + 1, 0, len - 1)];
                    sr += ((pn >> 16) & 255) - ((po >> 16) & 255);
                    sg += ((pn >> 8) & 255) - ((po >> 8) & 255);
                    sb += (pn & 255) - (po & 255);
                }
            }
        }
    }
}

/* ---------- texte ---------- */
int utf8_next(const char **s) {
    const u8 *p = (const u8 *)*s;
    int c = *p;
    if (!c) return 0;
    if (c < 0x80) { *s += 1; return c; }
    /* UTF-8 valide, sinon octet Latin-1 (noms de fichiers saisis au clavier) */
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { *s += 2; return ((c & 0x1F) << 6) | (p[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *s += 3;
        int u = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        if (u == 0x20AC) return 0x80;            /* € */
        if (u == 0x2026) return 0x85;            /* … (dessiné avec trois points) */
        if (u == 0x2019) return '\'';
        if (u == 0x2022) return 0xB7;
        if (u == 0x2013 || u == 0x2014 || u == 0x2212) return '-';
        if (u == 0x00A0 || u == 0x202F) return ' ';
        return '?';
    }
    *s += 1;
    return c;
}

int gfx_glyph(const struct font *f, int x, int y, color c, int ch) {
    if (ch == 0x85) {                            /* points de suspension */
        int w = 0;
        for (int i = 0; i < 3; i++) w += gfx_glyph(f, x + w, y, c, '.') - 1;
        return w;
    }
    if (ch < 0 || ch > 255) ch = '?';
    const struct glyph *g = &f->g[ch];
    if (!g->adv && ch != ' ') g = &f->g['?'];
    int gx = x + g->x, gy = y + f->asc + g->y;
    u32 a0 = c >> 24;
    if (g->w && g->h) {
        int cx = gx, cy = gy, cw = g->w, chh = g->h;
        if (cl(&cx, &cy, &cw, &chh)) {
            const u8 *px = f->px + g->off;
            for (int j = cy; j < cy + chh; j++) {
                const u8 *s = px + (j - gy) * g->w + (cx - gx);
                u32 *d = bb + j * scr_w + cx;
                for (int i = 0; i < cw; i++) {
                    u32 a = s[i];
                    if (!a) continue;
                    if (a0 != 255) a = a * a0 / 255;
                    d[i] = a >= 255 ? (c & 0xFFFFFF) : blend(d[i], c, a);
                }
            }
        }
    }
    return g->adv;
}

static int adv_of(const struct font *f, int ch) {
    if (ch == 0x85) return 3 * (f->g['.'].adv - 1);
    if (ch < 0 || ch > 255) ch = '?';
    const struct glyph *g = &f->g[ch];
    if (!g->adv && ch != ' ') g = &f->g['?'];
    return g->adv;
}

int text_w(const struct font *f, const char *s) {
    int w = 0, c;
    while ((c = utf8_next(&s))) w += adv_of(f, c);
    return w;
}
int text_w_l1(const struct font *f, const char *s, int n) {
    int w = 0;
    for (int i = 0; (n < 0 || i < n) && s[i]; i++) w += adv_of(f, (u8)s[i]);
    return w;
}
int gfx_text(const struct font *f, int x, int y, color c, const char *s) {
    int ch;
    while ((ch = utf8_next(&s))) x += gfx_glyph(f, x, y, c, ch);
    return x;
}
int gfx_text_l1(const struct font *f, int x, int y, color c, const char *s, int n) {
    for (int i = 0; (n < 0 || i < n) && s[i]; i++) x += gfx_glyph(f, x, y, c, (u8)s[i]);
    return x;
}
/* texte (UTF-8, ou Latin-1 en repli) tronqué à max_w pixels, terminé par « … » si nécessaire */
int gfx_text_ul(const struct font *f, int x, int y, color c, const char *s, int max_w) {
    if (text_w(f, s) <= max_w) return gfx_text(f, x, y, c, s);
    int ell = adv_of(f, 0x85), acc = 0, ch;
    const char *p = s;
    while ((ch = utf8_next(&p))) {
        int a = adv_of(f, ch);
        if (acc + a + ell > max_w) break;
        x += gfx_glyph(f, x, y, c, ch); acc += a;
    }
    return x + gfx_glyph(f, x, y, c, 0x85);
}
