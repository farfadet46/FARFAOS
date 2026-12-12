/* app_paint.c - Paint : dessin en 256 couleurs, fichiers BMP 8 bits (compression RLE8) */
#include "ui.h"

#define MAXW 1920
#define MAXH 1200
#define NSTATES 10              /* niveaux d'annulation */
#define MENU_H 0                         /* menus : barre commune (wm.c) */
#define RIB_H 76
#define STAT_H 26
#define MAXREG 96

enum { T_PENCIL, T_BRUSH, T_ERASER, T_FILL, T_PICK, T_TEXT, T_LINE, T_RECT, T_ELLIPSE, NTOOLS };
static const char *tool_names[NTOOLS] = { "Crayon", "Pinceau", "Gomme", "Remplissage", "Pipette", "Texte",
                                          "Ligne", "Rectangle", "Ellipse" };
static const int sizes[5] = { 1, 3, 5, 8, 12 };

struct state { u8 *px; int w, h; };
static struct {
    struct window *win;
    u8 *img;                    /* image : un octet (indice de couleur) par pixel */
    int w, h;
    u32 pal[256];
    struct state st[NSTATES];
    int st0, nst, cur;          /* tampon circulaire d'états : début, nombre, état courant (relatif) */
    int tool, size, filled, c1, c2, zoom;
    int sx, sy;                 /* défilement (pixels de l'image) */
    int drawing, btn, x0, y0, lx, ly, mx, my, inside;
    int rs;                     /* poignée du canevas tirée : 0 coin, 1 bord droit, 2 bord bas */
    int mod, entry, dir;
    char name[FS_NAME];
    int hover, press, more;     /* more : panneau « plus de couleurs » */
    struct reg { int id, x, y, w, h; } r[MAXREG];
    int nr;
    u32 *stack;                 /* pile du remplissage */
    int text_x, text_y, close_after;
} P;

static const u32 base_pal[28] = {
    0x000000, 0x404040, 0x7F7F7F, 0x880015, 0xED1C24, 0xFF7F27, 0xFFF200, 0x22B14C, 0x00A2E8, 0x3F48CC, 0xA349A4, 0x5B3A29, 0x0B5394, 0x274E13,
    0xFFFFFF, 0xC3C3C3, 0xE6E6E6, 0xB97A57, 0xFFAEC9, 0xFFC90E, 0xEFE4B0, 0xB5E61D, 0x99D9EA, 0x7092BE, 0xC8BFE7, 0xF4CCCC, 0xCFE2F3, 0xD9EAD3 };

static void std_palette(void) {
    for (int i = 0; i < 28; i++) P.pal[i] = base_pal[i];
    int k = 28;
    for (int r = 0; r < 6; r++) for (int g = 0; g < 6; g++) for (int b = 0; b < 6; b++)
        P.pal[k++] = (r * 51 << 16) | (g * 51 << 8) | (b * 51);
    for (int i = 0; i < 12; i++) { u32 v = 20 + i * 20; P.pal[k++] = v << 16 | v << 8 | v; }
}

/* ---------- géométrie ---------- */
static int can_x(void) { return CX(P.win) + 12; }
static int can_y(void) { return CY(P.win) + MENU_H + RIB_H + 12; }
static int view_w(void) { return CW(P.win) - 24 - 10; }
static int view_h(void) { return CH(P.win) - MENU_H - RIB_H - STAT_H - 24 - 10; }
static void clamp_scroll(void) {
    P.sx = CLAMP(P.sx, 0, MAX(0, P.w - view_w() / P.zoom));
    P.sy = CLAMP(P.sy, 0, MAX(0, P.h - view_h() / P.zoom));
}
static void to_img(int scx, int scy, int *ix, int *iy) {
    *ix = (scx - can_x()) / P.zoom + P.sx; *iy = (scy - can_y()) / P.zoom + P.sy;
    if (scx < can_x()) *ix = P.sx - 1 - (can_x() - scx - 1) / P.zoom;
    if (scy < can_y()) *iy = P.sy - 1 - (can_y() - scy - 1) / P.zoom;
}
/* zone modifiée de l'image -> zone d'écran à redessiner */
static void inval_img(int x0, int y0, int x1, int y1) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    int m = sizes[4] + 2;
    x0 -= m; y0 -= m; x1 += m; y1 += m;
    int sx = can_x() + (x0 - P.sx) * P.zoom, sy = can_y() + (y0 - P.sy) * P.zoom;
    invalidate(sx, sy, (x1 - x0 + 1) * P.zoom, (y1 - y0 + 1) * P.zoom);
}
static void inval_status(void) { invalidate(CX(P.win), CY(P.win) + CH(P.win) - STAT_H, CW(P.win), STAT_H); }

/* ---------- états (annulation) ---------- */
static int st_cap;
static struct state *st_at(int i) { return &P.st[(P.st0 + i) % st_cap]; }
static int st_save(struct state *s) {
    if (!s->px) {
        if (heap_free() >= MAXW * MAXH + 2 * 1024 * 1024) s->px = kalloc(MAXW * MAXH);
        if (!s->px) return 0;
    }
    memcpy(s->px, P.img, P.w * P.h); s->w = P.w; s->h = P.h;
    return 1;
}
static void st_load(struct state *s) { P.w = s->w; P.h = s->h; memcpy(P.img, s->px, P.w * P.h); }
static void commit(void) {                       /* enregistre l'état après une action */
    P.mod = 1;
    if (!st_cap) return;
    P.nst = P.cur + 1;
    if (P.nst == st_cap) { P.st0 = (P.st0 + 1) % st_cap; P.nst--; P.cur--; }
    P.cur++; P.nst++;
    if (!st_save(st_at(P.cur))) {                /* plus de mémoire : on garde moins de niveaux */
        int have = 0;
        for (int i = 0; i < NSTATES; i++) if (P.st[i].px) have++;
        /* réorganise : on recommence avec les tampons déjà alloués, état courant seulement */
        st_cap = have;
        P.st0 = 0; P.nst = 1; P.cur = 0;
        if (st_cap) st_save(&P.st[0]);
    }
}
static void reset_states(void) {
    if (!st_cap) st_cap = NSTATES;
    P.st0 = 0; P.nst = 1; P.cur = 0;
    if (!st_save(st_at(0))) st_cap = 0;          /* pas même un niveau : annulation désactivée */
}
static void restore_cur(void) { if (st_cap) st_load(st_at(P.cur)); }

