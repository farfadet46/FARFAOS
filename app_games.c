/* app_games.c - mini-jeux : Démineur, 2048, Serpent
 * Les meilleurs scores sont gardés dans les réglages (cfg.best_*). */
#include "ui.h"
void pit_set(int fast);

/* ---------- menus des jeux (Partie, Aide) ---------- */
enum { GA_NEW = 1, GA_CLOSE, GA_PAUSE, GA_HELP, GA_LV = 10 };
static void games_cb(int id, void *ctx);
static void games_prepare(void *ctx);
static struct menu_item ga_mines[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "", 0, MI_SEP },
    { "D\xc3\xa9""butant", GA_LV, 0 }, { "Interm\xc3\xa9""diaire", GA_LV + 1, 0 }, { "Expert", GA_LV + 2, 0 },
    { "", 0, MI_SEP }, { "Quitter\t\xc3\x89""chap", GA_CLOSE, 0 } };
static struct menu_item ga_2048[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "", 0, MI_SEP }, { "Quitter\t\xc3\x89""chap", GA_CLOSE, 0 } };
static struct menu_item ga_snake[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "Pause\tEspace", GA_PAUSE, 0 }, { "", 0, MI_SEP }, { "Quitter\t\xc3\x89""chap", GA_CLOSE, 0 } };
static struct menu_item ga_help[] = { { "R\xc3\xa8gles du jeu", GA_HELP, 0 } };
static const struct mbar_menu mb_mines[] = { { "Partie", ga_mines, 7 }, { "Aide", ga_help, 1 } };
static const struct mbar_menu mb_2048[] = { { "Partie", ga_2048, 3 }, { "Aide", ga_help, 1 } };
static const struct mbar_menu mb_snake[] = { { "Partie", ga_snake, 4 }, { "Aide", ga_help, 1 } };
static struct menubar gb_mines = { mb_mines, 2, games_cb, games_prepare, (void *)APP_MINES, -1, -1 };
static struct menubar gb_2048 = { mb_2048, 2, games_cb, games_prepare, (void *)APP_2048, -1, -1 };
static struct menubar gb_snake = { mb_snake, 2, games_cb, games_prepare, (void *)APP_SNAKE, -1, -1 };

static void center_text(const struct font *f, int x, int y, int w, color c, const char *s) {
    gfx_text(f, x + (w - text_w(f, s)) / 2, y, c, s);
}
static void overlay(struct window *w, int x, int y, int W, int H, const char *big, const char *small) {
    (void)w;
    gfx_fill(x, y, W, H, RGBA(0, 0, 0, 120));
    int bw = MAX(text_w(&font_title, big), text_w(&font_ui, small)) + 60;
    gfx_round(x + (W - bw) / 2, y + H / 2 - 50, bw, 100, 10, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF));
    center_text(&font_title, x, y + H / 2 - 34, W, T.text, big);
    center_text(&font_ui, x, y + H / 2 + 12, W, T.text2, small);
}

/* =====================================================================
 * Démineur
 * ===================================================================== */
#define MC 26                                   /* taille d'une case */
#define MHEAD 84
static const struct { int w, h, n; const char *name; } levels[3] = {
    { 9, 9, 10, "D\xc3\xa9""butant" }, { 16, 16, 40, "Interm\xc3\xa9""diaire" }, { 30, 16, 99, "Expert" } };
static struct {
    struct window *win;
    int lv, W, H, N;
    u8 mine[30 * 16], open[30 * 16], flag[30 * 16], num[30 * 16];
    int started, over, won, boom, flags, opened, secs, hover, press, hb;
} D;

