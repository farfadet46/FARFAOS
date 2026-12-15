/* app_settings.c - Paramètres */
extern int usb_mice;
#include "ui.h"
#include "version.h"
#include "net.h"
extern int net_autotime;

#define NAV_W 250
#define NPAGES 10
#define MAXREG 96

static const char *page_names[NPAGES] = {
    "Affichage", "Personnalisation", "Souris", "Date et heure", "Stockage", "R\xc3\xa9seau", "Presse-papiers", "Barre des t\xc3\xa2""ches", "Sons", "\xc3\x80 propos" };

struct reg { int id, x, y, w, h; };
static struct {
    struct window *win;
    int page, scroll, content_h;
    int hover, press, drag;
    struct reg r[MAXREG]; int nr;
    int sel_mode, old_mode, confirm, confirm_left;
    struct datetime dt; int dt_edit;
    u32 *thumbs[NWALLS]; int thumbs_dark;
} S;

/* ---------- zones cliquables enregistrées pendant le dessin ---------- */
static int clip_top, clip_bot;          /* zone de contenu visible (écran) */
static void reg(int id, int x, int y, int w, int h) {
    if (S.nr >= MAXREG || !S.win) return;
    int y0 = MAX(y, clip_top), y1 = MIN(y + h, clip_bot);
    if (y1 <= y0) return;
    S.r[S.nr++] = (struct reg){ id, x - CX(S.win), y0 - CY(S.win), w, y1 - y0 };
}
static int reg_at(int mx, int my) {
    for (int i = S.nr - 1; i >= 0; i--) if (ui_hit(mx, my, S.r[i].x, S.r[i].y, S.r[i].w, S.r[i].h)) return S.r[i].id;
    return -1;
}
static const struct reg *reg_get(int id) {
    for (int i = 0; i < S.nr; i++) if (S.r[i].id == id) return &S.r[i];
    return NULL;
}
static int hv(int id) { return S.hover == id ? UI_HOVER | (S.press == id ? UI_PRESS : 0) : 0; }

/* ---------- petites icônes vectorielles ---------- */
static void nav_glyph(int p, int x, int y, color c) {
    switch (p) {
    case 0: gfx_round_border(x, y + 1, 16, 11, 2, c); gfx_fill(x + 7, y + 12, 2, 2, c); gfx_fill(x + 4, y + 14, 8, 1, c); break;
    case 1: gfx_ring(x + 8, y + 8, 7, 1, c); gfx_circle(x + 5, y + 6, 1, c); gfx_circle(x + 9, y + 4, 1, c); gfx_circle(x + 12, y + 7, 1, c); gfx_circle(x + 7, y + 11, 2, c); break;
    case 2: gfx_round_border(x + 3, y, 10, 16, 5, c); gfx_fill(x + 8, y + 2, 1, 4, c); break;
    case 3: gfx_ring(x + 8, y + 8, 7, 1, c); gfx_line(x + 8, y + 8, x + 8, y + 4, 1.2f, c); gfx_line(x + 8, y + 8, x + 11, y + 10, 1.2f, c); break;
    case 4: gfx_round_border(x, y + 4, 16, 9, 2, c); gfx_circle(x + 12, y + 8, 1, c); gfx_fill(x + 3, y + 8, 5, 1, c); break;
    case 8: gfx_fill(x + 1, y + 5, 4, 6, c); gfx_line(x + 5, y + 5, x + 10, y + 1, 1.6f, c);     /* haut-parleur */
            gfx_line(x + 5, y + 11, x + 10, y + 15, 1.6f, c); gfx_line(x + 10, y + 1, x + 10, y + 15, 1.6f, c);
            gfx_line(x + 13, y + 5, x + 15, y + 8, 1.4f, c); gfx_line(x + 15, y + 8, x + 13, y + 11, 1.4f, c); break;
    case 9: gfx_ring(x + 8, y + 8, 7, 1, c); gfx_fill(x + 7, y + 7, 2, 5, c); gfx_fill(x + 7, y + 4, 2, 2, c); break;
    case 7: gfx_round_border(x, y + 1, 16, 14, 2, c); gfx_fill(x + 1, y + 10, 14, 1, c); gfx_fill(x + 4, y + 12, 2, 2, c); gfx_fill(x + 7, y + 12, 2, 2, c); gfx_fill(x + 10, y + 12, 2, 2, c); break;
    case 6: gfx_round_border(x + 2, y + 2, 12, 14, 2, c); gfx_round(x + 5, y, 6, 4, 1, c); gfx_fill(x + 5, y + 8, 6, 1, c); gfx_fill(x + 5, y + 11, 4, 1, c); break;
    case 5: gfx_ring(x + 8, y + 8, 7, 1, c); gfx_line(x + 8, y + 1, x + 8, y + 15, 1.0f, c); gfx_line(x + 1, y + 8, x + 15, y + 8, 1.0f, c);
            gfx_ring(x + 8, y + 8, 3, 1, c); break;
    }
}

/* ---------- composants locaux ---------- */
static void slider(int id, int x, int y, int w, int val, int max) {
    int tx = x + 10, tw = w - 20;
    int px = tx + tw * val / max;
    gfx_round(tx, y + 8, tw, 4, 2, T.dark ? HEX(0x9A9A9A) : HEX(0x8A8A8A));
    gfx_round(tx, y + 8, px - tx, 4, 2, T.accent);
    for (int i = 0; i <= max; i++) gfx_fill(tx + tw * i / max, y + 16, 1, 4, T.text3);
    gfx_circle(px, y + 10, 10, T.dark ? HEX(0x454545) : HEX(0xFFFFFF));
    gfx_ring(px, y + 10, 10, 1, T.ctl_border);
    gfx_circle(px, y + 10, S.hover == id || S.drag == id ? 7 : 5, T.accent);
    reg(id, x, y - 4, w, 28);
}
static int slider_val(int id, int mx, int max) {
    const struct reg *r = reg_get(id);
    if (!r) return -1;
    int tx = r->x + 10, tw = r->w - 20;
    return CLAMP(((mx - tx) * max + tw / 2) / tw, 0, max);
}
static void card_text(int x, int y, const char *t, const char *sub) {
    gfx_text(&font_ui, x, sub ? y : y + 7, T.text, t);
    if (sub) gfx_text(&font_sm, x, y + 18, T.text2, sub);
}
static void spinner(int id, int x, int y, int val, const char *label, int w) {
    ui_card(x, y, w, 96);
    gfx_text(&font_sm, x + (w - text_w(&font_sm, label)) / 2, y + 6, T.text2, label);
    if (S.hover == id) gfx_round(x + 4, y + 22, w - 8, 18, 3, T.hover);
    ui_glyph_chevron(x + w / 2, y + 31, 3, T.text);
    reg(id, x + 4, y + 22, w - 8, 18);
    char s[8]; sprintf(s, id == 504 ? "%d" : "%02d", val);
    gfx_text(&font_title, x + (w - text_w(&font_title, s)) / 2, y + 44, T.text, s);
    if (S.hover == id + 1) gfx_round(x + 4, y + 72, w - 8, 18, 3, T.hover);
    ui_glyph_chevron(x + w / 2, y + 81, 1, T.text);
    reg(id + 1, x + 4, y + 72, w - 8, 18);
}

/* ---------- informations système ---------- */
static const char *mois[] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
    "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