/* ---------- dessin dans l'image ---------- */
static inline void put(int x, int y, int c) { if ((unsigned)x < (unsigned)P.w && (unsigned)y < (unsigned)P.h) P.img[y * P.w + x] = c; }
static void hspan(int x0, int x1, int y, int c) {
    if ((unsigned)y >= (unsigned)P.h) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= P.w) x1 = P.w - 1;
    if (x0 <= x1) memset(P.img + y * P.w + x0, c, x1 - x0 + 1);
}
static void box(int x0, int y0, int x1, int y1, int c) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; y++) hspan(x0, x1, y, c);
}
static void stamp(int x, int y, int sz, int c, int square) {
    if (sz <= 1) { put(x, y, c); return; }
    int r = sz / 2;
    if (square) { box(x - r, y - r, x - r + sz - 1, y - r + sz - 1, c); return; }
    float rr = sz / 2.0f;
    for (int j = -r - 1; j <= r + 1; j++) {
        float dy = j + 0.5f - (sz & 1 ? 0.5f : 0.0f);
        float h = rr * rr - dy * dy;
        if (h < 0) continue;
        float s; __asm__("fsqrt" : "=t"(s) : "0"(h));
        int a = (int)(s - (sz & 1 ? 0.5f : 0.0f) + 0.5f);
        hspan(x - a + ((sz & 1) ? 0 : 1), x + a, y + j, c);
    }
}
static void line(int x0, int y0, int x1, int y1, int sz, int c, int square) {
    int dx = ABS(x1 - x0), dy = -ABS(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int guard = 0; guard < 4000; guard++) {
        stamp(x0, y0, sz, c, square);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static void rect(int x0, int y0, int x1, int y1, int t, int outline, int fill) {
    if (x0 > x1) { int k = x0; x0 = x1; x1 = k; }
    if (y0 > y1) { int k = y0; y0 = y1; y1 = k; }
    if (fill >= 0) box(x0, y0, x1, y1, fill);
    t = MIN(t, MAX(1, MIN(x1 - x0 + 1, y1 - y0 + 1) / 2 + 1));
    box(x0, y0, x1, y0 + t - 1, outline); box(x0, y1 - t + 1, x1, y1, outline);
    box(x0, y0, x0 + t - 1, y1, outline); box(x1 - t + 1, y0, x1, y1, outline);
}
static int ell_span(float cx, float cy, float a, float b, int y, int *l, int *r) {
    if (a <= 0 || b <= 0) return 0;
    float dy = (y + 0.5f - cy) / b;
    if (dy < -1 || dy > 1) return 0;
    float v = 1 - dy * dy, s;
    __asm__("fsqrt" : "=t"(s) : "0"(v));
    float dx = a * s;
    *l = (int)(cx - dx + 0.5f); *r = (int)(cx + dx - 0.5f);
    return *l <= *r;
}
static void ellipse(int x0, int y0, int x1, int y1, int t, int outline, int fill) {
    if (x0 > x1) { int k = x0; x0 = x1; x1 = k; }
    if (y0 > y1) { int k = y0; y0 = y1; y1 = k; }
    float cx = (x0 + x1 + 1) / 2.0f, cy = (y0 + y1 + 1) / 2.0f, a = (x1 - x0 + 1) / 2.0f, b = (y1 - y0 + 1) / 2.0f;
    for (int y = y0; y <= y1; y++) {
        int l, r, il, ir;
        if (!ell_span(cx, cy, a, b, y, &l, &r)) continue;
        if (ell_span(cx, cy, a - t, b - t, y, &il, &ir)) {
            if (fill >= 0) hspan(il, ir, y, fill);
            hspan(l, il - 1, y, outline); hspan(ir + 1, r, y, outline);
        } else hspan(l, r, y, outline);
    }
}
static void flood(int x, int y, int c) {
    if ((unsigned)x >= (unsigned)P.w || (unsigned)y >= (unsigned)P.h) return;
    int old = P.img[y * P.w + x];
    if (old == c) return;
    if (!P.stack) P.stack = kalloc(65536 * 4);
    int sp = 0;
    P.stack[sp++] = (y << 16) | x;
    while (sp) {
        u32 v = P.stack[--sp];
        int px = v & 0xFFFF, py = v >> 16;
        u8 *row = P.img + py * P.w;
        if (row[px] != old) continue;
        int l = px, r = px;
        while (l > 0 && row[l - 1] == old) l--;
        while (r < P.w - 1 && row[r + 1] == old) r++;
        memset(row + l, c, r - l + 1);
        for (int d = -1; d <= 1; d += 2) {
            int ny = py + d;
            if ((unsigned)ny >= (unsigned)P.h) continue;
            u8 *nr = P.img + ny * P.w;
            int in = 0;
            for (int i = l; i <= r; i++) {
                if (nr[i] == old) { if (!in && sp < 65535) P.stack[sp++] = (ny << 16) | i; in = 1; }
                else in = 0;
            }
        }
    }
}
static void stamp_text(int x, int y, const char *s, int c) {
    const struct font *f = P.size <= 1 ? &font_ui : P.size <= 2 ? &font_big : &font_title;
    int bx = x;
    for (; *s; s++) {
        const struct glyph *g = &f->g[(u8)*s];
        const u8 *px = f->px + g->off;
        for (int j = 0; j < g->h; j++)
            for (int i = 0; i < g->w; i++)
                if (px[j * g->w + i] >= 110) put(bx + g->x + i, y + f->asc + g->y + j, c);
        bx += g->adv;
    }
}

/* ---------- tampon commun : fichiers BMP et transformations ---------- */
#define PAINT_MAXFILE (10 * 1024 * 1024)      /* 1920 x 1200 en 32 bits, avec de la marge */
#define FBUF_SIZE (PAINT_MAXFILE + 64 * 1024)
static u8 *fbuf_p;
static u8 *fbuf(void) {
    u8 *b = fbuf_p;
    if (!b) b = fbuf_p = kalloc_try(FBUF_SIZE);
    if (!b) msgbox(P.win, "Paint", "M\xc3\xa9moire insuffisante pour cette op\xc3\xa9ration. Fermez d'autres applications.", MB_OK, NULL, NULL);
    return b;
}

/* ---------- fichiers BMP ---------- */
static void wr16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static u32 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static u32 rle8(u8 *o, u32 limit) {              /* compression RLE8, lignes de bas en haut ; 0 si trop long */
    u8 *s = o;
    for (int y = P.h - 1; y >= 0; y--) {
        if ((u32)(o - s) + 2 * P.w + 8 > limit) return 0;
        const u8 *row = P.img + y * P.w;
        int x = 0;
        while (x < P.w) {
            int run = 1;
            while (x + run < P.w && run < 255 && row[x + run] == row[x]) run++;
            if (run >= 3 || P.w - x < 3) { *o++ = run; *o++ = row[x]; x += run; continue; }
            int lit = 0;                          /* suite sans répétition : mode absolu */
            while (x + lit < P.w && lit < 255) {
                if (x + lit + 2 < P.w && row[x + lit] == row[x + lit + 1] && row[x + lit] == row[x + lit + 2]) break;
                lit++;
            }
            if (lit < 3) { *o++ = lit; *o++ = row[x]; if (lit > 1) { o[-2] = 1; *o++ = 1; *o++ = row[x + 1]; } x += lit; continue; }
            *o++ = 0; *o++ = lit;
            memcpy(o, row + x, lit); o += lit;
            if (lit & 1) *o++ = 0;
            x += lit;
        }
        *o++ = 0; *o++ = 0;                       /* fin de ligne */
    }
    o[-1] = 1;                                    /* fin de l'image (remplace la dernière fin de ligne) */
    return o - s;
}

static int save_to(int dir, const char *name) {
    u8 *buf = fbuf();
    if (!buf) return 0;
    u32 hdr = 14 + 40 + 1024, stride = (P.w + 3) & ~3;
    u8 *d = buf + hdr;
    u32 n = rle8(d, FBUF_SIZE - hdr), comp = 1;
    if (!n || n >= stride * P.h) {                      /* pas plus petit : sans compression */
        comp = 0; n = stride * P.h;
        for (int y = 0; y < P.h; y++) { memcpy(d + (P.h - 1 - y) * stride, P.img + y * P.w, P.w); memset(d + (P.h - 1 - y) * stride + P.w, 0, stride - P.w); }
    }
    memset(buf, 0, hdr);
    buf[0] = 'B'; buf[1] = 'M';
    wr32(buf + 2, hdr + n); wr32(buf + 10, hdr);
    wr32(buf + 14, 40); wr32(buf + 18, P.w); wr32(buf + 22, P.h); wr16(buf + 26, 1); wr16(buf + 28, 8);
    wr32(buf + 30, comp); wr32(buf + 34, n); wr32(buf + 38, 2835); wr32(buf + 42, 2835); wr32(buf + 46, 256);
    for (int i = 0; i < 256; i++) wr32(buf + 54 + i * 4, P.pal[i] & 0xFFFFFF);
    if (hdr + n > PAINT_MAXFILE) { msgbox(P.win, "Paint", fs_errmsg(E_BIG), MB_OK, NULL, NULL); return 0; }
    int e = fs_write(dir, name, buf, hdr + n);
    if (e < 0) { msgbox(P.win, "Paint", fs_errmsg(fs_err), MB_OK, NULL, NULL); return 0; }
    P.entry = e; P.dir = dir; strlcpy(P.name, name, FS_NAME); P.mod = 0;
    files_refresh_all();
    show_toast("Image enregistr\xc3\xa9""e");
    return 1;
}

static int nearest(u32 c) {
    int best = 0; u32 bd = 0xFFFFFFFF;
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    for (int i = 0; i < 256; i++) {
        int dr = r - (int)((P.pal[i] >> 16) & 255), dg = g - (int)((P.pal[i] >> 8) & 255), db = b - (int)(P.pal[i] & 255);
        u32 d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return best;
}

static int load(int e) {
    u8 *buf = fbuf();
    if (!buf) return 0;
    int n = fs_read(e, buf, PAINT_MAXFILE);
    if (n < 0 && fs_err == E_BIG) { msgbox(P.win, "Paint", "Image trop grande (1920 x 1200 pixels au plus).", MB_OK, NULL, NULL); return 0; }
    if (n < 0) { msgbox(P.win, "Paint", fs_errmsg(fs_err), MB_OK, NULL, NULL); return 0; }
    const char *bad = NULL;
    u32 off = rd32(buf + 10), hs = rd32(buf + 14);
    int w = n >= 54 ? (int)rd32(buf + 18) : 0, h = n >= 54 ? (int)rd32(buf + 22) : 0;
    int bpp = rd16(buf + 28), comp = rd32(buf + 30), top = 0;
    if (n < 54 || buf[0] != 'B' || buf[1] != 'M' || hs < 40) bad = "Ce fichier n'est pas une image BMP valide.";
    else {
        if (h < 0) { h = -h; top = 1; }
        if (w < 1 || h < 1 || w > MAXW || h > MAXH) bad = "Image trop grande (1920 x 1200 pixels au plus).";
        else if (!((bpp == 8 && (comp == 0 || comp == 1)) || ((bpp == 24 || bpp == 32) && comp == 0)))
            bad = "Format BMP non pris en charge (8, 24 ou 32 bits seulement).";
        else if (off >= (u32)n) bad = "Fichier BMP endommag\xc3\xa9.";
    }
    if (bad) { msgbox(P.win, "Paint", bad, MB_OK, NULL, NULL); return 0; }
    std_palette();
    if (bpp == 8) {
        u32 nc = rd32(buf + 46); if (!nc || nc > 256) nc = 256;
        for (u32 i = 0; i < nc; i++) P.pal[i] = rd32(buf + 14 + hs + i * 4) & 0xFFFFFF;
    }
    P.w = w; P.h = h;
    memset(P.img, 0, w * h);
    const u8 *s = buf + off, *end = buf + n;
    if (bpp == 8 && comp == 1) {
        int x = 0, y = h - 1;
        while (s + 1 < end && y >= 0) {
            int a = *s++, b = *s++;
            if (a) { for (int i = 0; i < a; i++, x++) if (x < w) P.img[y * w + x] = b; }
            else if (b == 0) { x = 0; y--; }
            else if (b == 1) break;
            else if (b == 2) { if (s + 1 >= end) break; x += s[0]; y -= s[1]; s += 2; }
            else { for (int i = 0; i < b && s < end; i++, x++) { if (x < w && y >= 0) P.img[y * w + x] = *s; s++; } if (b & 1) s++; }
        }
    } else {
        u32 bp = bpp / 8, stride = (w * bp + 3) & ~3;
        u32 cache_c = 0xFFFFFFFF; int cache_i = 0;
        for (int y = 0; y < h; y++) {
            const u8 *row = s + (top ? y : h - 1 - y) * stride;
            if (row + w * bp > end) break;
            for (int x = 0; x < w; x++) {
                if (bp == 1) { P.img[y * w + x] = row[x]; continue; }
                u32 c = row[x * bp] | row[x * bp + 1] << 8 | row[x * bp + 2] << 16;
                if (c != cache_c) { cache_c = c; cache_i = nearest(c); }
                P.img[y * w + x] = cache_i;
            }
        }
    }
    P.entry = e; P.dir = FE(e)->parent; strlcpy(P.name, FE(e)->name, FS_NAME);
    P.mod = 0; P.sx = P.sy = 0;
    reset_states();
    return 1;
}

/* ---------- titre, nouveau, ouvrir, enregistrer ---------- */
static void update_title(void) {
    char t[96];
    sprintf(t, "%s%s - Paint", P.mod ? "*" : "", P.name[0] ? P.name : "Sans titre");
    win_set_title(P.win, t);
}
static void new_image(int w, int h) {
    P.w = w; P.h = h;
    std_palette();
    memset(P.img, 14, w * h);                     /* blanc */
    P.entry = -1; P.name[0] = 0; P.mod = 0; P.sx = P.sy = 0;
    reset_states();
}
static void saveas_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!P.win) return;
    if (!ok) { P.close_after = 0; return; }
    char nm[FS_NAME]; strlcpy(nm, name, FS_NAME);
    if (!name_has_ext(nm, "bmp") && strlen(nm) < FS_NAME - 5) strlcat(nm, ".bmp", FS_NAME);
    if (save_to(dir, nm)) { update_title(); if (P.close_after) { P.close_after = 0; win_close(P.win); } }
}
static void save_as(void) {
    int d = P.name[0] ? P.dir : fs_find(FS_ROOT, "Documents");
    filedlg(P.win, 1, d < 0 ? FS_ROOT : d, P.name[0] ? P.name : "Sans titre.bmp", saveas_cb, NULL);
}
static void save(void) {
    if (P.name[0] && (P.dir == FS_ROOT || (fs_is_dir(P.dir) && !fs_in_trash(P.dir)))) {
        if (save_to(P.dir, P.name)) { update_title(); if (P.close_after) { P.close_after = 0; win_close(P.win); } }
    } else save_as();
}
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !P.win) return;
    int e = fs_find(dir, name);
    if (e >= 0 && load(e)) { update_title(); clamp_scroll(); win_invalidate(P.win); }
}
static int pending;                               /* action après « Enregistrer ? » : 1 nouveau, 2 ouvrir */
static void ask_cb(int r, void *ctx) {
    (void)ctx;
    if (r == R_CANCEL) return;
    if (r == R_YES) { save(); if (P.mod) return; }
    if (pending == 1) { new_image(640, 480); update_title(); win_invalidate(P.win); }
    else { int d = P.name[0] ? P.dir : fs_find(FS_ROOT, "Documents"); filedlg(P.win, 0, d < 0 ? FS_ROOT : d, "", open_cb, NULL); }
}
static void ask_then(int what) {
    pending = what;
    if (P.mod) msgbox(P.win, "Paint", "Voulez-vous enregistrer les modifications de l'image ?", MB_YESNOCANCEL, ask_cb, NULL);
    else ask_cb(R_NO, NULL);
}

