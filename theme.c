/* theme.c - thème clair/sombre, couleurs d'accent, fonds d'écran, configuration */
#include "ui.h"

struct config cfg;
struct theme T;
u32 *wallpaper, *wall_blur;
int wall_gen;                           /* change à chaque nouveau fond d'écran */
#define CFG_LBA 1008

const char *accent_names[NACCENTS] = { "Bleu", "Violet", "Vert", "Orange", "Framboise", "Graphite" };
static const u32 acc_light[NACCENTS] = { 0x0067C0, 0x744DA9, 0x107C10, 0xCA5010, 0xBF0077, 0x5D5A58 };
static const u32 acc_dark[NACCENTS] = { 0x4CC2FF, 0xB894F5, 0x6CCB5F, 0xFF9C5B, 0xFF7FC6, 0xB8B8B8 };
const char *wall_names[NWALLS] = { "Lueur", "Aurore", "Cr\xc3\xa9puscule", "Uni" };

color accent_color(int i, int dark) { i = i % NACCENTS; return HEX(dark ? acc_dark[i] : acc_light[i]); }

int cfg_found;                          /* réglages trouvés sur le disque */
void cfg_load(void) {
    static u8 sec[512];
    memset(&cfg, 0, sizeof cfg);
    cfg.w = 1024; cfg.h = 768; cfg.mspeed = 3; cfg.dbl = 1; cfg.wheel = 3; cfg.lock = 1; cfg.ui_sounds = 1;
    if (disk_read(CFG_LBA, 1, sec) && !memcmp(sec, "MCF4", 4)) { memcpy(&cfg, sec, sizeof cfg); cfg_found = 1; }
    else if (disk_read(CFG_LBA, 1, sec) && !memcmp(sec, "MCF3", 4)) {
        memcpy(&cfg, sec, __builtin_offsetof(struct config, ui_sounds));
        cfg.ui_sounds = 1; cfg.ui_sound_style = 0; cfg_found = 1;
    }
    memcpy(cfg.magic, "MCF4", 4);
    if (cfg.accent >= NACCENTS) cfg.accent = 0;
    if (cfg.wallpaper >= NWALLS) cfg.wallpaper = 0;
    if (cfg.mspeed > 6) cfg.mspeed = 3;
    if (cfg.cursize > 2) cfg.cursize = 0;
    if (cfg.dbl > 2) cfg.dbl = 1;
    if (cfg.wheel < 1 || cfg.wheel > 10) cfg.wheel = 3;
    if (cfg.pw_set > 1) cfg.pw_set = 0;
    cfg.pw_hint[sizeof cfg.pw_hint - 1] = 0;
    for (int i = 0; i < 3; i++) cfg.ui_sound_wav[i][sizeof cfg.ui_sound_wav[i] - 1] = 0;
    if (cfg.ui_sounds > 1) cfg.ui_sounds = 1;
    if (cfg.ui_sound_style > 1) cfg.ui_sound_style = 0;
}

void cfg_save(void) {
    static u8 sec[512];
    memset(sec, 0, 512);
    memcpy(sec, &cfg, sizeof cfg);
    disk_write(CFG_LBA, 1, sec);
}

