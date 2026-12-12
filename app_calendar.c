/* app_calendar.c - Calendrier : mois, jours fériés français, événements (fichier caché agenda.sys) */
#include "ui.h"

#define MAXEV 200
#define AGENDA "agenda.sys"
#define PANEL_W 270

struct event { u16 year; u8 month, day; s8 hour, min; char title[48]; };
static struct {
    struct window *win;
    int y, m;                   /* mois affiché */
    int sy, sm, sd;             /* jour sélectionné */
    struct event ev[MAXEV];
    int nev, loaded;
    int hover;
} C;

static const char *mois[] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
    "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
static const char *jours[] = { "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche" };
static const char *jcourt[] = { "lun.", "mar.", "mer.", "jeu.", "ven.", "sam.", "dim." };

/* ---------- calculs de dates ---------- */
static int days_from_civil(int y, int m, int d) {          /* jours depuis le 1/1/1970 */
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(int z, int *y, int *m, int *d) {
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = yoe + era * 400;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yy + (*m <= 2);
}
static int weekday(int y, int m, int d) { return (days_from_civil(y, m, d) + 3) % 7; }   /* 0 = lundi */
static int iso_week(int y, int m, int d) {
    int z = days_from_civil(y, m, d), wd = weekday(y, m, d);
    int th = z - wd + 3;                                    /* jeudi de la semaine */
    int ty, tm, td; civil_from_days(th, &ty, &tm, &td);
    return (th - days_from_civil(ty, 1, 1)) / 7 + 1;
}
static int easter(int y) {                                  /* dimanche de Pâques (jours depuis 1970) */
    int a = y % 19, b = y / 100, c = y % 100, d = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3;
    int h = (19 * a + b - d - g + 15) % 30, i = c / 4, k = c % 4, l = (32 + 2 * e + 2 * i - h - k) % 7;
    int m = (a + 11 * h + 22 * l) / 451;
    int month = (h + l - 7 * m + 114) / 31, day = ((h + l - 7 * m + 114) % 31) + 1;
    return days_from_civil(y, month, day);
}
static const char *holiday(int y, int m, int d) {
    static const struct { u8 m, d; const char *n; } fixed[] = {
        { 1, 1, "Jour de l'an" }, { 5, 1, "F\xc3\xaate du Travail" }, { 5, 8, "Victoire 1945" },
        { 7, 14, "F\xc3\xaate nationale" }, { 8, 15, "Assomption" }, { 11, 1, "Toussaint" },
        { 11, 11, "Armistice 1918" }, { 12, 25, "No\xc3\xabl" } };
    for (unsigned i = 0; i < sizeof fixed / sizeof fixed[0]; i++) if (fixed[i].m == m && fixed[i].d == d) return fixed[i].n;
    int z = days_from_civil(y, m, d), e = easter(y);
    if (z == e) return "P\xc3\xa2ques";
    if (z == e + 1) return "Lundi de P\xc3\xa2ques";
    if (z == e + 39) return "Ascension";
    if (z == e + 49) return "Pentec\xc3\xb4te";
    if (z == e + 50) return "Lundi de Pentec\xc3\xb4te";
    return NULL;
}

/* ---------- événements ---------- */
static int ev_cmp(const struct event *a, const struct event *b) {
    long ka = ((long)a->year * 13 + a->month) * 32 + a->day, kb = ((long)b->year * 13 + b->month) * 32 + b->day;
    if (ka != kb) return ka < kb ? -1 : 1;
    return (a->hour * 60 + a->min) - (b->hour * 60 + b->min);
}
static void ev_sort(void) {
    for (int i = 1; i < C.nev; i++) {
        struct event t = C.ev[i]; int j = i;
        while (j > 0 && ev_cmp(&C.ev[j - 1], &t) > 0) { C.ev[j] = C.ev[j - 1]; j--; }
        C.ev[j] = t;
    }
}
static int num(const char **p, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) { if (**p < '0' || **p > '9') return -1; v = v * 10 + *(*p)++ - '0'; }
    return v;
}
static void ev_load(void) {
    C.nev = 0; C.loaded = 1;
    int e = fs_find(FS_ROOT, AGENDA);
    if (e < 0) return;
    char *buf = kalloc_try(MAXEV * 72 + 16);
    if (!buf) return;
    int n = fs_read(e, (u8 *)buf, MAXEV * 72 + 15);
    if (n < 0) { kfree(buf); return; }
    buf[n] = 0;
    const char *p = buf;
    while (*p && C.nev < MAXEV) {
        struct event *v = &C.ev[C.nev];
        const char *q = p;
        int y = num(&q, 4); q++; int m = num(&q, 2); q++; int d = num(&q, 2); q++;
        int h = -1, mi = 0;
        if (*q == '-') q += 2; else { h = num(&q, 2); q++; mi = num(&q, 2); }
        if (*q == '|' && y > 1900 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
            q++;
            int k = 0;
            while (*q && *q != '\n' && k < 47) v->title[k++] = *q++;
            v->title[k] = 0;
            v->year = y; v->month = m; v->day = d; v->hour = h; v->min = h < 0 ? 0 : mi;
            C.nev++;
        }
        while (*q && *q != '\n') q++;
        if (*q) q++;
        p = q;
    }
    kfree(buf);
    ev_sort();
}
static void ev_save(void) {
    char *buf = kalloc_try(MAXEV * 72 + 16);
    if (!buf) { msgbox(C.win, "Calendrier", fs_errmsg(E_NOMEM), MB_OK, NULL, NULL); return; }
    char *o = buf;
    for (int i = 0; i < C.nev; i++) {
        struct event *v = &C.ev[i];
        if (v->hour >= 0) o += sprintf(o, "%04d-%02d-%02d %02d:%02d|%s\n", v->year, v->month, v->day, v->hour, v->min, v->title);
        else o += sprintf(o, "%04d-%02d-%02d --|%s\n", v->year, v->month, v->day, v->title);
    }
    int e = fs_write(FS_ROOT, AGENDA, (u8 *)buf, o - buf);
    kfree(buf);
    if (e < 0) { msgbox(C.win, "Calendrier", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    if (!(fs_dir[e].flags & FS_F_HIDDEN)) fs_set_hidden(e, 1);
}
static int day_has_ev(int y, int m, int d) {
    for (int i = 0; i < C.nev; i++) if (C.ev[i].year == y && C.ev[i].month == m && C.ev[i].day == d) return 1;
    return 0;
}

static void add_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !C.win) return;
    while (*text == ' ') text++;
    if (!*text) return;
    if (C.nev >= MAXEV) { msgbox(C.win, "Calendrier", "L'agenda est plein (200 \xc3\xa9v\xc3\xa9nements).", MB_OK, NULL, NULL); return; }
    struct event *v = &C.ev[C.nev];
    v->year = C.sy; v->month = C.sm; v->day = C.sd; v->hour = -1; v->min = 0;
    /* heure facultative au début : « 14:30 », « 14h30 » ou « 9h » */
    const char *p = text;
    int h = 0, n = 0;
    while (*p >= '0' && *p <= '9' && n < 2) { h = h * 10 + *p++ - '0'; n++; }
    if (n && (*p == ':' || *p == 'h' || *p == 'H') && h < 24) {
        p++;
        int mi = 0, k = 0;
        while (*p >= '0' && *p <= '9' && k < 2) { mi = mi * 10 + *p++ - '0'; k++; }
        if (mi < 60) { v->hour = h; v->min = mi; while (*p == ' ') p++; text = p; }
    }
    strlcpy(v->title, *text ? text : "\xc9v\xe9nement", sizeof v->title);
    for (char *q = v->title; *q; q++) if (*q == '|' || *q == '\n') *q = ' ';
    C.nev++;
    ev_sort();
    ev_save();
    win_invalidate(C.win);
}
static void del_ev(int i) {
    if (i < 0 || i >= C.nev) return;
    memmove(&C.ev[i], &C.ev[i + 1], (C.nev - i - 1) * sizeof C.ev[0]);
    C.nev--;
    ev_save();
}

