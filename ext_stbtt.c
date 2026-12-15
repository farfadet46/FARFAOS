/* ext_stbtt.c - contours des glyphes des polices TrueType et CFF (lib/stb_truetype.h, domaine
 * public / MIT) pour le Lecteur PDF. Seuls les contours servent : le rendu est fait par mod_pdfrender.c. */
#include <stddef.h>
void *kalloc_try(unsigned size);
void kfree(void *p);
double lc_floor(double), lc_ceil(double), lc_sqrt(double), lc_pow(double, double), lc_fmod(double, double);
double lc_cos(double), lc_fabs(double), lc_atan2(double, double);
static double acos_(double x) { return lc_atan2(lc_sqrt(1 - x * x), x); }
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
size_t strlen(const char *s);
#define STBTT_ifloor(x) ((int)lc_floor(x))
#define STBTT_iceil(x) ((int)lc_ceil(x))
#define STBTT_sqrt(x) lc_sqrt(x)
#define STBTT_pow(x, y) lc_pow(x, y)
#define STBTT_fmod(x, y) lc_fmod(x, y)
#define STBTT_cos(x) lc_cos(x)
#define STBTT_acos(x) acos_(x)
#define STBTT_fabs(x) lc_fabs(x)
#define STBTT_malloc(x, u) ((void)(u), kalloc_try(x))
#define STBTT_free(x, u) ((void)(u), kfree(x))
#define STBTT_assert(x) ((void)0)
#define STBTT_strlen(x) strlen(x)
#define STBTT_memcpy memcpy
#define STBTT_memset memset
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "lib/stb_truetype.h"

struct pvtx { float x, y; unsigned char op; };

void *pdf_tt_open(const unsigned char *data, int len) {
    (void)len;
    stbtt_fontinfo *f = kalloc_try(sizeof *f);
    if (!f) return 0;
    if (!stbtt_InitFont(f, data, 0)) { kfree(f); return 0; }
    return f;
}
int pdf_tt_index(void *f, int cp) { return stbtt_FindGlyphIndex(f, cp); }
int pdf_tt_upem(void *p) {
    stbtt_fontinfo *f = p;
    int u = ttUSHORT(f->data + f->head + 18);
    return f->cff.size ? 1000 : u >= 16 && u <= 16384 ? u : 1000;
}
int pdf_tt_advance(void *f, int gid) { int a, l; stbtt_GetGlyphHMetrics(f, gid, &a, &l); return a; }
/* contour : op 0 début, 1 ligne, 2 courbe cubique (2 points de contrôle op 3, puis le point d'arrivée op 2) */
int pdf_tt_shape(void *p, int gid, struct pvtx **out) {
    stbtt_fontinfo *f = p;
    stbtt_vertex *v;
    *out = 0;
    if (gid < 0 || (f->numGlyphs && gid >= f->numGlyphs && f->numGlyphs != 0xffff)) return 0;
    int n = stbtt_GetGlyphShape(f, gid, &v);
    if (n <= 0) return 0;
    struct pvtx *o = kalloc_try(n * 3 * sizeof *o);
    if (!o) { stbtt_FreeShape(f, v); return 0; }
    int k = 0; float px = 0, py = 0;
    for (int i = 0; i < n; i++) {
        float x = v[i].x, y = v[i].y;
        switch (v[i].type) {
        case STBTT_vmove: o[k].x = x; o[k].y = y; o[k++].op = 0; break;
        case STBTT_vline: o[k].x = x; o[k].y = y; o[k++].op = 1; break;
        case STBTT_vcurve: {                        /* quadratique -> cubique */
            float cx = v[i].cx, cy = v[i].cy;
            o[k].x = px + (cx - px) * 2 / 3; o[k].y = py + (cy - py) * 2 / 3; o[k++].op = 3;
            o[k].x = x + (cx - x) * 2 / 3; o[k].y = y + (cy - y) * 2 / 3; o[k++].op = 3;
            o[k].x = x; o[k].y = y; o[k++].op = 2;
            break;
        }
        case STBTT_vcubic:
            o[k].x = v[i].cx; o[k].y = v[i].cy; o[k++].op = 3;
            o[k].x = v[i].cx1; o[k].y = v[i].cy1; o[k++].op = 3;
            o[k].x = x; o[k].y = y; o[k++].op = 2;
            break;
        }
        px = x; py = y;
    }
    stbtt_FreeShape(f, v);
    *out = o;
    return k;
}
void pdf_tt_close(void *f) { kfree(f); }

/* rendu en niveaux de gris (grand texte des applications, mod_jeu.c) */
float tt_scale(void *f, float px) { return stbtt_ScaleForPixelHeight(f, px); }
void tt_vmetrics(void *f, int *asc, int *desc) { int g; stbtt_GetFontVMetrics(f, asc, desc, &g); }
unsigned char *tt_bitmap(void *f, int gid, float scale, int *w, int *h, int *xo, int *yo) {
    *w = *h = *xo = *yo = 0;
    if (gid <= 0) return 0;
    return stbtt_GetGlyphBitmap(f, scale, scale, gid, w, h, xo, yo);
}