static int lv_x0(struct window *w) {           /* boutons des niveaux, centrés */
    int t = 12;
    for (int i = 0; i < 3; i++) t += text_w(&font_sm, levels[i].name) + 26;
    return (CW(w) - t) / 2 + 6;
}
static void mines_size(void) {
    D.W = levels[D.lv].w; D.H = levels[D.lv].h; D.N = levels[D.lv].n;
    if (!D.win) return;
    win_set_client_size(D.win, MAX(D.W * MC + 32, 320), MHEAD + D.H * MC + 24);
}
static void mines_new(void) {
    memset(D.mine, 0, sizeof D.mine); memset(D.open, 0, sizeof D.open); memset(D.flag, 0, sizeof D.flag);
    D.started = D.over = D.won = 0; D.boom = -1; D.flags = D.opened = D.secs = 0;
    mines_size();
}
static void mines_place(int safe) {             /* après le premier clic : jamais de mine autour */
    int sx = safe % D.W, sy = safe / D.W, n = 0;
    while (n < D.N) {
        int c = rand32() % (D.W * D.H), x = c % D.W, y = c / D.W;
        if (D.mine[c] || (ABS(x - sx) <= 1 && ABS(y - sy) <= 1)) continue;
        D.mine[c] = 1; n++;
    }
    for (int y = 0; y < D.H; y++)
        for (int x = 0; x < D.W; x++) {
            int k = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                int xx = x + i, yy = y + j;
                if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H && D.mine[yy * D.W + xx]) k++;
            }
            D.num[y * D.W + x] = k;
        }
    D.started = 1;
}
static void mines_reveal(int c) {               /* ouvre une case ; les zéros s'étendent (pile, pas de récursion) */
    static u16 stack[30 * 16];
    int sp = 0;
    stack[sp++] = c;
    while (sp) {
        int k = stack[--sp];
        if (D.open[k] || D.flag[k]) continue;
        D.open[k] = 1; D.opened++;
        if (D.mine[k]) { D.over = 1; D.boom = k; return; }
        if (D.num[k]) continue;
        int x = k % D.W, y = k / D.W;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
            int xx = x + i, yy = y + j;
            if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H && !D.open[yy * D.W + xx] && sp < 30 * 16) stack[sp++] = yy * D.W + xx;
        }
    }
}
static void mines_check(void) {
    if (!D.over && D.opened == D.W * D.H - D.N) {
        D.over = D.won = 1;
        for (int i = 0; i < D.W * D.H; i++) if (D.mine[i]) D.flag[i] = 1;
        D.flags = D.N;
        if (!cfg.best_mines[D.lv] || D.secs < cfg.best_mines[D.lv]) { cfg.best_mines[D.lv] = MAX(1, D.secs); cfg_save(); }
    }
}
static void mines_draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_fill(x, y, W, H, T.dark ? HEX(0x202020) : HEX(0xF3F3F3));
    /* en-tête : niveaux, mines restantes, temps */
    char s[48];
    int bx = x + lv_x0(w);
    for (int i = 0; i < 3; i++) {               /* niveaux */
        int tw = text_w(&font_sm, levels[i].name) + 20;
        if (i == D.lv) gfx_round(bx, y + 10, tw, 28, 4, T.accent);
        else if (D.hb == i) gfx_round(bx, y + 10, tw, 28, 4, T.hover);
        gfx_text(&font_sm, bx + 10, y + 17, i == D.lv ? T.on_accent : T.text, levels[i].name);
        bx += tw + 6;
    }
    int gx0 = x + (W - D.W * MC) / 2;           /* mines restantes à gauche, temps à droite */
    sprintf(s, "%d", D.N - D.flags);
    gfx_circle(gx0 + 8, y + 59, 6, T.text);
    gfx_text(&font_uib, gx0 + 22, y + 50, T.text, s);
    char t[16]; sprintf(t, "%d s", D.secs);
    gfx_text(&font_uib, gx0 + D.W * MC - text_w(&font_uib, t), y + 50, T.text, t);
    /* grille */
    static const color ncol[9] = { 0, HEX(0x1976D2), HEX(0x388E3C), HEX(0xD32F2F), HEX(0x283593), HEX(0x8E2424), HEX(0x00838F), HEX(0x222222), HEX(0x757575) };
    int gx = x + (W - D.W * MC) / 2, gy = y + MHEAD;
    for (int j = 0; j < D.H; j++)
        for (int i = 0; i < D.W; i++) {
            int c = j * D.W + i, cx = gx + i * MC, cy = gy + j * MC;
            if (D.open[c] || (D.over && D.mine[c])) {
                gfx_fill(cx, cy, MC - 1, MC - 1, c == D.boom ? HEX(0xE53935) : T.dark ? HEX(0x2E2E2E) : HEX(0xE4E7EC));
                if (D.mine[c]) { gfx_circle(cx + MC / 2, cy + MC / 2, 6, HEX(0x222222)); gfx_circle(cx + MC / 2 - 2, cy + MC / 2 - 2, 1, HEX(0xFFFFFF)); }
                else if (D.num[c]) { char d[2] = { '0' + D.num[c], 0 }; center_text(&font_uib, cx, cy + 4, MC - 1, T.dark && D.num[c] == 7 ? HEX(0xDDDDDD) : ncol[D.num[c]], d); }
            } else {
                color top = D.hover == c && !D.over ? (T.dark ? HEX(0x5A5A5A) : HEX(0xC9D6E8)) : (T.dark ? HEX(0x4A4A4A) : HEX(0xB8C4D6));
                gfx_round(cx, cy, MC - 1, MC - 1, 3, top);
                if (D.flag[c]) {
                    gfx_fill(cx + 9, cy + 6, 2, 14, HEX(0x333333));
                    for (int k = 0; k < 7; k++) gfx_fill(cx + 11, cy + 6 + k, 8 - k, 1, HEX(0xE53935));
                    if (D.over && !D.mine[c]) ui_glyph_x(cx + MC / 2, cy + MC / 2, 7, HEX(0x000000));
                }
            }
        }
    if (D.over) {
        char m[80];
        if (D.won) sprintf(m, "Gagn\xc3\xa9 en %d s ! (record : %d s)  Cliquez pour rejouer.", D.secs, cfg.best_mines[D.lv]);
        else strcpy(m, "Boum ! Cliquez pour rejouer.");
        int mw = text_w(&font_ui, m) + 24;
        gfx_round(x + (W - mw) / 2, y + H - 22 - 4, mw, 24, 12, D.won ? HEX(0x2E7D32) : HEX(0x8E2424));
        center_text(&font_ui, x, y + H - 24, W, HEX(0xFFFFFF), m);
    }
}
static int mines_cell(struct window *w, int mx, int my) {
    int gx = (CW(w) - D.W * MC) / 2;
    int i = (mx - gx) / MC, j = (my - MHEAD) / MC;
    if (mx < gx || my < MHEAD || i >= D.W || j >= D.H) return -1;
    return j * D.W + i;
}
static int mines_lvbtn(struct window *w, int mx, int my) {
    if (my < 10 || my >= 38) return -1;
    int bx = lv_x0(w);
    for (int i = 0; i < 3; i++) { int tw = text_w(&font_sm, levels[i].name) + 20; if (mx >= bx && mx < bx + tw) return i; bx += tw + 6; }
    return -1;
}
static int mines_mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int c = mines_cell(w, mx, my), b = mines_lvbtn(w, mx, my);
    if (ev == EV_LEAVE) { c = -1; b = -1; }
    if (ev == EV_DOWN || ev == EV_RDOWN) {
        if (b >= 0 && ev == EV_DOWN) { D.lv = b; mines_new(); return 1; }
        if (D.over) { if (c >= 0 || my > MHEAD) mines_new(); return 1; }
        if (c < 0) return 0;
        if (ev == EV_RDOWN) {
            if (!D.open[c]) { D.flag[c] = !D.flag[c]; D.flags += D.flag[c] ? 1 : -1; }
            return 1;
        }
        if (D.flag[c]) return 0;
        if (!D.started) mines_place(c);
        if (D.open[c] && D.num[c]) {             /* clic sur un chiffre : ouvre autour si les drapeaux sont posés */
            int x = c % D.W, y = c / D.W, f = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                int xx = x + i, yy = y + j;
                if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H && D.flag[yy * D.W + xx]) f++;
            }
            if (f == D.num[c])
                for (int j = -1; j <= 1 && !D.over; j++) for (int i = -1; i <= 1 && !D.over; i++) {
                    int xx = x + i, yy = y + j;
                    if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H) mines_reveal(yy * D.W + xx);
                }
        } else mines_reveal(c);
        mines_check();
        return 1;
    }
    if (c != D.hover || b != D.hb) { D.hover = c; D.hb = b; return 1; }
    return 0;
}
static void mines_key(struct window *w, struct key_event *k) {
    if (k->code == K_F2 || k->ch == 'n' || k->ch == 'N') { mines_new(); win_invalidate(w); }
    if (k->code == K_ESC) win_close(w);
}
static void mines_tick(struct window *w) { if (D.started && !D.over && D.secs < 999) { D.secs++; win_invalidate(w); } }
static int mines_close(struct window *w) { (void)w; D.win = NULL; return 1; }
static const struct winops mines_ops = { mines_draw, mines_mouse, mines_key, mines_close, mines_tick, NULL };

