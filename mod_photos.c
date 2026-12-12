/* mod_photos.c - Photos : visionneuse d'images JPEG, PNG, GIF (animés aussi) et BMP
 *
 * Décodage par stb_image (ext_stb.c). Ajusté à la fenêtre ou zoomé, déplacement à la souris,
 * rotation, image précédente et suivante du même dossier, diaporama.
 * Fait partie du module complémentaire (ext.c). */
#include "ui.h"
#include "version.h"

unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *x, int *y, int *comp, int req);
unsigned char *stbi_load_gif_from_memory(const unsigned char *buf, int len, int **delays, int *x, int *y, int *z, int *comp, int req);
void stbi_image_free(void *p);
const char *stbi_failure_reason(void);
void free(void *p);

#define BAR_H 48
#define BG HEX(0x1C1C1C)
#define BARC HEX(0x2B2B2B)
#define MAXLIST 1024

static struct {
    struct window *win;
    int entry, dir;
    u16 list[MAXLIST]; int nlist, cur;
    u32 *img; int iw, ih;                       /* image affichée (une image du GIF) */
    u32 *frames; int nframes, frame; int *delays; u32 next_ms;
    float zoom; int fit;                        /* fit : ajustée à la fenêtre */
    int px, py;                                 /* décalage (déplacement à la souris) */
    u32 *sc; int sw, sh; float sc_zoom;         /* image réduite (zoom < 1) */
    int drag, dx0, dy0, px0, py0;
    int hover, press;
    int show; u32 show_next;                    /* diaporama */
    char name[FS_NAME * 7], err[160];
} P;

/* ---------- chargement ---------- */
static void drop(void) {
    kfree(P.sc); P.sc = NULL;
    if (P.frames) { kfree(P.frames); P.frames = NULL; }
    else kfree(P.img);
    P.img = NULL; P.nframes = 0;
    if (P.delays) { free(P.delays); P.delays = NULL; }
}
static u32 *to_pixels(u8 *rgba, int n) {        /* RVBA -> 0x00RRVVBB, sur fond sombre si transparent */
    u32 *o = kalloc_try((u32)n * 4);
    if (!o) return NULL;
    for (int i = 0; i < n; i++) {
        u32 r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
        if (a < 255) { r = (r * a + 0x1C * (255 - a)) / 255; g = (g * a + 0x1C * (255 - a)) / 255; b = (b * a + 0x1C * (255 - a)) / 255; }
        o[i] = r << 16 | g << 8 | b;
    }
    return o;
}
static void load(int e) {
    drop();
    P.entry = e; P.err[0] = 0;
    P.fit = 1; P.px = P.py = 0; P.frame = 0;
    strlcpy(P.name, fs_name(e), sizeof P.name);
    int n;
    u8 *data = fs_load(e, 128u * 1024 * 1024, &n);
    if (!data) { sprintf(P.err, "Impossible d'ouvrir ce fichier : %s", fs_errmsg(fs_err)); return; }
    int w, h, c, z = 1;
    u8 *px = NULL;
    if (name_has_ext(P.name, "gif")) px = stbi_load_gif_from_memory(data, n, &P.delays, &w, &h, &z, &c, 4);
    else px = stbi_load_from_memory(data, n, &w, &h, &c, 4);
    kfree(data);
    if (!px) { sprintf(P.err, "Cette image n'a pas pu \xc3\xaatre lue (%s).", stbi_failure_reason() ? stbi_failure_reason() : "format inconnu"); return; }
    if ((u32)w * h * z > 60u * 1000 * 1000) { stbi_image_free(px); strcpy(P.err, "Image trop grande."); return; }
    u32 *all = to_pixels(px, w * h * z);
    stbi_image_free(px);
    if (!all) { strcpy(P.err, "M\xc3\xa9moire insuffisante pour cette image."); return; }
    P.iw = w; P.ih = h;
    if (z > 1) { P.frames = all; P.nframes = z; P.img = all; P.next_ms = clock_ms() + (P.delays && P.delays[0] > 20 ? P.delays[0] : 100); }
    else P.img = all;
}