/* ---------- géométrie ---------- */
static int grid_w(struct window *w) { return CW(w) - PANEL_W - 32; }
static void cell_rect(struct window *w, int r, int c, int *x, int *y, int *cw, int *ch) {
    int gx = CX(w) + 48, gy = CY(w) + 96, gw = grid_w(w) - 40, gh = CH(w) - 96 - 16;
    *cw = gw / 7; *ch = gh / 6;
    *x = gx + c * *cw; *y = gy + r * *ch;
}
static int first_cell(void) { return days_from_civil(C.y, C.m, 1) - weekday(C.y, C.m, 1); }

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    struct datetime t; rtc_read(&t);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.dark ? HEX(0x202020) : HEX(0xF9F9F9), 12);
    /* en-tête */
    char s[96];
    sprintf(s, "%s %d", mois[C.m - 1], C.y);
    s[0] = s[0] - 32;
    gfx_text(&font_title, x + 24, y + 18, T.text, s);
    int bx = x + grid_w(w) - 190;
    ui_button(bx, y + 16, 100, 32, "Aujourd'hui", C.hover == 3 ? UI_HOVER : 0);
    for (int i = 0; i < 2; i++) {
        int ax = bx + 108 + i * 36;
        if (C.hover == 1 + i) gfx_round(ax, y + 16, 32, 32, 4, T.hover);
        ui_glyph_chevron(ax + 16, y + 32, i ? 0 : 2, T.text);
    }
    /* jours de la semaine */
    int cx0, cy0, cw, ch;
    cell_rect(w, 0, 0, &cx0, &cy0, &cw, &ch);
    for (int c = 0; c < 7; c++) gfx_text(&font_sm, cx0 + c * cw + (cw - text_w(&font_sm, jcourt[c])) / 2, y + 72, T.text2, jcourt[c]);
    gfx_text(&font_sm, x + 16, y + 72, T.text3, "sem.");
    int z0 = first_cell(), today = days_from_civil(t.year, t.month, t.day), sel = days_from_civil(C.sy, C.sm, C.sd);
    for (int r = 0; r < 6; r++) {
        int yy, mm, dd;
        civil_from_days(z0 + r * 7, &yy, &mm, &dd);
        int cx, cy; cell_rect(w, r, 0, &cx, &cy, &cw, &ch);
        sprintf(s, "%d", iso_week(yy, mm, dd));
        gfx_text(&font_sm, x + 20, cy + MIN(ch / 2 - 12, 14) + 2, T.text3, s);
        for (int c = 0; c < 7; c++) {
            int z = z0 + r * 7 + c;
            civil_from_days(z, &yy, &mm, &dd);
            cell_rect(w, r, c, &cx, &cy, &cw, &ch);
            int in = mm == C.m;
            const char *hol = holiday(yy, mm, dd);
            if (z == sel) gfx_round(cx + 2, cy + 2, cw - 4, ch - 4, 6, T.sel);
            else if (C.hover == 100 + r * 7 + c) gfx_round(cx + 2, cy + 2, cw - 4, ch - 4, 6, T.hover);
            sprintf(s, "%d", dd);
            int tw = text_w(&font_ui, s), r2 = 15;
            int tx = cx + (cw - tw) / 2, ty = cy + MIN(ch / 2 - 12, 14);
            color fg = !in ? T.text3 : hol ? (T.dark ? HEX(0xFF8A80) : HEX(0xC42B1C)) : c >= 5 ? T.text2 : T.text;
            if (z == today) { gfx_circle(cx + cw / 2, ty + 8, r2, T.accent); fg = T.on_accent; }
            gfx_text(z == today ? &font_uib : &font_ui, tx, ty, fg, s);
            int dots = 0;
            if (day_has_ev(yy, mm, dd)) dots |= 1;
            if (hol) dots |= 2;
            int dy = ty + 30;
            if (dy < cy + ch - 2) {
                if (dots == 3) { gfx_circle(cx + cw / 2 - 5, dy, 2, T.accent); gfx_circle(cx + cw / 2 + 5, dy, 2, T.dark ? HEX(0xFF8A80) : HEX(0xC42B1C)); }
                else if (dots == 1) gfx_circle(cx + cw / 2, dy, 2, T.accent);
                else if (dots == 2) gfx_circle(cx + cw / 2, dy, 2, T.dark ? HEX(0xFF8A80) : HEX(0xC42B1C));
            }
        }
    }
    /* panneau du jour */
    int px = x + W - PANEL_W - 16, py = y + 16, pw = PANEL_W, ph = H - 32;
    ui_card(px, py, pw, ph);
    int wd = weekday(C.sy, C.sm, C.sd);
    sprintf(s, "%s %d %s %d", jours[wd], C.sd, mois[C.sm - 1], C.sy);
    s[0] -= 32;
    gfx_text_ul(&font_uib, px + 16, py + 16, T.text, s, pw - 32);
    const char *hol = holiday(C.sy, C.sm, C.sd);
    int ly = py + 40;
    if (hol) { gfx_text(&font_sm, px + 16, ly, T.dark ? HEX(0xFF8A80) : HEX(0xC42B1C), hol); ly += 20; }
    sprintf(s, "Semaine %d", iso_week(C.sy, C.sm, C.sd));
    gfx_text(&font_sm, px + 16, ly, T.text3, s);
    ly += 28;
    ui_button(px + 16, ly, pw - 32, 32, "+ Ajouter un \xc3\xa9v\xc3\xa9nement", UI_ACCENT | (C.hover == 4 ? UI_HOVER : 0));
    ly += 46;
    int nday = 0;
    for (int i = 0; i < C.nev && ly + 40 < py + ph - 150; i++) {
        struct event *v = &C.ev[i];
        if (v->year != C.sy || v->month != C.sm || v->day != C.sd) continue;
        nday++;
        if (C.hover == 1000 + i) gfx_round(px + 8, ly, pw - 16, 40, 4, T.hover);
        gfx_round(px + 14, ly + 6, 3, 28, 1, T.accent);
        if (v->hour >= 0) sprintf(s, "%02d:%02d", v->hour, v->min); else strcpy(s, "Toute la journ\xc3\xa9""e");
        gfx_text(&font_sm, px + 24, ly + 4, T.text2, s);
        gfx_text_ul(&font_ui, px + 24, ly + 20, T.text, v->title, pw - 70);
        if (C.hover == 1000 + i) ui_glyph_x(px + pw - 26, ly + 20, 4, T.text2);
        ly += 44;
    }
    if (!nday) { gfx_text(&font_ui, px + 16, ly, T.text3, "Aucun \xc3\xa9v\xc3\xa9nement ce jour-l\xc3\xa0."); ly += 30; }
    /* à venir */
    int uy = MAX(ly + 10, py + ph - 140);
    gfx_fill(px + 16, uy, pw - 32, 1, T.sep);
    gfx_text(&font_uib, px + 16, uy + 10, T.text, "\xc3\x80 venir");
    uy += 34;
    int shown = 0;
    for (int i = 0; i < C.nev && shown < 4 && uy + 22 < py + ph; i++) {
        struct event *v = &C.ev[i];
        int z = days_from_civil(v->year, v->month, v->day);
        if (z < today) continue;
        sprintf(s, "%02d/%02d", v->day, v->month);
        gfx_text(&font_sm, px + 16, uy + 2, T.accent, s);
        gfx_text_ul(&font_ui, px + 62, uy, T.text, v->title, pw - 78);
        uy += 24; shown++;
    }
    if (!shown) gfx_text(&font_sm, px + 16, uy, T.text3, "Rien de pr\xc3\xa9vu.");
}

