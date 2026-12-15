/* props.c - fenêtre « Propriétés » d'un fichier, d'un dossier ou d'un disque
 * (clic droit > Propriétés, Alt+Entrée dans l'Explorateur). */
#include "ui.h"

#define NP 4
#define ROWH 26
#define LX 24                       /* colonne des libellés */
#define VX 186                      /* colonne des valeurs */
#define MAXCOUNT 200000             /* au-delà, on arrête de compter (« au moins ») */

enum { PB_OK = 1, PB_CANCEL, PB_HIDDEN };
struct props {
    int used, e, vol, dir, trash, hidden, can_hide;
    int nfiles, ndirs, partial;
    u64 bytes, disk;
    int hover, press, attr_y;
    struct window *win;
};
static struct props pp[NP];

/* ---------- textes ---------- */
static void fmt_int(u64 v, char *out) {               /* 1234567 -> « 1 234 567 » */
    char t[32]; int n = 0;
    do { t[n++] = '0' + (int)(v % 10); v /= 10; } while (v && n < 30);
    int k = 0;
    for (int i = n - 1; i >= 0; i--) { out[k++] = t[i]; if (i && i % 3 == 0) out[k++] = ' '; }
    out[k] = 0;
}
static void fmt_bytes(u64 v, char *out) {             /* « 1,2 Mo (1 234 567 octets) » */
    char n[32]; fmt_int(v, n);
    if (v < 1024) { sprintf(out, "%s octet%s", n, v > 1 ? "s" : ""); return; }
    static const char *u[] = { "Ko", "Mo", "Go", "To" };
    int k = 0; u64 d = 1024;
    while (k < 3 && v >= d * 1024) { d *= 1024; k++; }
    u32 x10 = (u32)((v * 10 + d / 2) / d);
    if (x10 >= 1000) sprintf(out, "%u %s (%s octets)", (x10 + 5) / 10, u[k], n);
    else sprintf(out, "%u,%u %s (%s octets)", x10 / 10, x10 % 10, u[k], n);
}
static void fmt_long_date(const u8 *d, char *out) {    /* « lundi 15 décembre 2026, 18:22 » */
    static const char *jours[7] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *mois[12] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
                                     "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
    if (!d[1] || d[1] > 12) { strcpy(out, "inconnue"); return; }
    int y = 2000 + d[0], m = d[1], j = d[2];
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };      /* jour de la semaine (Sakamoto) */
    int yy = m < 3 ? y - 1 : y;
    int wd = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + j) % 7;
    sprintf(out, "%s %d %s %d, %02d:%02d", jours[wd], j, mois[m - 1], y, d[3], d[4]);
}

static void fmt_place(int dir, char *out, int max) {   /* « Ce PC » Documents » Exemples » */
    char t[200]; fs_path(dir, t, sizeof t);
    int l = 0;
    const char *q = t;
    strlcpy(out, "Ce PC", max); l = 5;
    for (; *q && l < max - 6; q++) {
        if (*q == '/') { if (l) { out[l++] = ' '; out[l++] = 0xC2; out[l++] = 0xBB; out[l++] = ' '; } }
        else out[l++] = *q;
    }
    while (l > 3 && out[l - 1] == ' ' && (u8)out[l - 2] == 0xBB) l -= 4;   /* pas de » final */
    out[l] = 0;
}

/* ---------- comptage d'un dossier ---------- */
static void count(struct props *p, int dir, u32 unit, int depth) {
    if (depth > 24 || p->nfiles + p->ndirs >= MAXCOUNT) { p->partial = 1; return; }
    u16 *it = kalloc_try(FS_LISTMAX * 2);
    if (!it) { p->partial = 1; return; }
    int n = fs_list(dir, it, FS_LISTMAX);
    if (n >= FS_LISTMAX) p->partial = 1;
    for (int i = 0; i < n; i++) {
        int c = it[i];
        if (c == dir) continue;
        if (FE(c)->flags & FS_F_DIR) { p->ndirs++; count(p, c, unit, depth + 1); }
        else {
            u32 s = FE(c)->size;
            p->nfiles++; p->bytes += s; p->disk += (u64)((s + unit - 1) / unit) * unit;
        }
        if (p->nfiles + p->ndirs >= MAXCOUNT) { p->partial = 1; break; }
    }
    kfree(it);
}

/* ---------- dessin ---------- */
static int content_h(struct props *p) {                 /* même enchaînement que draw() */
    if (p->vol) return 64 + 15 + 2 * ROWH + 15 + 3 * ROWH + 34 + 15 + ROWH + 16 + 80;
    int rows = (p->dir ? 2 : 3) + (p->dir ? 3 : 2) + (p->trash ? 3 : 2);
    return 64 + 15 + rows * ROWH + 3 * 15 + ROWH + 16 + 80;
}
static void btn_rect(struct window *w, int i, int *x, int *y) {
    *x = CX(w) + CW(w) - 24 - (2 - i) * 118 + 8;
    *y = CY(w) + CH(w) - 56;
}
static void hide_rect(struct window *w, int *x, int *y) { struct props *p = w->data; *x = CX(w) + VX + 150; *y = CY(w) + p->attr_y; }