void mines_open(void) {
    if (D.win) { win_focus(D.win); return; }
    D.hover = D.hb = -1;
    D.win = win_create(APP_MINES, "D\xc3\xa9mineur", IC_MINES, 320, TITLE_H + MBAR_H + MHEAD + 9 * MC + 24, &mines_ops, NULL);
    if (!D.win) return;
    D.win->mbar = &gb_mines; gb_mines.hover = gb_mines.open = -1;
    D.win->resizable = 0;
    mines_new();
}

/* =====================================================================
 * 2048
 * ===================================================================== */
#define TS 96                                   /* tuile */
#define TG 12                                   /* espace */
static struct {
    struct window *win;
    int g[4][4], score, over, won, cont, hover;
    int anim_from[4][4];                        /* apparition : tuiles nouvelles */
    u32 anim_t;
} G;

static void g_add(void) {
    int free_[16], n = 0;
    for (int i = 0; i < 16; i++) if (!G.g[i / 4][i % 4]) free_[n++] = i;
    if (!n) return;
    int c = free_[rand32() % n];
    G.g[c / 4][c % 4] = rand32() % 10 ? 2 : 4;
    G.anim_from[c / 4][c % 4] = 1;
}
static void g_new(void) {
    memset(G.g, 0, sizeof G.g); memset(G.anim_from, 0, sizeof G.anim_from);
    G.score = G.over = G.won = G.cont = 0;
    g_add(); g_add();
    G.anim_t = clock_ms();
}
static int g_can_move(void) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        if (!G.g[y][x]) return 1;
        if (x < 3 && G.g[y][x] == G.g[y][x + 1]) return 1;
        if (y < 3 && G.g[y][x] == G.g[y + 1][x]) return 1;
    }
    return 0;
}
/* déplace vers la gauche une ligne lue par get/set selon la direction */
static int g_move(int dir) {                    /* 0 gauche, 1 droite, 2 haut, 3 bas */
    int moved = 0;
    memset(G.anim_from, 0, sizeof G.anim_from);
    for (int l = 0; l < 4; l++) {
        int *cell[4];
        for (int i = 0; i < 4; i++) {
            int k = dir == 1 || dir == 3 ? 3 - i : i;
            cell[i] = dir < 2 ? &G.g[l][k] : &G.g[k][l];
        }
        int v[4], n = 0, out[4] = { 0 }, merged[4] = { 0 }, m = 0;
        for (int i = 0; i < 4; i++) if (*cell[i]) v[n++] = *cell[i];
        for (int i = 0; i < n; i++) {
            if (m > 0 && out[m - 1] == v[i] && !merged[m - 1]) { out[m - 1] *= 2; merged[m - 1] = 1; G.score += out[m - 1]; if (out[m - 1] == 2048 && !G.cont) G.won = 1; }
            else out[m++] = v[i];
        }
        for (int i = 0; i < 4; i++) {
            if (*cell[i] != out[i]) moved = 1;
            *cell[i] = out[i];
            if (merged[i]) {                    /* fusion : petit effet aussi */
                int k = dir == 1 || dir == 3 ? 3 - i : i;
                if (dir < 2) G.anim_from[l][k] = 2; else G.anim_from[k][l] = 2;
            }
        }
    }
    if (moved) {
        g_add();
        G.anim_t = clock_ms();
        if ((u32)G.score > cfg.best2048) { cfg.best2048 = G.score; cfg_save(); }
        if (!g_can_move()) G.over = 1;
    }
    return moved;
}
static color g_color(int v) {
    switch (v) {
    case 2: return HEX(0xEEE4DA); case 4: return HEX(0xEDE0C8); case 8: return HEX(0xF2B179); case 16: return HEX(0xF59563);
    case 32: return HEX(0xF67C5F); case 64: return HEX(0xF65E3B); case 128: return HEX(0xEDCF72); case 256: return HEX(0xEDCC61);
    case 512: return HEX(0xEDC850); case 1024: return HEX(0xEDC53F); case 2048: return HEX(0xEDC22E);
    }
    return HEX(0x3C3A32);
}
static int g_board_x(struct window *w) { return (CW(w) - (4 * TS + 5 * TG)) / 2; }
#define GHEAD 78
static void g_draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_fill(x, y, W, H, HEX(0xFAF8EF));
    gfx_text(&font_huge, x + g_board_x(w), y + 14, HEX(0x776E65), "2048");
    char s[32];
    int bx = x + W - g_board_x(w);
    for (int k = 0; k < 2; k++) {
        sprintf(s, "%d", k ? (int)cfg.best2048 : G.score);
        int bw = MAX(80, text_w(&font_uib, s) + 24);
        bx -= bw;
        gfx_round(bx, y + 16, bw, 50, 6, HEX(0xBBADA0));
        center_text(&font_sm, bx, y + 21, bw, HEX(0xEEE4DA), k ? "RECORD" : "SCORE");
        center_text(&font_uib, bx, y + 39, bw, HEX(0xFFFFFF), s);
        bx -= 8;
    }
    int ox = x + g_board_x(w), oy = y + GHEAD;
    gfx_round(ox, oy, 4 * TS + 5 * TG, 4 * TS + 5 * TG, 8, HEX(0xBBADA0));
    u32 t = clock_ms() - G.anim_t;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            int cx = ox + TG + i * (TS + TG), cy = oy + TG + j * (TS + TG), v = G.g[j][i];
            gfx_round(cx, cy, TS, TS, 6, HEX(0xCDC1B4));
            if (!v) continue;
            int s2 = TS;
            if (G.anim_from[j][i] == 1 && t < 140) s2 = TS * (40 + (int)t * 60 / 140) / 100;          /* apparition */
            else if (G.anim_from[j][i] == 2 && t < 140) s2 = TS + (int)(t < 70 ? t : 140 - t) * 12 / 70;   /* fusion */
            int d = (TS - s2) / 2;
            gfx_round(cx + d, cy + d, s2, s2, 6, g_color(v));
            sprintf(s, "%d", v);
            const struct font *f = v < 100 ? &font_huge : v < 1000 ? &font_big : &font_title;
            color tc = v <= 4 ? HEX(0x776E65) : HEX(0xF9F6F2);
            if (s2 > TS / 2) gfx_text(f, cx + (TS - text_w(f, s)) / 2, cy + (TS - f->height) / 2 - 2, tc, s);
        }
    const char *help = "Fl\xc3\xa8""ches : d\xc3\xa9placer les tuiles   \xe2\x80\xa2   N : nouvelle partie";
    center_text(&font_sm, x, oy + 4 * TS + 5 * TG + 12, W, HEX(0x8F7A66), help);
    if (G.over) overlay(w, ox, oy, 4 * TS + 5 * TG, 4 * TS + 5 * TG, "Partie termin\xc3\xa9""e", "N ou clic : nouvelle partie");
    else if (G.won && !G.cont) overlay(w, ox, oy, 4 * TS + 5 * TG, 4 * TS + 5 * TG, "2048 !", "Clic : continuer   \xe2\x80\xa2   N : nouvelle partie");
}
static void g_key(struct window *w, struct key_event *k) {
    int d = -1;
    if (k->code == K_LEFT || k->ch == 'q' || k->ch == 'a') d = 0;
    else if (k->code == K_RIGHT || k->ch == 'd') d = 1;
    else if (k->code == K_UP || k->ch == 'z' || k->ch == 'w') d = 2;
    else if (k->code == K_DOWN || k->ch == 's') d = 3;
    else if (k->ch == 'n' || k->ch == 'N' || k->code == K_F2) { g_new(); win_invalidate(w); return; }
    else if (k->code == K_ESC) { win_close(w); return; }
    if (d < 0 || G.over || (G.won && !G.cont)) return;
    if (g_move(d)) win_invalidate(w);
}
static int g_mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)w; (void)mx; (void)my; (void)arg;
    if (ev == EV_DOWN) {
        if (G.over) { g_new(); return 1; }
        if (G.won && !G.cont) { G.cont = 1; return 1; }
    }
    return 0;
}
static void g_poll(struct window *w) {          /* animation des tuiles */
    static int animating;
    int a = clock_ms() - G.anim_t < 160;
    if (a || animating) win_invalidate(w);
    animating = a;
}
static int g_close(struct window *w) { (void)w; G.win = NULL; return 1; }
static const struct winops g_ops = { g_draw, g_mouse, g_key, g_close, NULL, g_poll };