/* ---------- interaction ---------- */
static int hit(struct window *w, int mx, int my) {
    int sx = CX(w) + mx, sy = CY(w) + my;
    int bx = CX(w) + grid_w(w) - 190;
    if (ui_hit(sx, sy, bx, CY(w) + 16, 100, 32)) return 3;
    for (int i = 0; i < 2; i++) if (ui_hit(sx, sy, bx + 108 + i * 36, CY(w) + 16, 32, 32)) return 1 + i;
    for (int r = 0; r < 6; r++) for (int c = 0; c < 7; c++) {
        int x, y, cw, ch; cell_rect(w, r, c, &x, &y, &cw, &ch);
        if (ui_hit(sx, sy, x, y, cw, ch)) return 100 + r * 7 + c;
    }
    int px = CX(w) + CW(w) - PANEL_W - 16, py = CY(w) + 16;
    const char *hol = holiday(C.sy, C.sm, C.sd);
    int ly = py + 40 + (hol ? 20 : 0) + 28;
    if (ui_hit(sx, sy, px + 16, ly, PANEL_W - 32, 32)) return 4;
    ly += 46;
    for (int i = 0; i < C.nev && ly + 40 < py + CH(w) - 32 - 150; i++) {
        struct event *v = &C.ev[i];
        if (v->year != C.sy || v->month != C.sm || v->day != C.sd) continue;
        if (ui_hit(sx, sy, px + 8, ly, PANEL_W - 16, 40)) return 1000 + i;
        ly += 44;
    }
    return -1;
}
static void go_month(int d) {
    C.m += d;
    while (C.m < 1) { C.m += 12; C.y--; }
    while (C.m > 12) { C.m -= 12; C.y++; }
    C.y = CLAMP(C.y, 1901, 2099);
}
static void select_day(int z) {
    civil_from_days(z, &C.sy, &C.sm, &C.sd);
    C.y = C.sy; C.m = C.sm;
}
static void go_today(void) {
    struct datetime t; rtc_read(&t);
    C.sy = C.y = t.year; C.sm = C.m = t.month; C.sd = t.day;
}
static void ask_add(void) {
    inputbox(C.win, "Nouvel \xc3\xa9v\xc3\xa9nement", "Titre (l'heure au d\xc3\xa9""but est facultative, ex. 14h30 Dentiste) :", "", add_cb, NULL);
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_DOWN) {
        if (h == 1 || h == 2) go_month(h == 1 ? -1 : 1);
        else if (h == 3) go_today();
        else if (h == 4) ask_add();
        else if (h >= 1000) {
            int px = CW(w) - PANEL_W - 16;
            if (mx > px + PANEL_W - 44) del_ev(h - 1000);
        } else if (h >= 100) {
            int z = first_cell() + h - 100;
            int yy, mm, dd; civil_from_days(z, &yy, &mm, &dd);
            C.sy = yy; C.sm = mm; C.sd = dd;
            if (mm != C.m) { C.y = yy; C.m = mm; }
            if (arg == 2) ask_add();
        }
        return 1;
    }
    if (ev == EV_WHEEL) { go_month(arg > 0 ? -1 : 1); return 1; }
    if (h != C.hover) { C.hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    int z = days_from_civil(C.sy, C.sm, C.sd);
    switch (k->code) {
    case K_LEFT: select_day(z - 1); break;
    case K_RIGHT: select_day(z + 1); break;
    case K_UP: select_day(z - 7); break;
    case K_DOWN: select_day(z + 7); break;
    case K_PGUP: go_month(-1); C.sm = C.m; C.sy = C.y; C.sd = MIN(C.sd, days_in_month(C.m, C.y)); break;
    case K_PGDN: go_month(1); C.sm = C.m; C.sy = C.y; C.sd = MIN(C.sd, days_in_month(C.m, C.y)); break;
    case K_HOME: go_today(); break;
    case K_ENTER: ask_add(); return;
    default: return;
    }
    win_invalidate(w);
}
static void tick(struct window *w) {
    static int last_day;
    struct datetime t; rtc_read(&t);
    if (t.day != last_day) { last_day = t.day; win_invalidate(w); }
}
static int close(struct window *w) { (void)w; C.win = NULL; return 1; }
static const struct winops ops = { draw, mouse, key, close, tick };