/* ---------- opérations sur l'image ---------- */
static int parse_size(const char *text, int *w, int *h, const char *title) {
    const char *p = text; *w = *h = 0;
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9' && *w < 100000) *w = *w * 10 + *p++ - '0';
    while (*p && (*p < '0' || *p > '9')) p++;
    while (*p >= '0' && *p <= '9' && *h < 100000) *h = *h * 10 + *p++ - '0';
    if (*w < 1 || *h < 1 || *w > MAXW || *h > MAXH) {
        msgbox(P.win, title, "Taille invalide : de 1 x 1 \xc3\xa0 1920 x 1200 pixels.", MB_OK, NULL, NULL);
        return 0;
    }
    return 1;
}
/* taille du canevas : l'image garde sa place en haut à gauche, le reste prend la couleur de fond */
static void canvas_size(int w, int h) {
    if (w == P.w && h == P.h) return;
    u8 *tmp = fbuf(); if (!tmp) return;
    memcpy(tmp, P.img, P.w * P.h);
    int ow = P.w, oh = P.h;
    P.w = w; P.h = h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) P.img[y * w + x] = (x < ow && y < oh) ? tmp[y * ow + x] : P.c2;
    commit(); clamp_scroll(); update_title(); win_invalidate(P.win);
}
/* redimensionner : l'image est étirée ou réduite (pixel le plus proche) */
static void scale_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    int w, h;
    if (!ok || !P.win || !parse_size(text, &w, &h, "Redimensionner l'image")) return;
    if (w == P.w && h == P.h) return;
    u8 *tmp = fbuf(); if (!tmp) return;
    memcpy(tmp, P.img, P.w * P.h);
    int ow = P.w, oh = P.h;
    P.w = w; P.h = h;
    for (int y = 0; y < h; y++) {
        const u8 *row = tmp + (y * oh / h) * ow;
        for (int x = 0; x < w; x++) P.img[y * w + x] = row[x * ow / w];
    }
    commit(); clamp_scroll(); update_title(); win_invalidate(P.win);
}
static void resize_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    int w, h;
    if (!ok || !P.win || !parse_size(text, &w, &h, "Taille du canevas")) return;
    canvas_size(w, h);
}
static void transform(int k) {                    /* 1 miroir horizontal, 2 vertical, 3 rotation à droite */
    u8 *tmp = fbuf(); if (!tmp) return;
    memcpy(tmp, P.img, P.w * P.h);
    int w = P.w, h = P.h;
    if (k == 3) {
        if (h > MAXW || w > MAXH) { msgbox(P.win, "Paint", "Image trop large pour \xc3\xaatre pivot\xc3\xa9""e (1200 pixels de large au plus).", MB_OK, NULL, NULL); return; }
        P.w = h; P.h = w;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) P.img[x * P.w + (h - 1 - y)] = tmp[y * w + x];
    } else
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            P.img[y * w + x] = k == 1 ? tmp[y * w + (w - 1 - x)] : tmp[(h - 1 - y) * w + x];
    commit(); clamp_scroll(); update_title(); win_invalidate(P.win);
}
static void undo(int dir) {
    int n = P.cur + dir;
    if (n < 0 || n >= P.nst) return;
    P.cur = n; restore_cur(); P.mod = 1;
    clamp_scroll(); update_title(); win_invalidate(P.win);
}

