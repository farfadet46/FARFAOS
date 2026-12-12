/* app_clock.c - Horloge : cadran analogique, heure numérique et chronomètre */
#include "ui.h"

static struct {
    struct window *win;
    int tab;                    /* 0 horloge, 1 chronomètre */
    int running;
    u32 start, acc;             /* ms */
    u32 laps[8]; int nlaps;
    int hover;
    u32 last;
} K;

/* sinus et cosinus par la FPU */
static float fsin(float a) { float r; __asm__("fsin" : "=t"(r) : "0"(a)); return r; }
static float fcos(float a) { float r; __asm__("fcos" : "=t"(r) : "0"(a)); return r; }
#define PI 3.14159265f

static const char *mois[] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
    "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
static const char *jours[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };

static u32 sw_now(void) { return K.acc + (K.running ? now_ms - K.start : 0); }
static void fmt_sw(u32 ms, char *o) { sprintf(o, "%02u:%02u:%02u,%u", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms / 100 % 10); }

static void hand(int cx, int cy, float ang, float len, float back, float wd, color c) {
    float s = fsin(ang), co = fcos(ang);
    gfx_line(cx - s * back, cy + co * back, cx + s * len, cy - co * len, wd, c);
}

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.side, 12);
    /* onglets */
    const char *tabs[] = { "Horloge", "Chronom\xc3\xa8tre" };
    int tx = x + 16;
    for (int i = 0; i < 2; i++) {
        int tw = text_w(&font_ui, tabs[i]) + 28;
        if (K.hover == 10 + i && K.tab != i) gfx_round(tx, y + 10, tw, 32, 4, T.hover);
        gfx_text(K.tab == i ? &font_uib : &font_ui, tx + 14, y + 19, K.tab == i ? T.text : T.text2, tabs[i]);
        if (K.tab == i) gfx_round(tx + tw / 2 - 8, y + 38, 16, 3, 1, T.accent);
        tx += tw + 4;
    }
    int top = y + 54;
    if (K.tab == 0) {
        struct datetime t; rtc_read(&t);
        int r = MIN(W - 40, H - 54 - 120) / 2;
        r = MAX(r, 40);
        int cx = x + W / 2, cy = top + 10 + r;
        gfx_circle(cx, cy, r + 6, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF));
        gfx_ring(cx, cy, r + 6, 1, T.card_border);
        for (int i = 0; i < 60; i++) {
            float a = i * PI / 30, s = fsin(a), c = fcos(a);
            float r0 = i % 5 ? r - 6 : r - 14;
            gfx_line(cx + s * r0, cy - c * r0, cx + s * (r - 2), cy - c * (r - 2), i % 5 ? 1.0f : 2.2f, i % 5 ? T.text3 : T.text);
        }
        if (r > 70)
            for (int i = 1; i <= 12; i++) {
                char n[4]; sprintf(n, "%d", i);
                float a = i * PI / 6, rr = r - 30;
                const struct font *f = r > 120 ? &font_big : &font_ui;
                gfx_text(f, cx + fsin(a) * rr - text_w(f, n) / 2, cy - fcos(a) * rr - f->height / 2, T.text, n);
            }
        float hs = t.sec, hm = t.min + hs / 60, hh = (t.hour % 12) + hm / 60;
        hand(cx, cy, hh * PI / 6, r * 0.52f, 0, 5.0f, T.text);
        hand(cx, cy, hm * PI / 30, r * 0.78f, 0, 3.4f, T.text);
        hand(cx, cy, hs * PI / 30, r * 0.86f, r * 0.15f, 1.4f, T.accent);
        gfx_circle(cx, cy, 5, T.accent);
        gfx_circle(cx, cy, 2, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF));
        char s[64];
        sprintf(s, "%02d:%02d:%02d", t.hour, t.min, t.sec);
        int yy = cy + r + 18;
        gfx_text(&font_huge, x + (W - text_w(&font_huge, s)) / 2, yy, T.text, s);
        int m = t.month, yr = t.year; if (m < 3) { m += 12; yr--; }
        int wd = (t.day + 13 * (m + 1) / 5 + yr + yr / 4 - yr / 100 + yr / 400 + 6) % 7;
        sprintf(s, "%s %d %s %d", jours[wd], t.day, mois[(t.month + 11) % 12], t.year);
        gfx_text(&font_ui, x + (W - text_w(&font_ui, s)) / 2, yy + 50, T.text2, s);
    } else {
        char s[32];
        u32 ms = sw_now();
        fmt_sw(ms, s);
        int cy = top + 40;
        gfx_text(&font_huge, x + (W - text_w(&font_huge, s)) / 2, cy, T.text, s);
        gfx_text(&font_sm, x + W / 2 - 110, cy + 50, T.text3, "h");
        gfx_text(&font_sm, x + W / 2 - 40, cy + 50, T.text3, "min");
        gfx_text(&font_sm, x + W / 2 + 34, cy + 50, T.text3, "s");
        /* boutons ronds */
        int by = cy + 84, bx = x + W / 2;
        struct { int id, dx; } b[3] = { { 20, -64 }, { 21, 0 }, { 22, 64 } };
        for (int i = 0; i < 3; i++) {
            int px = bx + b[i].dx, py = by + 24;
            if (i == 1) {
                gfx_circle(px, py, 24, K.hover == 21 ? T.accent_hover : T.accent);
                if (K.running) { gfx_fill(px - 7, py - 8, 5, 16, T.on_accent); gfx_fill(px + 2, py - 8, 5, 16, T.on_accent); }
                else for (int k = 0; k < 16; k++) gfx_fill(px - 5 + k * 13 / 16, py - 8 + k / 2, 1, 16 - k, T.on_accent);
            } else {
                gfx_circle(px, py, 24, K.hover == b[i].id ? T.ctl_hover : T.ctl);
                gfx_ring(px, py, 24, 1, T.ctl_border);
                if (i == 0) {                                   /* réinitialiser */
                    gfx_ring(px, py, 8, 1, T.text);
                    gfx_fill(px - 1, py - 10, 4, 4, T.dark ? HEX(0x2D2D2D) : HEX(0xFBFBFB));
                    gfx_line(px, py - 8, px + 4, py - 11, 1.3f, T.text);
                } else {                                        /* tour */
                    gfx_fill(px - 6, py - 9, 2, 18, T.text);
                    gfx_fill(px - 4, py - 9, 11, 7, T.text);
                }
            }
        }
        int ly = by + 70;
        for (int i = 0; i < K.nlaps && ly + 26 < y + H; i++, ly += 30) {
            int k = K.nlaps - 1 - i;
            char a[16], d[40];
            sprintf(a, "Tour %d", k + 1);
            fmt_sw(K.laps[k] - (k ? K.laps[k - 1] : 0), d);
            ui_card(x + 24, ly, W - 48, 26);
            gfx_text(&font_ui, x + 36, ly + 6, T.text2, a);
            fmt_sw(K.laps[k], s);
            gfx_text(&font_ui, x + W / 2 - text_w(&font_ui, d) / 2, ly + 6, T.text, d);
            gfx_text(&font_ui, x + W - 36 - text_w(&font_ui, s), ly + 6, T.text2, s);
        }
    }
}