static void row(int x, int *y, const char *label, const char *value, int w) {
    gfx_text(&font_ui, x + LX, *y, T.text2, label);
    gfx_text_ul(&font_ui, x + VX, *y, T.text, value, w - VX - 20);
    *y += ROWH;
}
static void sep(int x, int *y, int w) { *y += 4; gfx_fill(x + LX, *y, w - 2 * LX, 1, T.sep); *y += 11; }

static void draw(struct window *w) {
    struct props *p = w->data;
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w), e = p->e;
    gfx_fill(x, y, cw, ch, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF));
    if (!FE(e)->name[0]) { gfx_text(&font_ui, x + LX, y + 24, T.text2, "Cet \xc3\xa9l\xc3\xa9ment n'existe plus."); return; }
    char s[200], t[200];
    /* en-tête : icône et nom */
    gfx_blit(icon(file_icon(e), 32), 32, 32, x + LX, y + 18, 255);
    gfx_text_ul(&font_uib, x + 72, y + 24, T.text, fs_name(e), cw - 96);
    y += 64;
    sep(x, &y, cw);
    if (p->vol) {
        row(x, &y, "Type :", file_type(e), cw);
        sprintf(s, "FAT%d", vfs_type(e)); row(x, &y, "Syst\xc3\xa8me de fichiers :", s, cw);
        sep(x, &y, cw);
        u64 tot = (u64)fs_vol_total_kb(e) * 1024, fr = (u64)fs_vol_free_kb(e) * 1024, us = tot > fr ? tot - fr : 0;
        fmt_bytes(us, s); row(x, &y, "Espace utilis\xc3\xa9 :", s, cw);
        fmt_bytes(fr, s); row(x, &y, "Espace libre :", s, cw);
        fmt_bytes(tot, s); row(x, &y, "Capacit\xc3\xa9 :", s, cw);
        /* barre d'occupation */
        int bw = cw - 2 * LX, fill = tot ? (int)((u64)bw * us / tot) : 0;
        gfx_round(x + LX, y + 8, bw, 14, 7, T.dark ? HEX(0x454545) : HEX(0xE5E5E5));
        if (us > 0) gfx_round(x + LX, y + 8, MAX(fill, 14), 14, 7, fs_vol_free_kb(e) < fs_vol_total_kb(e) / 10 ? HEX(0xD13438) : T.accent);
        y += 34;
        sep(x, &y, cw);
        row(x, &y, "Acc\xc3\xa8s :", vfs_writable(e) ? "lecture et \xc3\xa9""criture" : "lecture seule (FarfaOS ne modifie pas ce disque)", cw);
    } else {
        row(x, &y, "Type :", file_type(e), cw);
        if (!p->dir) row(x, &y, "S'ouvre avec :", file_opener(e), cw);
        fmt_place(FE(e)->parent, t, sizeof t);
        if (p->trash) sprintf(s, "Corbeille (venait de %s)", t); else strcpy(s, t);
        row(x, &y, "Emplacement :", s, cw);
        sep(x, &y, cw);
        fmt_bytes(p->bytes, s); if (p->partial) { strcpy(t, "au moins "); strlcat(t, s, sizeof t); strcpy(s, t); }
        row(x, &y, "Taille :", s, cw);
        fmt_bytes(p->disk, s); row(x, &y, "Taille sur le disque :", s, cw);
        if (p->dir) {
            char a[32], b[32]; fmt_int(p->nfiles, a); fmt_int(p->ndirs, b);
            sprintf(s, "%s%s fichier%s, %s dossier%s", p->partial ? "au moins " : "", a, p->nfiles > 1 ? "s" : "", b, p->ndirs > 1 ? "s" : "");
            row(x, &y, "Contenu :", s, cw);
        }
        sep(x, &y, cw);
        u8 d[6];
        if (fs_created(e, d)) fmt_long_date(d, s); else strcpy(s, "inconnue");
        row(x, &y, "Cr\xc3\xa9\xc3\xa9 le :", s, cw);
        fmt_long_date(FE(e)->date, s); row(x, &y, "Modifi\xc3\xa9 le :", s, cw);
        if (p->trash) {
            if (fs_deleted(e, d)) fmt_long_date(d, s); else strcpy(s, "inconnue");
            row(x, &y, "Supprim\xc3\xa9 le :", s, cw);
        }
        sep(x, &y, cw);
        p->attr_y = y - CY(w);
        gfx_text(&font_ui, x + LX, y + 2, T.text2, "Attributs :");
        int ro = (FE(e)->flags & FS_F_RO) != 0;
        ui_check(x + VX, y, ro, 0);
        gfx_text(&font_ui, x + VX + 28, y + 2, ro ? T.text : T.text3, "Lecture seule");
        int hx, hy; hide_rect(w, &hx, &hy);
        ui_check(hx, y, p->hidden, p->can_hide && p->hover == PB_HIDDEN);
        gfx_text(&font_ui, hx + 28, y + 2, p->can_hide ? T.text : T.text3, "Cach\xc3\xa9");
    }
    /* boutons */
    gfx_fill(x, CY(w) + ch - 80, cw, 80, T.win);
    gfx_fill(x, CY(w) + ch - 80, cw, 1, T.sep);
    for (int i = 0; i < 2; i++) {
        int bx, by; btn_rect(w, i, &bx, &by);
        ui_button(bx, by, 110, 32, i ? "Annuler" : "OK",
                  (i == 0 ? UI_ACCENT : 0) | (p->hover == PB_OK + i ? UI_HOVER : 0) | (p->press == PB_OK + i ? UI_PRESS : 0));
    }
}