/* ---------- menus ---------- */
enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_CLOSE, M_UNDO, M_REDO, M_RESIZE, M_FLIPH, M_FLIPV, M_ROT, M_CLEAR, M_SCALE,
       M_Z1, M_Z2, M_Z4, M_Z8 };
static struct menu_item m_file[] = {
    { "Nouveau\tCtrl+N", M_NEW, 0 }, { "Ouvrir...\tCtrl+O", M_OPEN, 0 },
    { "Enregistrer\tCtrl+S", M_SAVE, 0 }, { "Enregistrer sous...", M_SAVEAS, 0 }, { "", 0, MI_SEP },
    { "Fermer\tAlt+F4", M_CLOSE, 0 } };
static struct menu_item m_edit[] = { { "Annuler\tCtrl+Z", M_UNDO, 0 }, { "R\xc3\xa9tablir\tCtrl+Y", M_REDO, 0 } };
static struct menu_item m_img[] = {
    { "Taille du canevas...\tCtrl+E", M_RESIZE, 0 }, { "Redimensionner l'image...\tCtrl+R", M_SCALE, 0 }, { "", 0, MI_SEP },
    { "Miroir horizontal", M_FLIPH, 0 }, { "Miroir vertical", M_FLIPV, 0 },
    { "Faire pivoter de 90\xc2\xb0", M_ROT, 0 }, { "", 0, MI_SEP }, { "Effacer l'image", M_CLEAR, 0 } };
static struct menu_item m_view[] = {
    { "Zoom 100 %", M_Z1, 0 }, { "Zoom 200 %", M_Z2, 0 }, { "Zoom 400 %", M_Z4, 0 }, { "Zoom 800 %", M_Z8, 0 } };