static void scan_folder(int e) {               /* images du même dossier, par ordre alphabétique */
    P.dir = FE(e)->parent; P.nlist = 0; P.cur = 0;
    u16 *items = kalloc_try(FS_LISTMAX * 2);
    if (!items) return;
    int n = fs_list(P.dir, items, FS_LISTMAX);
    for (int i = 0; i < n && P.nlist < MAXLIST; i++) {
        if (FE(items[i])->flags & FS_F_DIR || !is_image_name(FE(items[i])->name)) continue;
        if (items[i] == e) P.cur = P.nlist;
        P.list[P.nlist++] = items[i];
    }
    kfree(items);
}
static void update_title(void) {
    char t[96];
    sprintf(t, "%s - Photos", P.img || P.err[0] ? P.name : "Photos");
    if (!P.img && !P.err[0]) strcpy(t, "Photos");
    win_set_title(P.win, t);
}
static void go(int d) {
    if (P.nlist < 2) return;
    P.cur = (P.cur + d + P.nlist) % P.nlist;
    load(P.list[P.cur]);
    update_title();
    win_invalidate(P.win);
}

/* ---------- affichage ---------- */
static int view_w(struct window *w) { return CW(w); }
static int view_h(struct window *w) { return CH(w) - BAR_H; }
static float cur_zoom(struct window *w) {
    if (!P.fit) return P.zoom;
    float zx = (float)view_w(w) / P.iw, zy = (float)view_h(w) / P.ih, z = zx < zy ? zx : zy;
    return z > 1 ? 1 : z;
}
/* réduction par moyenne des pixels couverts (meilleure qualité qu'un simple échantillonnage) */
static void build_scaled(float z) {
    int sw = (int)(P.iw * z + 0.5f), sh = (int)(P.ih * z + 0.5f);
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;
    if (P.sc && P.sw == sw && P.sh == sh && P.sc_zoom == z) return;
    kfree(P.sc);
    P.sc = kalloc_try((u32)sw * sh * 4);
    P.sw = sw; P.sh = sh; P.sc_zoom = z;
    if (!P.sc) return;
    for (int y = 0; y < sh; y++) {
        int y0 = y * P.ih / sh, y1 = (y + 1) * P.ih / sh;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < sw; x++) {
            int x0 = x * P.iw / sw, x1 = (x + 1) * P.iw / sw;
            if (x1 <= x0) x1 = x0 + 1;
            u32 r = 0, g = 0, b = 0, n = 0;
            int sx = (x1 - x0 + 3) / 4, sy = (y1 - y0 + 3) / 4;   /* au plus 4 x 4 échantillons */
            for (int j = y0; j < y1; j += sy)
                for (int i = x0; i < x1; i += sx) {
                    u32 p = P.img[j * P.iw + i];
                    r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; n++;
                }
            P.sc[y * sw + x] = (r / n) << 16 | (g / n) << 8 | (b / n);
        }
    }
}
static void clamp_pan(struct window *w, float z) {
    int dw = (int)(P.iw * z), dh = (int)(P.ih * z);
    int mx = dw > view_w(w) ? (dw - view_w(w)) / 2 : 0, my = dh > view_h(w) ? (dh - view_h(w)) / 2 : 0;
    P.px = CLAMP(P.px, -mx, mx); P.py = CLAMP(P.py, -my, my);
}

static void glyph_btn(int x, int y, int k, int hov, int on) {
    if (hov || on) gfx_round(x, y, 40, 36, 4, on ? HEX(0x3D5A80) : HEX(0x3A3A3A));
    color c = HEX(0xF0F0F0);
    int cx = x + 20, cy = y + 18;
    switch (k) {
    case 0: gfx_line(cx + 3, cy - 7, cx - 4, cy, 2, c); gfx_line(cx - 4, cy, cx + 3, cy + 7, 2, c); break;   /* précédente */
    case 1: gfx_line(cx - 3, cy - 7, cx + 4, cy, 2, c); gfx_line(cx + 4, cy, cx - 3, cy + 7, 2, c); break;   /* suivante */
    case 2: gfx_line(cx - 7, cy, cx + 7, cy, 2, c); break;                                                   /* zoom - */
    case 3: gfx_line(cx - 7, cy, cx + 7, cy, 2, c); gfx_line(cx, cy - 7, cx, cy + 7, 2, c); break;          /* zoom + */
    case 4: gfx_round_border(cx - 9, cy - 7, 18, 14, 2, c); gfx_line(cx - 4, cy, cx + 4, cy, 1.5f, c); break; /* ajuster */
    case 5: gfx_ring(cx, cy, 7, 2, c); gfx_fill(cx + 1, cy - 9, 8, 8, HEX(0x2B2B2B)); gfx_line(cx + 2, cy - 7, cx + 7, cy - 7, 2, c); gfx_line(cx + 7, cy - 7, cx + 7, cy - 2, 2, c); break;   /* pivoter */
    case 6: gfx_line(cx - 4, cy - 7, cx - 4, cy + 7, 2, c); gfx_line(cx - 4, cy - 7, cx + 7, cy, 2, c); gfx_line(cx + 7, cy, cx - 4, cy + 7, 2, c); break; /* diaporama */
    }
}
static const char *tips[] = { "Pr\xc3\xa9""c\xc3\xa9""dente (\xe2\x86\x90)", "Suivante (\xe2\x86\x92)", "Zoom arri\xc3\xa8re (-)", "Zoom avant (+)",
                              "Ajuster \xc3\xa0 la fen\xc3\xaatre (0)", "Pivoter (R)", "Diaporama (F5)" };