static const char *jours[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
static int weekday(int d, int m, int y) { if (m < 3) { m += 12; y--; } return (d + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7; }

/* ---------- pages ---------- */
static int page_display(int x, int y, int w) {
    char s[96];
    if (S.confirm) {
        ui_card(x, y, w, 76);
        gfx_round(x, y, 4, 76, 2, T.accent);
        gfx_text(&font_uib, x + 18, y + 12, T.text, "Conserver ces param\xc3\xa8tres d'affichage ?");
        sprintf(s, "Retour aux param\xc3\xa8tres pr\xc3\xa9""c\xc3\xa9""dents dans %d secondes.", S.confirm_left);
        gfx_text(&font_ui, x + 18, y + 36, T.text2, s);
        ui_button(x + w - 250, y + 22, 116, 32, "Conserver", UI_ACCENT | hv(151)); reg(151, x + w - 250, y + 22, 116, 32);
        ui_button(x + w - 126, y + 22, 112, 32, "R\xc3\xa9tablir", hv(152)); reg(152, x + w - 126, y + 22, 112, 32);
        y += 88;
    }
    ui_card(x, y, w, 68);
    nav_glyph(0, x + 18, y + 26, T.text);
    sprintf(s, "%d x %d, %d bits par pixel (%s couleurs)", screen_w, screen_h, scr_bpp, scr_bpp >= 24 ? "16,7 millions de" : "65 536");
    card_text(x + 52, y + 16, "R\xc3\xa9solution actuelle", s);
    y += 76;
    gfx_text(&font_uib, x + 2, y + 10, T.text, "R\xc3\xa9solutions disponibles");
    y += 34;
    int lh = 40;
    ui_card(x, y, w, nvmodes * lh + 8);
    for (int i = 0; i < nvmodes; i++) {
        int ry = y + 4 + i * lh;
        if (S.hover == 200 + i) gfx_round(x + 4, ry, w - 8, lh - 2, 4, T.hover);
        ui_radio(x + 16, ry + 9, S.sel_mode == i, S.hover == 200 + i);
        sprintf(s, "%d x %d", vmodes[i].w, vmodes[i].h);
        gfx_text(&font_ui, x + 50, ry + 12, T.text, s);
        int next = uefi && cfg.w == vmodes[i].w && cfg.h == vmodes[i].h && i != cur_vmode;
        sprintf(s, "%d bits%s", vmodes[i].bpp, i == cur_vmode ? "  \xe2\x80\x94  actuelle" : next ? "  \xe2\x80\x94  au prochain d\xc3\xa9marrage" : "");
        gfx_text(&font_ui, x + 200, ry + 12, T.text2, s);
        int ratio = vmodes[i].w * 100 / vmodes[i].h;
        const char *ar = ratio == 133 ? "4:3" : ratio == 177 ? "16:9" : ratio == 160 ? "16:10" : ratio == 125 ? "5:4" : "";
        gfx_text(&font_ui, x + w - 20 - text_w(&font_ui, ar), ry + 12, T.text3, ar);
        reg(200 + i, x + 4, ry, w - 8, lh - 2);
    }
    y += nvmodes * lh + 16;
    if (uefi) {                                   /* UEFI : l'écran est réglé au démarrage */
        gfx_text(&font_sm, x + 2, y + 8, T.text2, "D\xc3\xa9marrage UEFI : la nouvelle r\xc3\xa9solution s'applique au prochain d\xc3\xa9marrage.");
        int en2 = S.sel_mode >= 0 && S.sel_mode < nvmodes && (vmodes[S.sel_mode].w != cfg.w || vmodes[S.sel_mode].h != cfg.h);
        ui_button(x + w - 130, y + 28, 130, 32, "Appliquer", UI_ACCENT | (en2 ? hv(153) : UI_OFF));
        if (en2) reg(153, x + w - 130, y + 28, 130, 32);
        return y + 72;
    }
    int en = S.sel_mode != cur_vmode && !S.confirm;
    ui_button(x + w - 130, y, 130, 32, "Appliquer", UI_ACCENT | (en ? hv(150) : UI_OFF));
    if (en) reg(150, x + w - 130, y, 130, 32);
    return y + 44;
}

static int page_perso(int x, int y, int w) {
    gfx_text(&font_uib, x + 2, y + 6, T.text, "Mode de couleur");
    y += 30;
    for (int i = 0; i < 2; i++) {
        int tx = x + i * 172, tw = 160;
        ui_card(tx, y, tw, 120);
        if (cfg.dark == i) gfx_round_border(tx, y, tw, 120, 6, T.accent), gfx_round_border(tx + 1, y + 1, tw - 2, 118, 5, T.accent);
        else if (S.hover == 300 + i) gfx_round_border(tx, y, tw, 120, 6, T.text3);
        /* aperçu */
        color bgc = i ? HEX(0x202020) : HEX(0xF3F3F3), wc = i ? HEX(0x2C2C2C) : HEX(0xFFFFFF), lc = i ? HEX(0x5A5A5A) : HEX(0xD0D0D0);
        gfx_round(tx + 12, y + 12, tw - 24, 70, 4, bgc);
        gfx_round(tx + 26, y + 24, tw - 52, 46, 4, wc);
        gfx_fill(tx + 34, y + 34, 60, 4, lc); gfx_fill(tx + 34, y + 44, 40, 4, lc);
        gfx_round(tx + 34, y + 54, 30, 8, 3, accent_color(cfg.accent, i));
        ui_radio(tx + 12, y + 90, cfg.dark == i, S.hover == 300 + i);
        gfx_text(&font_ui, tx + 40, y + 93, T.text, i ? "Sombre" : "Clair");
        reg(300 + i, tx, y, tw, 120);
    }
    y += 136;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "Couleur d'accentuation");
    y += 30;
    ui_card(x, y, w, 70);
    for (int i = 0; i < NACCENTS; i++) {
        int cx = x + 34 + i * 52, cy = y + 35;
        if (cfg.accent == i) gfx_ring(cx, cy, 20, 2, T.text);
        else if (S.hover == 310 + i) gfx_ring(cx, cy, 20, 1, T.text3);
        gfx_circle(cx, cy, 15, accent_color(i, cfg.dark));
        if (cfg.accent == i) gfx_line(cx - 6, cy, cx - 2, cy + 4, 1.8f, T.on_accent), gfx_line(cx - 2, cy + 4, cx + 6, cy - 4, 1.8f, T.on_accent);
        reg(310 + i, cx - 21, cy - 21, 42, 42);
    }
    gfx_text(&font_ui, x + 34 + NACCENTS * 52, y + 28, T.text2, accent_names[cfg.accent]);
    y += 86;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "Arri\xc3\xa8re-plan");
    y += 30;
    if (S.thumbs_dark != cfg.dark || !S.thumbs[0]) {
        for (int i = 0; i < NWALLS; i++) {
            if (!S.thumbs[i]) S.thumbs[i] = kalloc(128 * 80 * 4);
            wallpaper_thumb(i, cfg.dark, S.thumbs[i], 128, 80);
        }
        S.thumbs_dark = cfg.dark;
    }
    for (int i = 0; i < NWALLS; i++) {
        int tx = x + i * 142;
        gfx_blit(S.thumbs[i], 128, 80, tx + 4, y + 4, 255);
        if (cfg.wallpaper == i) gfx_round_border(tx, y, 136, 88, 6, T.accent), gfx_round_border(tx + 1, y + 1, 134, 86, 5, T.accent), gfx_round_border(tx + 2, y + 2, 132, 84, 4, T.accent);
        else if (S.hover == 320 + i) gfx_round_border(tx + 2, y + 2, 132, 84, 4, T.text3);
        gfx_text(&font_ui, tx + (136 - text_w(&font_ui, wall_names[i])) / 2, y + 96, T.text, wall_names[i]);
        reg(320 + i, tx, y, 136, 112);
    }
    y += 126;
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "\xc3\x89""cran de verrouillage au d\xc3\xa9marrage", "Affiche l'heure et la date avant le bureau");
    ui_toggle(x + w - 60, y + 22, cfg.lock, S.hover == 330);
    reg(330, x + w - 70, y + 14, 60, 36);
    y += 76;
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "Mot de passe de session",
              cfg.pw_set ? "Demand\xc3\xa9 au d\xc3\xa9marrage, au verrouillage et au retour de l'\xc3\xa9""conomiseur" : "Aucun : le bureau s'ouvre sans mot de passe");
    if (cfg.pw_set) {
        ui_button(x + w - 252, y + 16, 116, 32, "Modifier...", hv(360)); reg(360, x + w - 252, y + 16, 116, 32);
        ui_button(x + w - 128, y + 16, 110, 32, "Supprimer...", hv(361)); reg(361, x + w - 128, y + 16, 110, 32);
    } else { ui_button(x + w - 128, y + 16, 110, 32, "D\xc3\xa9""finir...", UI_ACCENT | hv(362)); reg(362, x + w - 128, y + 16, 110, 32); }
    y += 88;
    /* économiseur d'écran */
    gfx_text(&font_uib, x + 2, y + 6, T.text, "\xc3\x89""conomiseur d'\xc3\xa9""cran");
    y += 30;
    for (int i = 0; i < NSAVERS; i++) {
        int tx = x + i * 142;
        saver_thumb(i, tx + 4, y + 4, 128, 80);
        if (cfg.saver == i) gfx_round_border(tx, y, 136, 88, 6, T.accent), gfx_round_border(tx + 1, y + 1, 134, 86, 5, T.accent), gfx_round_border(tx + 2, y + 2, 132, 84, 4, T.accent);
        else if (S.hover == 340 + i) gfx_round_border(tx + 2, y + 2, 132, 84, 4, T.text3);
        gfx_text(&font_ui, tx + (136 - text_w(&font_ui, saver_names[i])) / 2, y + 96, T.text, saver_names[i]);
        reg(340 + i, tx, y, 136, 112);
    }
    y += 126;
    char s[24];
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "D\xc3\xa9marrer apr\xc3\xa8s", "Temps sans clavier ni souris");
    ui_button(x + w - 170, y + 16, 40, 32, "-", hv(350)); reg(350, x + w - 170, y + 16, 40, 32);
    if (cfg.saver_min == 255) strcpy(s, "Jamais"); else sprintf(s, "%d min", saver_delay_min());
    gfx_text(&font_uib, x + w - 95 - text_w(&font_uib, s) / 2, y + 25, T.text, s);
    ui_button(x + w - 58, y + 16, 40, 32, "+", hv(351)); reg(351, x + w - 58, y + 16, 40, 32);
    y += 76;
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "\xc3\x89""cran de verrouillage au retour",
              cfg.pw_set ? "Toujours, puisqu'un mot de passe est d\xc3\xa9""fini" : "Il faut cliquer une fois de plus pour retrouver le bureau");
    ui_toggle(x + w - 60, y + 22, cfg.saver_lock || cfg.pw_set, S.hover == 352 && !cfg.pw_set);
    if (!cfg.pw_set) reg(352, x + w - 70, y + 14, 60, 36);
    y += 76;
    ui_button(x, y, 120, 32, "Aper\xc3\xa7u", hv(353)); reg(353, x, y, 120, 32);
    return y + 48;
}