static const struct mbar_menu pt_bar[] = { { "Fichier", m_file, 6 }, { "\xc3\x89""dition", m_edit, 2 }, { "Image", m_img, 9 }, { "Affichage", m_view, 4 } };
static struct menubar pt_mb;

static void pt_prepare(void *ctx) {
    (void)ctx;
    m_edit[0].flags = P.cur > 0 ? 0 : MI_OFF; m_edit[1].flags = P.cur < P.nst - 1 ? 0 : MI_OFF;
    for (int i = 0; i < 4; i++) m_view[i].flags = P.zoom == (1 << i) ? MI_CHECK : 0;
}
static void set_zoom(int z) {
    int cx = P.sx + view_w() / P.zoom / 2, cy = P.sy + view_h() / P.zoom / 2;
    P.zoom = z;
    P.sx = cx - view_w() / z / 2; P.sy = cy - view_h() / z / 2;
    clamp_scroll(); win_invalidate(P.win);
}
static void do_menu(int id, void *ctx) {
    (void)ctx;
    if (!P.win) return;
    switch (id) {
    case M_NEW: ask_then(1); break;
    case M_OPEN: ask_then(2); break;
    case M_SAVE: save(); break;
    case M_SAVEAS: save_as(); break;
    case M_CLOSE: win_close(P.win); break;
    case M_UNDO: undo(-1); break;
    case M_REDO: undo(1); break;
    case M_RESIZE: { static char s[24]; sprintf(s, "%dx%d", P.w, P.h);
        inputbox(P.win, "Taille du canevas", "Largeur x hauteur en pixels (1920 x 1200 au plus) :", s, resize_cb, NULL); break; }
    case M_SCALE: { static char s[24]; sprintf(s, "%dx%d", P.w, P.h);
        inputbox(P.win, "Redimensionner l'image", "Nouvelle taille en pixels (largeur x hauteur) :", s, scale_cb, NULL); break; }
    case M_FLIPH: transform(1); break;
    case M_FLIPV: transform(2); break;
    case M_ROT: transform(3); break;
    case M_CLEAR: memset(P.img, P.c2, P.w * P.h); commit(); update_title(); win_invalidate(P.win); break;
    case M_Z1: set_zoom(1); break;
    case M_Z2: set_zoom(2); break;
    case M_Z4: set_zoom(4); break;
    case M_Z8: set_zoom(8); break;
    }
}
static void text_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !P.win || !text[0]) return;
    stamp_text(P.text_x, P.text_y, text, P.c1);
    commit(); update_title(); win_invalidate(P.win);
}

/* ---------- zones cliquables ---------- */
static void reg(int id, int x, int y, int w, int h) {
    if (P.nr < MAXREG) P.r[P.nr++] = (struct reg){ id, x - CX(P.win), y - CY(P.win), w, h };
}
static int reg_at(int mx, int my) {
    for (int i = P.nr - 1; i >= 0; i--) if (ui_hit(mx, my, P.r[i].x, P.r[i].y, P.r[i].w, P.r[i].h)) return P.r[i].id;
    return -1;
}

/* ---------- icônes des outils ---------- */
static void tool_glyph(int t, int cx, int cy, color c) {
    switch (t) {
    case T_PENCIL: gfx_line(cx - 7, cy + 7, cx + 5, cy - 5, 3.0f, c); gfx_line(cx - 8, cy + 8, cx - 6, cy + 6, 1.2f, c); break;
    case T_BRUSH: gfx_line(cx + 7, cy - 8, cx - 1, cy + 1, 2.2f, c); gfx_circle(cx - 4, cy + 4, 4, c); break;
    case T_ERASER: gfx_line(cx - 6, cy + 4, cx + 2, cy - 4, 7.0f, c); gfx_line(cx - 8, cy + 8, cx + 8, cy + 8, 1.2f, c); break;
    case T_FILL: gfx_round_border(cx - 7, cy - 5, 11, 11, 2, c); gfx_line(cx - 7, cy - 5, cx - 2, cy - 10, 1.4f, c); gfx_circle(cx + 7, cy + 5, 2, c); break;
    case T_PICK: gfx_line(cx - 7, cy + 7, cx + 3, cy - 3, 2.0f, c); gfx_circle(cx + 5, cy - 5, 3, c); break;
    case T_TEXT: gfx_text(&font_title, cx - 6, cy - 12, c, "A"); break;
    case T_LINE: gfx_line(cx - 7, cy + 7, cx + 7, cy - 7, 1.6f, c); break;
    case T_RECT: gfx_round_border(cx - 8, cy - 6, 16, 12, 1, c); break;
    case T_ELLIPSE: gfx_ring(cx, cy, 8, 1, c); break;
    }
}