void theme_apply(void) {
    int d = cfg.dark;
    T.dark = d;
    T.accent = accent_color(cfg.accent, d);
    T.accent_hover = mix(T.accent, d ? HEX(0x000000) : HEX(0xFFFFFF), 30);
    T.accent_press = mix(T.accent, d ? HEX(0x000000) : HEX(0xFFFFFF), 60);
    T.sel = ALPHA(T.accent, d ? 70 : 45);
    if (!d) {
        T.text = HEX(0x1A1A1A); T.text2 = HEX(0x4A4A4A); T.text3 = HEX(0x707070);
        T.win = HEX(0xF3F3F3); T.side = HEX(0xEEEEEE);
        T.border = RGBA(0, 0, 0, 40);
        T.ctl = HEX(0xFDFDFD); T.ctl_hover = HEX(0xF6F6F6); T.ctl_press = HEX(0xF0F0F0);
        T.ctl_border = RGBA(0, 0, 0, 30);
        T.field = HEX(0xFFFFFF); T.field_border = RGBA(0, 0, 0, 40);
        T.on_accent = HEX(0xFFFFFF);
        T.hover = RGBA(0, 0, 0, 12); T.press = RGBA(0, 0, 0, 20); T.sep = RGBA(0, 0, 0, 22);
        T.taskbar = RGBA(238, 240, 244, 200); T.menu = RGBA(245, 246, 248, 215);
        T.card = HEX(0xFBFBFB); T.card_border = RGBA(0, 0, 0, 20);
    } else {
        T.text = HEX(0xFFFFFF); T.text2 = HEX(0xD0D0D0); T.text3 = HEX(0xA0A0A0);
        T.win = HEX(0x202020); T.side = HEX(0x1B1B1B);
        T.border = RGBA(255, 255, 255, 28);
        T.ctl = HEX(0x2D2D2D); T.ctl_hover = HEX(0x333333); T.ctl_press = HEX(0x292929);
        T.ctl_border = RGBA(255, 255, 255, 22);
        T.field = HEX(0x1F1F1F); T.field_border = RGBA(255, 255, 255, 36);
        T.on_accent = HEX(0x000000);
        T.hover = RGBA(255, 255, 255, 14); T.press = RGBA(255, 255, 255, 9); T.sep = RGBA(255, 255, 255, 22);
        T.taskbar = RGBA(28, 28, 30, 205); T.menu = RGBA(40, 40, 42, 220);
        T.card = HEX(0x2B2B2B); T.card_border = RGBA(255, 255, 255, 14);
    }
}

/* ---------- fonds d'écran calculés (taches de lumière floues) ---------- */
struct blob { float x, y, r; u32 c; float a; };

static void wall_params(int idx, int dark, u32 *top, u32 *bot, struct blob *b, int *nb) {
    *nb = 0;
#define B(X, Y, R, C, A) do { b[*nb].x = X; b[*nb].y = Y; b[*nb].r = R; b[*nb].c = C; b[*nb].a = A; (*nb)++; } while (0)
    switch (idx) {
    case 0:                                     /* Lueur : bleus et violets */
        if (!dark) { *top = 0xDCE8F7; *bot = 0xEEF1FA;
            B(0.70f, 0.55f, 0.55f, 0x3F7DF0, 0.85f); B(0.55f, 0.75f, 0.45f, 0x7A5AF0, 0.6f);
            B(0.85f, 0.35f, 0.35f, 0x5CC8FF, 0.7f); B(0.20f, 0.20f, 0.40f, 0xFFFFFF, 0.6f);
        } else { *top = 0x0A1024; *bot = 0x12112A;
            B(0.70f, 0.55f, 0.55f, 0x2456D6, 0.85f); B(0.52f, 0.78f, 0.45f, 0x6236C9, 0.7f);
            B(0.88f, 0.30f, 0.30f, 0x1FA2F2, 0.6f);
        }
        break;
    case 1:                                     /* Aurore : verts et bleus */
        if (!dark) { *top = 0xD8F0EC; *bot = 0xE8F4F8;
            B(0.30f, 0.40f, 0.50f, 0x2BC4A0, 0.7f); B(0.70f, 0.65f, 0.55f, 0x2F8FE0, 0.6f);
            B(0.50f, 0.15f, 0.35f, 0xB0F0C8, 0.6f);
        } else { *top = 0x04161A; *bot = 0x061322;
            B(0.30f, 0.45f, 0.50f, 0x0E9C7E, 0.75f); B(0.72f, 0.62f, 0.50f, 0x1D5FB8, 0.7f);
            B(0.55f, 0.15f, 0.30f, 0x3CD69B, 0.5f);
        }
        break;
    case 2:                                     /* Crépuscule : orange, rose, violet */
        if (!dark) { *top = 0xF6E6E8; *bot = 0xF4EAF4;
            B(0.25f, 0.70f, 0.50f, 0xFF8A5C, 0.75f); B(0.60f, 0.55f, 0.50f, 0xE0559B, 0.6f);
            B(0.85f, 0.30f, 0.40f, 0x8C6CF0, 0.55f);
        } else { *top = 0x1A0A16; *bot = 0x120A1E;
            B(0.25f, 0.72f, 0.50f, 0xD9572B, 0.75f); B(0.60f, 0.55f, 0.50f, 0xB02C78, 0.7f);
            B(0.86f, 0.28f, 0.38f, 0x5B3AC4, 0.6f);
        }
        break;
    default:                                    /* Uni */
        if (!dark) { *top = 0xE4EAF2; *bot = 0xD9E1EC; } else { *top = 0x16181D; *bot = 0x0F1114; }
    }
#undef B
}