static int page_mouse(int x, int y, int w) {
    static const char *spd[] = { "Tr\xc3\xa8s lente", "Lente", "Un peu lente", "Normale", "Un peu rapide", "Rapide", "Tr\xc3\xa8s rapide" };
    ui_card(x, y, w, 84);
    card_text(x + 18, y + 14, "Vitesse du pointeur", spd[cfg.mspeed]);
    slider(400, x + 18, y + 50, MIN(w - 36, 420), cfg.mspeed, 6);
    y += 96;
    ui_card(x, y, w, 120);
    card_text(x + 18, y + 14, "Taille du pointeur", NULL);
    for (int i = 0; i < 3; i++) {
        int tx = x + 18 + i * 96, ty = y + 44;
        gfx_round(tx, ty, 84, 64, 6, T.dark ? HEX(0x1F1F1F) : HEX(0xF3F3F3));
        if (cfg.cursize == i) gfx_round_border(tx, ty, 84, 64, 6, T.accent), gfx_round_border(tx + 1, ty + 1, 82, 62, 5, T.accent);
        else if (S.hover == 410 + i) gfx_round_border(tx, ty, 84, 64, 6, T.text3);
        int cw = cursor_w[i], ch = cursor_h[i];
        for (int j = 0; j < ch && j < 60; j++) gfx_blit(cursor_img[i] + j * 32, cw, 1, tx + (84 - cw) / 2 + 4, ty + (64 - MIN(ch, 60)) / 2 + j, 255);
        reg(410 + i, tx, ty, 84, 64);
    }
    y += 132;
    static const char *dbl[] = { "Lente", "Moyenne", "Rapide" };
    ui_card(x, y, w, 84);
    card_text(x + 18, y + 14, "Vitesse du double-clic", dbl[cfg.dbl]);
    slider(420, x + 18, y + 50, MIN(w - 36, 260), cfg.dbl, 2);
    y += 96;
    ui_card(x, y, w, 64);
    char s[48]; sprintf(s, "%d ligne%s \xc3\xa0 la fois", cfg.wheel, cfg.wheel > 1 ? "s" : "");
    card_text(x + 18, y + 14, "D\xc3\xa9""filement avec la molette", s);
    ui_button(x + w - 130, y + 16, 40, 32, "-", hv(430)); reg(430, x + w - 130, y + 16, 40, 32);
    sprintf(s, "%d", cfg.wheel);
    gfx_text(&font_uib, x + w - 75 - text_w(&font_uib, s) / 2, y + 25, T.text, s);
    ui_button(x + w - 58, y + 16, 40, 32, "+", hv(431)); reg(431, x + w - 58, y + 16, 40, 32);
    y += 76;
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "Molette de la souris", mouse_wheel_ok ? "D\xc3\xa9tect\xc3\xa9""e (souris IntelliMouse)" : "Non d\xc3\xa9tect\xc3\xa9""e");
    return y + 76;
}

static int page_date(int x, int y, int w) {
    struct datetime t; rtc_read(&t);
    char s[96];
    ui_card(x, y, w, 110);
    sprintf(s, "%02d:%02d:%02d", t.hour, t.min, t.sec);
    gfx_text(&font_huge, x + 22, y + 14, T.text, s);
    sprintf(s, "%s %d %s %d", jours[weekday(t.day, t.month, t.year)], t.day, mois[(t.month + 11) % 12], t.year);
    gfx_text(&font_big, x + 24, y + 68, T.text2, s);
    y += 122;
    if (!S.dt_edit) S.dt = t;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "R\xc3\xa9gler la date et l'heure");
    y += 30;
    ui_card(x, y, w, 186);
    gfx_text(&font_sm, x + 18, y + 14, T.text2, "Utilisez les fl\xc3\xa8""ches pour modifier les valeurs, puis cliquez sur Appliquer.");
    const char *lbl[] = { "Jour", "Mois", "Ann\xc3\xa9""e", "Heure", "Minute" };
    int val[] = { S.dt.day, S.dt.month, S.dt.year, S.dt.hour, S.dt.min };
    for (int i = 0; i < 5; i++) spinner(500 + 2 * i, x + 18 + i * 92 + (i >= 3 ? 20 : 0), y + 38, val[i], lbl[i], 80);
    ui_button(x + 18, y + 144, 120, 30, "Appliquer", UI_ACCENT | (S.dt_edit ? hv(520) : UI_OFF));
    if (S.dt_edit) reg(520, x + 18, y + 144, 120, 30);
    ui_button(x + 148, y + 144, 120, 30, "Annuler", S.dt_edit ? hv(521) : UI_OFF);
    if (S.dt_edit) reg(521, x + 148, y + 144, 120, 30);
    y += 198;
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "Source de l'heure", "Horloge temps r\xc3\xa9""el (CMOS) de l'ordinateur");
    return y + 76;
}