static int btn_x(struct window *w, int k) { return CW(w) / 2 - 7 * 46 / 2 + k * 46; }

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_fill(x, y, W, H - BAR_H, BG);
    struct rect old = gfx_get_clip(), vr = { x, y, W, H - BAR_H };
    if (P.img && rect_intersect(&vr, old)) {
        float z = cur_zoom(w);
        clamp_pan(w, z);
        int dw = (int)(P.iw * z + 0.5f), dh = (int)(P.ih * z + 0.5f);
        int ox = x + (W - dw) / 2 + P.px, oy = y + (H - BAR_H - dh) / 2 + P.py;
        if (z < 0.999f) {
            build_scaled(z);
            if (P.sc) {
                struct rect r = { ox, oy, P.sw, P.sh };
                if (rect_intersect(&r, vr))
                    for (int j = r.y; j < r.y + r.h; j++)
                        memcpy(bb + j * scr_w + r.x, P.sc + (j - oy) * P.sw + (r.x - ox), r.w * 4);
            }
        } else {                                 /* 100 % et plus : chaque pixel de l'image grossi */
            struct rect r = { ox, oy, dw, dh };
            if (rect_intersect(&r, vr)) {
                int zi = (int)(z * 256);
                for (int j = r.y; j < r.y + r.h; j++) {
                    int sy = (j - oy) * 256 / zi;
                    if (sy >= P.ih) sy = P.ih - 1;
                    const u32 *src = P.img + sy * P.iw;
                    u32 *d = bb + j * scr_w;
                    for (int i = r.x; i < r.x + r.w; i++) { int sx = (i - ox) * 256 / zi; d[i] = src[sx < P.iw ? sx : P.iw - 1]; }
                }
            }
        }
    } else if (!P.img) {
        const char *m = P.err[0] ? P.err : "Ouvrez une image depuis l'Explorateur (double-clic sur un fichier JPEG, PNG, GIF ou BMP).";
        int tw = text_w(&font_ui, m);
        gfx_blit(icon(IC_PHOTOS, 32), 32, 32, x + W / 2 - 16, y + (H - BAR_H) / 2 - 50, 255);
        gfx_text(&font_ui, x + (W - tw) / 2, y + (H - BAR_H) / 2, HEX(0xD0D0D0), m);
    }
    /* barre du bas */
    int by = y + H - BAR_H;
    gfx_fill(x, by, W, BAR_H, BARC);
    for (int k = 0; k < 7; k++) {
        int off = (k <= 1 && P.nlist < 2) || (k >= 2 && k <= 5 && !P.img) || (k == 6 && P.nlist < 2);
        if (off) continue;
        glyph_btn(x + btn_x(w, k), by + 6, k, P.hover == k, k == 6 && P.show);
    }
    char s[64] = "";
    if (P.img) sprintf(s, "%d x %d   %d %%", P.iw, P.ih, (int)(cur_zoom(w) * 100 + 0.5f));
    gfx_text(&font_sm, x + 14, by + 16, HEX(0xC8C8C8), s);
    if (P.nlist > 1) { sprintf(s, "%d / %d", P.cur + 1, P.nlist); gfx_text(&font_sm, x + W - 14 - text_w(&font_sm, s), by + 16, HEX(0xC8C8C8), s); }
    if (P.hover >= 0 && P.hover < 7) {           /* info-bulle au-dessus du bouton */
        int tw = text_w(&font_sm, tips[P.hover]), tx = x + btn_x(w, P.hover) + 20 - tw / 2 - 8;
        gfx_round(tx, by - 30, tw + 16, 24, 4, HEX(0x3A3A3A));
        gfx_text(&font_sm, tx + 8, by - 25, HEX(0xF0F0F0), tips[P.hover]);
    }
}