void wallpaper_build(void) {
    static u32 wsize;
    u32 need = (u32)scr_w * scr_h * 4;
    if (!wallpaper || need != wsize) { kfree(wallpaper); wallpaper = kalloc(need); wsize = need; }
    wall_blur = wallpaper;
    wall_gen++;
    u32 top, bot; struct blob b[8]; int nb;
    wall_params(cfg.wallpaper, cfg.dark, &top, &bot, b, &nb);
    /* calcul sur une grille réduite, puis agrandissement lissé */
    enum { GW = 160, GH = 100 };
    typedef float grid[GW + 1];
    static grid *gr, *gg, *gb;
    if (!gr) { gr = kalloc(sizeof(grid) * (GH + 1)); gg = kalloc(sizeof(grid) * (GH + 1)); gb = kalloc(sizeof(grid) * (GH + 1)); }
    float aspect = (float)scr_w / scr_h;
    for (int j = 0; j <= GH; j++)
        for (int i = 0; i <= GW; i++) {
            float u = (float)i / GW, v = (float)j / GH;
            float r = ((top >> 16) & 255) * (1 - v) + ((bot >> 16) & 255) * v;
            float g = ((top >> 8) & 255) * (1 - v) + ((bot >> 8) & 255) * v;
            float bl = (top & 255) * (1 - v) + (bot & 255) * v;
            for (int k = 0; k < nb; k++) {
                float dx = (u - b[k].x) * aspect, dy = v - b[k].y;
                float t = 1.0f - (dx * dx + dy * dy) / (b[k].r * b[k].r);
                if (t <= 0) continue;
                t = t * t * (3 - 2 * t) * b[k].a;
                r += (((b[k].c >> 16) & 255) - r) * t;
                g += (((b[k].c >> 8) & 255) - g) * t;
                bl += ((b[k].c & 255) - bl) * t;
            }
            gr[j][i] = r; gg[j][i] = g; gb[j][i] = bl;
        }
    for (int y = 0; y < scr_h; y++) {
        float fy = (float)y * GH / scr_h;
        int j = (int)fy; float ty = fy - j;
        if (j >= GH) { j = GH - 1; ty = 1; }
        u32 *p = wallpaper + y * scr_w;
        for (int x = 0; x < scr_w; x++) {
            float fx = (float)x * GW / scr_w;
            int i = (int)fx; float tx = fx - i;
            if (i >= GW) { i = GW - 1; tx = 1; }
#define BL(a) ((a[j][i] * (1 - tx) + a[j][i + 1] * tx) * (1 - ty) + (a[j + 1][i] * (1 - tx) + a[j + 1][i + 1] * tx) * ty)
            int n = ((x * 7 + y * 13) & 3) - 1;     /* léger bruit contre les bandes */
            int r = (int)BL(gr) + n, g = (int)BL(gg) + n, bl = (int)BL(gb) + n;
#undef BL
            p[x] = (CLAMP(r, 0, 255) << 16) | (CLAMP(g, 0, 255) << 8) | CLAMP(bl, 0, 255);
        }
    }
}

/* vignette d'un fond d'écran (pour les Paramètres) */
void wallpaper_thumb(int idx, int dark, u32 *out, int w, int h) {
    u32 top, bot; struct blob b[8]; int nb;
    wall_params(idx, dark, &top, &bot, b, &nb);
    float aspect = (float)scr_w / scr_h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float u = (float)x / (w - 1), v = (float)y / (h - 1);
            float r = ((top >> 16) & 255) * (1 - v) + ((bot >> 16) & 255) * v;
            float g = ((top >> 8) & 255) * (1 - v) + ((bot >> 8) & 255) * v;
            float bl = (top & 255) * (1 - v) + (bot & 255) * v;
            for (int k = 0; k < nb; k++) {
                float dx = (u - b[k].x) * aspect, dy = v - b[k].y;
                float t = 1.0f - (dx * dx + dy * dy) / (b[k].r * b[k].r);
                if (t <= 0) continue;
                t = t * t * (3 - 2 * t) * b[k].a;
                r += (((b[k].c >> 16) & 255) - r) * t;
                g += (((b[k].c >> 8) & 255) - g) * t;
                bl += ((b[k].c & 255) - bl) * t;
            }
            out[y * w + x] = 0xFF000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)bl;
        }
}