static void kb_str(u32 kb, char *o) {             /* 1234 Ko, 56,7 Mo, 8,9 Go */
    if (kb < 10240) sprintf(o, "%u Ko", kb);
    else if (kb < 10240u * 1024) sprintf(o, "%u,%u Mo", kb / 1024, kb % 1024 * 10 / 1024);
    else sprintf(o, "%u,%u Go", kb / 1048576, kb % 1048576 / 104858);
}
static int page_storage(int x, int y, int w) {
    char s[96], k1[24], k2[24];
    u32 tot = fs_total_kb(), fr = fs_free_kb(), used = tot - fr;
    ui_card(x, y, w, 120);
    nav_glyph(4, x + 18, y + 18, T.text);
    gfx_text(&font_uib, x + 48, y + 18, T.text, "Disque syst\xc3\xa8me (C:)");
    kb_str(used, k1); kb_str(tot, k2);
    sprintf(s, "%s utilis\xc3\xa9s sur %s", k1, k2);
    gfx_text(&font_ui, x + w - 18 - text_w(&font_ui, s), y + 18, T.text2, s);
    int bw = w - 36;
    gfx_round(x + 18, y + 52, bw, 10, 5, T.dark ? HEX(0x3A3A3A) : HEX(0xE0E0E0));
    if (tot) gfx_round(x + 18, y + 52, MAX(10, (int)((u32)bw * used / tot)), 10, 5, T.accent);
    kb_str(fr, k1); sprintf(s, "%s disponibles", k1);
    gfx_text(&font_sm, x + 18, y + 76, T.text2, s);
    sprintf(s, "Syst\xc3\xa8me de fichiers FarfaFS  \xe2\x80\xa2  %s", disk_lba ? "acc\xc3\xa8s LBA" : "acc\xc3\xa8s CHS");
    gfx_text(&font_sm, x + 18, y + 94, T.text3, s);
    y += 132;
    int nf = 0, nd = 0, nt = 0, used_e = 0; u32 bytes = 0, tbytes = 0;      /* en Ko */
    for (int i = 0; i < FS_NENT; i++) if (fs_dir[i].name[0]) {
        used_e++;
        if (fs_in_trash(i)) { if (!(fs_dir[i].flags & 1)) tbytes += (fs_dir[i].size + 1023) / 1024; if (fs_dir[i].flags & FS_F_TRASH) nt++; continue; }
        if (fs_dir[i].flags & FS_F_HIDDEN) continue;
        if (fs_dir[i].flags & 1) nd++; else { nf++; bytes += (fs_dir[i].size + 1023) / 1024; }
    }
    const char *lab[] = { "Fichiers", "Dossiers", "Taille des fichiers", "Corbeille", "Entr\xc3\xa9""es libres" };
    char v[5][48];
    sprintf(v[0], "%d", nf); sprintf(v[1], "%d", nd);
    kb_str(bytes, v[2]);
    kb_str(tbytes, k1); sprintf(v[3], "%d \xc3\xa9l\xc3\xa9ment(s), %s", nt, k1);
    sprintf(v[4], "%d sur %d", FS_NENT - used_e, FS_NENT);
    ui_card(x, y, w, 5 * 44 + 8);
    for (int i = 0; i < 5; i++) {
        int ry = y + 4 + i * 44;
        if (i) gfx_fill(x + 16, ry, w - 32, 1, T.sep);
        gfx_text(&font_ui, x + 18, ry + 14, T.text, lab[i]);
        gfx_text(&font_ui, x + w - 18 - text_w(&font_ui, v[i]), ry + 14, T.text2, v[i]);
    }
    y += 5 * 44 + 20;
    /* clés USB et disques amovibles (formatés ou non) */
    int nk = 0;
    for (int d = 1; d < nbdisks; d++) {
        if (!disk_formattable(d)) continue;
        nk++;
        char desc[120]; disk_describe(d, desc);
        char *nl = desc; while (*nl && *nl != '\n') nl++;
        if (*nl) *nl++ = 0;
        u32 gb10 = ((bdisks[d].sectors / 2048) * 10 + 512) / 1024;
        ui_card(x, y, w, 84);
        gfx_blit(icon(IC_USB, 24), 24, 24, x + 16, y + 14, 255);
        char t[100];
        sprintf(t, "Cl\xc3\xa9 USB  \xe2\x80\x94  %u,%u Go", gb10 / 10, gb10 % 10);
        gfx_text(&font_uib, x + 50, y + 16, T.text, t);
        /* volumes montés : place libre ; sinon, contenu brut (NTFS, exFAT, vide...) */
        u16 vr[8]; int nv = vfs_roots(vr, 8), shown = 0;
        for (int i = 0; i < nv; i++) {
            if (fatvols_disk(vr[i]) != d) continue;
            u32 vt = vfs_total_kb(vr[i]), vf = vfs_free_kb(vr[i]);
            sprintf(t, "%s (FAT%d) \xe2\x80\x94 %u Mo libres sur %u Mo", FE(vr[i])->name, vfs_type(vr[i]), vf / 1024, vt / 1024);
            gfx_text(&font_sm, x + 50, y + 44, T.text2, t);
            shown = 1; break;
        }
        if (!shown) {
            sprintf(t, "%s \xe2\x80\x94 illisible par FarfaOS : formatez-la pour l'utiliser", nl);
            gfx_text(&font_sm, x + 50, y + 44, T.text2, t);
        }
        ui_button(x + w - 140, y + 26, 120, 32, "Formater...", hv(610 + d)); reg(610 + d, x + w - 140, y + 26, 120, 32);
        y += 96;
    }
    /* autres volumes (disque dur avec une partition FAT, etc.) */
    u16 vr[8]; int nv = vfs_roots(vr, 8);
    for (int i = 0; i < nv; i++) {
        if (disk_formattable(fatvols_disk(vr[i]))) continue;
        u32 vt = vfs_total_kb(vr[i]), vf = vfs_free_kb(vr[i]);
        ui_card(x, y, w, 84);
        gfx_blit(icon(file_icon(vr[i]), 24), 24, 24, x + 16, y + 14, 255);
        char t[80];
        sprintf(t, "%s  (%s)", FE(vr[i])->name, file_type(vr[i]));
        gfx_text(&font_uib, x + 50, y + 16, T.text, t);
        sprintf(t, "%u Mo libres sur %u Mo", vf / 1024, vt / 1024);
        gfx_text(&font_ui, x + w - 18 - text_w(&font_ui, t), y + 16, T.text2, t);
        gfx_round(x + 18, y + 52, bw, 10, 5, T.dark ? HEX(0x3A3A3A) : HEX(0xE0E0E0));
        if (vt) gfx_round(x + 18, y + 52, MAX(10, (int)((u32)bw * ((vt - vf) / 64) / (vt / 64 + 1))), 10, 5, T.accent);
        y += 96;
    }
    if (!nk && !nv) {
        ui_card(x, y, w, 56);
        gfx_text(&font_ui, x + 18, y + 12, T.text2, "Aucune cl\xc3\xa9 USB branch\xc3\xa9""e.");
        gfx_text(&font_sm, x + 18, y + 32, T.text3, "Branchez-en une \xc3\xa0 tout moment : elle appara\xc3\xaetra ici et dans l'Explorateur.");
        y += 68;
    }
    ui_button(x, y, 220, 32, "Ouvrir l'Explorateur de fichiers", hv(600)); reg(600, x, y, 220, 32);
    ui_button(x + 230, y, 160, 32, "Ouvrir la corbeille", hv(601)); reg(601, x + 230, y, 160, 32);
    return y + 44;
}