/* ---------- actions ---------- */
static void zoom_by(struct window *w, float f) {
    if (!P.img) return;
    float z = cur_zoom(w) * f;
    if (z < 0.02f) z = 0.02f;
    if (z > 16) z = 16;
    P.px = (int)(P.px * z / cur_zoom(w)); P.py = (int)(P.py * z / cur_zoom(w));
    P.zoom = z; P.fit = 0;
    win_invalidate(w);
}
static void rotate(void) {
    if (!P.img || P.nframes > 1) return;
    u32 *n = kalloc_try((u32)P.iw * P.ih * 4);
    if (!n) return;
    for (int y = 0; y < P.ih; y++)
        for (int x = 0; x < P.iw; x++) n[x * P.ih + (P.ih - 1 - y)] = P.img[y * P.iw + x];
    kfree(P.img); P.img = n;
    int t = P.iw; P.iw = P.ih; P.ih = t;
    kfree(P.sc); P.sc = NULL; P.fit = 1; P.px = P.py = 0;
}
static void action(struct window *w, int k) {
    switch (k) {
    case 0: go(-1); break;
    case 1: go(1); break;
    case 2: zoom_by(w, 1 / 1.25f); break;
    case 3: zoom_by(w, 1.25f); break;
    case 4: P.fit = 1; P.px = P.py = 0; break;
    case 5: rotate(); break;
    case 6: if (P.nlist > 1) { P.show = !P.show; P.show_next = clock_ms() + 4000; } break;
    }
    win_invalidate(w);
}

static int hit(struct window *w, int mx, int my) {
    if (my < CH(w) - BAR_H + 6 || my >= CH(w) - 6) return -1;
    for (int k = 0; k < 7; k++) if (ui_hit(mx, my, btn_x(w, k), CH(w) - BAR_H + 6, 40, 36)) return k;
    return -1;
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_WHEEL) { zoom_by(w, arg > 0 ? 1 / 1.15f : 1.15f); return 1; }
    if (ev == EV_DOWN) {
        if (h >= 0) { P.press = h; return 1; }
        if (my < CH(w) - BAR_H && arg == 2 && P.img) {          /* double-clic : ajusté <-> 100 % */
            if (P.fit && cur_zoom(w) < 0.999f) { P.fit = 0; P.zoom = 1; } else { P.fit = 1; P.px = P.py = 0; }
            return 1;
        }
        P.drag = 1; P.dx0 = mx; P.dy0 = my; P.px0 = P.px; P.py0 = P.py;
        return 0;
    }
    if (ev == EV_MOVE && P.drag && (arg & 1)) { P.px = P.px0 + mx - P.dx0; P.py = P.py0 + my - P.dy0; return 1; }
    if (ev == EV_UP) {
        P.drag = 0;
        int p = P.press; P.press = -1;
        if (p >= 0 && p == h) { action(w, p); return 1; }
        return 0;
    }
    if (h != P.hover) { P.hover = h; return 1; }
    return 0;
}
static void open_cb(int ok, int dir, const char *name, void *ctx);
static void key(struct window *w, struct key_event *k) {
    switch (k->code) {
    case K_LEFT: action(w, 0); return;
    case K_RIGHT: case ' ': action(w, 1); return;
    case K_F5: action(w, 6); return;
    case K_ESC: if (P.show) { P.show = 0; win_invalidate(w); } else win_close(w); return;
    }
    if (CTRL_ONLY(k) && k->ch == 'o') { filedlg(w, 0, P.dir >= 0 && P.img ? P.dir : user_dir(UD_PICS), "", open_cb, NULL); return; }
    switch (k->ch) {
    case '-': action(w, 2); return;
    case '+': case '=': action(w, 3); return;
    case '0': action(w, 4); return;
    case '1': if (P.img) { P.fit = 0; P.zoom = 1; win_invalidate(w); } return;
    case 'r': case 'R': action(w, 5); return;
    }
}
static void poll(struct window *w) {
    u32 now = clock_ms();
    if (P.nframes > 1 && (int)(now - P.next_ms) >= 0) {        /* GIF animé */
        P.frame = (P.frame + 1) % P.nframes;
        P.img = P.frames + (u32)P.frame * P.iw * P.ih;
        kfree(P.sc); P.sc = NULL;
        int d = P.delays ? P.delays[P.frame] : 100;
        P.next_ms = now + (d > 20 ? d : 100);
        win_invalidate(w);
    }
    if (P.show && (int)(now - P.show_next) >= 0) { P.show_next = now + 4000; go(1); }
}
static int close(struct window *w) {
    (void)w;
    drop();
    P.win = NULL;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, NULL, poll };