static void finish(struct window *w, int ok) {
    struct props *p = w->data;
    if (ok && p->can_hide && FE(p->e)->name[0] && p->hidden != !!(FE(p->e)->flags & FS_F_HIDDEN)) {
        if (fs_set_hidden(p->e, p->hidden) < 0) msgbox(NULL, "Propri\xc3\xa9t\xc3\xa9s", fs_errmsg(fs_err), MB_OK, NULL, NULL);
        files_refresh_all(); desktop_changed();
    }
    win_close(w);
}
static int hit(struct window *w, int mx, int my) {
    struct props *p = w->data;
    for (int i = 0; i < 2; i++) { int bx, by; btn_rect(w, i, &bx, &by); if (ui_hit(mx, my, bx, by, 110, 32)) return PB_OK + i; }
    if (!p->vol && p->can_hide) {
        int hx, hy; hide_rect(w, &hx, &hy);
        if (ui_hit(mx, my, hx - 4, hy - 4, 100, 28)) return PB_HIDDEN;
    }
    return 0;
}
static int mouse(struct window *w, int ev, int x, int y, int arg) {
    (void)arg;
    struct props *p = w->data;
    int h = ev == EV_LEAVE ? 0 : hit(w, x + CX(w), y + CY(w));
    if (ev == EV_DOWN) { p->press = h; return 1; }
    if (ev == EV_UP) {
        int pr = p->press; p->press = 0;
        if (pr && pr == h) {
            if (h == PB_HIDDEN) { p->hidden = !p->hidden; return 1; }
            finish(w, h == PB_OK); return 0;
        }
        return 1;
    }
    if (h != p->hover) { p->hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (k->code == K_ENTER) finish(w, 1);
    else if (k->code == K_ESC) finish(w, 0);
}
static int close(struct window *w) { struct props *p = w->data; p->used = 0; return 1; }
static const struct winops ops = { draw, mouse, key, close, NULL, NULL, NULL };

void fileprops_open(int e) {
    if (e < 0 || e == FS_TRASHV || !FE(e)->name[0]) return;
    for (int i = 0; i < NP; i++) if (pp[i].used && pp[i].e == e && pp[i].win) { win_focus(pp[i].win); return; }
    struct props *p = NULL;
    for (int i = 0; i < NP; i++) if (!pp[i].used) { p = &pp[i]; break; }
    if (!p) { msgbox(NULL, "Propri\xc3\xa9t\xc3\xa9s", "Fermez d'abord une autre fen\xc3\xaatre Propri\xc3\xa9t\xc3\xa9s.", MB_OK, NULL, NULL); return; }
    memset(p, 0, sizeof *p);
    p->used = 1; p->e = e;
    p->vol = (FE(e)->flags & FS_F_VOLUME) != 0;
    p->dir = !p->vol && (FE(e)->flags & FS_F_DIR);
    p->trash = !vfs_range(e) && fs_in_trash(e);
    p->hidden = (FE(e)->flags & FS_F_HIDDEN) != 0;
    p->can_hide = !vfs_range(e) && !p->vol && user_dir_kind(e) < 0;       /* FarfaFS seulement ; pas les dossiers personnels */
    u32 unit = fs_alloc_unit(e);
    if (p->dir) {
        show_toast("Calcul de la taille..."); wm_flush();
        count(p, e, unit, 0);
    } else if (!p->vol) {
        p->bytes = FE(e)->size; p->disk = (u64)((FE(e)->size + unit - 1) / unit) * unit; p->nfiles = 1;
    }
    static char title[96];
    char nm[64]; strlcpy(nm, fs_name(e), 48);
    sprintf(title, "Propri\xc3\xa9t\xc3\xa9s de %s", nm);
    int h = TITLE_H + content_h(p);
    p->win = win_create(APP_DIALOG, title, file_icon(e), 520, h, &ops, p);
    if (!p->win) { p->used = 0; return; }
    p->win->resizable = 0;
    p->win->x = (scr_w - p->win->w) / 2; p->win->y = MAX(0, (scr_h - TASKBAR_H - p->win->h) / 2);
    win_focus(p->win);
    invalidate_all();
}