static int page_net(int x, int y, int w) {
    char s[128];
    int any = 0;
    for (int i = 0; i < 4; i++) {
        struct netif *n = net_if(i);
        if (!n) continue;
        any = 1;
        int active = n == netcfg.nif, link = !n->gone && n->link(n);
        ui_card(x, y, w, 76);
        nav_glyph(5, x + 18, y + 18, T.text);
        gfx_text(&font_uib, x + 48, y + 16, T.text, n->kind);
        sprintf(s, "%s  \xe2\x80\xa2  %02x:%02x:%02x:%02x:%02x:%02x", n->name, n->mac[0], n->mac[1], n->mac[2], n->mac[3], n->mac[4], n->mac[5]);
        gfx_text(&font_sm, x + 48, y + 42, T.text3, s);
        const char *st = !link ? (n->kind[0] == 'E' ? "C\xc3\xa2""ble d\xc3\xa9""branch\xc3\xa9" : "Pas de lien")
                       : active && netcfg.state == 2 ? "Connect\xc3\xa9" : active ? "Connexion en cours..." : "En attente";
        gfx_text(&font_ui, x + w - 18 - text_w(&font_ui, st), y + 16, active && netcfg.state == 2 ? T.accent : T.text2, st);
        y += 88;
    }
    if (!any) {
        ui_card(x, y, w, 76);
        gfx_text(&font_ui, x + 18, y + 14, T.text2, "Aucune carte r\xc3\xa9seau prise en charge.");
        gfx_text(&font_sm, x + 18, y + 38, T.text3, "Cartes g\xc3\xa9r\xc3\xa9""es : Intel PRO/1000 et I217/I218/I219, Realtek RTL8139/8111/8168, partage USB.");
        y += 88;
    }
    if (net_ready()) {
        const char *lab[] = { "Adresse IP", "Masque", "Passerelle", "Serveur DNS" };
        u32 val[] = { netcfg.ip, netcfg.mask, netcfg.gw, netcfg.dns };
        ui_card(x, y, w, 4 * 40 + 8);
        for (int i = 0; i < 4; i++) {
            ip_str(val[i], s);
            gfx_text(&font_ui, x + 18, y + 14 + i * 40, T.text, lab[i]);
            gfx_text(&font_ui, x + w - 18 - text_w(&font_ui, s), y + 14 + i * 40, T.text2, s);
            if (i) gfx_fill(x + 12, y + 4 + i * 40, w - 24, 1, T.sep);
        }
        y += 4 * 40 + 20;
    }
    ui_card(x, y, w, 68);
    gfx_text(&font_ui, x + 18, y + 14, T.text, "Mettre l'horloge \xc3\xa0 l'heure par Internet");
    gfx_text(&font_sm, x + 18, y + 38, T.text3, "Une fois, apr\xc3\xa8s chaque connexion (serveurs NTP).");
    ui_toggle(x + w - 60, y + 22, net_autotime, S.hover == 700); reg(700, x + w - 60, y + 22, 40, 20);
    y += 80;
    ui_card(x, y, w, 92);
    gfx_text(&font_uib, x + 18, y + 14, T.text, "Pas de Wi-Fi ?");
    gfx_text(&font_sm, x + 18, y + 40, T.text2, "Branchez votre t\xc3\xa9l\xc3\xa9phone en USB et activez le partage de connexion USB");
    gfx_text(&font_sm, x + 18, y + 60, T.text2, "(Android : Param\xc3\xa8tres > Point d'acc\xc3\xa8s et partage de connexion > Partage via USB).");
    y += 104;
    ui_button(x, y, 200, 32, "Ouvrir le Navigateur", hv(701)); reg(701, x, y, 200, 32);
    return y + 44;
}