/* ---------- dessin de la fenêtre ---------- */
static void handle(int id, int hx, int hy) {   /* petite poignée carrée */
    gfx_fill(hx - 1, hy - 1, 9, 9, P.hover == id ? T.accent : T.text3);
    gfx_fill(hx, hy, 7, 7, P.hover == id ? T.accent : HEX(0xFFFFFF));
    reg(id, hx - 5, hy - 5, 17, 17);
}
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    P.nr = 0;
    clamp_scroll();
    gfx_fill(x, y, W, MENU_H + RIB_H, T.win);
    /* ruban */
    int ry = y + MENU_H;
    gfx_round(x + 8, ry + 2, W - 16, RIB_H - 8, 8, T.dark ? HEX(0x2C2C2C) : HEX(0xFFFFFF));
    gfx_round_border(x + 8, ry + 2, W - 16, RIB_H - 8, 8, T.card_border);
    int gx = x + 20;
    /* outils : 2 rangées */
    for (int t = 0; t < NTOOLS; t++) {
        int bx = gx + (t % 5) * 34, by = ry + 8 + (t / 5) * 30;
        if (P.tool == t) gfx_round(bx, by, 32, 28, 4, T.sel);
        else if (P.hover == 100 + t) gfx_round(bx, by, 32, 28, 4, T.hover);
        tool_glyph(t, bx + 16, by + 14, T.text);
        reg(100 + t, bx, by, 32, 28);
    }
    gx += 5 * 34 + 12;
    gfx_fill(gx, ry + 10, 1, RIB_H - 24, T.sep);
    gx += 12;
    /* forme : contour ou rempli */
    for (int i = 0; i < 2; i++) {
        int bx = gx, by = ry + 8 + i * 30, bw = 80;
        if (P.filled == i) gfx_round(bx, by, bw, 28, 4, T.sel);
        else if (P.hover == 120 + i) gfx_round(bx, by, bw, 28, 4, T.hover);
        if (i) { gfx_round(bx + 8, by + 7, 16, 14, 2, P.pal[P.c2] | 0xFF000000); gfx_round_border(bx + 8, by + 7, 16, 14, 2, T.text); }
        else gfx_round_border(bx + 8, by + 7, 16, 14, 2, T.text);
        gfx_text(&font_ui, bx + 30, by + 7, T.text, i ? "Rempli" : "Contour");
        reg(120 + i, bx, by, bw, 28);
    }
    gx += 92;
    gfx_fill(gx, ry + 10, 1, RIB_H - 24, T.sep);
    gx += 12;
    /* tailles */
    for (int i = 0; i < 5; i++) {
        int bx = gx + i * 30, by = ry + 8;
        if (P.size == i) gfx_round(bx, by, 28, 58, 4, T.sel);
        else if (P.hover == 130 + i) gfx_round(bx, by, 28, 58, 4, T.hover);
        int d = sizes[i];
        if (d <= 1) gfx_fill(bx + 14, by + 22, 1, 1, T.text); else gfx_circle(bx + 14, by + 22, d / 2 + 1, T.text);
        char s[4]; sprintf(s, "%d", d);
        gfx_text(&font_sm, bx + 14 - text_w(&font_sm, s) / 2, by + 40, T.text2, s);
        reg(130 + i, bx, by, 28, 58);
    }
    gx += 5 * 30 + 8;
    gfx_fill(gx, ry + 10, 1, RIB_H - 24, T.sep);
    gx += 12;
    /* couleurs 1 et 2 */
    for (int i = 0; i < 2; i++) {
        int bx = gx + i * 46, by = ry + 6;
        int sel = (i == 0);
        gfx_round(bx, by, 40, 40, 6, sel ? T.sel : 0);
        gfx_circle(bx + 20, by + 20, 14, (i ? P.pal[P.c2] : P.pal[P.c1]) | 0xFF000000);
        gfx_ring(bx + 20, by + 20, 14, 1, T.text3);
        gfx_text(&font_sm, bx + 20 - 8, by + 46, T.text2, i ? "Fond" : "Trait");
        reg(140 + i, bx, by, 40, 40);
    }
    gx += 2 * 46 + 6;
    /* palette */
    for (int i = 0; i < 28; i++) {
        int bx = gx + (i % 14) * 24, by = ry + 10 + (i / 14) * 26;
        int c = P.pal[i] | 0xFF000000;
        if (P.hover == 200 + i) gfx_round(bx - 2, by - 2, 24, 24, 5, T.hover);
        gfx_circle(bx + 10, by + 10, 9, c);
        gfx_ring(bx + 10, by + 10, 9, 1, T.dark ? RGBA(255, 255, 255, 50) : RGBA(0, 0, 0, 50));
        if (i == P.c1) gfx_ring(bx + 10, by + 10, 11, 2, T.accent);
        reg(200 + i, bx - 2, by - 2, 24, 24);
    }
    gx += 14 * 24 + 4;
    if (gx + 32 < x + W - 8) {
        if (P.hover == 150 || P.more) gfx_round(gx, ry + 8, 32, 54, 4, T.hover);
        gfx_text(&font_title, gx + 9, ry + 22, T.text, "+");
        reg(150, gx, ry + 8, 32, 54);
    }
    /* zone de travail */
    int ay = y + MENU_H + RIB_H, ah = H - MENU_H - RIB_H - STAT_H;
    gfx_fill(x, ay, W, ah, T.dark ? HEX(0x161616) : HEX(0xE5E9EF));
    int cx = can_x(), cy = can_y(), vw = MIN(view_w(), (P.w - P.sx) * P.zoom), vh = MIN(view_h(), (P.h - P.sy) * P.zoom);
    gfx_shadow(cx, cy, vw, vh, 0, 10, 50);
    struct rect old = gfx_get_clip(), cr = { cx, cy, vw, vh };
    if (rect_intersect(&cr, old)) {
        for (int sy = cr.y; sy < cr.y + cr.h; sy++) {
            int iy = P.sy + (sy - cy) / P.zoom;
            const u8 *row = P.img + iy * P.w;
            u32 *d = bb + sy * scr_w;
            for (int sx = cr.x; sx < cr.x + cr.w; sx++) d[sx] = P.pal[row[P.sx + (sx - cx) / P.zoom]];
        }
        if (P.zoom >= 4)                          /* grille de pixels */
            for (int sy = cr.y; sy < cr.y + cr.h; sy++) {
                u32 *d = bb + sy * scr_w;
                if (((sy - cy) % P.zoom) == 0) { for (int sx = cr.x; sx < cr.x + cr.w; sx++) d[sx] = blend(d[sx], 0x808080, 60); }
                else for (int sx = cr.x + ((P.zoom - (cr.x - cx) % P.zoom) % P.zoom); sx < cr.x + cr.w; sx += P.zoom) d[sx] = blend(d[sx], 0x808080, 60);
            }
    }
    /* poignées du canevas : bord droit, bord bas et coin (glisser pour changer la taille) */
    if (P.drawing == 2) {                       /* aperçu de la nouvelle taille : cadre en pointillés */
        struct rect wa = { x, ay, W, ah }, oc = gfx_get_clip();
        if (rect_intersect(&wa, oc)) {
            gfx_clip_rect(wa);
            int ox = cx - P.sx * P.zoom, oy = cy - P.sy * P.zoom, nw = P.lx * P.zoom, nh = P.ly * P.zoom;
            color dc = T.dark ? HEX(0xFFFFFF) : HEX(0x202020);
            for (int i = 0; i < nw; i += 8) { gfx_fill(ox + i, oy - 1, MIN(4, nw - i), 1, dc); gfx_fill(ox + i, oy + nh, MIN(4, nw - i), 1, dc); }
            for (int i = 0; i < nh; i += 8) { gfx_fill(ox - 1, oy + i, 1, MIN(4, nh - i), dc); gfx_fill(ox + nw, oy + i, 1, MIN(4, nh - i), dc); }
            gfx_clip_rect(oc);
        }
    } else {
        int ex = (P.w - P.sx) * P.zoom <= view_w(), ey = (P.h - P.sy) * P.zoom <= view_h();
        int hx = cx + vw + 2, hy = cy + vh + 2;
        if (ex) handle(161, hx, cy + vh / 2 - 3);
        if (ey) handle(162, cx + vw / 2 - 3, hy);
        if (ex && ey) handle(160, hx, hy);
    }
    /* barres de défilement */
    if (P.w * P.zoom > view_w()) {
        int tw = MAX(30, view_w() * view_w() / (P.w * P.zoom)), tx = cx + (view_w() - tw) * P.sx / MAX(1, P.w - view_w() / P.zoom);
        gfx_round(tx, ay + ah - 8, tw, 4, 2, T.text3);
    }
    if (P.h * P.zoom > view_h()) ui_scrollbar(x + W - 9, cy, view_h(), P.h, view_h() / P.zoom, P.sy);
    /* panneau « plus de couleurs » */
    if (P.more) {
        int pw = 14 + 18 * 14 + 14, ph = 36 + 13 * 14 + 30;
        int px = MAX(x + 8, x + W - pw - 16), py = ay + 4;
        gfx_shadow(px, py, pw, ph, 8, 16, 60);
        gfx_round(px, py, pw, ph, 8, T.menu | 0xFF000000);
        gfx_round_border(px, py, pw, ph, 8, T.card_border);
        gfx_text(&font_uib, px + 14, py + 10, T.text, "Plus de couleurs");
        reg(399, px, py, pw, ph);                 /* fond du panneau : absorbe les clics */
        for (int i = 0; i < 228; i++) {
            int k = 28 + i, col = i % 18, row = i / 18;
            int bx = px + 14 + col * 14, by = py + 36 + row * 14;
            gfx_fill(bx, by, 13, 13, P.pal[k] | 0xFF000000);
            if (k == P.c1) gfx_round_border(bx - 1, by - 1, 15, 15, 1, T.accent);
            reg(400 + k, bx, by, 14, 14);
        }
        gfx_text(&font_sm, px + 14, py + ph - 22, T.text2, "Clic gauche : trait   \xc2\xb7   clic droit : fond");
    }
    /* barre d'état */
    int sy = y + H - STAT_H;
    gfx_round_ex(x, sy, W, STAT_H, w->max ? 0 : 8, T.win, 12);
    gfx_fill(x, sy, W, 1, T.sep);
    char s[64];
    if (P.inside) { sprintf(s, "%d, %d px", P.mx, P.my); gfx_text(&font_sm, x + 14, sy + 6, T.text2, s); }
    if (P.drawing == 2) { sprintf(s, "Nouvelle taille : %d x %d px", P.lx, P.ly); gfx_text(&font_uib, x + 140, sy + 5, T.text, s); }
    else { sprintf(s, "%d x %d px", P.w, P.h); gfx_text(&font_sm, x + 140, sy + 6, T.text2, s); }
    if (P.drawing != 2) gfx_text(&font_sm, x + 260, sy + 6, T.text3, tool_names[P.tool]);
    sprintf(s, "%d %%", P.zoom * 100);
    int zx = x + W - 150;
    if (P.hover == 170) gfx_round(zx, sy + 2, 24, 22, 4, T.hover);
    gfx_text(&font_uib, zx + 8, sy + 4, T.text, "-");
    reg(170, zx, sy + 2, 24, 22);
    gfx_text(&font_sm, zx + 62 - text_w(&font_sm, s) / 2, sy + 6, T.text, s);
    if (P.hover == 171) gfx_round(zx + 100, sy + 2, 24, 22, 4, T.hover);
    gfx_text(&font_uib, zx + 107, sy + 4, T.text, "+");
    reg(171, zx + 100, sy + 2, 24, 22);
}