void g2048_open(void) {
    if (G.win) { win_focus(G.win); return; }
    G.win = win_create(APP_2048, "2048", IC_2048, 4 * TS + 5 * TG + 64, TITLE_H + MBAR_H + GHEAD + 4 * TS + 5 * TG + 44, &g_ops, NULL);
    if (!G.win) return;
    G.win->mbar = &gb_2048; gb_2048.hover = gb_2048.open = -1;
    G.win->resizable = 0;
    pit_set(1);
    if (!G.g[0][0] && !G.score) g_new();
    g_new();
}

/* =====================================================================
 * Serpent
 * ===================================================================== */
#define SW 26
#define SH 18
#define SC 24
#define SHEAD 44
static struct {
    struct window *win;
    u8 bx[SW * SH], by[SW * SH];                /* corps : tête en [0] */
    int len, dir, ndir, ax, ay, score, over, paused, started;
    u32 next;
} S;

static void s_apple(void) {
    for (;;) {
        int x = rand32() % SW, y = rand32() % SH, ok = 1;
        for (int i = 0; i < S.len; i++) if (S.bx[i] == x && S.by[i] == y) { ok = 0; break; }
        if (ok) { S.ax = x; S.ay = y; return; }
    }
}
static void s_new(void) {
    S.len = 4; S.dir = S.ndir = 1;
    for (int i = 0; i < S.len; i++) { S.bx[i] = 8 - i; S.by[i] = SH / 2; }
    S.score = 0; S.over = 0; S.paused = 0; S.started = 0;
    s_apple();
    S.next = clock_ms() + 400;
}
static int s_delay(void) { int d = 140 - S.score * 3; return d < 60 ? 60 : d; }
static void s_step(void) {
    static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };   /* haut, droite, bas, gauche */
    S.dir = S.ndir;
    int nx = S.bx[0] + dx[S.dir], ny = S.by[0] + dy[S.dir];
    int grow = nx == S.ax && ny == S.ay;
    if (nx < 0 || ny < 0 || nx >= SW || ny >= SH) { S.over = 1; }
    for (int i = 0; i < S.len - (grow ? 0 : 1) && !S.over; i++) if (S.bx[i] == nx && S.by[i] == ny) S.over = 1;
    if (S.over) {
        if (S.score > cfg.best_snake) { cfg.best_snake = S.score; cfg_save(); }
        return;
    }
    if (grow && S.len < SW * SH) S.len++;
    for (int i = S.len - 1; i > 0; i--) { S.bx[i] = S.bx[i - 1]; S.by[i] = S.by[i - 1]; }
    S.bx[0] = nx; S.by[0] = ny;
    if (grow) { S.score++; s_apple(); }
}
static void s_draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_fill(x, y, W, H, HEX(0x16202C));
    char s[64];
    sprintf(s, "Pommes : %d", S.score);
    gfx_text(&font_uib, x + 16, y + 12, HEX(0xE8EEF4), s);
    sprintf(s, "Record : %d", cfg.best_snake);
    gfx_text(&font_ui, x + W - 16 - text_w(&font_ui, s), y + 13, HEX(0x9AA8B8), s);
    int ox = x + (W - SW * SC) / 2, oy = y + SHEAD;
    gfx_fill(ox, oy, SW * SC, SH * SC, HEX(0x1C2A38));
    for (int j = 0; j < SH; j++) for (int i = (j & 1); i < SW; i += 2) gfx_fill(ox + i * SC, oy + j * SC, SC, SC, HEX(0x1F2E3D));
    gfx_circle(ox + S.ax * SC + SC / 2, oy + S.ay * SC + SC / 2, SC / 2 - 3, HEX(0xEB463C));
    gfx_fill(ox + S.ax * SC + SC / 2, oy + S.ay * SC + 2, 2, 5, HEX(0x6B8E23));
    for (int i = S.len - 1; i >= 0; i--) {
        int t = i * 60 / MAX(1, S.len);
        color c = RGBA(80 - t / 2, 210 - t, 110 - t / 2, 255);
        gfx_round(ox + S.bx[i] * SC + 1, oy + S.by[i] * SC + 1, SC - 2, SC - 2, i ? 6 : 8, c);
    }
    int hx = ox + S.bx[0] * SC, hy = oy + S.by[0] * SC;          /* yeux */
    gfx_circle(hx + SC / 2 - 4, hy + SC / 2 - 3, 2, HEX(0x16202C));
    gfx_circle(hx + SC / 2 + 4, hy + SC / 2 - 3, 2, HEX(0x16202C));
    if (S.over) overlay(w, ox, oy, SW * SC, SH * SC, "Perdu !", "Espace : rejouer");
    else if (!S.started) overlay(w, ox, oy, SW * SC, SH * SC, "Serpent", "Fl\xc3\xa8""ches pour diriger, Espace pour commencer ou faire une pause");
    else if (S.paused) overlay(w, ox, oy, SW * SC, SH * SC, "Pause", "Espace : reprendre");
}
static void s_key(struct window *w, struct key_event *k) {
    int d = -1;
    if (k->code == K_UP) d = 0; else if (k->code == K_RIGHT) d = 1; else if (k->code == K_DOWN) d = 2; else if (k->code == K_LEFT) d = 3;
    if (k->code == K_ESC) { win_close(w); return; }
    if (k->code == K_F2) { s_new(); win_invalidate(w); return; }
    if (k->ch == ' ') {
        if (S.over) s_new();
        else if (!S.started) { S.started = 1; S.next = clock_ms() + s_delay(); }
        else S.paused = !S.paused;
        win_invalidate(w);
        return;
    }
    if (d >= 0) {
        if (!S.started && !S.over) { S.started = 1; S.next = clock_ms() + s_delay(); }
        if ((d + 2) % 4 != S.dir) S.ndir = d;          /* pas de demi-tour */
    }
}
static void s_poll(struct window *w) {
    if (!S.started || S.over || S.paused || w->min || win_focused() != w) return;
    u32 now = clock_ms();
    if ((int)(now - S.next) < 0) return;
    S.next = now + s_delay();
    s_step();
    win_invalidate(w);
}
static int s_mouse(struct window *w, int ev, int mx, int my, int arg) { (void)w; (void)ev; (void)mx; (void)my; (void)arg; return 0; }
static int s_close(struct window *w) { (void)w; S.win = NULL; return 1; }
static const struct winops s_ops = { s_draw, s_mouse, s_key, s_close, NULL, s_poll };