static int page_clip(int x, int y, int w) {
    ui_card(x, y, w, 68);
    gfx_text(&font_ui, x + 18, y + 14, T.text, "Historique du presse-papiers");
    gfx_text(&font_sm, x + 18, y + 38, T.text3, "Garde les derniers textes copi\xc3\xa9s. Ouvrez-le avec l'ic\xc3\xb4ne \xc3\xa0 c\xc3\xb4t\xc3\xa9 de l'heure ou Win+V.");
    ui_toggle(x + w - 60, y + 22, !cfg.clip_off, S.hover == 800); reg(800, x + w - 60, y + 22, 40, 20);
    y += 80;
    ui_card(x, y, w, 68);
    gfx_text(&font_ui, x + 18, y + 14, cfg.clip_off ? T.text3 : T.text, "Nombre de textes gard\xc3\xa9s");
    gfx_text(&font_sm, x + 18, y + 38, T.text3, "Les plus anciens sont oubli\xc3\xa9s au-del\xc3\xa0.");
    static const int vals[3] = { 10, 25, 50 }, codes[3] = { 1, 0, 2 };
    for (int i = 0; i < 3; i++) {
        int rx = x + w - 270 + i * 86;
        ui_radio(rx, y + 24, cfg.clip_max == codes[i], S.hover == 810 + i);
        char t[8]; sprintf(t, "%d", vals[i]);
        gfx_text(&font_ui, rx + 26, y + 24, cfg.clip_off ? T.text3 : T.text, t);
        reg(810 + i, rx, y + 16, 80, 36);
    }
    y += 80;
    ui_card(x, y, w, 68);
    gfx_text(&font_ui, x + 18, y + 14, cfg.clip_off ? T.text3 : T.text, "Conserver apr\xc3\xa8s le red\xc3\xa9marrage");
    gfx_text(&font_sm, x + 18, y + 38, T.text3, "Enregistr\xc3\xa9 sur le disque sans chiffrement : \xc3\xa0 \xc3\xa9viter pour des informations sensibles.");
    ui_toggle(x + w - 60, y + 22, cfg.clip_keep, S.hover == 801); reg(801, x + w - 60, y + 22, 40, 20);
    y += 80;
    char t[64]; int n = cliphist_count();
    sprintf(t, n ? "%d texte%s dans l'historique" : "L'historique est vide", n, n > 1 ? "s" : "");
    gfx_text(&font_ui, x + 2, y + 8, T.text2, t);
    ui_button(x + w - 180, y, 180, 32, "Effacer l'historique", n ? hv(802) : UI_OFF); if (n) reg(802, x + w - 180, y, 180, 32);
    return y + 44;
}
static int page_taskbar(int x, int y, int w) {
    ui_card(x, y, w, 68);
    gfx_text(&font_ui, x + 18, y + 14, T.text, "Alignement");
    gfx_text(&font_sm, x + 18, y + 38, T.text3, "Position des ic\xc3\xb4nes et du menu D\xc3\xa9marrer.");
    for (int i = 0; i < 2; i++) {
        int rx = x + w - 250 + i * 120;
        ui_radio(rx, y + 24, cfg.tb_left == i, S.hover == 820 + i);
        gfx_text(&font_ui, rx + 26, y + 24, T.text, i ? "\xc3\x80 gauche" : "Au centre");
        reg(820 + i, rx, y + 16, 112, 36);
    }
    y += 84;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "\xc3\x89l\xc3\xa9ments \xc3\xa9pingl\xc3\xa9s");
    y += 30;
    int n = pin_count(), rh = 52;
    ui_card(x, y, w, MAX(1, n) * rh + 8);
    if (!n) gfx_text(&font_ui, x + 18, y + 18, T.text3, "Aucun \xc3\xa9l\xc3\xa9ment \xc3\xa9pingl\xc3\xa9.");
    for (int i = 0; i < n; i++) {
        struct pin *p = pin_get(i);
        int ry = y + 4 + i * rh, e = p->kind == PIN_FILE ? pin_resolve(i) : -1;
        int xi = p->kind == PIN_XAPP && ext_ok ? xapp_find(p->path) : -1;
        int ic = p->kind == PIN_APP ? app_icon(p->app) : p->kind == PIN_XAPP ? (xi >= 0 ? IC_EXT + xi : IC_APPS) : e >= 0 ? file_icon(e) : IC_DOC;
        gfx_blit(icon(ic, 24), 24, 24, x + 18, ry + 14, p->kind == PIN_FILE && e < 0 ? 110 : 255);
        char lb[80]; strlcpy(lb, pin_label(i), 60);
        gfx_text(&font_ui, x + 56, ry + 8, T.text, lb);
        char sub[96];
        if (p->kind == PIN_APP) strcpy(sub, "Application");
        else if (p->kind == PIN_XAPP) strcpy(sub, xi >= 0 ? "Application install\xc3\xa9""e" : "Application d\xc3\xa9sinstall\xc3\xa9""e");
        else { strlcpy(sub, p->path, 70); if (strlen(p->path) > 69) strlcat(sub, "...", sizeof sub); if (e < 0) strlcat(sub, "  (introuvable)", sizeof sub); }
        gfx_text(&font_sm, x + 56, ry + 28, T.text3, sub);
        int bx = x + w - 214;
        for (int k = 0; k < 2; k++) {                /* monter, descendre : chevrons dessinés */
            int on = k ? i < n - 1 : i > 0, ax = bx + k * 40, cy = ry + 26, d = k ? 3 : -3;
            ui_button(ax, ry + 10, 36, 32, "", on ? hv(1000 + k + i * 4) : UI_OFF);
            if (on) reg(1000 + k + i * 4, ax, ry + 10, 36, 32);
            color c = on ? T.text : T.text3;
            gfx_line(ax + 12, cy - d, ax + 18, cy + d, 1.6f, c); gfx_line(ax + 18, cy + d, ax + 24, cy - d, 1.6f, c);
        }
        ui_button(bx + 84, ry + 10, 112, 32, "D\xc3\xa9tacher", hv(1002 + i * 4)); reg(1002 + i * 4, bx + 84, ry + 10, 112, 32);
        if (i < n - 1) gfx_fill(x + 16, ry + rh - 1, w - 32, 1, T.border);
    }
    y += MAX(1, n) * rh + 20;
    ui_button(x + w - 250, y, 250, 32, "R\xc3\xa9tablir les ic\xc3\xb4nes par d\xc3\xa9""faut", hv(822)); reg(822, x + w - 250, y, 250, 32);
    y += 48;
    static const char *tips[] = {
        "Pour \xc3\xa9pingler : clic droit sur une application du menu D\xc3\xa9marrer, sur une application ouverte",
        "dans la barre, ou sur un fichier ou un dossier ; on peut aussi tirer un fichier sur la barre.",
        "Tirez une ic\xc3\xb4ne le long de la barre pour la d\xc3\xa9placer, ou vers le haut pour la d\xc3\xa9tacher.",
        "Win+1 \xc3\xa0 Win+9 ouvrent les ic\xc3\xb4nes de la barre dans l'ordre.",
    };
    for (int i = 0; i < 4; i++) gfx_text(&font_sm, x + 2, y + i * 20, T.text2, tips[i]);
    return y + 4 * 20 + 12;
}
static int page_about(int x, int y, int w) {
    ui_card(x, y, w, 90);
    gfx_round(x + 18, y + 17, 56, 56, 8, T.accent);
    gfx_blit(icon(IC_START, 32), 32, 32, x + 30, y + 29, 255);
    gfx_text(&font_title, x + 92, y + 22, T.text, "FARFAOS-PC");
    gfx_text(&font_ui, x + 92, y + 50, T.text2, "Un projet de farfadet");
    y += 102;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "Caract\xc3\xa9ristiques de l'appareil");
    y += 30;
    char v[8][64];
    const char *lab[8] = { "Processeur", "M\xc3\xa9moire install\xc3\xa9""e", "M\xc3\xa9moire utilis\xc3\xa9""e", "Affichage",
                           "Disque de d\xc3\xa9marrage", "Souris", "Clavier", "Type du syst\xc3\xa8me" };
    strlcpy(v[0], cpu_brand(), 64);
    u32 mem = ram_kb;
    sprintf(v[1], "%u Mo", (mem + 512) / 1024);
    sprintf(v[2], "%u Ko (tas du noyau)", heap_used() / 1024);
    sprintf(v[3], "%d x %d, %d bits (VESA)", screen_w, screen_h, scr_bpp);
    if (bdisks[0].kind == 1) strcpy(v[4], "Cl\xc3\xa9 USB (pilote USB de FarfaOS)");
    else sprintf(v[4], "Unit\xc3\xa9 %x, %s", BOOT_DRIVE, disk_lba ? "LBA" : "CHS");
    if (usb_mice) strcpy(v[5], "USB");
    else sprintf(v[5], mouse_present ? (mouse_wheel_ok ? "PS/2 avec molette" : "PS/2") : "Non d\xc3\xa9tect\xc3\xa9""e");
    strcpy(v[6], "AZERTY fran\xc3\xa7""ais");
    strcpy(v[7], "Noyau 32 bits, mode prot\xc3\xa9g\xc3\xa9");
    ui_card(x, y, w, 8 * 40 + 8);
    for (int i = 0; i < 8; i++) {
        int ry = y + 4 + i * 40;
        if (i) gfx_fill(x + 16, ry, w - 32, 1, T.sep);
        gfx_text(&font_ui, x + 18, ry + 12, T.text2, lab[i]);
        gfx_text_ul(&font_ui, x + 200, ry + 12, T.text, v[i], w - 220);
    }
    y += 8 * 40 + 20;
    gfx_text(&font_uib, x + 2, y + 6, T.text, "Sp\xc3\xa9""cifications du syst\xc3\xa8me");
    y += 30;
    {
        char bid[16]; sprintf(bid, "%08x", (u32)BUILD_ID);
        const char *sl[3] = { "Version", "Date de compilation", "Identifiant de compilation" };
        const char *sv[3] = { OS_REF, OS_DATE, bid };
        ui_card(x, y, w, 3 * 40 + 8);
        for (int i = 0; i < 3; i++) {
            int ry = y + 4 + i * 40;
            if (i) gfx_fill(x + 16, ry, w - 32, 1, T.sep);
            gfx_text(&font_ui, x + 18, ry + 12, T.text2, sl[i]);
            gfx_text_ul(&font_ui, x + 200, ry + 12, T.text, sv[i], w - 220);
        }
        y += 3 * 40 + 20;
    }
    ui_card(x, y, w, 64);
    card_text(x + 18, y + 14, "FarfaOS", "Syst\xc3\xa8me d'exploitation \xc3\xa9""ducatif. Police Inter (SIL OFL), DejaVu Sans Mono.");
    return y + 76;
}

static int sound_pick_event;
static void sound_file_chosen(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !name || !*name) return;
    int n = strlen(name);
    if (n < 4 || name[n-4] != '.' || (name[n-3] | 32) != 'w' || (name[n-2] | 32) != 'a' || (name[n-1] | 32) != 'v') {
        msgbox(S.win, "Sons", "Choisissez un fichier WAV (.wav).", MB_OK, NULL, NULL); return;
    }
    char path[256];
    fs_path(dir, path, sizeof path);
    int p = strlen(path);
    if (p > 1 && path[p-1] != '/') path[p++] = '/';
    if (p + n >= (int)sizeof cfg.ui_sound_wav[0]) {
        msgbox(S.win, "Sons", "Le chemin est trop long (63 caractères maximum).", MB_OK, NULL, NULL); return;
    }
    memcpy(path + p, name, n + 1);
    strcpy(cfg.ui_sound_wav[sound_pick_event], path);
    cfg_save(); win_invalidate(S.win);
}