/* ---------- souris ---------- */
static int canvas_hit(int mx, int my) {
    int sx = CX(P.win) + mx, sy = CY(P.win) + my;
    int vw = MIN(view_w(), (P.w - P.sx) * P.zoom), vh = MIN(view_h(), (P.h - P.sy) * P.zoom);
    return ui_hit(sx, sy, can_x(), can_y(), vw, vh);
}
static void apply_shape(int ix, int iy) {        /* aperçu : on repart de l'état enregistré */
    restore_cur();
    int c = P.btn == 2 ? P.c2 : P.c1, f = P.btn == 2 ? P.c1 : P.c2;
    int t = sizes[P.size];
    if (P.tool == T_LINE) line(P.x0, P.y0, ix, iy, t, c, 0);
    else if (P.tool == T_RECT) rect(P.x0, P.y0, ix, iy, t, c, P.filled ? f : -1);
    else ellipse(P.x0, P.y0, ix, iy, t, c, P.filled ? f : -1);
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    int id = reg_at(mx, my);
    int ix, iy;
    to_img(CX(w) + mx, CY(w) + my, &ix, &iy);
    int on_canvas = canvas_hit(mx, my) && id < 0;
    if (ev == EV_LEAVE) { id = -1; if (P.inside) { P.inside = 0; inval_status(); } }
    if (ev == EV_MOVE && on_canvas != P.inside) { P.inside = on_canvas; inval_status(); }
    if (on_canvas && (ix != P.mx || iy != P.my)) { P.mx = ix; P.my = iy; inval_status(); }

    if (ev == EV_DOWN || ev == EV_RDOWN) {
        int right = ev == EV_RDOWN;
        if (P.more && id >= 400) { if (right) P.c2 = id - 400; else P.c1 = id - 400; win_invalidate(w); return 0; }
        if (P.more && id != 150) { P.more = 0; win_invalidate(w); if (id == 399) return 0; }
        if (id >= 100 && id < 100 + NTOOLS) { P.tool = id - 100; return 1; }
        if (id == 120 || id == 121) { P.filled = id - 120; return 1; }
        if (id >= 130 && id < 135) { P.size = id - 130; return 1; }
        if (id == 141) { int t = P.c1; P.c1 = P.c2; P.c2 = t; return 1; }
        if (id >= 200 && id < 228) { if (right) P.c2 = id - 200; else P.c1 = id - 200; return 1; }
        if (id == 150) { P.more = !P.more; return 1; }
        if (id == 170 || id == 171) { int z = P.zoom; z = id == 170 ? MAX(1, z / 2) : MIN(8, z * 2); set_zoom(z); return 1; }
        if (id >= 160 && id <= 162 && !right) { P.drawing = 2; P.rs = id - 160; P.btn = 1; P.lx = P.w; P.ly = P.h; P.x0 = ix - P.w; P.y0 = iy - P.h; return 1; }   /* taille du canevas à la souris */
        if (!on_canvas) return 0;
        P.btn = right ? 2 : 1;
        int c = right ? P.c2 : P.c1;
        switch (P.tool) {
        case T_PICK: { int k = P.img[iy * P.w + ix]; if (right) P.c2 = k; else P.c1 = k; win_invalidate(w); return 0; }
        case T_FILL: flood(ix, iy, c); commit(); update_title(); win_invalidate(w); return 0;
        case T_TEXT:
            P.text_x = ix; P.text_y = iy;
            inputbox(w, "Texte", "Texte \xc3\xa0 \xc3\xa9""crire (taille selon l'\xc3\xa9paisseur choisie) :", "", text_cb, NULL);
            return 0;
        }
        P.drawing = 1; P.x0 = P.lx = ix; P.y0 = P.ly = iy;
        if (P.tool == T_PENCIL) put(ix, iy, c);
        else if (P.tool == T_BRUSH) stamp(ix, iy, sizes[P.size], c, 0);
        else if (P.tool == T_ERASER) stamp(ix, iy, sizes[P.size] * 2 + 2, P.btn == 2 ? P.c1 : P.c2, 1);
        else if (st_cap) apply_shape(ix, iy);   /* sans mémoire d'annulation, la forme est tracée au relâchement */
        inval_img(ix, iy, ix, iy);
        return 0;
    }
    if (ev == EV_MOVE && P.drawing == 2) {           /* poignée : nouvelle taille */
        int nw = P.rs == 2 ? P.w : CLAMP(ix - P.x0, 1, MAXW), nh = P.rs == 1 ? P.h : CLAMP(iy - P.y0, 1, MAXH);
        if (nw != P.lx || nh != P.ly) { P.lx = nw; P.ly = nh; win_invalidate(w); }
        return 0;
    }
    if (ev == EV_MOVE && P.drawing == 1 && (arg & 3)) {
        int c = P.btn == 2 ? P.c2 : P.c1;
        if (P.tool == T_PENCIL) line(P.lx, P.ly, ix, iy, 1, c, 0);
        else if (P.tool == T_BRUSH) line(P.lx, P.ly, ix, iy, sizes[P.size], c, 0);
        else if (P.tool == T_ERASER) line(P.lx, P.ly, ix, iy, sizes[P.size] * 2 + 2, P.btn == 2 ? P.c1 : P.c2, 1);
        else {
            if (!st_cap) { P.lx = ix; P.ly = iy; return 0; }
            apply_shape(ix, iy);
            int ax = MIN(P.x0, MIN(P.lx, ix)), bx = MAX(P.x0, MAX(P.lx, ix)), ay = MIN(P.y0, MIN(P.ly, iy)), by = MAX(P.y0, MAX(P.ly, iy));
            inval_img(ax, ay, bx, by);
            P.lx = ix; P.ly = iy;
            return 0;
        }
        inval_img(P.lx, P.ly, ix, iy);
        P.lx = ix; P.ly = iy;
        return 0;
    }
    if (ev == EV_UP && P.drawing) {
        if (P.drawing == 2) {
            P.drawing = 0;
            if (P.lx > 0 && P.ly > 0) canvas_size(P.lx, P.ly);
            win_invalidate(w);
            return 1;
        }
        P.drawing = 0;
        if (!st_cap && P.tool >= T_LINE) { apply_shape(P.lx, P.ly); win_invalidate(w); }
        commit(); update_title();
        return 0;
    }
    if (ev == EV_WHEEL) {
        P.sy -= arg * 20 / P.zoom;
        clamp_scroll();
        return 1;
    }
    if (ev == EV_MOVE || ev == EV_LEAVE) {
        if (id != P.hover) {
            int old = P.hover; P.hover = id;
            if ((old >= 0 && old < 300) || (id >= 0 && id < 300) || old >= 400 || id >= 400) return 1;
        }
    }
    return 0;
}