static int hit(struct window *w, int mx, int my) {
    int tx = 16;
    const char *tabs[] = { "Horloge", "Chronom\xc3\xa8tre" };
    for (int i = 0; i < 2; i++) {
        int tw = text_w(&font_ui, tabs[i]) + 28;
        if (ui_hit(mx, my, tx, 10, tw, 32)) return 10 + i;
        tx += tw + 4;
    }
    if (K.tab == 1) {
        int by = 54 + 40 + 84 + 24, bx = CW(w) / 2;
        for (int i = 0; i < 3; i++) {
            int dx = mx - (bx + (i - 1) * 64), dy = my - by;
            if (dx * dx + dy * dy <= 26 * 26) return 20 + i;
        }
    }
    return -1;
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_DOWN) {
        if (h == 10 || h == 11) K.tab = h - 10;
        else if (h == 21) {
            if (K.running) { K.acc += now_ms - K.start; K.running = 0; }
            else { K.start = now_ms; K.running = 1; }
        } else if (h == 20) { K.running = 0; K.acc = 0; K.nlaps = 0; }
        else if (h == 22 && K.running) {
            if (K.nlaps == 8) { memmove(K.laps, K.laps + 1, 7 * 4); K.nlaps--; }
            K.laps[K.nlaps++] = sw_now();
        }
        return 1;
    }
    if (h != K.hover) { K.hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (k->code == K_TAB) K.tab ^= 1;
    else if (k->ch == ' ' && K.tab == 1) mouse(w, EV_DOWN, CW(w) / 2, 54 + 40 + 84 + 24, 1);
    else return;
    win_invalidate(w);
}
static void tick(struct window *w) { if (K.tab == 0) win_invalidate(w); }
static int close(struct window *w) { (void)w; K.win = NULL; return 1; }
static const struct winops ops = { draw, mouse, key, close, tick };