/* ---------- menus ---------- */
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !P.win) return;
    int e = fs_find(dir, name);
    if (e < 0) return;
    if (!is_image_name(FE(e)->name)) { show_toast("Ce fichier n'est pas une image"); return; }
    P.show = 0; scan_folder(e); load(e); update_title(); win_invalidate(P.win);
}
enum { PM_OPEN = 20, PM_CLOSE, PM_REAL, PM_ABOUT };
static struct menu_item pm_file[] = { { "Ouvrir...\tCtrl+O", PM_OPEN, 0 }, { "", 0, MI_SEP }, { "Fermer\t\xc3\x89""chap", PM_CLOSE, 0 } };
static struct menu_item pm_img[] = { { "Pr\xc3\xa9""c\xc3\xa9""dente\tGauche", 0, 0 }, { "Suivante\tDroite", 1, 0 }, { "", 0, MI_SEP }, { "Faire pivoter\tR", 5, 0 } };
static struct menu_item pm_view[] = { { "Zoom avant\t+", 3, 0 }, { "Zoom arri\xc3\xa8re\t-", 2, 0 }, { "Ajuster \xc3\xa0 la fen\xc3\xaatre\t0", 4, 0 },
    { "Taille r\xc3\xa9""elle\t1", PM_REAL, 0 }, { "", 0, MI_SEP }, { "Diaporama\tF5", 6, 0 } };
static struct menu_item pm_help[] = { { "\xc3\x80 propos de Photos", PM_ABOUT, 0 } };
static const struct mbar_menu pm_bar[] = { { "Fichier", pm_file, 3 }, { "Image", pm_img, 4 }, { "Affichage", pm_view, 6 }, { "Aide", pm_help, 1 } };
static struct menubar pm_mb;
static void pm_prepare(void *ctx) {
    (void)ctx;
    int many = P.nlist > 1, img = P.img != NULL;
    pm_img[0].flags = pm_img[1].flags = many ? 0 : MI_OFF;
    pm_img[3].flags = img && P.nframes <= 1 ? 0 : MI_OFF;
    for (int i = 0; i < 4; i++) pm_view[i].flags = img ? 0 : MI_OFF;
    if (img && P.fit) pm_view[2].flags = MI_CHECK;
    pm_view[5].flags = !many ? MI_OFF : P.show ? MI_CHECK : 0;
}
static void pm_cb(int id, void *ctx) {
    (void)ctx;
    struct window *w = P.win;
    if (!w) return;
    if (id < 10) { action(w, id); return; }
    if (id == PM_OPEN) filedlg(w, 0, P.dir >= 0 && P.img ? P.dir : user_dir(UD_PICS), "", open_cb, NULL);
    else if (id == PM_CLOSE) win_close(w);
    else if (id == PM_REAL && P.img) { P.fit = 0; P.zoom = 1; win_invalidate(w); }
    else if (id == PM_ABOUT) msgbox(w, "Photos", "Photos de " OS_REF "\nJPEG, PNG, BMP et GIF anim\xc3\xa9s.\nMolette : zoom ; glisser : d\xc3\xa9placer ; double-clic : ajuster / 100 %.", MB_OK, NULL, NULL);
}

void photos_open(int e) {
    if (!P.win) {
        P.hover = P.press = -1;
        P.win = win_create(APP_PHOTOS, "Photos", IC_PHOTOS, 960, 680 + MBAR_H, &ops, NULL);
        if (!P.win) return;
        P.win->minw = 420; P.win->minh = 300 + MBAR_H;
        pm_mb = (struct menubar){ pm_bar, 4, pm_cb, pm_prepare, NULL, -1, -1 };
        P.win->mbar = &pm_mb;
    } else win_focus(P.win);
    P.show = 0;
    if (e >= 0) { scan_folder(e); load(e); }
    update_title();
    win_invalidate(P.win);
}