static void key(struct window *w, struct key_event *k) {
    if (P.drawing == 2 && k->code == K_ESC) { P.drawing = 0; win_invalidate(w); return; }   /* annule le redimensionnement */
    if (k->mods & MOD_CTRL) {
        switch (k->ch) {
        case 'z': undo(-1); return;
        case 'y': undo(1); return;
        case 's': save(); return;
        case 'o': ask_then(2); return;
        case 'n': ask_then(1); return;
        case 'e': do_menu(M_RESIZE, NULL); return;
        case 'r': do_menu(M_SCALE, NULL); return;
        case 'w': win_close(w); return;
        }
        return;
    }
    int step = 40 / P.zoom + 1;
    switch (k->code) {
    case K_UP: P.sy -= step; break;
    case K_DOWN: P.sy += step; break;
    case K_LEFT: P.sx -= step; break;
    case K_RIGHT: P.sx += step; break;
    case K_ESC: if (P.more) P.more = 0; break;
    default:
        switch (k->ch) {                          /* raccourcis des outils */
        case 'p': P.tool = T_PENCIL; break;
        case 'b': P.tool = T_BRUSH; break;
        case 'e': P.tool = T_ERASER; break;
        case 'f': P.tool = T_FILL; break;
        case 'i': P.tool = T_PICK; break;
        case 't': P.tool = T_TEXT; break;
        case 'l': P.tool = T_LINE; break;
        case 'r': P.tool = T_RECT; break;
        case 'o': P.tool = T_ELLIPSE; break;
        case '+': set_zoom(MIN(8, P.zoom * 2)); return;
        case '-': set_zoom(MAX(1, P.zoom / 2)); return;
        default: return;
        }
    }
    clamp_scroll();
    win_invalidate(w);
}

/* ---------- fermeture ---------- */
static void paint_free(void);
static void close_cb(int r, void *ctx) {
    (void)ctx;
    if (!P.win) return;
    if (r == R_YES) { P.close_after = 1; save(); }
    else if (r == R_NO) { P.mod = 0; win_close(P.win); }
}
static int close(struct window *w) {
    if (P.mod) {
        static char q[128];
        sprintf(q, "Voulez-vous enregistrer les modifications apport\xc3\xa9""es \xc3\xa0 \xc2\xab %s \xc2\xbb ?", P.name[0] ? P.name : "Sans titre");
        msgbox(w, "Paint", q, MB_YESNOCANCEL, close_cb, NULL);
        return 0;
    }
    P.win = NULL;
    paint_free();
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, NULL };

int paint_unsaved(void) { return P.win && P.mod; }

static void paint_free(void) {                    /* rend toute la mémoire de Paint */
    kfree(P.img); P.img = NULL;
    for (int i = 0; i < NSTATES; i++) { kfree(P.st[i].px); P.st[i].px = NULL; }
    kfree(P.stack); P.stack = NULL;
    kfree(fbuf_p); fbuf_p = NULL;
    st_cap = 0;
}
u32 paint_mem(void) {
    if (!P.win) return 0;
    u32 n = (P.img ? MAXW * MAXH : 0) + (P.stack ? 65536 * 4 : 0) + (fbuf_p ? FBUF_SIZE : 0);
    for (int i = 0; i < NSTATES; i++) if (P.st[i].px) n += MAXW * MAXH;
    return n;
}

void paint_open(int entry) {
    if (P.win) {
        win_focus(P.win);
        if (entry >= 0) {
            if (P.mod) { show_toast("Enregistrez ou fermez l'image en cours d'abord"); return; }
            if (load(entry)) { update_title(); win_invalidate(P.win); }
        }
        return;
    }
    if (!P.img) P.img = kalloc_try(MAXW * MAXH);
    if (!P.img) { show_toast("M\xc3\xa9moire insuffisante pour ouvrir Paint"); return; }
    P.tool = T_BRUSH; P.size = 1; P.filled = 0; P.c1 = 0; P.c2 = 14; P.zoom = 1;
    P.hover = P.press = -1; P.more = 0; P.drawing = 0;
    new_image(640, 480);
    P.win = win_create(APP_PAINT, "Sans titre - Paint", IC_PAINT, 1000, 720 + MBAR_H, &ops, NULL);
    if (!P.win) return;
    P.win->minw = 640; P.win->minh = 420 + MBAR_H;
    pt_mb = (struct menubar){ pt_bar, 4, do_menu, pt_prepare, NULL, -1, -1 };
    P.win->mbar = &pt_mb;
    if (entry >= 0 && !load(entry)) new_image(640, 480);
    update_title();
}