void snake_open(void) {
    if (S.win) { win_focus(S.win); return; }
    S.win = win_create(APP_SNAKE, "Serpent", IC_SNAKE, SW * SC + 40, TITLE_H + MBAR_H + SHEAD + SH * SC + 20, &s_ops, NULL);
    if (!S.win) return;
    S.win->mbar = &gb_snake; gb_snake.hover = gb_snake.open = -1;
    S.win->resizable = 0;
    pit_set(1);
    s_new();
}

static void games_prepare(void *ctx) {
    int app = (int)(long)ctx;
    if (app == APP_MINES) for (int i = 0; i < 3; i++) ga_mines[2 + i].flags = D.lv == i ? MI_CHECK : 0;
    if (app == APP_SNAKE) {
        ga_snake[1].flags = S.started && !S.over ? (S.paused ? MI_CHECK : 0) : MI_OFF;
    }
}
static void games_cb(int id, void *ctx) {
    int app = (int)(long)ctx;
    struct window *w = app == APP_MINES ? D.win : app == APP_2048 ? G.win : S.win;
    if (!w) return;
    switch (id) {
    case GA_CLOSE: win_close(w); return;
    case GA_NEW: if (app == APP_MINES) mines_new(); else if (app == APP_2048) g_new(); else s_new(); break;
    case GA_PAUSE: if (S.started && !S.over) S.paused = !S.paused; break;
    case GA_HELP:
        msgbox(w, app_names[app], app == APP_MINES ?
            "Ouvrez toutes les cases sans mine.\nUn chiffre indique le nombre de mines voisines.\nClic droit : poser un drapeau. Clic sur un chiffre : ouvrir autour.\nLe premier clic ne tombe jamais sur une mine." :
            app == APP_2048 ? "Faites glisser les tuiles avec les fl\xc3\xa8""ches (ou Z Q S D).\nDeux tuiles identiques fusionnent.\nAtteignez la tuile 2048 !" :
            "Guidez le serpent avec les fl\xc3\xa8""ches et mangez les pommes.\nNe touchez ni les bords ni votre queue.\nEspace : pause.",
            MB_OK, NULL, NULL);
        return;
    default:
        if (id >= GA_LV && id < GA_LV + 3 && app == APP_MINES) { D.lv = id - GA_LV; mines_new(); }
    }
    win_invalidate(w);
}