static int page_sounds(int x, int y, int w) {
    ui_card(x, y, w, 88);
    card_text(x + 18, y + 12, "Sons d’interface", "Sons système ou fichiers WAV personnalisés.");
    ui_toggle(x + w - 60, y + 22, cfg.ui_sounds, S.hover == 900);
    reg(900, x + w - 70, y + 14, 60, 36);
    y += 102;
    ui_card(x, y, w, 86);
    card_text(x + 18, y + 10, "Style", cfg.ui_sound_style ? "Chaleureux" : "Clair");
    ui_button(x + w - 236, y + 26, 104, 32, "Clair", hv(901)); reg(901, x + w - 236, y + 26, 104, 32);
    ui_button(x + w - 124, y + 26, 104, 32, "Chaleureux", hv(902)); reg(902, x + w - 124, y + 26, 104, 32);
    y += 100;
    ui_card(x, y, w, 70);
    card_text(x + 18, y + 10, "Aperçu", "Tester le son sélectionné.");
    ui_button(x + w - 124, y + 18, 104, 32, "Écouter", hv(903)); reg(903, x + w - 124, y + 18, 104, 32);
    y += 84;
    static const char *labels[3] = { "Ouverture de fenêtre", "Notification", "Erreur" };
    for (int i = 0; i < 3; i++) {
        ui_card(x, y, w, 72);
        card_text(x + 14, y + 8, labels[i], cfg.ui_sound_wav[i][0] ? cfg.ui_sound_wav[i] : "Son système");
        ui_button(x + w - 218, y + 18, 98, 32, "Choisir WAV...", hv(910 + i)); reg(910 + i, x + w - 218, y + 18, 98, 32);
        ui_button(x + w - 108, y + 18, 92, 32, "Supprimer", hv(920 + i)); reg(920 + i, x + w - 108, y + 18, 92, 32);
        y += 82;
    }
    return y;
}

/* ---------- dessin ---------- */
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    S.nr = 0;
    clip_top = y; clip_bot = y + H;
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.side, 12);
    /* navigation */
    gfx_blit(icon(IC_USER, 32), 32, 32, x + 20, y + 14, 255);
    gfx_text(&font_uib, x + 62, y + 16, T.text, "Utilisateur");
    gfx_text(&font_sm, x + 62, y + 34, T.text2, "Compte local");
    for (int i = 0; i < NPAGES; i++) {
        int ny = y + 66 + i * 40;
        if (S.page == i) { gfx_round(x + 8, ny, NAV_W - 16, 36, 4, T.hover); gfx_round(x + 8, ny + 10, 3, 16, 2, T.accent); }
        else if (S.hover == 10 + i) gfx_round(x + 8, ny, NAV_W - 16, 36, 4, T.press);
        nav_glyph(i == 5 ? 5 : i == 6 ? 6 : i, x + 22, ny + 10, T.text);
        gfx_text(S.page == i ? &font_uib : &font_ui, x + 52, ny + 11, T.text, page_names[i]);
        reg(10 + i, x + 8, ny, NAV_W - 16, 36);
    }
    /* contenu */
    int cx = x + NAV_W + 8, cw = W - NAV_W - 36;
    gfx_text(&font_title, cx, y + 14, T.text, page_names[S.page]);
    int top = y + 56;
    struct rect old = gfx_get_clip(), nc = { x + NAV_W, top, W - NAV_W, y + H - top - 6 };
    rect_intersect(&nc, old);
    gfx_clip_rect(nc);
    clip_top = top; clip_bot = y + H - 6;
    int cy = top - S.scroll, end = cy;
    switch (S.page) {
    case 0: end = page_display(cx, cy, cw); break;
    case 1: end = page_perso(cx, cy, cw); break;
    case 2: end = page_mouse(cx, cy, cw); break;
    case 3: end = page_date(cx, cy, cw); break;
    case 4: end = page_storage(cx, cy, cw); break;
    case 5: end = page_net(cx, cy, cw); break;
    case 6: end = page_clip(cx, cy, cw); break;
    case 7: end = page_taskbar(cx, cy, cw); break;
    case 8: end = page_sounds(cx, cy, cw); break;
    case 9: end = page_about(cx, cy, cw); break;
    }
    gfx_clip_rect(old);
    S.content_h = end - cy;
    int vis = y + H - 6 - top;
    if (S.content_h > vis) ui_scrollbar(x + W - 10, top, vis, S.content_h, vis, S.scroll);
    if (S.scroll > MAX(0, S.content_h - vis)) { S.scroll = MAX(0, S.content_h - vis); win_invalidate(w); }
}

/* ---------- actions ---------- */
static void restyle(void) { cfg_save(); theme_apply(); wallpaper_build(); invalidate_all(); }

static void revert_mode(void) {
    S.confirm = 0;
    if (video_set(S.old_mode)) screen_resized();
    S.sel_mode = cur_vmode;
    invalidate_all();
}
/* ---------- mot de passe : actuel (Modifier, Supprimer), nouveau, confirmation, indice ---------- */
static int pw_flow;                     /* 1 modifier, 2 supprimer, 3 nouveau, 4 confirmation, 5 indice */
static char pw_new[64];
static void pw_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok && pw_flow == 6) { ok = 1; text = ""; }   /* indice refusé : mot de passe sans indice */
    if (!ok || !S.win) { memset(pw_new, 0, sizeof pw_new); pw_flow = 0; return; }
    switch (pw_flow) {
    case 1: case 2:
        if (!pw_check(text)) {
            msgbox(S.win, "Mot de passe", "Mot de passe actuel incorrect.", MB_OK, NULL, NULL);
            pw_flow = 0; return;
        }
        if (pw_flow == 2) { pw_clear(); pw_flow = 0; show_toast("Mot de passe supprim\xc3\xa9"); win_invalidate(S.win); return; }
        /* fall through */
    case 3:
        pw_flow = 4;
        inputbox_secret(S.win, "Mot de passe de session", "Nouveau mot de passe (63 caract\xc3\xa8res au plus) :", pw_cb, NULL);
        return;
    case 4:
        if (!text[0]) { msgbox(S.win, "Mot de passe", "Le mot de passe ne peut pas \xc3\xaatre vide.", MB_OK, NULL, NULL); pw_flow = 0; return; }
        strlcpy(pw_new, text, sizeof pw_new);
        pw_flow = 5;
        inputbox_secret(S.win, "Mot de passe de session", "Retapez le mot de passe :", pw_cb, NULL);
        return;
    case 5:
        if (strcmp(text, pw_new)) {
            memset(pw_new, 0, sizeof pw_new); pw_flow = 0;
            msgbox(S.win, "Mot de passe", "Les deux mots de passe sont diff\xc3\xa9rents. Rien n'a \xc3\xa9t\xc3\xa9 chang\xc3\xa9.", MB_OK, NULL, NULL);
            return;
        }
        pw_flow = 6;
        inputbox(S.win, "Mot de passe de session", "Indice (facultatif, montr\xc3\xa9 apr\xc3\xa8s 3 erreurs) :", "", pw_cb, NULL);
        return;
    case 6:
        pw_set(pw_new, text);
        memset(pw_new, 0, sizeof pw_new); pw_flow = 0;
        show_toast("Mot de passe enregistr\xc3\xa9");
        win_invalidate(S.win);
        return;
    }
}