enum { HM_CLOSE = 1, HM_CLOCK, HM_SW, HM_START, HM_LAP, HM_RESET };
static struct menu_item hm_file[] = { { "Fermer\tAlt+F4", HM_CLOSE, 0 } };
static struct menu_item hm_view[] = { { "Horloge", HM_CLOCK, 0 }, { "Chronom\xc3\xa8tre", HM_SW, 0 } };
static struct menu_item hm_sw[] = { { "D\xc3\xa9marrer\tEspace", HM_START, 0 }, { "Tour", HM_LAP, 0 }, { "Remettre \xc3\xa0 z\xc3\xa9ro", HM_RESET, 0 } };
static const struct mbar_menu hm_bar[] = { { "Fichier", hm_file, 1 }, { "Affichage", hm_view, 2 }, { "Chronom\xc3\xa8tre", hm_sw, 3 } };
static struct menubar hm_mb;
static void hm_prepare(void *ctx) {
    (void)ctx;
    hm_view[0].flags = K.tab == 0 ? MI_CHECK : 0; hm_view[1].flags = K.tab == 1 ? MI_CHECK : 0;
    hm_sw[0].label = K.running ? "Arr\xc3\xaater\tEspace" : "D\xc3\xa9marrer\tEspace";
    hm_sw[1].flags = K.running ? 0 : MI_OFF;
    hm_sw[2].flags = K.running || K.acc ? 0 : MI_OFF;
}
static void hm_cb(int id, void *ctx) {
    (void)ctx;
    if (!K.win) return;
    switch (id) {
    case HM_CLOSE: win_close(K.win); return;
    case HM_CLOCK: K.tab = 0; break;
    case HM_SW: K.tab = 1; break;
    case HM_START:
        K.tab = 1;
        if (K.running) { K.acc += now_ms - K.start; K.running = 0; } else { K.start = now_ms; K.running = 1; }
        break;
    case HM_LAP:
        if (K.running) { if (K.nlaps == 8) { memmove(K.laps, K.laps + 1, 7 * 4); K.nlaps--; } K.laps[K.nlaps++] = sw_now(); }
        break;
    case HM_RESET: K.running = 0; K.acc = 0; K.nlaps = 0; break;
    }
    win_invalidate(K.win);
}

void clock_fast(void) {
    if (K.win && K.tab == 1 && K.running && !K.win->min && now_ms - K.last >= 100) {
        K.last = now_ms;
        win_invalidate(K.win);
    }
}

void clock_open(void) {
    if (K.win) { win_focus(K.win); return; }
    K.hover = -1;
    K.win = win_create(APP_CLOCK, "Horloge", IC_CLOCK, 420, 560 + MBAR_H, &ops, NULL);
    if (K.win) {
        K.win->minw = 320; K.win->minh = 440 + MBAR_H;
        hm_mb = (struct menubar){ hm_bar, 3, hm_cb, hm_prepare, NULL, -1, -1 };
        K.win->mbar = &hm_mb;
    }
}