enum { KM_ADD = 1, KM_CLOSE, KM_TODAY, KM_PREV, KM_NEXT, KM_PREVY, KM_NEXTY, KM_HELP };
static struct menu_item km_file[] = { { "Nouvel \xc3\xa9v\xc3\xa9nement...\tEntr\xc3\xa9""e", KM_ADD, 0 }, { "", 0, MI_SEP }, { "Fermer\tAlt+F4", KM_CLOSE, 0 } };
static struct menu_item km_view[] = { { "Aujourd'hui\tD\xc3\xa9""but", KM_TODAY, 0 }, { "", 0, MI_SEP },
    { "Mois pr\xc3\xa9""c\xc3\xa9""dent\tPg.pr\xc3\xa9""c", KM_PREV, 0 }, { "Mois suivant\tPg.suiv", KM_NEXT, 0 },
    { "Ann\xc3\xa9""e pr\xc3\xa9""c\xc3\xa9""dente", KM_PREVY, 0 }, { "Ann\xc3\xa9""e suivante", KM_NEXTY, 0 } };
static struct menu_item km_help[] = { { "Utilisation", KM_HELP, 0 } };
static const struct mbar_menu km_bar[] = { { "Fichier", km_file, 3 }, { "Affichage", km_view, 6 }, { "Aide", km_help, 1 } };
static struct menubar km_mb;
static void km_cb(int id, void *ctx) {
    (void)ctx;
    if (!C.win) return;
    switch (id) {
    case KM_ADD: ask_add(); return;
    case KM_CLOSE: win_close(C.win); return;
    case KM_TODAY: go_today(); break;
    case KM_PREV: case KM_NEXT: case KM_PREVY: case KM_NEXTY:
        go_month(id == KM_PREV ? -1 : id == KM_NEXT ? 1 : id == KM_PREVY ? -12 : 12);
        C.sm = C.m; C.sy = C.y; C.sd = MIN(C.sd, days_in_month(C.m, C.y)); break;
    case KM_HELP: msgbox(C.win, "Calendrier", "Cliquez un jour pour voir ses \xc3\xa9v\xc3\xa9nements, double-cliquez pour en ajouter un.\nFl\xc3\xa8""ches : changer de jour, Pg.pr\xc3\xa9""c/Pg.suiv : changer de mois, D\xc3\xa9""but : aujourd'hui.\nLes jours f\xc3\xa9ri\xc3\xa9s fran\xc3\xa7""ais sont indiqu\xc3\xa9s.", MB_OK, NULL, NULL); return;
    }
    win_invalidate(C.win);
}

void calendar_open(void) {
    if (C.win) { win_focus(C.win); return; }
    ev_load();
    go_today();
    C.hover = -1;
    C.win = win_create(APP_CALENDAR, "Calendrier", IC_CALENDAR, 900, 600 + MBAR_H, &ops, NULL);
    if (C.win) {
        C.win->minw = 680; C.win->minh = 460 + MBAR_H;
        km_mb = (struct menubar){ km_bar, 3, km_cb, NULL, NULL, -1, -1 };
        C.win->mbar = &km_mb;
    }
}