static void click(int id, int mx) {
    if (id >= 10 && id < 10 + NPAGES) { S.page = id - 10; S.scroll = 0; S.dt_edit = 0; return; }
    if (id >= 200 && id < 200 + nvmodes) { S.sel_mode = id - 200; return; }
    if (id >= 1000 && id < 1000 + PIN_MAX * 4) {     /* éléments épinglés : monter, descendre, détacher */
        int i = (id - 1000) / 4, a = (id - 1000) % 4;
        if (a == 0) pin_move(i, i - 1), pins_save();
        else if (a == 1) pin_move(i, i + 1), pins_save();
        else pin_remove(i);
        taskbar_changed();
        return;
    }
    switch (id) {
    case 150:
        S.old_mode = cur_vmode;
        if (!video_set(S.sel_mode)) { msgbox(S.win, "Affichage", "Ce mode vid\xc3\xa9o n'a pas pu \xc3\xaatre activ\xc3\xa9.", MB_OK, NULL, NULL); video_set(S.old_mode); }
        else { S.confirm = 1; S.confirm_left = 15; S.scroll = 0; }
        screen_resized();
        return;
    case 153:
        if (S.sel_mode >= 0 && S.sel_mode < nvmodes) {
            cfg.w = vmodes[S.sel_mode].w; cfg.h = vmodes[S.sel_mode].h; cfg_save();
            show_toast("R\xc3\xa9solution enregistr\xc3\xa9""e : red\xc3\xa9marrez pour l'utiliser");
        }
        return;
    case 151: S.confirm = 0; cfg.w = scr_w; cfg.h = scr_h; cfg_save(); show_toast("R\xc3\xa9solution enregistr\xc3\xa9""e"); return;
    case 152: revert_mode(); return;
    case 300: case 301: if (cfg.dark != id - 300) { cfg.dark = id - 300; restyle(); } return;
    case 900: cfg.ui_sounds ^= 1; cfg_save(); return;
    case 901: cfg.ui_sound_style = 0; cfg_save(); audio_ui_event(0); return;
    case 902: cfg.ui_sound_style = 1; cfg_save(); audio_ui_event(0); return;
    case 903: audio_ui_event(0); return;
    case 910: case 911: case 912:
        sound_pick_event = id - 910; filedlg(S.win, 0, user_dir(UD_MUSIC), NULL, sound_file_chosen, NULL); return;
    case 920: case 921: case 922:
        memset(cfg.ui_sound_wav[id - 920], 0, sizeof cfg.ui_sound_wav[0]); cfg_save(); return;
    case 330: cfg.lock ^= 1; cfg_save(); return;
    case 340: case 341: case 342: case 343: cfg.saver = id - 340; cfg_save(); return;
    case 350: cfg.saver_min = saver_step_delay(-1); cfg_save(); return;
    case 351: cfg.saver_min = saver_step_delay(1); cfg_save(); return;
    case 352: cfg.saver_lock ^= 1; cfg_save(); return;
    case 353: saver_start(1); return;
    case 360: pw_flow = 1; inputbox_secret(S.win, "Modifier le mot de passe", "Mot de passe actuel :", pw_cb, NULL); return;
    case 361: pw_flow = 2; inputbox_secret(S.win, "Supprimer le mot de passe", "Mot de passe actuel :", pw_cb, NULL); return;
    case 362: pw_flow = 3; pw_cb(1, "", NULL); return;
    case 410: case 411: case 412: cfg.cursize = id - 410; cfg_save(); invalidate_all(); return;
    case 430: if (cfg.wheel > 1) cfg.wheel--; cfg_save(); return;
    case 431: if (cfg.wheel < 10) cfg.wheel++; cfg_save(); return;
    case 520: rtc_write(&S.dt); S.dt_edit = 0; show_toast("Date et heure modifi\xc3\xa9""es"); invalidate_all(); return;
    case 521: S.dt_edit = 0; return;
    case 600: files_open(FS_ROOT); return;
    case 601: files_open(FS_TRASHV); return;
    case 611: case 612: case 613: case 614: case 615: case 616: case 617: format_dialog(S.win, id - 610); return;
    case 700: net_autotime = !net_autotime; return;
    case 800: cfg.clip_off = !cfg.clip_off; if (cfg.clip_off) cliphist_clear(); cfg_save(); taskbar_changed(); return;
    case 801: cfg.clip_keep = !cfg.clip_keep; cfg_save(); if (cfg.clip_keep) cliphist_save(); else { int e = fs_find(FS_ROOT, "presse-papiers.dat"); if (e >= 0) fs_delete(e); } return;
    case 802: cliphist_clear(); return;
    case 820: case 821: cfg.tb_left = id - 820; cfg_save(); invalidate_all(); return;
    case 822: pins_reset(); pins_save(); taskbar_changed(); return;
    case 810: case 811: case 812: cfg.clip_max = id == 810 ? 1 : id == 811 ? 0 : 2; cfg_save(); cliphist_trim(); return;
    case 701: app_launch(APP_WEB); return;
    }
    if (id >= 310 && id < 310 + NACCENTS) { cfg.accent = id - 310; restyle(); return; }
    if (id >= 320 && id < 320 + NWALLS) { cfg.wallpaper = id - 320; restyle(); return; }
    if (id == 400) { int v = slider_val(400, mx, 6); if (v >= 0) { cfg.mspeed = v; cfg_save(); } S.drag = 400; return; }
    if (id == 420) { int v = slider_val(420, mx, 2); if (v >= 0) { cfg.dbl = v; cfg_save(); } S.drag = 420; return; }
    if (id >= 500 && id < 510) {
        int k = (id - 500) / 2, d = (id & 1) ? -1 : 1;
        struct datetime *t = &S.dt;
        S.dt_edit = 1;
        switch (k) {
        case 0: t->day += d; break;
        case 1: t->month = (t->month - 1 + d + 12) % 12 + 1; break;
        case 2: t->year = CLAMP(t->year + d, 2000, 2099); break;
        case 3: t->hour = (t->hour + d + 24) % 24; break;
        case 4: t->min = (t->min + d + 60) % 60; break;
        }
        int dm = days_in_month(t->month, t->year);
        if (t->day < 1) t->day = dm;
        if (t->day > dm) t->day = k == 0 ? 1 : dm;
        t->sec = 0;
    }
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)w;
    int id = reg_at(mx, my);
    if (ev == EV_LEAVE) id = -1;
    switch (ev) {
    case EV_WHEEL:
        S.scroll = MAX(0, S.scroll - arg * 40);
        return 1;
    case EV_DOWN:
        S.press = id;
        if (id >= 0) click(id, mx);
        return 1;
    case EV_UP:
        S.press = -1;
        if (S.drag) { S.drag = 0; return 1; }
        break;
    case EV_MOVE:
        if (S.drag && (arg & 1)) {
            int max = S.drag == 400 ? 6 : 2, v = slider_val(S.drag, mx, max);
            u8 *p = S.drag == 400 ? &cfg.mspeed : &cfg.dbl;
            if (v >= 0 && v != *p) { *p = v; cfg_save(); return 1; }
            return 0;
        }
        break;
    }
    if (id != S.hover) { S.hover = id; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (k->code == K_UP && S.page > 0) { S.page--; S.scroll = 0; }
    else if (k->code == K_DOWN && S.page < NPAGES - 1) { S.page++; S.scroll = 0; }
    else if (k->code == K_PGDN) S.scroll += 200;
    else if (k->code == K_PGUP) S.scroll = MAX(0, S.scroll - 200);
    else if (k->code == K_ESC && S.confirm) revert_mode();
    else return;
    win_invalidate(w);
}
static void tick(struct window *w) {
    if (S.confirm && --S.confirm_left <= 0) { revert_mode(); show_toast("Param\xc3\xa8tres d'affichage r\xc3\xa9tablis"); }
    if (S.page == 3 || S.page == 4 || S.page == 5 || S.confirm) win_invalidate(w);
}
static int close(struct window *w) {
    (void)w;
    if (S.confirm) { S.win = NULL; revert_mode(); }
    S.win = NULL;
    for (int i = 0; i < NWALLS; i++) { kfree(S.thumbs[i]); S.thumbs[i] = NULL; }   /* vignettes */
    return 1;
}
u32 settings_mem(void) { u32 n = 0; for (int i = 0; i < NWALLS; i++) if (S.thumbs[i]) n += 128 * 80 * 4; return n; }
static const struct winops ops = { draw, mouse, key, close, tick };

void settings_open(int page) {
    if (S.win) { S.page = CLAMP(page, 0, NPAGES - 1); S.scroll = 0; win_focus(S.win); win_invalidate(S.win); return; }
    S.page = CLAMP(page, 0, NPAGES - 1); S.scroll = 0; S.hover = S.press = -1; S.drag = 0;
    S.sel_mode = cur_vmode; S.confirm = 0; S.dt_edit = 0;
    S.win = win_create(APP_SETTINGS, "Param\xc3\xa8tres", IC_SETTINGS, 980, 680, &ops, NULL);
    if (S.win) { S.win->minw = 620; S.win->minh = 400; }
}
