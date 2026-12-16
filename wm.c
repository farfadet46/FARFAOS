/* wm.c - bureau façon Windows 11 : fenêtres, composition, barre des tâches,
 * menu Démarrer, menus contextuels, notifications, écran de verrouillage */
#include "ui.h"
#include "version.h"
#include "net.h"
#include "usb.h"

#define MAXWIN 24
#define SHADOW 26
static struct window wins[MAXWIN];
static struct window *zord[MAXWIN];
static int nz;
static struct window *focus;
int mouse_x, mouse_y, mouse_btn;
u32 now_ms;

const char *app_names[NAPPS] = { "Explorateur", "Bloc-notes", "Paint", "Terminal", "Calculatrice", "Calendrier",
                                 "Horloge", "Gestionnaire des t\xc3\xa2""ches", "Param\xc3\xa8tres", "Installer FarfaOS", "Navigateur",
                                 "Photos", "Lecteur multim\xc3\xa9""dia", "D\xc3\xa9mineur", "2048", "Serpent", "Courrier", "Applications", "Atelier Lua", "Lecteur PDF" };
const int app_icons[NAPPS] = { IC_FILES, IC_NOTEPAD, IC_PAINT, IC_TERMINAL, IC_CALC, IC_CALENDAR, IC_CLOCK,
                               IC_TASKMGR, IC_SETTINGS, IC_INSTALL, IC_WEB, IC_PHOTOS, IC_MEDIA, IC_MINES, IC_2048, IC_SNAKE, IC_MAIL, IC_APPS, IC_LUA, IC_PDF };
const char *app_moved(int a) {
    switch (a) { case APP_CALC: return "calculatrice"; case APP_CLOCK: return "horloge"; case APP_MINES: return "demineur";
                 case APP_2048: return "2048"; case APP_SNAKE: return "serpent"; }
    return NULL;
}
static int moved_ext(int a) { const char *m = app_moved(a); int i = m && ext_ok ? xapp_find(m) : -1; return i; }
const char *app_name(int a) {
    if (a >= 0 && a < NAPPS) { int i = moved_ext(a); return i >= 0 ? xapp_label(i) : app_names[a]; }
    if (a >= APP_X0 && a < NAPPS_ALL && ext_ok) return xapp_label(a - APP_X0);
    return NULL;
}
int app_icon(int a) {
    if (a >= 0 && a < NAPPS) { int i = moved_ext(a); return i >= 0 ? IC_EXT + i : app_icons[a]; }
    return a >= APP_X0 && a < NAPPS_ALL ? IC_EXT + a - APP_X0 : IC_DOC;
}

/* ---------- zones à redessiner ---------- */
#define NDIRTY 24
static struct rect dirty[NDIRTY];
static int ndirty, dirty_all;

/* zone d'écran à recomposer (le contenu des fenêtres, gardé en cache, n'est pas redessiné) */
static void inval_scr(int x, int y, int w, int h) {
    struct rect r = { x, y, w, h }, s = { 0, 0, scr_w, scr_h };
    if (!rect_intersect(&r, s)) return;
    for (int i = 0; i < ndirty; i++) {
        struct rect u = rect_union(dirty[i], r);
        if (u.w * u.h <= dirty[i].w * dirty[i].h + r.w * r.h + 4096) { dirty[i] = u; return; }
    }
    if (ndirty < NDIRTY) dirty[ndirty++] = r;
    else dirty_all = 1;
}
static int rendering;                   /* dessin d'une fenêtre dans son cache en cours */
static struct window *render_win;
static int render_again;
static int adj_shift(struct window *w);
static void cache_mark(struct window *w, int x, int y, int ww, int hh) {   /* coordonnées d'écran */
    int s = adj_shift(w);                       /* pendant un appel à l'application : géométrie réelle */
    struct rect r = { x - w->x, y - (w->y - s), ww, hh }, b = { 0, 0, w->w, w->h + s };
    if (!rect_intersect(&r, b)) return;
    w->cd = w->cd.w ? rect_union(w->cd, r) : r;
}
/* invalidation ordinaire : le contenu des fenêtres touchées a pu changer */
void invalidate(int x, int y, int w, int h) {
    if (rendering) { render_again = 1; return; }  /* appelé pendant le dessin : on recommencera */
    for (int i = 0; i < nz; i++) if (!zord[i]->min) cache_mark(zord[i], x, y, w, h);
    inval_scr(x, y, w, h);
}
void invalidate_all(void) {
    for (int i = 0; i < nz; i++) cache_mark(zord[i], zord[i]->x, zord[i]->y, zord[i]->w, zord[i]->h);
    dirty_all = 1;
}
void invalidate_screen(void) { dirty_all = 1; }
static void inval_all_scr(void) { dirty_all = 1; }
static int adj_pause(struct window *w);
static void adj_resume(struct window *w, int p);
static void inval_geom(struct window *w) { inval_scr(w->x - SHADOW, w->y - SHADOW, w->w + 2 * SHADOW, w->h + 2 * SHADOW); }
static void inval_win(struct window *w) { invalidate(w->x - SHADOW, w->y - SHADOW, w->w + 2 * SHADOW, w->h + 2 * SHADOW); }
void win_invalidate(struct window *w) { if (w && !w->min) invalidate(w->x, w->y, w->w, w->h); }

/* ---------- état ---------- */
static int start_open;
static void usb_toast(void);
u64 idle_cycles;
static int lock_on;
static char toast_text[96];
static u32 toast_until;
static int tb_hover = -1, tb_hover_prev = -1;
static u32 tb_hover_since;
static int tip_shown;
static int sm_hover = -1;
static int desk_sel = -1, desk_hover = -1;
static u16 desk_items[64];
static int desk_n, desk_dir = -1, desk_trash;
#define DESK_FIXED 2                /* « Ce PC » et « Corbeille » */

/* menu contextuel */
static const struct menu_item *menu_items;
static int menu_n, menu_x, menu_y, menu_w, menu_h, menu_hover = -1, menu_on;
static void (*menu_cb)(int, void *);
static void *menu_ctx;

/* ---------- fenêtres ---------- */
static void z_remove(struct window *w) {
    int k = 0;
    for (int i = 0; i < nz; i++) if (zord[i] != w) zord[k++] = zord[i];
    nz = k;
}
static void z_top(struct window *w) { z_remove(w); zord[nz++] = w; }

struct window *win_focused(void) { return focus; }
struct window *win_find_app(int app) {
    for (int i = nz - 1; i >= 0; i--) if (zord[i]->app == app) return zord[i];
    return NULL;
}
int win_count_app(int app) { int n = 0; for (int i = 0; i < nz; i++) if (zord[i]->app == app) n++; return n; }
static struct window *modal_of(struct window *w) {
    for (int i = nz - 1; i >= 0; i--) if (zord[i]->modal && zord[i]->owner == w) return zord[i];
    return NULL;
}

void win_focus(struct window *w) {
    if (!w) return;
    struct window *m = modal_of(w);
    if (m) w = m;
    if (w->min) { w->min = 0; inval_win(w); }
    struct window *old = focus;
    if (w->owner) { z_top(w->owner); }
    z_top(w);
    focus = w;
    if (old && old != w && !old->min) inval_win(old);
    inval_win(w);
    inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
}

static void focus_next(void) {
    focus = NULL;
    for (int i = nz - 1; i >= 0; i--) if (!zord[i]->min) { win_focus(zord[i]); return; }
    inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
}

struct window *win_create(int app, const char *title, int ic, int w, int h, const struct winops *ops, void *data) {
    audio_ui_event(0);
    struct window *win = NULL;
    for (int i = 0; i < MAXWIN; i++) if (!wins[i].used) { win = &wins[i]; break; }
    if (!win) { show_toast("Trop de fen\xc3\xaatres ouvertes"); return NULL; }
    memset(win, 0, sizeof *win);
    win->used = 1; win->app = app; win->icon = ic; win->ops = ops; win->data = data;
    strlcpy(win->title, title, sizeof win->title);
    int avail_h = scr_h - TASKBAR_H;
    win->w = MIN(w, scr_w - 16); win->h = MIN(h, avail_h - 16);
    win->minw = 280; win->minh = 160; win->resizable = 1;
    static int cascade;
    win->x = (scr_w - win->w) / 2 + cascade * 26 - 52;
    win->y = (avail_h - win->h) / 2 + cascade * 26 - 52;
    cascade = (cascade + 1) % 5;
    win->x = CLAMP(win->x, 0, scr_w - win->w);
    win->y = CLAMP(win->y, 0, avail_h - win->h);
    zord[nz++] = win;
    win_focus(win);
    return win;
}

void win_close(struct window *w) {
    if (!w || !w->used) return;
    struct window *m = modal_of(w);
    if (m) { win_focus(m); return; }
    if (w->ops && w->ops->close && !w->ops->close(w)) return;
    adj_pause(w);                               /* fermée pendant un appel : géométrie réelle */
    inval_geom(w);
    z_remove(w);
    w->used = 0;
    kfree(w->cache); w->cache = NULL; w->cw = w->ch = 0;
    if (focus == w) {
        focus = NULL;
        if (w->owner && w->owner->used) win_focus(w->owner); else focus_next();
    }
    inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
}

void win_set_title(struct window *w, const char *t) {
    if (strcmp(w->title, t)) {
        strlcpy(w->title, t, sizeof w->title);
        int p = adj_pause(w); invalidate(w->x, w->y, w->w, TITLE_H); adj_resume(w, p);
        inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
    }
}

static void win_minimize(struct window *w) { w->min = 1; inval_geom(w); if (focus == w) focus_next(); }
void win_maximize_toggle(struct window *w);
static void win_toggle_max(struct window *w) {
    inval_win(w);
    if (w->max) { w->max = 0; w->x = w->saved.x; w->y = w->saved.y; w->w = w->saved.w; w->h = w->saved.h; }
    else { w->saved.x = w->x; w->saved.y = w->y; w->saved.w = w->w; w->saved.h = w->h;
           w->max = 1; w->x = 0; w->y = 0; w->w = scr_w; w->h = scr_h - TASKBAR_H; }
    inval_win(w);
}

void win_maximize_toggle(struct window *w) { if (w->resizable) { int p = adj_pause(w); win_toggle_max(w); adj_resume(w, p); } }
void win_set_client_size(struct window *w, int cw, int ch) {   /* taille de la zone de l'application */
    int p = adj_pause(w);
    inval_win(w);
    w->w = cw; w->h = TITLE_H + (w->mbar ? MBAR_H : 0) + ch;
    if (w->x + w->w > screen_w) w->x = MAX(0, screen_w - w->w);
    if (w->y + w->h > screen_h - TASKBAR_H) w->y = MAX(0, screen_h - TASKBAR_H - w->h);
    inval_win(w);
    adj_resume(w, p);
}
void win_invalidate_frame(struct window *w) { int p = adj_pause(w); inval_win(w); adj_resume(w, p); }

void screen_resized(void) {
    wallpaper_build();
    for (int i = 0; i < nz; i++) {
        struct window *w = zord[i];
        if (w->max) { w->w = scr_w; w->h = scr_h - TASKBAR_H; continue; }
        w->w = MIN(w->w, scr_w); w->h = MIN(w->h, scr_h - TASKBAR_H);
        w->x = CLAMP(w->x, 0, scr_w - w->w); w->y = CLAMP(w->y, 0, scr_h - TASKBAR_H - w->h);
    }
    mouse_x = CLAMP(mouse_x, 0, scr_w - 1); mouse_y = CLAMP(mouse_y, 0, scr_h - 1);
    invalidate_all();
}

void show_toast(const char *t) {
    audio_ui_event(1);
    strlcpy(toast_text, t, sizeof toast_text);
    toast_until = now_ms + 3000;
    inval_all_scr();
}

void menu_open(int x, int y, const struct menu_item *items, int n, void (*cb)(int, void *), void *ctx) {
    menu_items = items; menu_n = n; menu_cb = cb; menu_ctx = ctx; menu_hover = -1;
    menu_w = 160; menu_h = 8;
    int lw = 0, sw = 0;
    for (int i = 0; i < n; i++) {
        if (items[i].flags & MI_SEP) { menu_h += 9; continue; }
        char l[96]; strlcpy(l, items[i].label, sizeof l);
        char *t = l; while (*t && *t != '\t') t++;
        if (*t) { *t++ = 0; sw = MAX(sw, text_w(&font_ui, t)); }
        lw = MAX(lw, text_w(&font_ui, l));
        menu_h += 32;
    }
    menu_w = MAX(menu_w, lw + (sw ? sw + 48 : 0) + 64);
    menu_x = CLAMP(x, 4, scr_w - menu_w - 4);
    menu_y = y + menu_h > scr_h - TASKBAR_H ? y - menu_h : y;
    menu_y = CLAMP(menu_y, 4, scr_h - menu_h - 4);
    menu_on = 1;
    inval_scr(menu_x - 20, menu_y - 20, menu_w + 40, menu_h + 40);
}
static struct menubar *mb_act;           /* barre de menus dont un menu est ouvert */
static struct window *mb_win;
static void menu_close(void) {
    if (!menu_on) return;
    menu_on = 0;
    if (mb_act) { mb_act->open = -1; if (mb_win && mb_win->used) invalidate(CX(mb_win), CY(mb_win), CW(mb_win), MBAR_H); mb_act = NULL; }
    inval_scr(menu_x - 20, menu_y - 20, menu_w + 40, menu_h + 40);
}
static int menu_item_at(int mx, int my) {
    int y = menu_y + 4;
    for (int i = 0; i < menu_n; i++) {
        if (menu_items[i].flags & MI_SEP) { y += 9; continue; }
        if (mx >= menu_x + 4 && mx < menu_x + menu_w - 4 && my >= y && my < y + 32)
            return (menu_items[i].flags & MI_OFF) ? -1 : i;
        y += 32;
    }
    return -1;
}

/* ---------- géométrie : barre des tâches, menu Démarrer ---------- */
#define TB_SLOT 44
/* emplacements : Démarrer, puis les éléments épinglés (pins.c), puis les applications ouvertes non épinglées */
static int tb_list[NAPPS_ALL + PIN_MAX + 1], tb_pin[NAPPS_ALL + PIN_MAX + 1], tb_n;
static void tb_build(void) {
    tb_n = 0;
    tb_list[tb_n] = -1; tb_pin[tb_n++] = -1;        /* Démarrer */
    for (int i = 0; i < pin_count(); i++) {
        struct pin *p = pin_get(i);
        int a = -2;
        if (p->kind == PIN_APP) a = p->app;
        else if (p->kind == PIN_XAPP && ext_ok) { int x = xapp_find(p->path); if (x >= 0) a = APP_X0 + x; }
        tb_list[tb_n] = a; tb_pin[tb_n++] = i;
    }
    for (int a = 0; a < NAPPS_ALL; a++)
        if (pin_find_app(a) < 0 && win_count_app(a) > 0) { tb_list[tb_n] = a; tb_pin[tb_n++] = -1; }
}
static int tb_count(void) { tb_build(); return tb_n; }
static int tb_app(int i) { return (i > 0 && i < tb_n) ? tb_list[i] : -1; }   /* -2 : fichier ou dossier épinglé */
static int tb_pinof(int i) { return (i > 0 && i < tb_n) ? tb_pin[i] : -1; }
#define QS_BW 96                                    /* bouton des réglages rapides : réseau, son, luminosité */
#define QS_BX (scr_w - 114 - QS_BW)
/* Les icônes ne doivent pas passer sous la zone de droite (presse-papiers, réglages rapides, horloge).
 * Sur un petit écran (netbook 800 ou 1024 pixels de large), elles se resserrent ; s'il en reste
 * trop, les dernières passent dans un bouton « » » qui les liste. */
#define TB_MINP 36                                  /* pas minimal entre deux icônes */
#define TB_MORE 104                                 /* numéro du bouton « » » pour tb_at() */
static int tb_pitch = TB_SLOT + 4, tb_shown, tb_more, tb_xs;
static int tb_right(void) { return (cfg.clip_off ? QS_BX : QS_BX - 44) - 8; }
static void tb_geom(void) {
    int n = tb_count(), avail = tb_right() - 8;
    tb_pitch = TB_SLOT + 4; tb_shown = n; tb_more = 0;
    if (n * tb_pitch > avail) tb_pitch = MAX(TB_MINP, avail / MAX(n, 1));
    if (n * tb_pitch > avail) { tb_more = 1; tb_shown = MAX(1, avail / tb_pitch - 1); }
    int w = (tb_shown + tb_more) * tb_pitch;
    tb_xs = cfg.tb_left ? 8 : (scr_w - w) / 2;
    if (tb_xs + w > tb_right()) tb_xs = tb_right() - w;
    if (tb_xs < 8) tb_xs = 8;
}
#define TB_SW (tb_pitch - 4)                        /* largeur d'un emplacement */
static int tb_x0(void) { tb_geom(); return tb_xs; }
static void tb_slot(int i, int *x, int *y) {        /* i = TB_MORE : le bouton « » » */
    tb_geom();
    *x = tb_xs + (i == TB_MORE ? tb_shown : i) * tb_pitch; *y = scr_h - TASKBAR_H + 4;
}
static int tb_at(int mx, int my) {
    if (my < scr_h - TASKBAR_H) return -1;
    tb_geom();
    for (int i = 0; i < tb_shown; i++) {
        int x, y; tb_slot(i, &x, &y);
        if (ui_hit(mx, my, x, y, TB_SW, 40)) return i;
    }
    if (tb_more) { int x, y; tb_slot(TB_MORE, &x, &y); if (ui_hit(mx, my, x, y, TB_SW, 40)) return TB_MORE; }
    if (mx >= scr_w - 110 && mx < scr_w - 8) return 100;       /* horloge */
    if (mx >= QS_BX && mx < QS_BX + QS_BW) return 103;         /* réglages rapides */
    if (!cfg.clip_off && mx >= QS_BX - 44 && mx < QS_BX - 4) return 102;   /* historique du presse-papiers */
    if (mx >= scr_w - 8) return 101;                           /* afficher le bureau */
    return -1;
}
static int sm_w(void) { return MIN(780, scr_w - 40); }
static int sm_h(void) { return MIN(600, scr_h - TASKBAR_H - 24); }
static int sm_x(void) { return cfg.tb_left ? 12 : (scr_w - sm_w()) / 2; }
static int sm_y(void) { return scr_h - TASKBAR_H - 12 - sm_h(); }
static void sm_inval(void) { inval_scr(sm_x() - 30, sm_y() - 30, sm_w() + 60, sm_h() + 60); }

/* catégories : à gauche ; les applications de la catégorie choisie : à droite */
enum { CAT_ALL, CAT_OFFICE, CAT_MEDIA, CAT_NET, CAT_GAMES, CAT_SYS, CAT_RECENT, NCAT };
static const char *cat_names[NCAT] = { "Toutes les applications", "Bureautique", "Multim\xc3\xa9""dia", "Internet", "Jeux",
                                       "Syst\xc3\xa8me", "Fichiers r\xc3\xa9""cents" };
static const char *cat_short[NCAT] = { "Toutes", "Bureautique", "Multim\xc3\xa9""dia", "Internet", "Jeux", "Syst\xc3\xa8me", "R\xc3\xa9""cents" };
static const char *cat_desc[NCAT] = { "Toutes les applications de FarfaOS", "\xc3\x89""crire, calculer, s'organiser",
                                      "Photos, musique, vid\xc3\xa9o et dessin", "Naviguer sur le Web", "Pour se d\xc3\xa9tendre",
                                      "Fichiers, r\xc3\xa9glages et outils", "Les derniers fichiers modifi\xc3\xa9s" };
static const int cat_icon[NCAT] = { IC_START, IC_NOTEPAD, IC_MEDIA, IC_WEB, IC_2048, IC_SETTINGS, IC_DOC };
static int app_cat(int a) {
    if (a >= APP_X0) return xapp_category(a - APP_X0);
    switch (a) {
    case APP_NOTEPAD: case APP_CALC: case APP_CALENDAR: case APP_CLOCK: case APP_PDF: return CAT_OFFICE;
    case APP_PHOTOS: case APP_MEDIA: case APP_PAINT: return CAT_MEDIA;
    case APP_WEB: case APP_MAIL: return CAT_NET;
    case APP_MINES: case APP_2048: case APP_SNAKE: return CAT_GAMES;
    }
    return CAT_SYS;                                  /* Explorateur, Terminal, Paramètres, Gestionnaire, Installer */
}
static int sm_cat;                                   /* catégorie affichée */

/* applications de la catégorie (Toutes : par ordre alphabétique) */
static int sm_apps(int *out) {
    int n = 0;
    for (int i = 0; i < NAPPS; i++) {
        if (i == APP_INSTALL && bdisks[0].installed) continue;   /* déjà installé : pas d'installateur */
        if (app_moved(i)) continue;                              /* devenue application installable */
        if (sm_cat != CAT_ALL && app_cat(i) != sm_cat) continue;
        out[n++] = i;
    }
    for (int i = 0; ext_ok && i < xapp_n(); i++)                 /* applications installables */
        if (xapp_listed(i) && (sm_cat == CAT_ALL || xapp_category(i) == sm_cat)) out[n++] = APP_X0 + i;
    if (sm_cat == CAT_ALL)
        for (int a = 1; a < n; a++)
            for (int b = a; b > 0 && stricmp(app_name(out[b - 1]), app_name(out[b])) > 0; b--) { int t = out[b]; out[b] = out[b - 1]; out[b - 1] = t; }
    return n;
}
static int sm_cat_count(int c) {
    int save = sm_cat, l[NAPPS_ALL];
    sm_cat = c; int n = sm_apps(l); sm_cat = save;
    return n;
}
#define SM_SIDE 210                                  /* largeur de la colonne des catégories */
#define SM_FOOT 64
#define SM_TILE_H 84
static int sm_cols(void) { return MAX(3, (sm_w() - SM_SIDE - 40) / 104); }
static int sm_tile_w(void) { return (sm_w() - SM_SIDE - 40) / sm_cols(); }
static void sm_tile(int k, int *x, int *y) {
    *x = sm_x() + SM_SIDE + 20 + (k % sm_cols()) * sm_tile_w(); *y = sm_y() + 84 + (k / sm_cols()) * (SM_TILE_H + 4);
}
static void sm_cat_rect(int c, int *x, int *y) { *x = sm_x() + 12; *y = sm_y() + 20 + c * 44; }

static void sm_recent_rect(int k, int *x, int *y, int *w);
static void sm_panel_inval(void) { inval_scr(sm_x() + SM_SIDE, sm_y(), sm_w() - SM_SIDE, sm_h() - SM_FOOT); }
static void sm_item_inval(int k) {               /* zone d'un élément du menu (tuile, fichier, bouton, catégorie) */
    int x, y, w;
    if (k < 0) return;
    if (k < 50) { sm_tile(k, &x, &y); inval_scr(x, y, sm_tile_w(), SM_TILE_H); }
    else if (k < 90) { sm_recent_rect(k - 50, &x, &y, &w); inval_scr(x, y, w, 46); }
    else if (k == 90) inval_scr(sm_x() + 24, sm_y() + sm_h() - 52, 170, 40);
    else if (k == 91) inval_scr(sm_x() + sm_w() - 80, sm_y() + sm_h() - 52, 40, 40);
    else if (k >= 100 && k < 100 + NCAT) { sm_cat_rect(k - 100, &x, &y); inval_scr(x, y, SM_SIDE - 24, 40); }
}

static int sm_hit(void);
/* documents récents : fichiers les plus récemment modifiés */
static int recent[10], nrecent;
static u32 date_key(int i) {
    u8 *d = FE(i)->date;
    return ((u32)d[0] << 26) | ((u32)d[1] << 22) | ((u32)d[2] << 17) | ((u32)d[3] << 12) | ((u32)d[4] << 6) | d[5];
}
static void find_recent(void) {
    nrecent = 0;
    if (!fs_ok) return;
    for (int i = 0; i < FS_NENT; i++) {
        if (!FE(i)->name[0] || (FE(i)->flags & (FS_F_DIR | FS_F_HIDDEN)) || fs_in_trash(i)) continue;
        int hid = 0;                                 /* dans un dossier caché (données des applications) : non */
        for (int d = FE(i)->parent, g = 0; d != FS_ROOT && d >= 0 && d < FS_NENT && g < 32; d = FE(d)->parent, g++)
            if (FE(d)->flags & FS_F_HIDDEN) { hid = 1; break; }
        if (hid) continue;
        u32 k = date_key(i);
        int p = nrecent < 10 ? nrecent++ : 10;
        if (p == 10) { if (k <= date_key(recent[9])) continue; p = 9; }
        while (p > 0 && date_key(recent[p - 1]) < k) { recent[p] = recent[p - 1]; p--; }
        recent[p] = i;
    }
}
static void sm_recent_rect(int k, int *x, int *y, int *w) {
    int cw = (sm_w() - SM_SIDE - 40) / 2;
    *x = sm_x() + SM_SIDE + 20 + (k % 2) * cw; *y = sm_y() + 84 + (k / 2) * 54; *w = cw - 8;
}

/* ---------- bureau : contenu du dossier « Bureau » ---------- */
static void desk_refresh(void);
void desktop_changed(void) { desk_refresh(); inval_all_scr(); }
static void desk_refresh(void) {
    desk_n = 0;
    pins_touch();
    if (!fs_ok) return;
    if (desk_dir < 0 || !FE(desk_dir)->name[0]) desk_dir = fs_find(FS_ROOT, "Bureau");
    u16 t[2]; desk_trash = fs_list_trash(t, 1);
    if (desk_dir < 0) return;
    desk_n = fs_list(desk_dir, desk_items, 60);
}
static void desk_pos(int k, int *x, int *y) {
    int rows = MAX(1, (scr_h - TASKBAR_H - 8) / 90);
    *x = 8 + (k / rows) * 84; *y = 8 + (k % rows) * 90;
}
static int desk_at(int mx, int my) {
    for (int k = 0; k < desk_n + DESK_FIXED; k++) {
        int x, y; desk_pos(k, &x, &y);
        if (ui_hit(mx, my, x, y, 80, 84)) return k;
    }
    return -1;
}

/* ---------- dessin ---------- */
static void draw_caption_btn(struct window *w, int i, int hov, int act) {
    int bx = w->x + w->w - 46 * (i + 1), by = w->y;
    color fg = act ? T.text : T.text3;
    if (i == 1 && !w->resizable) { fg = ALPHA(T.text3, 90); hov = 0; }   /* taille fixe : bouton grisé */
    if (hov) {
        color bg = i == 0 ? HEX(0xC42B1C) : T.hover;
        if (i == 0) gfx_round_ex(bx, by, 46, TITLE_H, w->max ? 0 : 8, bg, 2);
        else gfx_fill(bx, by, 46, TITLE_H, bg);
        if (i == 0) fg = HEX(0xFFFFFF);
    }
    int cx = bx + 23, cy = by + 16;
    if (i == 0) ui_glyph_x(cx, cy, 5, fg);
    else if (i == 1) {
        if (w->max) { gfx_round_border(cx - 4, cy - 2, 8, 8, 1, fg); gfx_fill(cx - 2, cy - 5, 8, 1, fg); gfx_fill(cx + 5, cy - 5, 1, 8, fg); }
        else gfx_round_border(cx - 5, cy - 5, 10, 10, 2, fg);
    } else gfx_fill(cx - 5, cy, 10, 1, fg);
}

static struct window *cap_hover_win;
static int cap_hover = -1;

/* ---------- barre de menus ---------- */
/* pendant les appels à l'application, la zone cliente commence sous la barre de menus */
/* Pendant les appels à l'application, la zone cliente commence sous la barre de menus :
 * y et h sont décalés, puis rétablis. Un changement de géométrie demandé à ce moment
 * (agrandir, redimensionner) suspend le décalage (adj_pause / adj_resume). */
static struct window *adj_w;
static int *adj_py, *adj_ph;
static void adj(struct window *w, int *y0, int *h0) {
    *y0 = w->y; *h0 = w->h;
    if (w->mbar) { w->y += MBAR_H; w->h -= MBAR_H; adj_w = w; adj_py = y0; adj_ph = h0; }
}
static void unadj(struct window *w, int y0, int h0) {   /* sauf si l'application a déplacé la fenêtre */
    if (w->mbar && w->y == y0 + MBAR_H && w->h == h0 - MBAR_H) { w->y = y0; w->h = h0; }
    if (adj_w == w) adj_w = NULL;
}
static int adj_shift(struct window *w) {
    return w->mbar && adj_w == w && w->y == *adj_py + MBAR_H && w->h == *adj_ph - MBAR_H ? MBAR_H : 0;
}
static int adj_pause(struct window *w) {
    if (!w->mbar || adj_w != w || w->y != *adj_py + MBAR_H || w->h != *adj_ph - MBAR_H) return 0;
    w->y = *adj_py; w->h = *adj_ph; return 1;
}
static void adj_resume(struct window *w, int p) {
    if (!p) return;
    *adj_py = w->y; *adj_ph = w->h; w->y += MBAR_H; w->h -= MBAR_H;
}
static int mbar_tx(struct menubar *b, int i) {     /* position du titre i dans la barre */
    int x = 6;
    for (int k = 0; k < i; k++) x += text_w(&font_ui, b->m[k].title) + 22;
    return x;
}
static int mbar_at(struct window *w, int sx, int sy) {   /* titre sous un point de l'écran, ou -1 */
    struct menubar *b = w->mbar;
    if (!b || sy < CY(w) || sy >= CY(w) + MBAR_H) return -1;
    for (int i = 0; i < b->nm; i++) {
        int x = CX(w) + mbar_tx(b, i);
        if (sx >= x && sx < x + text_w(&font_ui, b->m[i].title) + 20) return i;
    }
    return -1;
}
static void mbar_draw(struct window *w) {
    struct menubar *b = w->mbar;
    int x = CX(w), y = CY(w);
    gfx_fill(x, y, CW(w), MBAR_H, T.win);
    for (int i = 0; i < b->nm; i++) {
        int tx = x + mbar_tx(b, i), tw = text_w(&font_ui, b->m[i].title) + 20;
        if (b->open == i) gfx_round(tx, y + 3, tw, MBAR_H - 6, 4, T.press);
        else if (b->hover == i) gfx_round(tx, y + 3, tw, MBAR_H - 6, 4, T.hover);
        gfx_text(&font_ui, tx + 10, y + 7, T.text, b->m[i].title);
    }
    gfx_fill(x, y + MBAR_H - 1, CW(w), 1, T.sep);
}
static void mbar_cb(int id, void *ctx) {           /* l'application voit sa zone cliente sous la barre */
    struct window *w = ctx;
    if (!w->used || !w->mbar || !w->mbar->cb) return;
    int y0, h0; adj(w, &y0, &h0);
    w->mbar->cb(id, w->mbar->ctx);
    if (w->used) unadj(w, y0, h0); else if (adj_w == w) adj_w = NULL;
}
static void mbar_open(struct window *w, int i) {
    struct menubar *b = w->mbar;
    if (i < 0 || i >= b->nm) return;
    menu_close();
    if (b->prepare) b->prepare(b->ctx);
    menu_open(CX(w) + mbar_tx(b, i), CY(w) + MBAR_H - 2, b->m[i].items, b->m[i].n, mbar_cb, w);
    b->open = i; mb_act = b; mb_win = w;
    invalidate(CX(w), CY(w), CW(w), MBAR_H);
}
/* Alt + initiale (ou F10) : ouvre un menu de la barre ; 1 si la touche est prise */
static int mbar_key(struct window *w, struct key_event *k) {
    struct menubar *b = w->mbar;
    if (!b) return 0;
    if (k->code == K_F10 && !k->mods) { mbar_open(w, 0); return 1; }
    if (!(k->mods & MOD_ALT) || (k->mods & (MOD_CTRL | MOD_ALTGR)) || k->ch < 'A') return 0;
    int c = to_lower(k->ch);
    int s0 = mb_act == b && b->open >= 0 ? b->open + 1 : 0;     /* même initiale : menu suivant */
    for (int j = 0; j < b->nm; j++) {
        int i = (s0 + j) % b->nm;
        u8 f = (u8)b->m[i].title[0];
        if (f == 0xC3) f = (u8)b->m[i].title[1] == 0x89 ? 'e' : 0;     /* « Édition » : Alt+E */
        if (to_lower(f) == c) { mbar_open(w, i); return 1; }
    }
    return 0;
}

static void draw_window(struct window *w) {    /* sans l'ombre : dessiné dans le cache de la fenêtre */
    int act = w == focus;
    int r = w->max ? 0 : 8;
    gfx_round(w->x, w->y, w->w, w->h, r, T.win);
    gfx_blit(icon(w->icon, 16), 16, 16, w->x + 12, w->y + 8, act ? 255 : 160);
    int nb = w->modal ? 1 : 3;
    gfx_text_ul(&font_ui, w->x + 38, w->y + 9, act ? T.text : T.text3, w->title, w->w - 50 - nb * 46);
    for (int i = 0; i < nb; i++) draw_caption_btn(w, i, cap_hover_win == w && cap_hover == i, act);
    struct rect old = gfx_get_clip(), c = { CX(w), CY(w), CW(w), CH(w) };
    if (w->mbar) {                              /* barre de menus, puis le reste de la zone cliente */
        struct rect bc = { CX(w), CY(w), CW(w), MBAR_H };
        if (rect_intersect(&bc, old)) { gfx_clip_rect(bc); mbar_draw(w); gfx_clip_rect(old); }
        c.y += MBAR_H; c.h -= MBAR_H;
    }
    if (rect_intersect(&c, old)) {
        gfx_clip_rect(c);
        int y0, h0; adj(w, &y0, &h0);
        if (w->ops && w->ops->draw) w->ops->draw(w);
        unadj(w, y0, h0);
        gfx_clip_rect(old);
    }
    if (!w->max) gfx_round_border(w->x, w->y, w->w, w->h, 8, act ? RGBA(0, 0, 0, T.dark ? 120 : 60) : T.border);
}

/* ---------- cache des fenêtres ----------
 * Chaque fenêtre est dessinée dans sa propre image, et seulement la partie qui a changé.
 * Déplacer une fenêtre, ouvrir un menu ou fermer une fenêtre ne fait que recopier ces images. */
static u8 corner_cov[8 * 8];                    /* couverture d'un coin arrondi (rayon 8) */
static void corner_init(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++) {
            float dx = 8 - (i + 0.5f), dy = 8 - (j + 0.5f), d2 = dx * dx + dy * dy, d;
            __asm__("fsqrt" : "=t"(d) : "0"(d2));
            float c = 8.5f - d;
            corner_cov[j * 8 + i] = c >= 1 ? 255 : c <= 0 ? 0 : (u8)(c * 255);
        }
}
static void render_cache(struct window *w) {
    if (!w->cache || w->cw != w->w || w->ch != w->h) {
        kfree(w->cache);
        w->cache = kalloc_try((u32)w->w * w->h * 4);
        w->cw = w->w; w->ch = w->h;
        struct rect all = { 0, 0, w->w, w->h };
        w->cd = all;
        if (!w->cache) { w->cw = w->ch = 0; return; }
    }
    if (!w->cd.w) return;
    struct rect d = w->cd, b = { 0, 0, w->w, w->h };
    w->cd.w = w->cd.h = 0;
    if (!rect_intersect(&d, b)) return;
    u32 *sbb = bb; int sw = scr_w, sh = scr_h, sx = w->x, sy = w->y;
    struct rect sclip = gfx_get_clip();
    bb = w->cache; scr_w = w->w; scr_h = w->h; w->x = 0; w->y = 0;
    rendering = 1; render_win = w; render_again = 0;
    gfx_clip_rect(d);
    gfx_fill(d.x, d.y, d.w, d.h, T.win);         /* coins : fond uni, découpé à la recopie */
    draw_window(w);
    rendering = 0; render_win = NULL;
    bb = sbb; scr_w = sw; scr_h = sh; w->x = sx; w->y = sy;
    gfx_clip_rect(sclip);
    if (render_again) { struct rect all = { 0, 0, w->w, w->h }; w->cd = all; inval_scr(w->x, w->y, w->w, w->h); }
}
static void render_caches(void) {
    for (int i = 0; i < nz; i++) if (!zord[i]->min && (zord[i]->cd.w || !zord[i]->cache)) render_cache(zord[i]);
}
/* recopie l'image de la fenêtre (coins arrondis découpés) dans la zone de découpe courante */
static void blit_window(struct window *w) {
    if (!w->cache) { draw_window(w); return; }
    struct rect c = gfx_get_clip(), r = { w->x, w->y, w->w, w->h };
    if (!rect_intersect(&r, c)) return;
    int round = !w->max;
    for (int y = r.y; y < r.y + r.h; y++) {
        int ly = y - w->y;
        const u32 *src = w->cache + ly * w->cw + (r.x - w->x);
        u32 *dst = bb + y * scr_w + r.x;
        int cj = ly < 8 ? ly : ly >= w->h - 8 ? w->h - 1 - ly : -1;
        if (!round || cj < 0) { memcpy(dst, src, r.w * 4); continue; }
        for (int i = 0; i < r.w; i++) {
            int lx = r.x - w->x + i;
            int ci = lx < 8 ? lx : lx >= w->w - 8 ? w->w - 1 - lx : -1;
            if (ci < 0) { dst[i] = src[i]; continue; }
            u32 a = corner_cov[cj * 8 + ci];
            dst[i] = a >= 255 ? src[i] : a ? blend(dst[i], src[i], a) : dst[i];
        }
    }
}

/* le fond d'écran est-il clair sous cette zone ? (luminance moyenne) */
static int wall_is_light(int x, int y, int w, int h) {
    if (!wallpaper) return 0;
    u32 sum = 0, n = 0;
    for (int j = y; j < y + h && j < scr_h; j += 2)
        for (int i = x; i < x + w && i < scr_w; i += 2) {
            u32 c = wallpaper[j * scr_w + i];
            sum += (((c >> 16) & 255) * 77 + ((c >> 8) & 255) * 150 + (c & 255) * 29) >> 8;
            n++;
        }
    return n && sum / n > 150;
}
/* texte avec halo contrastant ; n = -1 : tout, -2 : tronqué à 76 px, sinon n caractères */
static void desk_label(int x, int y, const char *s, int n, int utf, int light) {
    color fg = light ? HEX(0x101010) : HEX(0xFFFFFF);
    color halo = light ? RGBA(255, 255, 255, 110) : RGBA(0, 0, 0, 120);
    static const s8 off[8][2] = { {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,1},{-1,1},{1,-1} };
    for (int pass = 0; pass < 9; pass++) {
        int dx = pass < 8 ? off[pass][0] : 0, dy = pass < 8 ? off[pass][1] : 0;
        color c = pass < 8 ? (pass < 4 ? halo : ALPHA(halo, light ? 50 : 60)) : fg;
        if (!light && pass == 3) dy = 2;            /* ombre portée vers le bas sur fond sombre */
        if (n == -2) gfx_text_ul(&font_ui, x + dx, y + dy, c, s, 76);
        else if (utf) gfx_text(&font_ui, x + dx, y + dy, c, s);
        else gfx_text_l1(&font_ui, x + dx, y + dy, c, s, n);
    }
}
static void draw_desktop_icons(void) {
    for (int k = 0; k < desk_n + DESK_FIXED; k++) {
        int x, y; desk_pos(k, &x, &y);
        struct rect r = { x, y, 80, 84 }, c = gfx_get_clip();
        if (!rect_intersect(&r, c)) continue;
        if (k == desk_sel) { gfx_round(x, y, 80, 84, 4, RGBA(255, 255, 255, 70)); gfx_round_border(x, y, 80, 84, 4, RGBA(255, 255, 255, 110)); }
        else if (k == desk_hover) gfx_round(x, y, 80, 84, 4, RGBA(255, 255, 255, 40));
        int ic; const char *name; char buf[48];
        if (k == 0) { ic = IC_FILES; name = "Ce PC"; }
        else if (k == 1) { ic = desk_trash ? IC_TRASH_FULL : IC_TRASH; name = "Corbeille"; }
        else { int e = desk_items[k - DESK_FIXED]; ic = file_icon(e); strlcpy(buf, FE(e)->name, 48); name = buf; }
        gfx_blit(icon(ic, 32), 32, 32, x + 24, y + 8, 255);
        /* libellé sur deux lignes au plus ; couleur selon la clarté du fond d'écran */
        int ty = y + 46, utf = k < DESK_FIXED;
        int light = wall_is_light(x + 4, ty, 72, 32);
        int lw = utf ? text_w(&font_ui, name) : text_w_l1(&font_ui, name, -1);
        if (lw <= 76) desk_label(x + (80 - lw) / 2, ty, name, -1, utf, light);
        else {
            int n = 0, acc = 0;
            while (name[n] && acc + font_ui.g[(u8)name[n]].adv <= 76) acc += font_ui.g[(u8)name[n++]].adv;
            for (int b = n; b > n / 2; b--)            /* coupe de préférence à un espace ou avant l'extension */
                if (name[b] == ' ' || name[b] == '.') { n = b + (name[b] == ' '); break; }
            acc = text_w_l1(&font_ui, name, name[n - 1] == ' ' ? n - 1 : n);
            desk_label(x + (80 - acc) / 2, ty, name, name[n - 1] == ' ' ? n - 1 : n, utf, light);
            int rw = MIN(text_w_l1(&font_ui, name + n, -1), 76);
            desk_label(x + (80 - rw) / 2, ty + font_ui.height + 1, name + n, -2, utf, light);
        }
    }
}

/* pictogrammes des réglages rapides, centrés en (cx, cy) */
static void g_net(int cx, int cy, color c, int st) {          /* écran relié : 0 connecté, 1 pas de connexion, 2 coupé */
    gfx_round_border(cx - 9, cy - 8, 18, 12, 2, c);
    gfx_fill(cx - 1, cy + 4, 2, 3, c); gfx_fill(cx - 5, cy + 7, 10, 2, c);
    if (st == 1) { gfx_circle(cx + 8, cy + 5, 5, T.accent); ui_glyph_x(cx + 8, cy + 5, 2, HEX(0xFFFFFF)); }
    if (st == 2) gfx_line(cx - 10, cy - 10, cx + 10, cy + 10, 1.8f, c);
}
static void g_spk(int cx, int cy, color c, int vol, int mute) {
    gfx_fill(cx - 9, cy - 3, 4, 6, c);
    gfx_line(cx - 5, cy - 3, cx + 1, cy - 8, 1.6f, c); gfx_line(cx - 5, cy + 3, cx + 1, cy + 8, 1.6f, c);
    gfx_line(cx + 1, cy - 8, cx + 1, cy + 8, 1.6f, c);
    if (mute || !vol) { ui_glyph_x(cx + 7, cy, 3, c); return; }
    gfx_line(cx + 4, cy - 3, cx + 6, cy, 1.4f, c); gfx_line(cx + 6, cy, cx + 4, cy + 3, 1.4f, c);
    if (vol > 50) { gfx_line(cx + 7, cy - 7, cx + 10, cy, 1.4f, c); gfx_line(cx + 10, cy, cx + 7, cy + 7, 1.4f, c); }
}
static void g_sun(int cx, int cy, color c, int dim, int night) {
    static const s8 r[8][2] = { { 10, 0 }, { 7, 7 }, { 0, 10 }, { -7, 7 }, { -10, 0 }, { -7, -7 }, { 0, -10 }, { 7, -7 } };
    gfx_ring(cx, cy, 4, 2, c);
    if (dim < 50) gfx_circle(cx, cy, 2, c);
    for (int i = 0; i < 8; i++) gfx_line(cx + r[i][0] * 0.65f, cy + r[i][1] * 0.65f, cx + r[i][0] * 0.95f, cy + r[i][1] * 0.95f, 1.5f, c);
    if (night) gfx_circle(cx + 7, cy - 7, 3, HEX(0xF2A33A));
}
static int tbd_slot, tbd_on, tbd_out, tbd_x0, tbd_y0;   /* icône épinglée qu'on tire dans la barre */
static void draw_taskbar(void) {
    int y0 = scr_h - TASKBAR_H;
    struct rect tb = { 0, y0, scr_w, TASKBAR_H }, c = gfx_get_clip();
    if (!rect_intersect(&tb, c)) return;
    /* fond flouté : calculé une fois par fond d'écran, puis simplement recopié */
    static u32 *tbc; static int tbc_gen = -1, tbc_w, tbc_h;
    if (!tbc || tbc_gen != wall_gen || tbc_w != scr_w || tbc_h != scr_h) {
        kfree(tbc); tbc = kalloc_try(scr_w * TASKBAR_H * 4);
        tbc_gen = wall_gen; tbc_w = scr_w; tbc_h = scr_h;
        if (tbc) {
            struct rect old = gfx_get_clip(), full = { 0, y0, scr_w, TASKBAR_H };
            gfx_clip_rect(full);
            gfx_copy_from(wall_blur, 0, y0, scr_w, TASKBAR_H);
            gfx_blur(0, y0, scr_w, TASKBAR_H, 12);
            memcpy(tbc, bb + y0 * scr_w, scr_w * TASKBAR_H * 4);
            gfx_clip_rect(old);
        }
    }
    if (tbc) gfx_copy_from(tbc - y0 * scr_w, 0, y0, scr_w, TASKBAR_H);
    else { gfx_copy_from(wall_blur, 0, y0, scr_w, TASKBAR_H); gfx_blur(0, y0, scr_w, TASKBAR_H, 12); }
    gfx_fill(0, y0, scr_w, TASKBAR_H, T.taskbar);
    gfx_fill(0, y0, scr_w, 1, T.dark ? RGBA(255, 255, 255, 18) : RGBA(0, 0, 0, 18));
    tb_geom();
    if (tb_more) {                                   /* « » » : les icônes qui ne tiennent pas */
        int x, y; tb_slot(TB_MORE, &x, &y);
        int act = 0;
        for (int i = tb_shown; i < tb_n; i++) { int a = tb_app(i); if (a >= 0 && focus && focus->app == a) act = 1; }
        if (tb_hover == TB_MORE || act) gfx_round(x, y, TB_SW, 40, 4, T.dark ? RGBA(255, 255, 255, 22) : RGBA(255, 255, 255, 150));
        ui_glyph_chevron(x + TB_SW / 2 - 4, y + 20, 0, T.text);
        ui_glyph_chevron(x + TB_SW / 2 + 3, y + 20, 0, T.text);
    }
    for (int i = 0; i < tb_shown; i++) {
        int x, y; tb_slot(i, &x, &y);
        int app = tb_app(i), fe = -1, alpha = 255;
        int ic = i == 0 ? IC_START : app >= 0 ? app_icon(app) : IC_DOC;
        if (app == -2) { fe = pin_resolve(tb_pinof(i)); if (fe >= 0) ic = file_icon(fe); else alpha = 110; }
        int running = app >= 0 && win_count_app(app) > 0;
        int active = app >= 0 && focus && (focus->app == app || (focus->owner && focus->owner->app == app));
        if (i == 0 && start_open) active = 1;
        if (tbd_on && i == tbd_slot) {             /* icône qu'on tire : à sa place, ou partie pour être détachée */
            if (tbd_out) continue;
            active = 1;
        }
        if (tb_hover == i || active) gfx_round(x, y, TB_SW, 40, 4, tb_hover == i ? (T.dark ? RGBA(255, 255, 255, 22) : RGBA(255, 255, 255, 150)) : (T.dark ? RGBA(255, 255, 255, 14) : RGBA(255, 255, 255, 110)));
        if (tb_hover == i || active) gfx_round_border(x, y, TB_SW, 40, 4, T.dark ? RGBA(255, 255, 255, 12) : RGBA(0, 0, 0, 10));
        gfx_blit(icon(ic, 24), 24, 24, x + (TB_SW - 24) / 2, y + 7 - (mouse_btn && tb_hover == i ? -1 : 0), alpha);
        if (running) {
            int pw = active ? 16 : 6;
            gfx_round(x + (TB_SW - pw) / 2, y + 36, pw, 3, 1, active ? T.accent : T.text3);
        }
    }
    /* horloge et date */
    struct datetime t; rtc_read(&t);
    char a[16], b[16];
    sprintf(a, "%02d:%02d", t.hour, t.min);
    sprintf(b, "%02d/%02d/%d", t.day, t.month, t.year);
    if (tb_hover == 100) gfx_round(scr_w - 110, y0 + 4, 100, 40, 4, T.dark ? RGBA(255, 255, 255, 18) : RGBA(255, 255, 255, 140));
    {
        extern int cp_open, qs_open;
        color hv = T.dark ? RGBA(255, 255, 255, 18) : RGBA(255, 255, 255, 140);
        int qx = QS_BX, cy = y0 + 24;                /* réglages rapides : réseau, son, luminosité */
        if (tb_hover == 103 || qs_open) gfx_round(qx, y0 + 4, QS_BW, 40, 4, hv);
        g_net(qx + 20, cy, T.text, net_off ? 2 : net_ready() ? 0 : 1);
        g_spk(qx + 48, cy, T.text, audio_volume, audio_mute);
        g_sun(qx + 76, cy, T.text, cfg.qs_dim, cfg.qs_night);
        if (cfg.clip_off) goto no_clip;
        int cx = QS_BX - 44;                         /* presse-papiers (si l'historique est activé) */
        if (tb_hover == 102 || cp_open) gfx_round(cx, y0 + 4, 40, 40, 4, hv);
        gfx_round_border(cx + 12, y0 + 13, 16, 20, 3, T.text);
        gfx_round(cx + 16, y0 + 10, 8, 6, 2, T.text);
        gfx_fill(cx + 16, y0 + 21, 8, 1, T.text2); gfx_fill(cx + 16, y0 + 25, 6, 1, T.text2);
    }
no_clip:
    int w1 = text_w(&font_ui, a), w2 = text_w(&font_ui, b);
    gfx_text(&font_ui, scr_w - 20 - w1, y0 + 7, T.text, a);
    gfx_text(&font_ui, scr_w - 20 - w2, y0 + 25, T.text, b);
    gfx_fill(scr_w - 6, y0 + 12, 1, 24, tb_hover == 101 ? T.text3 : RGBA(0, 0, 0, 0));
}

static void acrylic(int x, int y, int w, int h, int r, color tint) {
    gfx_shadow(x, y, w, h, r, 28, T.dark ? 110 : 70);
    gfx_blur(x, y, w, h, 18);
    gfx_round(x, y, w, h, r, tint);
    gfx_round_border(x, y, w, h, r, T.dark ? RGBA(255, 255, 255, 30) : RGBA(0, 0, 0, 30));
}

static void draw_tooltip(void) {
    if (!tip_shown || tb_hover < 0 || tb_hover >= tb_count()) return;
    if (tbd_on) return;
    int app = tb_app(tb_hover);
    const char *s = tb_hover == 0 ? "D\xc3\xa9marrer" : app >= 0 ? app_name(app) : pin_label(tb_pinof(tb_hover));
    char buf[120];
    if (app == -2 && pin_resolve(tb_pinof(tb_hover)) < 0) { sprintf(buf, "%.90s (introuvable)", s); s = buf; }
    int x, y; tb_slot(tb_hover, &x, &y);
    int w = text_w(&font_ui, s) + 20;
    int tx = CLAMP(x + TB_SW / 2 - w / 2, 4, scr_w - w - 4), ty = y - 40;
    gfx_shadow(tx, ty, w, 30, 4, 10, 50);
    gfx_round(tx, ty, w, 30, 4, T.dark ? HEX(0x2B2B2B) : HEX(0xF9F9F9));
    gfx_round_border(tx, ty, w, 30, 4, T.border);
    gfx_text(&font_ui, tx + 10, ty + 7, T.text, s);
}

/* fond du menu Démarrer (ombre + flou + teinte) : calculé une fois à l'ouverture puis recopié.
 * Sans cela, chaque survol refaisait le flou de tout le menu (saccade), et un flou limité à une
 * petite zone ne donnait pas exactement le même résultat (léger changement de teinte). */
static u32 *smc;
static int smc_ok, smc_x, smc_y, smc_w, smc_h;
static void sm_cache_drop(void) { smc_ok = 0; }
static void start_backdrop(int x, int y, int w, int h) {
    struct rect b = { x - 30, y - 30, w + 60, h + 60 };
    struct rect scr = { 0, 0, scr_w, scr_h };
    rect_intersect(&b, scr);
    if (smc_ok && smc_x == b.x && smc_y == b.y && smc_w == b.w && smc_h == b.h) {
        struct rect c = gfx_get_clip(), r = b;
        if (!rect_intersect(&r, c)) return;
        for (int j = r.y; j < r.y + r.h; j++)
            memcpy(bb + j * scr_w + r.x, smc + (j - b.y) * b.w + (r.x - b.x), r.w * 4);
        return;
    }
    acrylic(x, y, w, h, 8, T.menu);
    struct rect c = gfx_get_clip();
    if (c.x > b.x || c.y > b.y || c.x + c.w < b.x + b.w || c.y + c.h < b.y + b.h) return;   /* dessin partiel */
    if (!smc || smc_w * smc_h < b.w * b.h) { kfree(smc); smc = kalloc_try(b.w * b.h * 4); smc_ok = 0; if (!smc) return; }
    for (int j = 0; j < b.h; j++) memcpy(smc + j * b.w, bb + (b.y + j) * scr_w + b.x, b.w * 4);
    smc_x = b.x; smc_y = b.y; smc_w = b.w; smc_h = b.h; smc_ok = 1;
}

static int sm_hit(void) {                         /* élément du menu sous la souris */
    int mx = mouse_x, my = mouse_y;
    for (int c = 0; c < NCAT; c++) { int x, y; sm_cat_rect(c, &x, &y); if (ui_hit(mx, my, x, y, SM_SIDE - 24, 40)) return 100 + c; }
    if (sm_cat == CAT_RECENT) {
        for (int k = 0; k < nrecent; k++) { int x, y, w; sm_recent_rect(k, &x, &y, &w); if (ui_hit(mx, my, x, y, w, 46)) return 50 + k; }
    } else {
        int list[NAPPS_ALL], n = sm_apps(list);
        for (int k = 0; k < n; k++) { int x, y; sm_tile(k, &x, &y); if (y + SM_TILE_H <= sm_y() + sm_h() - SM_FOOT && ui_hit(mx, my, x, y, sm_tile_w(), SM_TILE_H - 4)) return k; }
    }
    if (ui_hit(mx, my, sm_x() + 24, sm_y() + sm_h() - 52, 170, 40)) return 90;
    if (ui_hit(mx, my, sm_x() + sm_w() - 80, sm_y() + sm_h() - 52, 40, 40)) return 91;
    return -1;
}
static void sm_draw_tile(int tx, int ty, int cw, int app, int hov) {
    if (hov) gfx_round(tx + 2, ty, cw - 4, SM_TILE_H - 4, 6, T.hover);
    gfx_blit(icon(app_icon(app), 32), 32, 32, tx + (cw - 32) / 2, ty + 10, 255);
    const char *nm = app_name(app);
    int lw = text_w(&font_sm, nm);
    if (lw <= cw - 8) gfx_text(&font_sm, tx + (cw - lw) / 2, ty + 50, T.text, nm);
    else {                                          /* nom long : deux lignes */
        char a[48]; strlcpy(a, nm, sizeof a);
        char *sp = NULL;
        for (char *p = a; *p; p++) if (*p == ' ') { *p = 0; if (text_w(&font_sm, a) <= cw - 8) sp = p; *p = ' '; }
        if (sp) {
            *sp = 0;
            gfx_text(&font_sm, tx + (cw - text_w(&font_sm, a)) / 2, ty + 44, T.text, a);
            gfx_text_ul(&font_sm, tx + MAX(4, (cw - text_w(&font_sm, sp + 1)) / 2), ty + 58, T.text, sp + 1, cw - 8);
        } else gfx_text_ul(&font_sm, tx + 4, ty + 50, T.text, nm, cw - 8);
    }
}
static void draw_start(void) {
    if (!start_open) return;
    int x = sm_x(), y = sm_y(), w = sm_w(), h = sm_h();
    start_backdrop(x, y, w, h);
    /* colonne des catégories */
    gfx_fill(x + SM_SIDE, y + 16, 1, h - SM_FOOT - 32, T.sep);
    for (int c = 0; c < NCAT; c++) {
        int cx, cy; sm_cat_rect(c, &cx, &cy);
        int sel = c == sm_cat, hov = sm_hover == 100 + c;
        if (sel) gfx_round(cx, cy, SM_SIDE - 24, 40, 6, T.dark ? RGBA(255, 255, 255, 22) : RGBA(255, 255, 255, 170));
        else if (hov) gfx_round(cx, cy, SM_SIDE - 24, 40, 6, T.hover);
        if (sel) gfx_round(cx, cy + 12, 3, 16, 1, T.accent);
        gfx_blit(icon(cat_icon[c], 16), 16, 16, cx + 14, cy + 12, 255);
        gfx_text(sel ? &font_uib : &font_ui, cx + 42, cy + 11, T.text, cat_short[c]);
        char n[8];
        int k = c == CAT_RECENT ? nrecent : sm_cat_count(c);
        sprintf(n, "%d", k);
        gfx_text(&font_sm, cx + SM_SIDE - 24 - 14 - text_w(&font_sm, n), cy + 13, T.text3, n);
        if (c == CAT_ALL) gfx_fill(cx + 10, cy + 47, SM_SIDE - 44, 1, T.sep);
        if (c == CAT_SYS) gfx_fill(cx + 10, cy + 47, SM_SIDE - 44, 1, T.sep);
    }
    /* contenu de la catégorie */
    int px = x + SM_SIDE + 28;
    gfx_text(&font_title, px, y + 22, T.text, cat_names[sm_cat]);
    gfx_text(&font_sm, px, y + 54, T.text2, cat_desc[sm_cat]);
    if (sm_cat == CAT_RECENT) {
        if (!nrecent) gfx_text(&font_ui, px, y + 96, T.text2, "Les fichiers r\xc3\xa9""cents appara\xc3\xaetront ici.");
        for (int k = 0; k < nrecent; k++) {
            int rx, ry2, rw; sm_recent_rect(k, &rx, &ry2, &rw);
            if (sm_hover == 50 + k) gfx_round(rx, ry2, rw, 46, 6, T.hover);
            gfx_blit(icon(file_icon(recent[k]), 32), 32, 32, rx + 8, ry2 + 7, 255);
            gfx_text_ul(&font_ui, rx + 50, ry2 + 6, T.text, FE(recent[k])->name, rw - 60);
            char d[24]; fs_fmt_date(recent[k], d);
            gfx_text(&font_sm, rx + 50, ry2 + 25, T.text2, d);
        }
    } else {
        int list[NAPPS_ALL], n = sm_apps(list);
        for (int k = 0; k < n; k++) {
            int tx, ty; sm_tile(k, &tx, &ty);
            if (ty + SM_TILE_H > y + h - SM_FOOT) break;
            sm_draw_tile(tx, ty, sm_tile_w(), list[k], sm_hover == k);
        }
    }
    /* bas : utilisateur et marche/arrêt */
    gfx_round_ex(x, y + h - SM_FOOT, w, SM_FOOT, 8, T.dark ? RGBA(0, 0, 0, 50) : RGBA(0, 0, 0, 10), 12);
    gfx_fill(x, y + h - SM_FOOT, w, 1, T.sep);
    if (sm_hover == 90) gfx_round(x + 24, y + h - 52, 170, 40, 6, T.hover);
    gfx_blit(icon(IC_USER, 32), 32, 32, x + 32, y + h - 48, 255);
    gfx_text(&font_ui, x + 74, y + h - 40, T.text, "Utilisateur");
    if (sm_hover == 91) gfx_round(x + w - 80, y + h - 52, 40, 40, 6, T.hover);
    gfx_blit(icon(IC_POWER, 16), 16, 16, x + w - 68, y + h - 40, 255);
}

static void draw_menu(void) {
    if (!menu_on) return;
    acrylic(menu_x, menu_y, menu_w, menu_h, 8, T.menu);
    int y = menu_y + 4;
    for (int i = 0; i < menu_n; i++) {
        if (menu_items[i].flags & MI_SEP) { gfx_fill(menu_x + 4, y + 4, menu_w - 8, 1, T.sep); y += 9; continue; }
        if (i == menu_hover) gfx_round(menu_x + 4, y + 2, menu_w - 8, 28, 4, T.hover);
        color c = (menu_items[i].flags & MI_OFF) ? T.text3 : T.text;
        char l[96]; strlcpy(l, menu_items[i].label, sizeof l);
        char *t = l; while (*t && *t != '\t') t++;
        if (*t) { *t++ = 0; gfx_text(&font_ui, menu_x + menu_w - 18 - text_w(&font_ui, t), y + 8, T.text3, t); }
        if (menu_items[i].flags & MI_CHECK) { gfx_line(menu_x + 12, y + 16, menu_x + 15, y + 19, 1.6f, c); gfx_line(menu_x + 15, y + 19, menu_x + 22, y + 11, 1.6f, c); }
        gfx_text(&font_ui, menu_x + 32, y + 8, c, l);
        y += 32;
    }
}

static void draw_toast(void) {
    if (!toast_text[0] || now_ms > toast_until) return;
    int w = text_w(&font_ui, toast_text) + 64, h = 56;
    int x = scr_w - w - 16, y = scr_h - TASKBAR_H - h - 16;
    acrylic(x, y, w, h, 8, T.menu);
    gfx_blit(icon(IC_INFO, 24), 24, 24, x + 16, y + 16, 255);
    gfx_text(&font_ui, x + 50, y + 20, T.text, toast_text);
}

/* ---------- écran de verrouillage et mot de passe ---------- */
static struct ledit lock_pw;
static int lock_fail;
static u32 lock_wait_until;
static char lock_msg[96];
static void lock_session(void) {
    lock_on = 1;
    memset(&lock_pw, 0, sizeof lock_pw); lock_pw.secret = 1; lock_pw.max = 63;
    lock_msg[0] = 0;
    menu_close();
    inval_all_scr();
}
static void unlock(void) {
    static int once;
    if (!once) { once = 1; audio_ui_event(3); }        /* ouverture de la session : petit accord */
    lock_on = 0; lock_fail = 0; lock_msg[0] = 0;
    memset(&lock_pw, 0, sizeof lock_pw);
    inval_all_scr();
    usb_toast();
}
static int lock_wait_left(void) { return lock_wait_until && (int)(lock_wait_until - now_ms) > 0 ? (lock_wait_until - now_ms + 999) / 1000 : 0; }
static void lock_key(struct key_event *k) {
    if (!cfg.pw_set) { unlock(); return; }
    lock_pw.secret = 1; lock_pw.max = 63;
    if (lock_wait_left()) return;                /* trop d'erreurs : on patiente */
    if (k->code == K_ESC) { memset(&lock_pw, 0, sizeof lock_pw); lock_pw.secret = 1; }
    else if (k->code == K_ENTER) {
        if (!lock_pw.len) return;
        int ok = pw_check(lock_pw.buf);
        memset(&lock_pw, 0, sizeof lock_pw); lock_pw.secret = 1;
        if (ok) { unlock(); return; }
        lock_fail++;
        strcpy(lock_msg, "Mot de passe incorrect.");
        if (lock_fail % 5 == 0) lock_wait_until = now_ms + 30000;
    } else ledit_key(&lock_pw, k);
    inval_all_scr();
}

static void draw_lock(void) {
    gfx_copy_from(wallpaper, 0, 0, scr_w, scr_h);
    gfx_fill(0, 0, scr_w, scr_h, RGBA(0, 0, 0, 40));
    struct datetime t; rtc_read(&t);
    char a[16], b[64];
    static const char *days[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *months[] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
                                    "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
    int m = t.month, y = t.year;                 /* jour de la semaine (Zeller) */
    if (m < 3) { m += 12; y--; }
    int dow = (t.day + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7;
    sprintf(a, "%02d:%02d", t.hour, t.min);
    sprintf(b, "%s %d %s", days[dow], t.day, months[(t.month - 1) % 12]);
    int w1 = text_w(&font_huge, a);
    gfx_text(&font_huge, (scr_w - w1) / 2 + 1, scr_h / 5 + 1, RGBA(0, 0, 0, 90), a);
    gfx_text(&font_huge, (scr_w - w1) / 2, scr_h / 5, HEX(0xFFFFFF), a);
    int w2 = text_w(&font_title, b);
    gfx_text(&font_title, (scr_w - w2) / 2, scr_h / 5 + 58, HEX(0xFFFFFF), b);
    if (cfg.pw_set) {                            /* avatar, nom et champ du mot de passe */
        int cx = scr_w / 2, cy = scr_h / 2 + 10;
        gfx_circle(cx, cy, 40, RGBA(255, 255, 255, 200));
        gfx_circle(cx, cy - 10, 14, HEX(0x5A6478));
        gfx_round(cx - 24, cy + 10, 48, 26, 13, HEX(0x5A6478));
        const char *nm = "Utilisateur";
        gfx_text(&font_title, cx - text_w(&font_title, nm) / 2, cy + 54, HEX(0xFFFFFF), nm);
        int fw = 280, fx = cx - fw / 2, fy = cy + 96;
        int wait = lock_wait_left();
        ui_ledit(fx, fy, fw, 36, &lock_pw, !wait);
        if (!lock_pw.len) gfx_text(&font_ui, fx + 12, fy + 9, T.text3, wait ? "Veuillez patienter..." : "Mot de passe");
        char m[128];
        if (wait) sprintf(m, "Trop d'essais. Nouvel essai possible dans %d s.", wait);
        else if (lock_msg[0] && lock_fail >= 3 && cfg.pw_hint[0]) sprintf(m, "%s Indice : %s", lock_msg, cfg.pw_hint);
        else strlcpy(m, lock_msg[0] ? lock_msg : "Tapez le mot de passe, puis appuyez sur Entr\xc3\xa9""e", sizeof m);
        int w3 = text_w(&font_ui, m);
        gfx_round(cx - w3 / 2 - 14, fy + 50, w3 + 28, 30, 15, RGBA(0, 0, 0, 80));
        gfx_text(&font_ui, cx - w3 / 2, fy + 56, HEX(0xFFFFFF), m);
        return;
    }
    const char *hint = "Cliquez ou appuyez sur une touche pour ouvrir la session";
    int w3 = text_w(&font_ui, hint);
    gfx_round((scr_w - w3) / 2 - 16, scr_h - 90, w3 + 32, 34, 17, RGBA(0, 0, 0, 70));
    gfx_text(&font_ui, (scr_w - w3) / 2, scr_h - 81, HEX(0xFFFFFF), hint);
}

/* ---------- curseur (dessiné à l'écran, par-dessus l'image) ---------- */
static int cur_x = -100, cur_y = -100, cur_on, cur_hit;
static void cursor_hide(void) {
    if (!cur_on) return;
    int s = cfg.cursize;
    video_present(cur_x, cur_y, cursor_w[s], cursor_h[s]);
    cur_on = 0;
}
static void cursor_show(void) {
    int s = cfg.cursize, w = cursor_w[s], h = cursor_h[s];
    const u32 *img = cursor_img[s];
    for (int j = 0; j < h; j++) {
        int y = mouse_y + j;
        if (y >= scr_h) break;
        for (int i = 0; i < w; i++) {
            int x = mouse_x + i;
            if (x >= scr_w) break;
            u32 p = img[j * 32 + i], a = p >> 24;
            if (!a) continue;
            u32 d = bb[y * scr_w + x];
            video_put_front(x, y, a >= 255 ? p : blend(d, p, a));
        }
    }
    cur_x = mouse_x; cur_y = mouse_y; cur_on = 1;
}

static struct window *win_at(int x, int y, int margin);
/* ---------- historique du presse-papiers : panneau au-dessus de l'icône de la barre des tâches ---------- */
int cp_open;
static int cp_hover = -1, cp_scroll;
#define CP_W 380
#define CP_ROW 62
static int cp_h(void) { return MIN(540, scr_h - TASKBAR_H - 24); }
static int cp_x(void) { return scr_w - CP_W - 12; }
static int cp_y(void) { return scr_h - TASKBAR_H - 12 - cp_h(); }
static void cp_inval(void) { inval_scr(cp_x() - 30, cp_y() - 30, CP_W + 60, cp_h() + 60); inval_scr(scr_w - 320, scr_h - TASKBAR_H, 320, TASKBAR_H); }
static int cp_rows(void) { return (cp_h() - 56 - 48) / CP_ROW; }
/* -1 dehors, 1000 dans le panneau, i ligne, 2000 + i effacer la ligne, 3000 tout effacer, 3001 réglages, 3002 activer */
static int cp_hit(int mx, int my) {
    int x = cp_x(), y = cp_y(), h = cp_h();
    if (!ui_hit(mx, my, x, y, CP_W, h)) return -1;
    if (my < y + 52) { if (cliphist_enabled() && cliphist_count() && mx >= x + CP_W - 120) return 3000; return 1000; }
    if (my >= y + h - 44) return mx < x + 260 ? 3001 : 1000;
    if (!cliphist_enabled()) return ui_hit(mx, my, x + 20, y + 110, 120, 32) ? 3002 : 1000;
    int r = (my - y - 56) / CP_ROW, i = cp_scroll + r;
    if (r >= cp_rows() || i >= cliphist_count()) return 1000;
    if (mx >= x + CP_W - 44) return 2000 + i;
    return i;
}
extern int qs_open;
static void qs_inval(void);
void clip_panel_toggle(void) { if (qs_open) { qs_open = 0; qs_inval(); } cp_open = !cp_open; cp_hover = -1; cp_scroll = 0; cp_inval(); }
static void acrylic(int x, int y, int w, int h, int r, color tint);
static void draw_clip_panel(void) {
    if (!cp_open) return;
    int x = cp_x(), y = cp_y(), h = cp_h();
    acrylic(x, y, CP_W, h, 8, T.dark ? RGBA(36, 36, 36, 235) : RGBA(250, 250, 250, 235));
    gfx_text(&font_uib, x + 20, y + 18, T.text, "Presse-papiers");
    int n = cliphist_count();
    if (cliphist_enabled() && n) {
        if (cp_hover == 3000) gfx_round(x + CP_W - 120, y + 10, 104, 32, 4, T.hover);
        gfx_text(&font_ui, x + CP_W - 108, y + 18, T.accent, "Tout effacer");
    }
    gfx_fill(x + 12, y + 52, CP_W - 24, 1, T.sep);
    if (!cliphist_enabled()) {
        gfx_text(&font_ui, x + 20, y + 70, T.text2, "L'historique du presse-papiers est d\xc3\xa9sactiv\xc3\xa9.");
        ui_button(x + 20, y + 110, 120, 32, "Activer", UI_ACCENT | (cp_hover == 3002 ? UI_HOVER : 0));
    } else if (!n) {
        gfx_text(&font_ui, x + 20, y + 70, T.text2, "Rien pour le moment.");
        gfx_text(&font_sm, x + 20, y + 94, T.text3, "Les textes copi\xc3\xa9s (Ctrl+C) appara\xc3\xaetront ici.");
    } else {
        struct rect old = gfx_get_clip(), lc = { x, y + 56, CP_W, cp_rows() * CP_ROW };
        rect_intersect(&lc, old); gfx_clip_rect(lc);
        for (int r = 0; r < cp_rows() && cp_scroll + r < n; r++) {
            int i = cp_scroll + r, ry = y + 56 + r * CP_ROW, len;
            struct datetime d;
            const char *t = cliphist_get(i, &len, &d);
            int hov = cp_hover == i || cp_hover == 2000 + i;
            gfx_round(x + 10, ry + 3, CP_W - 20, CP_ROW - 6, 6, hov ? T.hover : (T.dark ? RGBA(255, 255, 255, 10) : RGBA(255, 255, 255, 170)));
            char line[120]; int k = 0, p = 0;
            while (p < len && (t[p] == ' ' || t[p] == '\n')) p++;
            for (; p < len && t[p] != '\n' && k < 110; p++) line[k++] = t[p] == '\t' ? ' ' : t[p];
            line[k] = 0;
            struct rect tc = { x + 22, ry, CP_W - 80, CP_ROW }, o2 = gfx_get_clip();
            if (rect_intersect(&tc, o2)) { gfx_clip_rect(tc); gfx_text_l1(&font_ui, x + 22, ry + 12, T.text, line, k); gfx_clip_rect(o2); }
            char info[64];
            struct datetime now; rtc_read(&now);
            int nl = 0; for (int q = 0; q < len; q++) if (t[q] == '\n') nl++;
            if (now.day == d.day && now.month == d.month && now.year == d.year) sprintf(info, "%d caract\xc3\xa8re%s%s  \xc2\xb7  %02d:%02d", len, len > 1 ? "s" : "", nl ? " sur plusieurs lignes" : "", d.hour, d.min);
            else sprintf(info, "%d caract\xc3\xa8re%s  \xc2\xb7  %02d/%02d %02d:%02d", len, len > 1 ? "s" : "", d.day, d.month, d.hour, d.min);
            gfx_text(&font_sm, x + 22, ry + 34, T.text3, info);
            if (hov) {
                if (cp_hover == 2000 + i) gfx_round(x + CP_W - 44, ry + 15, 28, 28, 4, T.dark ? RGBA(255, 255, 255, 30) : RGBA(0, 0, 0, 20));
                ui_glyph_x(x + CP_W - 30, ry + 29, 5, T.text2);
            }
        }
        gfx_clip_rect(old);
        if (n > cp_rows()) ui_scrollbar(x + CP_W - 8, y + 58, cp_rows() * CP_ROW - 4, n, cp_rows(), cp_scroll);
    }
    gfx_fill(x + 12, y + h - 44, CP_W - 24, 1, T.sep);
    gfx_text(&font_ui, x + 20, y + h - 31, cp_hover == 3001 ? T.accent_hover : T.accent, "Param\xc3\xa8tres du presse-papiers");
    gfx_text(&font_sm, x + CP_W - 20 - text_w(&font_sm, "Win+V"), y + h - 29, T.text3, "Win+V");
}
/* ---------- réglages rapides : panneau au-dessus du bouton réseau / son / luminosité ---------- */
int qs_open;
static int qs_hover = -1, qs_drag = -1, qs_dirty;
#define QS_W 372
#define QS_H 366
static int qs_x(void) { return scr_w - QS_W - 12; }
static int qs_y(void) { return scr_h - TASKBAR_H - 12 - QS_H; }
static void qs_inval(void) { inval_scr(qs_x() - 30, qs_y() - 30, QS_W + 60, QS_H + 60); inval_scr(scr_w - 320, scr_h - TASKBAR_H, 320, TASKBAR_H); }
static const char *const qs_names[6] = { "R\xc3\xa9seau", "Son", "Mode sombre", "\xc3\x89""clairage nocturne", "Ne pas d\xc3\xa9ranger", "Capture d'\xc3\xa9""cran" };
static int qs_on(int i) {
    switch (i) { case 0: return !net_off; case 1: return !audio_mute; case 2: return cfg.dark; case 3: return cfg.qs_night; case 4: return cfg.qs_dnd; }
    return 0;
}
#define QS_SL_X (qs_x() + 58)
#define QS_SL_W (QS_W - 58 - 64)
/* -1 dehors, 99 dans le panneau, 0..5 tuiles, 10 volume, 11 luminosité, 12 icône du son, 20 état du réseau, 21 Paramètres */
static int qs_hit(int mx, int my) {
    int x = qs_x(), y = qs_y();
    if (!ui_hit(mx, my, x, y, QS_W, QS_H)) return -1;
    for (int i = 0; i < 6; i++) if (ui_hit(mx, my, x + 16 + (i % 3) * 116, y + 16 + (i / 3) * 96, 108, 52)) return i;
    if (my >= y + 210 && my < y + 246) return mx < QS_SL_X - 6 ? 12 : mx < QS_SL_X + QS_SL_W + 12 ? 10 : 99;
    if (my >= y + 258 && my < y + 294 && mx >= QS_SL_X - 6 && mx < QS_SL_X + QS_SL_W + 12) return 11;
    if (my >= y + QS_H - 56) return mx >= x + QS_W - 56 ? 21 : 20;
    return 99;
}
static void qs_slider(int sy, int v, int hov) {
    int x = QS_SL_X, w = QS_SL_W, kx = x + v * w / 100;
    gfx_round(x, sy - 2, w, 4, 2, T.dark ? RGBA(255, 255, 255, 60) : RGBA(0, 0, 0, 60));
    gfx_round(x, sy - 2, kx - x, 4, 2, T.accent);
    gfx_circle(kx, sy, 10, T.dark ? HEX(0x454545) : HEX(0xFFFFFF));
    gfx_ring(kx, sy, 10, 1, T.dark ? RGBA(255, 255, 255, 40) : RGBA(0, 0, 0, 40));
    gfx_circle(kx, sy, hov ? 6 : 5, T.accent);
    char b[8]; sprintf(b, "%d", v);
    gfx_text(&font_ui, x + w + 22, sy - 9, T.text, b);
}
static void draw_qs_panel(void) {
    if (!qs_open) return;
    int x = qs_x(), y = qs_y();
    acrylic(x, y, QS_W, QS_H, 8, T.dark ? RGBA(36, 36, 36, 235) : RGBA(250, 250, 250, 235));
    for (int i = 0; i < 6; i++) {
        int tx = x + 16 + (i % 3) * 116, ty = y + 16 + (i / 3) * 96, on = qs_on(i), hov = qs_hover == i;
        color bg = on ? (hov ? T.accent_hover : T.accent) : (T.dark ? RGBA(255, 255, 255, hov ? 30 : 16) : RGBA(255, 255, 255, hov ? 255 : 200));
        gfx_round(tx, ty, 108, 52, 6, bg);
        if (!on) gfx_round_border(tx, ty, 108, 52, 6, T.dark ? RGBA(255, 255, 255, 24) : RGBA(0, 0, 0, 24));
        color c = on ? HEX(0xFFFFFF) : T.text;
        int cx = tx + 54, cy = ty + 26;
        switch (i) {
        case 0: g_net(cx, cy, c, net_off ? 2 : 0); break;
        case 1: g_spk(cx, cy, c, audio_volume, audio_mute); break;
        case 2: gfx_ring(cx, cy, 9, 2, c); gfx_clip(cx, cy - 9, 10, 19); gfx_circle(cx, cy, 9, c); gfx_noclip(); break;
        case 3: gfx_circle(cx, cy, 9, c); gfx_circle(cx + 5, cy - 4, 8, bg); break;
        case 4: gfx_circle(cx, cy - 3, 6, c); gfx_fill(cx - 6, cy - 3, 12, 6, c); gfx_line(cx - 6, cy + 2, cx - 9, cy + 5, 1.5f, c);
                gfx_line(cx + 6, cy + 2, cx + 9, cy + 5, 1.5f, c); gfx_fill(cx - 9, cy + 4, 18, 2, c);
                gfx_circle(cx, cy + 8, 2, c); gfx_circle(cx, cy - 10, 1, c); break;
        case 5: for (int k = 0; k < 4; k++) {
                    int sx = k & 1 ? 1 : -1, sy = k & 2 ? 1 : -1;
                    gfx_fill(cx + sx * 11 - (sx > 0 ? 6 : 0), cy + sy * 8 - (sy > 0 ? 1 : 0), 7, 2, c);
                    gfx_fill(cx + sx * 11 - (sx > 0 ? 1 : 0), cy + sy * 8 - (sy > 0 ? 5 : 0), 2, 7, c);
                }
                gfx_circle(cx, cy, 3, c); break;
        }
        const char *l = qs_names[i]; int lw = text_w(&font_sm, l);
        gfx_text(&font_sm, tx + 54 - lw / 2, ty + 60, T.text, l);
    }
    if (qs_hover == 12) gfx_round(x + 12, y + 210, 40, 36, 4, T.hover);
    g_spk(x + 32, y + 228, T.text, audio_volume, audio_mute);
    qs_slider(y + 228, audio_volume, qs_hover == 10 || qs_drag == 10);
    g_sun(x + 32, y + 276, T.text, cfg.qs_dim, 0);
    qs_slider(y + 276, 100 - cfg.qs_dim, qs_hover == 11 || qs_drag == 11);
    gfx_fill(x, y + QS_H - 56, QS_W, 56, T.dark ? RGBA(0, 0, 0, 40) : RGBA(0, 0, 0, 10));
    gfx_fill(x, y + QS_H - 56, QS_W, 1, T.sep);
    char a[64], b[40];
    if (net_off) { strcpy(a, "R\xc3\xa9seau d\xc3\xa9sactiv\xc3\xa9"); strcpy(b, "Activez la tuile R\xc3\xa9seau pour vous connecter"); }
    else if (net_ready()) { sprintf(a, "Connect\xc3\xa9 \xc3\xa0 Internet (%s)", netcfg.nif->kind); ip_str(netcfg.ip, b); }
    else if (net_present()) { strcpy(a, netcfg.state == 1 ? "Connexion en cours..." : "Pas de connexion"); strcpy(b, netcfg.state == 1 ? "Recherche d'une adresse" : "C\xc3\xa2""ble r\xc3\xa9seau d\xc3\xa9""branch\xc3\xa9 ?"); }
    else { strcpy(a, "Aucune carte r\xc3\xa9seau"); b[0] = 0; }
    gfx_text(&font_ui, x + 18, y + QS_H - 47, qs_hover == 20 ? T.accent : T.text, a);
    gfx_text(&font_sm, x + 18, y + QS_H - 25, T.text3, b);
    if (qs_hover == 21) gfx_round(x + QS_W - 50, y + QS_H - 46, 36, 36, 4, T.hover);
    {                                            /* engrenage : Paramètres */
        int gx = x + QS_W - 32, gy = y + QS_H - 28;
        for (int k = 0; k < 4; k++) { float a2 = k * 0.785f; float dx = 0, dy = 0;
            switch (k) { case 0: dx = 8; break; case 1: dx = 5.7f; dy = 5.7f; break; case 2: dy = 8; break; case 3: dx = -5.7f; dy = 5.7f; break; }
            (void)a2; gfx_line(gx - dx, gy - dy, gx + dx, gy + dy, 3, T.text); }
        gfx_circle(gx, gy, 6, T.text);
        gfx_circle(gx, gy, 3, T.dark ? HEX(0x2A2A2A) : HEX(0xF3F3F3));
    }
}
static void qs_apply_vol(void) { cfg.qs_vol = audio_volume + 1; }
static void qs_set(int h, int mx) {                  /* curseurs */
    int v = CLAMP((mx - QS_SL_X) * 100 / QS_SL_W, 0, 100);
    if (h == 10) { audio_volume = v; if (v) audio_mute = cfg.qs_mute = 0; qs_apply_vol(); }
    else { v = MAX(v, 20); if (100 - v != cfg.qs_dim) { cfg.qs_dim = 100 - v; video_filter(cfg.qs_dim, cfg.qs_night); inval_all_scr(); } }
    qs_inval();
}
static void screenshot(void);
static void qs_click(int h) {
    switch (h) {
    case 0: net_off = cfg.qs_nonet = !net_off; break;
    case 1: case 12: audio_mute = cfg.qs_mute = !audio_mute; break;
    case 2: cfg.dark = !cfg.dark; cfg_save(); theme_apply(); wallpaper_build(); inval_all_scr(); invalidate_all(); return;
    case 3: cfg.qs_night = !cfg.qs_night; video_filter(cfg.qs_dim, cfg.qs_night); inval_all_scr(); break;
    case 4: cfg.qs_dnd = !cfg.qs_dnd; break;
    case 5: qs_open = 0; qs_inval(); wm_flush(); screenshot(); return;
    case 10: case 11: qs_drag = h; qs_set(h, mouse_x); return;
    case 20: qs_open = 0; qs_inval(); settings_open(5); return;
    case 21: qs_open = 0; qs_inval(); settings_open(0); return;
    default: return;
    }
    cfg_save(); qs_inval();
}
void notify(const char *t) { if (!cfg.qs_dnd) show_toast(t); }
static void on_key(struct key_event *k);
static void cp_click(int h) {
    if (h == 3000) { cliphist_clear(); cp_scroll = 0; cp_inval(); return; }
    if (h == 3001) { cp_open = 0; cp_inval(); settings_open(6); return; }
    if (h == 3002) { cfg.clip_off = 0; cfg_save(); cp_inval(); return; }
    if (h >= 2000) { cliphist_del(h - 2000); cp_scroll = MAX(0, MIN(cp_scroll, cliphist_count() - cp_rows())); cp_inval(); return; }
    if (h >= 0 && h < 1000) {                       /* le texte revient dans le presse-papiers et est collé */
        int n; const char *t = cliphist_get(h, &n, NULL);
        static char tmp[16384];
        memcpy(tmp, t, n);
        clip_set(tmp, n);
        cp_open = 0; cp_inval();
        if (focus && focus->ops && focus->ops->key && !focus->modal) { struct key_event k = { 0 }; k.ch = 'v'; k.mods = MOD_CTRL; on_key(&k); }
        else show_toast("Texte copi\xc3\xa9 dans le presse-papiers");
    }
}

/* ---------- glisser-déposer de fichiers (Explorateur, bureau, applications) ---------- */
static int dnd_pend = -1, dnd_on, dnd_x0, dnd_y0, dnd_dest = -1, dnd_copy;
static char dnd_label[96];
void dnd_begin(int entry) { dnd_pend = entry; dnd_on = 0; dnd_x0 = mouse_x; dnd_y0 = mouse_y; }
int dnd_active(void) { return dnd_on; }
static int same_volume(int a, int b) {
    int va = vfs_range(a), vb = vfs_range(b);
    if (va != vb) return 0;
    return !va || vfs_root_of(a) == vfs_root_of(b);
}
static int is_inside(int e, int dir) {              /* dir est-il e ou un de ses sous-dossiers ? */
    for (int d = dir, n = 0; d >= 0 && n < 64; n++) {
        if (d == e) return 1;
        if (d == FS_ROOT) break;
        d = FE(d)->parent;
    }
    return 0;
}
/* destination sous le pointeur : dossier, -2 corbeille, -3 ouvrir dans l'application, -1 rien */
static struct window *dnd_app_win;
static int dnd_target(void) {
    dnd_app_win = NULL;
    if (mouse_y >= scr_h - TASKBAR_H) return tb_at(mouse_x, mouse_y) >= 100 ? -1 : -4;   /* barre : épingler */
    struct window *w = win_at(mouse_x, mouse_y, 0);
    if (w) {
        if (mouse_y < CY(w) + (w->mbar ? MBAR_H : 0)) return -1;
        if (w->ops && w->ops->drop) {
            int y0, h0; adj(w, &y0, &h0);
            int d = w->ops->drop(w, mouse_x - CX(w), mouse_y - CY(w));
            unadj(w, y0, h0);
            return d;
        }
        if (!(FE(dnd_pend)->flags & FS_F_DIR) && (w->app == APP_NOTEPAD || w->app == APP_PAINT || w->app == APP_PHOTOS || w->app == APP_MEDIA)) { dnd_app_win = w; return -3; }
        return -1;
    }
    int k = desk_at(mouse_x, mouse_y);
    if (k == 1) return -2;
    if (k >= DESK_FIXED) { int e = desk_items[k - DESK_FIXED]; if (FE(e)->flags & FS_F_DIR) return e; }
    if (k == 0) return -1;
    return desk_dir;
}
static void dnd_update(void) {
    int d = dnd_target(), e = dnd_pend;
    dnd_dest = d; dnd_copy = 0;
    if (d == -3) { sprintf(dnd_label, "Ouvrir avec %s", app_name(dnd_app_win->app)); return; }
    if (d == -4) {
        if (pin_find_entry(e) >= 0) { dnd_dest = -1; strcpy(dnd_label, "D\xc3\xa9j\xc3\xa0 \xc3\xa9pingl\xc3\xa9 \xc3\xa0 la barre des t\xc3\xa2""ches"); }
        else strcpy(dnd_label, "\xc3\x89pingler \xc3\xa0 la barre des t\xc3\xa2""ches");
        return;
    }
    if (d == -2) { if (fs_on_volume(e)) { dnd_dest = -1; dnd_label[0] = 0; } else strcpy(dnd_label, "D\xc3\xa9placer vers la Corbeille"); return; }
    if (d < 0 || d == FS_ROOT || is_inside(e, d) || (FE(e)->parent == d && !(kbd_mods() & MOD_CTRL)) || (FE(e)->flags & FS_F_VOLUME) ||
        (vfs_range(d) && !vfs_writable(d))) { dnd_dest = -1; dnd_label[0] = 0; return; }
    dnd_copy = (kbd_mods() & MOD_CTRL) || !same_volume(e, d) || (vfs_range(e) && !vfs_writable(e));
    char nm[44]; strlcpy(nm, d == desk_dir ? "Bureau" : FE(d)->name, 40);
    sprintf(dnd_label, "%s vers %s", dnd_copy ? "Copier" : "D\xc3\xa9placer", nm);
}
static int tb_full(void) { return pin_count() >= MIN(PIN_MAX, (scr_w - 420) / (TB_SLOT + 4) - 1); }
void taskbar_changed(void) { invalidate_all(); }   /* barre, menu Démarrer et page des Paramètres */
static void tb_full_msg(void) {
    msgbox(NULL, "Barre des t\xc3\xa2""ches", "La barre des t\xc3\xa2""ches est pleine : d\xc3\xa9tachez d'abord un autre \xc3\xa9l\xc3\xa9ment.", MB_OK, NULL, NULL);
}
void taskbar_pin_toggle(int e) {
    int p = pin_find_entry(e);
    if (p >= 0) { pin_remove(p); show_toast("D\xc3\xa9tach\xc3\xa9 de la barre des t\xc3\xa2""ches"); }
    else if (tb_full() || pin_add_entry(e) < 0) tb_full_msg();
    else show_toast("\xc3\x89pingl\xc3\xa9 \xc3\xa0 la barre des t\xc3\xa2""ches");
    taskbar_changed();
}
static void tb_app_pin_toggle(int app) {
    int p = pin_find_app(app);
    if (p >= 0) pin_remove(p);
    else if (tb_full() || pin_add_app(app) < 0) tb_full_msg();
    taskbar_changed();
}
static void tbd_inval(void) { inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H); inval_scr(mouse_x - 40, mouse_y - 80, 600, 200); }
static void draw_dnd(void) {
    if (tbd_on && tbd_out) {                      /* icône épinglée tirée hors de la barre */
        int app = tb_app(tbd_slot), ic = app >= 0 ? app_icon(app) : IC_DOC;
        if (app == -2) { int fe = pin_resolve(tb_pinof(tbd_slot)); if (fe >= 0) ic = file_icon(fe); }
        const char *nm = app >= 0 ? app_name(app) : pin_label(tb_pinof(tbd_slot));
        const char *lb = "D\xc3\xa9tacher de la barre des t\xc3\xa2""ches";
        int x = mouse_x + 14, y = mouse_y + 16, w = MAX(text_w(&font_ui, nm), text_w(&font_sm, lb)) + 56;
        if (y + 50 > scr_h - TASKBAR_H) y = mouse_y - 62;
        gfx_round(x, y, w, 50, 6, T.dark ? RGBA(40, 40, 40, 220) : RGBA(255, 255, 255, 225));
        gfx_round_border(x, y, w, 50, 6, T.dark ? RGBA(255, 255, 255, 40) : RGBA(0, 0, 0, 40));
        gfx_blit(icon(ic, 24), 24, 24, x + 8, y + 5, 230);
        gfx_text(&font_ui, x + 42, y + 8, T.text, nm);
        gfx_text(&font_sm, x + 42, y + 29, T.accent, lb);
        return;
    }
    if (!dnd_on || dnd_pend < 0) return;
    int x = mouse_x + 14, y = mouse_y + 16;
    const char *nm = FE(dnd_pend)->name;
    int tw = MAX(text_w(&font_ui, nm), dnd_label[0] ? text_w(&font_sm, dnd_label) : 0);
    int w = tw + 56, h = dnd_label[0] ? 50 : 34;
    if (y + h > scr_h - TASKBAR_H) y = mouse_y - h - 12;           /* près de la barre : au-dessus du pointeur */
    gfx_round(x, y, w, h, 6, T.dark ? RGBA(40, 40, 40, 220) : RGBA(255, 255, 255, 225));
    gfx_round_border(x, y, w, h, 6, T.dark ? RGBA(255, 255, 255, 40) : RGBA(0, 0, 0, 40));
    gfx_blit(icon(file_icon(dnd_pend), 24), 24, 24, x + 8, y + 5, 230);
    if (dnd_copy && dnd_dest >= 0) { gfx_circle(x + 30, y + 26, 7, T.accent); gfx_fill(x + 27, y + 25, 7, 2, T.on_accent); gfx_fill(x + 29, y + 23, 2, 7, T.on_accent); }
    gfx_text(&font_ui, x + 42, y + 8, T.text, nm);
    if (dnd_label[0]) gfx_text(&font_sm, x + 42, y + 29, dnd_dest == -1 ? T.text3 : T.accent, dnd_label);
}
static void dnd_inval(void) { inval_scr(mouse_x - 40, mouse_y - 80, 900, 200); }
static void dnd_drop(void) {
    int e = dnd_pend, d = dnd_dest;
    dnd_on = 0; dnd_pend = -1;
    if (e < 0 || !FE(e)->name[0]) return;
    if (d == -4) { taskbar_pin_toggle(e); return; }
    if (d == -3 && dnd_app_win) {
        if (dnd_app_win->app == APP_NOTEPAD) notepad_open(e);
        else if (dnd_app_win->app == APP_PAINT) paint_open(e);
        else shell_open(e);
        return;
    }
    if (d == -2) { if (fs_trash(e) < 0) msgbox(NULL, "Supprimer", fs_errmsg(fs_err), MB_OK, NULL, NULL); }
    else if (d >= 0) {
        int r;
        if (dnd_copy) {
            static char nm[260], base[250], ext[250];
            strlcpy(nm, fs_name(e), sizeof nm);
            for (int k = 2; fs_find(d, nm) >= 0 && k < 100; k++) {
                strlcpy(base, fs_name(e), sizeof base); ext[0] = 0;
                char *dot = NULL; for (char *p = base; *p; p++) if (*p == '.') dot = p;
                if (dot && dot != base && !(FE(e)->flags & FS_F_DIR)) { strlcpy(ext, dot, sizeof ext); *dot = 0; }
                sprintf(nm, "%s (%d)%s", base, k, ext);
            }
            show_toast("Copie en cours..."); wm_flush();
            r = fs_copy(e, d, nm);
        } else {
            if (fs_find(d, fs_name(e)) >= 0) { msgbox(NULL, "D\xc3\xa9placer", "Un \xc3\xa9l\xc3\xa9ment du m\xc3\xaame nom existe d\xc3\xa9j\xc3\xa0 dans ce dossier.", MB_OK, NULL, NULL); return; }
            r = fs_move(e, d);
        }
        if (r < 0) msgbox(NULL, dnd_copy ? "Copier" : "D\xc3\xa9placer", fs_errmsg(fs_err), MB_OK, NULL, NULL);
        else if (dnd_copy) show_toast("Copie termin\xc3\xa9""e");
    } else return;
    desk_sel = -1; desk_refresh(); files_refresh_all(); inval_all_scr();
}

static void compose(struct rect r) {
    gfx_clip_rect(r);
    if (saver_active()) saver_draw();
    else if (lock_on) { draw_lock(); }
    else {
        gfx_copy_from(wallpaper, r.x, r.y, r.w, r.h);
        draw_desktop_icons();
        for (int i = 0; i < nz; i++) {
            struct window *w = zord[i];
            if (w->min) continue;
            struct rect wr = { w->x - SHADOW, w->y - SHADOW, w->w + 2 * SHADOW, w->h + 2 * SHADOW };
            if (!rect_intersect(&wr, r)) continue;
            int act = w == focus;
            if (!w->max) gfx_shadow(w->x, w->y, w->w, w->h, 8, act ? 24 : 16, act ? 80 : 45);
            blit_window(w);
        }
        draw_taskbar();
        draw_tooltip();
        draw_start();
        draw_clip_panel();
        draw_qs_panel();
        draw_menu();
        draw_toast();
        draw_dnd();
    }
    gfx_noclip();
    video_present(r.x, r.y, r.w, r.h);
    if (cur_on && cur_x < r.x + r.w && cur_x + 48 > r.x && cur_y < r.y + r.h && cur_y + 72 > r.y) cur_hit = 1;
}

u32 perf_last_us, perf_max_us, perf_present_last, perf_count, perf_sum_us, perf_sum_present;    /* commande « video » du Terminal */
extern u32 video_present_us;
u32 perf_us(void);
static void flush(void) {
    if (saver_active()) {                       /* pas de pointeur sur l'économiseur */
        if (dirty_all || ndirty) { dirty_all = 0; ndirty = 0; struct rect a = { 0, 0, scr_w, scr_h }; compose(a); }
        cur_on = 0; cur_hit = 0;
        return;
    }
    if (!dirty_all && !ndirty) {
        if (!cur_on || cur_hit || cur_x != mouse_x || cur_y != mouse_y) { cursor_hide(); cursor_show(); cur_hit = 0; }
        return;
    }
    u32 t0 = perf_us();
    video_present_us = 0;
    corner_init();
    if (!lock_on) render_caches();
    if (dirty_all) { ndirty = 0; dirty_all = 0; struct rect a = { 0, 0, scr_w, scr_h }; compose(a); }
    while (ndirty) { struct rect r = dirty[--ndirty]; compose(r); }
    if (!cur_on || cur_hit || cur_x != mouse_x || cur_y != mouse_y) { cursor_hide(); cursor_show(); cur_hit = 0; }
    perf_last_us = perf_us() - t0; perf_present_last = video_present_us; perf_count++;
    perf_sum_us += perf_last_us; perf_sum_present += video_present_us;
    if (perf_last_us > perf_max_us && perf_last_us < 5000000) perf_max_us = perf_last_us;
}

/* ---------- actions ---------- */
static void start_toggle(void) {
    start_open = !start_open;
    sm_cache_drop();
    if (start_open) { find_recent(); sm_hover = -1; sm_cat = CAT_ALL; }
    menu_close();
    sm_inval();
    inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
}

static void taskbar_activate(int app) {
    struct window *top = NULL;
    for (int i = nz - 1; i >= 0; i--) if (zord[i]->app == app) { top = zord[i]; break; }
    if (!top) { app_launch(app); return; }
    if (focus == top && !top->min) { win_minimize(top); return; }
    win_focus(top);
}

static void pin_gone_cb(int r, void *ctx) { if (r == R_YES) { pin_remove((int)ctx); taskbar_changed(); } }
static void pin_open(int p) {
    struct pin *q = pin_get(p);
    if (!q) return;
    if (q->kind == PIN_APP) { taskbar_activate(q->app); return; }
    if (q->kind == PIN_XAPP) { int x = ext_ok ? xapp_find(q->path) : -1; if (x >= 0) { taskbar_activate(APP_X0 + x); return; } }
    q->at = 0;
    int e = pin_resolve(p);
    if (e >= 0) { shell_open(e); return; }
    static char m[260];
    sprintf(m, "\xc2\xab %.60s \xc2\xbb est introuvable (d\xc3\xa9plac\xc3\xa9, renomm\xc3\xa9, supprim\xc3\xa9 ou sur une cl\xc3\xa9 retir\xc3\xa9""e). Le d\xc3\xa9tacher de la barre des t\xc3\xa2""ches ?", pin_label(p));
    msgbox(NULL, "Barre des t\xc3\xa2""ches", m, MB_YESNO, pin_gone_cb, (void *)p);
}
static void tb_click(int s) {
    int a = tb_app(s);
    if (a >= 0) taskbar_activate(a);
    else if (a == -2) pin_open(tb_pinof(s));
}
static struct menu_item more_items[24];
static void more_cb(int id, void *ctx) { (void)ctx; if (id >= 40 && id - 40 < tb_count()) tb_click(id - 40); }
static void tb_more_menu(void) {
    tb_geom();
    int n = 0;
    for (int i = tb_shown; i < tb_n && n < 24; i++) {
        int a = tb_app(i);
        const char *l = a >= 0 ? app_name(a) : pin_label(tb_pinof(i));
        more_items[n++] = (struct menu_item){ l, 40 + i, 0 };
    }
    int x, y; tb_slot(TB_MORE, &x, &y);
    menu_open(MAX(4, x - 120), scr_h - TASKBAR_H - 4, more_items, n, more_cb, NULL);
}
/* clic droit sur une icône de la barre */
static struct menu_item tbm_items[6];
static char tbm_name[64];
static int tbm_app, tbm_pin;
static void tbm_cb(int id, void *ctx) {
    (void)ctx;
    int a = tbm_app, p = tbm_pin;
    switch (id) {
    case 20: if (a >= 0) app_launch(a); else pin_open(p); break;
    case 21: if (p >= 0) { pin_remove(p); taskbar_changed(); } else tb_app_pin_toggle(a); break;
    case 22: {
        struct window *l[MAXWIN]; int n = 0;
        for (int i = 0; i < nz; i++) if (zord[i]->app == a && !zord[i]->modal) l[n++] = zord[i];
        for (int i = 0; i < n; i++) if (l[i]->used) win_close(l[i]);
    } break;
    case 23: { int e = pin_resolve(p); if (e >= 0) files_open(FE(e)->parent); else pin_open(p); } break;
    }
}
static void tb_slot_menu(int s) {
    int a = tb_app(s), n = 0;
    tbm_app = a; tbm_pin = tb_pinof(s);
    const char *unpin = "D\xc3\xa9tacher de la barre des t\xc3\xa2""ches";
    if (a >= 0) {
        strlcpy(tbm_name, app_name(a), sizeof tbm_name);
        tbm_items[n++] = (struct menu_item){ tbm_name, 20, 0 };
        tbm_items[n++] = (struct menu_item){ "", 0, MI_SEP };
        tbm_items[n++] = (struct menu_item){ tbm_pin >= 0 ? unpin : "\xc3\x89pingler \xc3\xa0 la barre des t\xc3\xa2""ches", 21, 0 };
        int w = win_count_app(a);
        if (w) tbm_items[n++] = (struct menu_item){ w > 1 ? "Fermer toutes les fen\xc3\xaatres" : "Fermer la fen\xc3\xaatre", 22, 0 };
    } else {
        int ok = pin_resolve(tbm_pin) >= 0;
        tbm_items[n++] = (struct menu_item){ "Ouvrir", 20, 0 };
        tbm_items[n++] = (struct menu_item){ "Ouvrir l'emplacement", 23, ok ? 0 : MI_OFF };
        tbm_items[n++] = (struct menu_item){ "", 0, MI_SEP };
        tbm_items[n++] = (struct menu_item){ unpin, 21, 0 };
    }
    int x, y; tb_slot(s, &x, &y);
    menu_open(x, scr_h - TASKBAR_H - 4, tbm_items, n, tbm_cb, NULL);
}
/* clic droit dans le menu Démarrer */
static struct menu_item smm_items[3];
static int smm_app, smm_e;
static void start_toggle(void);
static void smm_cb(int id, void *ctx) {
    (void)ctx;
    if (id == 30) { start_toggle(); if (smm_app >= 0) app_launch(smm_app); else shell_open(smm_e); }
    else if (id == 31) { if (smm_app >= 0) tb_app_pin_toggle(smm_app); else taskbar_pin_toggle(smm_e); }
}
static void sm_item_menu(int app, int e) {
    smm_app = app; smm_e = e;
    int pinned = app >= 0 ? pin_find_app(app) >= 0 : pin_find_entry(e) >= 0;
    smm_items[0] = (struct menu_item){ "Ouvrir", 30, 0 };
    smm_items[1] = (struct menu_item){ "", 0, MI_SEP };
    smm_items[2] = (struct menu_item){ pinned ? "D\xc3\xa9tacher de la barre des t\xc3\xa2""ches" : "\xc3\x89pingler \xc3\xa0 la barre des t\xc3\xa2""ches", 31, 0 };
    menu_open(mouse_x, mouse_y, smm_items, 3, smm_cb, NULL);
}

static void power_cb(int id, void *ctx);
static const struct menu_item power_items[] = {
    { "Verrouiller", 3, 0 }, { "", 0, MI_SEP }, { "Red\xc3\xa9marrer", 1, 0 }, { "Arr\xc3\xaater", 2, 0 },
};
static int pending_power;

static void shutdown_screen(const char *msg) {
    gfx_noclip();
    gfx_fill(0, 0, scr_w, scr_h, T.dark ? HEX(0x101010) : HEX(0x0F3D6E));
    int w = text_w(&font_title, msg);
    gfx_text(&font_title, (scr_w - w) / 2, scr_h / 2 - 10, HEX(0xFFFFFF), msg);
    for (int i = 0; i < 6; i++) gfx_circle(scr_w / 2 - 50 + i * 20, scr_h / 2 + 40, 3, RGBA(255, 255, 255, 80 + i * 30));
    video_present(0, 0, scr_w, scr_h);
}
static void do_power(int what) {
    if (what == 1) { shutdown_screen("Red\xc3\xa9marrage..."); sleep_ticks(9); sys_reboot(); }
    shutdown_screen("Arr\xc3\xaat en cours...");
    sleep_ticks(9);
    sys_poweroff();
    shutdown_screen("Vous pouvez maintenant \xc3\xa9teindre votre ordinateur.");
    cli();
    for (;;) hlt();
}
static void power_confirm(int r, void *ctx) { if (r == R_YES) do_power(pending_power); }
static void power_cb(int id, void *ctx) {
    if (id == 3) { lock_session(); return; }
    pending_power = id;
    if (notepad_unsaved() || paint_unsaved()) {
        msgbox(NULL, id == 1 ? "Red\xc3\xa9marrer" : "Arr\xc3\xaater",
               "Des documents ne sont pas enregistr\xc3\xa9s (Bloc-notes ou Paint). Continuer quand m\xc3\xaame ?",
               MB_YESNO, power_confirm, NULL);
        return;
    }
    do_power(id);
}

/* menus du bureau */
static const struct menu_item desk_menu[] = {
    { "Nouveau dossier", 1, 0 }, { "Nouveau document texte", 2, 0 }, { "", 0, MI_SEP },
    { "Ouvrir dans le Terminal", 3, 0 }, { "Actualiser", 4, 0 }, { "", 0, MI_SEP },
    { "Personnaliser", 5, 0 }, { "Param\xc3\xa8tres d'affichage", 6, 0 },
};
static struct menu_item item_menu[] = {
    { "Ouvrir", 10, 0 }, { "", 0, MI_SEP }, { "Renommer", 11, 0 }, { "Supprimer", 12, 0 }, { "", 0, MI_SEP }, { "", 14, 0 },
    { "", 0, MI_SEP }, { "Propri\xc3\xa9t\xc3\xa9s", 15, 0 },
};
static struct menu_item trash_menu[] = {
    { "Ouvrir", 10, 0 }, { "", 0, MI_SEP }, { "Vider la corbeille", 13, 0 },
};
static const struct menu_item tb_menu[] = { { "Gestionnaire des t\xc3\xa2""ches", 1, 0 } };
static void tb_menu_cb(int id, void *ctx) { (void)ctx; if (id == 1) taskmgr_open(); }
static int menu_target;
static void desk_new_cb(int ok, const char *text, void *ctx) {
    if (!ok || desk_dir < 0) return;
    int r = (int)ctx == 1 ? fs_mkdir(desk_dir, text) : fs_write(desk_dir, text, (const u8 *)"", 0);
    if (r < 0) msgbox(NULL, "Erreur", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    desk_refresh(); files_refresh_all(); inval_all_scr();
}
static void desk_rename_cb(int ok, const char *text, void *ctx) {
    if (!ok) return;
    if (fs_rename((int)ctx, text) < 0) msgbox(NULL, "Renommer", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    desk_refresh(); files_refresh_all(); inval_all_scr();
}
static void desk_delete_cb(int r, void *ctx) {
    if (r != R_YES) return;
    if (fs_purge((int)ctx) < 0) msgbox(NULL, "Supprimer", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    desk_sel = -1; desk_refresh(); files_refresh_all(); inval_all_scr();
}
static void desk_trash_item(int e, int forever) {
    if (forever) {
        static char q[160];
        sprintf(q, "Voulez-vous vraiment supprimer d\xc3\xa9""finitivement \xc2\xab %s \xc2\xbb ?", FE(e)->name);
        msgbox(NULL, "Supprimer d\xc3\xa9""finitivement", q, MB_YESNO, desk_delete_cb, (void *)e);
        return;
    }
    if (fs_trash(e) < 0) msgbox(NULL, "Supprimer", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    desk_sel = -1; desk_refresh(); files_refresh_all(); inval_all_scr();
}
static void empty_cb(int r, void *ctx) {
    (void)ctx;
    if (r != R_YES) return;
    if (fs_empty_trash() < 0) msgbox(NULL, "Corbeille", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    desk_refresh(); files_refresh_all(); inval_all_scr();
}
static void desk_open(int k) {
    if (k == 0) { files_open(FS_ROOT); return; }
    if (k == 1) { files_open(FS_TRASHV); return; }
    shell_open(desk_items[k - DESK_FIXED]);
}
static void desk_menu_cb(int id, void *ctx) {
    switch (id) {
    case 1: inputbox(NULL, "Nouveau dossier", "Nom du dossier :", "Nouveau dossier", desk_new_cb, (void *)1); break;
    case 2: inputbox(NULL, "Nouveau document", "Nom du fichier :", "Nouveau document.txt", desk_new_cb, (void *)2); break;
    case 3: { int d = fs_find(FS_ROOT, "Bureau"); term_open_at(d < 0 ? FS_ROOT : d); } break;
    case 4: desk_refresh(); inval_all_scr(); break;
    case 5: settings_open(1); break;
    case 6: settings_open(0); break;
    case 10: desk_open(menu_target); break;
    case 11: if (menu_target >= DESK_FIXED) { int e = desk_items[menu_target - DESK_FIXED]; inputbox(NULL, "Renommer", "Nouveau nom :", FE(e)->name, desk_rename_cb, (void *)e); } break;
    case 12: if (menu_target >= DESK_FIXED) desk_trash_item(desk_items[menu_target - DESK_FIXED], 0); break;
    case 14: if (menu_target >= DESK_FIXED) taskbar_pin_toggle(desk_items[menu_target - DESK_FIXED]); break;
    case 15: if (menu_target >= DESK_FIXED) fileprops_open(desk_items[menu_target - DESK_FIXED]); break;
    case 13: if (desk_trash) msgbox(NULL, "Vider la corbeille", "Voulez-vous vraiment supprimer d\xc3\xa9""finitivement tous les \xc3\xa9l\xc3\xa9ments de la corbeille ?", MB_YESNO, empty_cb, NULL); break;
    }
}

/* ---------- souris ---------- */
static int drag_mode;               /* 1 déplacer, 2 redimensionner, 3 zone cliente */
static struct window *drag_win;
static int drag_dx, drag_dy, drag_edges;
static struct rect drag_r0;
static int drag_mx0, drag_my0;
static u32 last_click_ms;
static int last_click_x, last_click_y, click_count;
static struct window *hover_client;

static struct window *win_at(int mx, int my, int margin) {
    for (int i = nz - 1; i >= 0; i--) {
        struct window *w = zord[i];
        if (w->min) continue;
        int m = (w->resizable && !w->max) ? margin : 0;
        if (ui_hit(mx, my, w->x - m, w->y - m, w->w + 2 * m, w->h + 2 * m)) return w;
    }
    return NULL;
}
static int edges_at(struct window *w, int mx, int my) {
    if (!w->resizable || w->max) return 0;
    int e = 0;
    if (mx < w->x + 4) e |= 1;
    if (mx >= w->x + w->w - 4) e |= 2;
    if (my < w->y + 4) e |= 4;
    if (my >= w->y + w->h - 4) e |= 8;
    return e;
}
static int caption_at(struct window *w, int mx, int my) {
    if (my < w->y || my >= w->y + TITLE_H) return -1;
    int nb = w->modal ? 1 : 3;
    for (int i = 0; i < nb; i++) if (ui_hit(mx, my, w->x + w->w - 46 * (i + 1), w->y, 46, TITLE_H)) return i;
    return -1;
}

static void send_mouse(struct window *w, int ev, int arg) {
    if (w->mbar) {
        struct menubar *b = w->mbar;
        int t = ev == EV_LEAVE ? -1 : mbar_at(w, mouse_x, mouse_y);
        if (t != b->hover) { b->hover = t; invalidate(CX(w), CY(w), CW(w), MBAR_H); }
        if (mouse_y < CY(w) + MBAR_H && ev != EV_LEAVE && ev != EV_UP && !(ev == EV_MOVE && (arg & 1))) {
            if (ev == EV_DOWN && t >= 0) mbar_open(w, t);
            return;
        }
        if (!w->ops || !w->ops->mouse) return;
        int y0, h0; adj(w, &y0, &h0);
        int r = w->ops->mouse(w, ev, mouse_x - CX(w), mouse_y - CY(w), arg);
        unadj(w, y0, h0);
        if (r) win_invalidate(w);
        return;
    }
    if (!w->ops || !w->ops->mouse) return;
    if (w->ops->mouse(w, ev, mouse_x - CX(w), mouse_y - CY(w), arg)) win_invalidate(w);
}

/* ---------- moitiés d'écran (glisser contre un bord, ou Win + flèche) ---------- */
static void unsnap_size(struct window *w) { w->w = w->saved.w; w->h = w->saved.h; w->snapped = 0; }
static void snap(struct window *w, int right) {
    if (!w->resizable) return;
    inval_win(w);
    if (w->max) { w->max = 0; }
    else if (!w->snapped) { w->saved.x = w->x; w->saved.y = w->y; w->saved.w = w->w; w->saved.h = w->h; }
    else if ((w->x > 0) == right) {              /* déjà collée de ce côté : rien ; de l'autre : on change */
        inval_win(w); return;
    }
    w->snapped = 1;
    w->w = scr_w / 2; w->h = scr_h - TASKBAR_H;
    w->x = right ? scr_w - w->w : 0; w->y = 0;
    inval_win(w);
    win_focus(w);
}
static int desk_shown;                           /* Win+D : fenêtres réduites par ce raccourci */
static void show_desktop(void) {
    int any = 0;
    for (int i = 0; i < nz; i++) if (!zord[i]->min && !zord[i]->modal) any = 1;
    if (any) {
        for (int i = 0; i < nz; i++) if (!zord[i]->min && !zord[i]->modal) { zord[i]->min = 2; inval_geom(zord[i]); }
        focus = NULL; desk_shown = 1;
    } else if (desk_shown) {
        struct window *top = NULL;
        for (int i = 0; i < nz; i++) if (zord[i]->min == 2) { zord[i]->min = 0; inval_win(zord[i]); top = zord[i]; }
        if (top) win_focus(top);
        desk_shown = 0;
    }
    inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H);
}

static void on_move(void) {
    if (qs_drag >= 0 && (mouse_btn & 1)) { qs_set(qs_drag, mouse_x); return; }
    if (qs_open) { int h = qs_hit(mouse_x, mouse_y); if (h != qs_hover) { qs_hover = h; qs_inval(); } }
    if (tbd_slot > 0 && (mouse_btn & 1)) {            /* icône épinglée tirée : ranger ou détacher */
        if (!tbd_on && tb_pinof(tbd_slot) >= 0 && ABS(mouse_x - tbd_x0) + ABS(mouse_y - tbd_y0) > 8) { tbd_on = 1; tip_shown = 0; }
        if (tbd_on) {
            tbd_inval();
            tbd_out = mouse_y < scr_h - TASKBAR_H - 24;
            if (!tbd_out) {
                int t = CLAMP((mouse_x - tb_x0()) / tb_pitch, 1, MIN(pin_count(), MAX(1, tb_shown - 1)));
                if (t != tbd_slot) { pin_move(tbd_slot - 1, t - 1); tbd_slot = t; }
            }
            tb_hover = tbd_out ? -1 : tbd_slot;
            tbd_inval();
            return;
        }
    }
    if (dnd_pend >= 0 && (mouse_btn & 1)) {           /* glisser-déposer */
        if (!dnd_on && ABS(mouse_x - dnd_x0) + ABS(mouse_y - dnd_y0) > 8) { dnd_on = 1; if (menu_on) menu_close(); }
        if (dnd_on) { dnd_inval(); dnd_update(); dnd_inval(); return; }
    }
    if (cp_open) {
        int h = cp_hit(mouse_x, mouse_y);
        if (h != cp_hover) { cp_hover = h; cp_inval(); }
    }
    if (drag_mode == 1) {
        struct window *w = drag_win;
        inval_geom(w);
        if (w->snapped) {                       /* sortir d'une moitié d'écran en tirant */
            unsnap_size(w);
            drag_dx = MIN(drag_dx, w->w - 60);
        }
        if (w->max) {                           /* sortir de l'agrandissement en tirant */
            int rw = w->saved.w;
            w->max = 0; w->w = rw; w->h = w->saved.h;
            drag_dx = MIN(drag_dx, rw - 60);
        }
        w->x = mouse_x - drag_dx;
        w->y = CLAMP(mouse_y - drag_dy, 0, scr_h - TASKBAR_H - TITLE_H);
        if (w->w != w->cw || w->h != w->ch) inval_win(w); else inval_geom(w);
        return;
    }
    if (drag_mode == 2) {
        struct window *w = drag_win;
        inval_win(w);
        int dx = mouse_x - drag_mx0, dy = mouse_y - drag_my0;
        struct rect r = drag_r0;
        if (drag_edges & 2) r.w = MAX(w->minw, drag_r0.w + dx);
        if (drag_edges & 8) r.h = MAX(w->minh, drag_r0.h + dy);
        if (drag_edges & 1) { r.w = MAX(w->minw, drag_r0.w - dx); r.x = drag_r0.x + drag_r0.w - r.w; }
        if (drag_edges & 4) { r.h = MAX(w->minh, drag_r0.h - dy); r.y = drag_r0.y + drag_r0.h - r.h; }
        w->x = r.x; w->y = MAX(0, r.y); w->w = r.w; w->h = r.h;
        inval_win(w);
        return;
    }
    if (drag_mode == 3) { send_mouse(drag_win, EV_MOVE, mouse_btn); return; }
    if (lock_on) return;
    /* survols */
    if (menu_on) {
        if (mb_act && mb_win && mb_win->used) {     /* barre de menus : glisser d'un titre à l'autre */
            int t = mbar_at(mb_win, mouse_x, mouse_y);
            if (t >= 0 && t != mb_act->open) { mbar_open(mb_win, t); return; }
        }
        int h = menu_item_at(mouse_x, mouse_y);
        if (h != menu_hover) { menu_hover = h; inval_scr(menu_x, menu_y, menu_w, menu_h); }
        return;
    }
    int th = tb_at(mouse_x, mouse_y);
    if (th != tb_hover) { tb_hover = th; tb_hover_since = now_ms; if (tip_shown) { tip_shown = 0; inval_scr(0, scr_h - TASKBAR_H - 50, scr_w, 50); } inval_scr(0, scr_h - TASKBAR_H, scr_w, TASKBAR_H); }
    if (start_open) {
        int h = sm_hit();
        if (h >= 100 && h - 100 != sm_cat) { sm_cat = h - 100; sm_hover = -1; sm_panel_inval(); inval_scr(sm_x(), sm_y(), SM_SIDE, sm_h() - SM_FOOT); }   /* survol : la catégorie s'affiche */
        if (h != sm_hover) { sm_item_inval(sm_hover); sm_hover = h; sm_item_inval(h); }
        if (ui_hit(mouse_x, mouse_y, sm_x(), sm_y(), sm_w(), sm_h())) return;
    }
    struct window *w = th < 0 ? win_at(mouse_x, mouse_y, 0) : NULL;
    int ch = w ? caption_at(w, mouse_x, mouse_y) : -1;
    if (w != cap_hover_win || ch != cap_hover) {
        if (cap_hover_win && cap_hover_win->used) invalidate(cap_hover_win->x, cap_hover_win->y, cap_hover_win->w, TITLE_H);
        cap_hover_win = w; cap_hover = ch;
        if (w) invalidate(w->x, w->y, w->w, TITLE_H);
    }
    struct window *hc = (w && mouse_y >= CY(w)) ? w : NULL;
    if (hover_client && hover_client != hc && hover_client->used) send_mouse(hover_client, EV_LEAVE, 0);
    hover_client = hc;
    if (hc) send_mouse(hc, EV_MOVE, 0);
    int dh = (!w && th < 0) ? desk_at(mouse_x, mouse_y) : -1;
    if (dh != desk_hover) {
        int old = desk_hover; desk_hover = dh;
        int x, y;
        if (old >= 0) { desk_pos(old, &x, &y); inval_scr(x, y, 80, 84); }
        if (dh >= 0) { desk_pos(dh, &x, &y); inval_scr(x, y, 80, 84); }
    }
}

static void on_down(int right) {
    if (lock_on) { if (!cfg.pw_set) unlock(); return; }
    u32 t = now_ms;
    if (!right && t - last_click_ms < (u32)(cfg.dbl == 0 ? 700 : cfg.dbl == 1 ? 500 : 300) &&
        ABS(mouse_x - last_click_x) < 5 && ABS(mouse_y - last_click_y) < 5) click_count++;
    else click_count = 1;
    if (!right) { last_click_ms = t; last_click_x = mouse_x; last_click_y = mouse_y; }
    dnd_pend = -1; dnd_on = 0;
    if (tip_shown) { tip_shown = 0; inval_scr(0, scr_h - TASKBAR_H - 50, scr_w, 50); }
    tb_hover_since = now_ms;
    if (cp_open) {
        int h = cp_hit(mouse_x, mouse_y);
        if (h >= 0) { if (!right) cp_click(h); return; }
        cp_open = 0; cp_inval();
        if (tb_at(mouse_x, mouse_y) == 102) return;
    }
    if (qs_open) {
        int h = qs_hit(mouse_x, mouse_y);
        if (h >= 0) { if (!right) qs_click(h); return; }
        qs_open = 0; qs_inval();
        if (tb_at(mouse_x, mouse_y) == 103) return;
    }

    if (menu_on) {
        int h = menu_item_at(mouse_x, mouse_y);
        int inside = ui_hit(mouse_x, mouse_y, menu_x, menu_y, menu_w, menu_h);
        menu_close();
        if (h >= 0 && menu_cb) menu_cb(menu_items[h].id, menu_ctx);
        if (inside || !start_open) return;
    }
    int th = tb_at(mouse_x, mouse_y);
    if (start_open) {
        if (ui_hit(mouse_x, mouse_y, sm_x(), sm_y(), sm_w(), sm_h())) {
            int h = sm_hit(), list[NAPPS_ALL], n = sm_apps(list);
            if (right) {
                if (h >= 0 && h < 50 && h < n) sm_item_menu(list[h], -1);
                else if (h >= 50 && h < 50 + nrecent) sm_item_menu(-1, recent[h - 50]);
                return;
            }
            if (h >= 0 && h < 50 && h < n) { start_toggle(); app_launch(list[h]); return; }
            if (h >= 50 && h < 50 + nrecent) { int e = recent[h - 50]; start_toggle(); shell_open(e); return; }
            if (h >= 100) { sm_cat = h - 100; sm_inval(); return; }
            if (sm_hover == 90) { start_toggle(); settings_open(9); return; }
            if (sm_hover == 91) { menu_open(sm_x() + sm_w() - 180, sm_y() + sm_h() - 60 - 110, power_items, 4, power_cb, NULL); return; }
            return;
        }
        if (th != 0) start_toggle();
        if (th < 0) return;
    }
    if (right && th > 0 && th < 100) { tb_slot_menu(th); return; }
    if (right && th == TB_MORE) { tb_more_menu(); return; }
    if (right && mouse_y >= scr_h - TASKBAR_H) { menu_open(mouse_x, scr_h - TASKBAR_H - 44, tb_menu, 1, tb_menu_cb, NULL); return; }
    if (th >= 0) {
        if (right) return;
        if (th == 0) start_toggle();
        else if (th == 100) calendar_open();
        else if (th == 102) clip_panel_toggle();
        else if (th == 103) { if (cp_open) clip_panel_toggle(); qs_open = 1; qs_hover = -1; qs_inval(); }
        else if (th == TB_MORE) tb_more_menu();
        else if (th == 101) { for (int i = 0; i < nz; i++) if (!zord[i]->min && !zord[i]->modal) win_minimize(zord[i]); }
        else { tbd_slot = th; tbd_on = tbd_out = 0; tbd_x0 = mouse_x; tbd_y0 = mouse_y; }   /* traité au relâchement */
        return;
    }
    struct window *w = win_at(mouse_x, mouse_y, 6);
    if (w) {
        /* une fenêtre qui a une boîte modale ne reçoit pas le clic */
        struct window *m = modal_of(w);
        if (m) { win_focus(m); return; }
        if (w != focus) win_focus(w);
        int e = edges_at(w, mouse_x, mouse_y);
        if (!right && e && !(mouse_y >= w->y + 4 && mouse_y < w->y + TITLE_H && !(e & ~4) && 0)) {
            if (ui_hit(mouse_x, mouse_y, w->x, w->y, w->w, w->h) == 0 || (e && caption_at(w, mouse_x, mouse_y) < 0)) {
                drag_mode = 2; drag_win = w; drag_edges = e; drag_mx0 = mouse_x; drag_my0 = mouse_y;
                drag_r0.x = w->x; drag_r0.y = w->y; drag_r0.w = w->w; drag_r0.h = w->h;
                return;
            }
        }
        int cb = caption_at(w, mouse_x, mouse_y);
        if (cb >= 0 && !right) {
            if (cb == 0) win_close(w);
            else if (cb == 1) { if (w->resizable) win_toggle_max(w); }
            else win_minimize(w);
            return;
        }
        if (mouse_y < w->y + TITLE_H) {
            if (right) return;
            if (click_count == 2 && w->resizable) { win_toggle_max(w); click_count = 0; return; }
            drag_mode = 1; drag_win = w; drag_dx = mouse_x - w->x; drag_dy = mouse_y - w->y;
            return;
        }
        if (right) { drag_mode = 3; drag_win = w; send_mouse(w, EV_RDOWN, 0); return; }
        drag_mode = 3; drag_win = w;
        send_mouse(w, EV_DOWN, click_count);
        return;
    }
    /* bureau */
    int k = desk_at(mouse_x, mouse_y);
    int old = desk_sel;
    desk_sel = k;
    if (old != k) inval_all_scr();
    if (right) {
        if (k >= DESK_FIXED) {
            menu_target = k;
            item_menu[5].label = pin_find_entry(desk_items[k - DESK_FIXED]) >= 0 ? "D\xc3\xa9tacher de la barre des t\xc3\xa2""ches" : "\xc3\x89pingler \xc3\xa0 la barre des t\xc3\xa2""ches";
            menu_open(mouse_x, mouse_y, item_menu, 8, desk_menu_cb, NULL);
        }
        else if (k == 1) { menu_target = 1; trash_menu[2].flags = desk_trash ? 0 : MI_OFF; menu_open(mouse_x, mouse_y, trash_menu, 3, desk_menu_cb, NULL); }
        else if (k == 0) { menu_target = 0; menu_open(mouse_x, mouse_y, item_menu, 1, desk_menu_cb, NULL); }
        else menu_open(mouse_x, mouse_y, desk_menu, 8, desk_menu_cb, NULL);
        return;
    }
    if (k >= 0 && click_count == 2) { desk_open(k); click_count = 0; return; }
    if (k >= DESK_FIXED) dnd_begin(desk_items[k - DESK_FIXED]);
}

static void on_up(void) {
    if (qs_drag >= 0) { qs_drag = -1; cfg_save(); qs_inval(); return; }
    if (tbd_slot > 0) {
        int s0 = tbd_slot, on = tbd_on, out = tbd_out;
        tbd_inval();
        tbd_slot = 0; tbd_on = tbd_out = 0;
        tb_hover = tb_at(mouse_x, mouse_y); tb_hover_since = now_ms;
        if (on) {
            if (out) { pin_remove(s0 - 1); show_toast("D\xc3\xa9tach\xc3\xa9 de la barre des t\xc3\xa2""ches"); }
            else pins_save();
            taskbar_changed();
        } else if (tb_at(mouse_x, mouse_y) == s0) tb_click(s0);
        return;
    }
    if (dnd_on) {                                    /* fin d'un glisser-déposer */
        dnd_inval();
        if (drag_mode == 3 && drag_win && drag_win->used) send_mouse(drag_win, EV_UP, 0);
        drag_mode = 0; drag_win = NULL;
        dnd_update();
        dnd_drop();
        return;
    }
    dnd_pend = -1;
    if (drag_mode == 3 && drag_win && drag_win->used) send_mouse(drag_win, EV_UP, 0);
    if (drag_mode == 1 && drag_win && mouse_y <= 0 && drag_win->resizable && !drag_win->max) win_toggle_max(drag_win);
    else if (drag_mode == 1 && drag_win && drag_win->resizable && mouse_x <= 0) snap(drag_win, 0);
    else if (drag_mode == 1 && drag_win && drag_win->resizable && mouse_x >= scr_w - 1) snap(drag_win, 1);
    drag_mode = 0; drag_win = NULL;
}

/* ---------- clavier ---------- */
/* Impr. écran : capture PNG dans Images > Captures d'écran */
static void screenshot(void) {
    if (!need_ext()) { show_toast("Capture impossible : module compl\xc3\xa9mentaire absent"); return; }
    int pics = user_dir(UD_PICS), d = fs_find(pics, "Captures d'\xe9""cran");
    if (d < 0) d = fs_mkdir(pics, "Captures d'\xe9""cran");
    if (d < 0) d = pics;
    struct datetime t; rtc_read(&t);
    char nm[64];
    sprintf(nm, "Capture %04d-%02d-%02d %02dh%02dm%02ds.png", t.year, t.month, t.day, t.hour, t.min, t.sec);
    int e = png_save(d, nm, bb, scr_w, scr_h);       /* l'image affichée, sans le pointeur */
    if (e < 0) { msgbox(NULL, "Capture d'\xc3\xa9""cran", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    files_refresh_all();
    show_toast("Capture enregistr\xc3\xa9""e dans Images \xe2\x80\xba Captures d'\xc3\xa9""cran");
}
static void on_key(struct key_event *k) {
    if (lock_on) { lock_key(k); return; }                 /* session verrouillée : pas de capture */
    if (k->code == K_PRINT) { screenshot(); return; }
    if (k->code == K_ESC && (k->mods & MOD_CTRL) && (k->mods & MOD_SHIFT)) { taskmgr_open(); return; }
    if (k->code == K_WIN || (k->code == K_ESC && (k->mods & MOD_CTRL))) { start_toggle(); return; }
    if (menu_on) {                              /* menu ouvert : flèches, Entrée, Échap */
        if (k->code == K_ESC) { menu_close(); return; }
        if (mb_act && mb_win && mb_win->used && (k->mods & MOD_ALT) && mbar_key(mb_win, k)) return;
        if ((k->code == K_LEFT || k->code == K_RIGHT) && mb_act && mb_win) {
            int i = (mb_act->open + (k->code == K_LEFT ? mb_act->nm - 1 : 1)) % mb_act->nm;
            struct window *w = mb_win;
            mbar_open(w, i);
            return;
        }
        if (k->code == K_UP || k->code == K_DOWN) {
            int d = k->code == K_UP ? -1 : 1, i = menu_hover;
            for (int g = 0; g < menu_n; g++) {
                i = i < 0 ? (d > 0 ? 0 : menu_n - 1) : (i + d + menu_n) % menu_n;
                if (!(menu_items[i].flags & (MI_SEP | MI_OFF))) break;
            }
            menu_hover = i; inval_scr(menu_x, menu_y, menu_w, menu_h);
            return;
        }
        if (k->code == K_ENTER && menu_hover >= 0) {
            int id = menu_items[menu_hover].id; void (*cb)(int, void *) = menu_cb; void *ctx = menu_ctx;
            menu_close();
            if (cb) cb(id, ctx);
        }
        return;
    }
    if (dnd_on && k->code == K_ESC) { dnd_inval(); dnd_on = 0; dnd_pend = -1; return; }   /* glisser annulé */
    if (cp_open && k->code == K_ESC) { clip_panel_toggle(); return; }
    if (qs_open && k->code == K_ESC) { qs_open = 0; qs_inval(); return; }
    if ((k->mods & MOD_WIN) && (k->ch | 0x20) == 'v') { if (start_open) start_toggle(); clip_panel_toggle(); return; }
    if (start_open && !(k->mods & MOD_WIN)) {
        if (k->code == K_ESC) { start_toggle(); return; }
        if (k->code == K_UP || k->code == K_DOWN) {   /* flèches : catégorie précédente ou suivante */
            sm_cat = (sm_cat + (k->code == K_UP ? NCAT - 1 : 1)) % NCAT; sm_hover = -1; sm_inval();
        }
        return;
    }
    if (start_open) start_toggle();
    if (k->mods & MOD_WIN) {                    /* raccourcis avec la touche Windows */
        int c = k->ch | 0x20;
        if (c == 'e') { files_open(FS_ROOT); return; }
        {                                           /* Win+1 à Win+9 : icônes de la barre (rangée du haut, AZERTY ou chiffres) */
            static const char top[] = "&\xe9\"'(-\xe8_\xe7";
            int n = 0;
            if (k->ch >= '1' && k->ch <= '9') n = k->ch - '0';
            else for (int i = 0; i < 9 && k->ch; i++) if ((u8)top[i] == (u8)k->ch) n = i + 1;
            if (n) { if (n < tb_count()) tb_click(n); return; }
        }
        if (c == 'l') { lock_session(); return; }
        if (c == 'd') { show_desktop(); return; }
        struct window *w = focus;
        if (!w || w->modal) return;
        if (k->code == K_UP) { if (w->resizable && !w->max) { if (w->snapped) unsnap_size(w); win_toggle_max(w); } return; }
        if (k->code == K_DOWN) { if (w->max) win_toggle_max(w); else if (w->snapped) { inval_win(w); unsnap_size(w); w->x = w->saved.x; w->y = w->saved.y; inval_win(w); } else win_minimize(w); return; }
        if (k->code == K_LEFT) { snap(w, 0); return; }
        if (k->code == K_RIGHT) { snap(w, 1); return; }
        return;
    }
    if (start_open) return;
    if ((k->mods & MOD_ALT) && k->code == K_F4) { if (focus) win_close(focus); return; }
    if ((k->mods & MOD_ALT) && k->code == K_TAB) {
        if (nz > 1) { struct window *b = zord[0]; if (b->min) b->min = 0; win_focus(b); }
        return;
    }
    if (focus && focus->mbar && mbar_key(focus, k)) return;
    if (focus && focus->ops && focus->ops->key) { struct window *f = focus; int y0, h0; adj(f, &y0, &h0); f->ops->key(f, k); unadj(f, y0, h0); return; }
    if (!focus && desk_sel >= 0) {
        if (k->code == K_ENTER) desk_open(desk_sel);
        if (k->code == K_DEL && desk_sel >= DESK_FIXED) desk_trash_item(desk_items[desk_sel - DESK_FIXED], k->mods & MOD_SHIFT);
        if (k->code == K_F2 && desk_sel >= DESK_FIXED) { menu_target = desk_sel; desk_menu_cb(11, NULL); }
    }
}

/* ---------- boucle principale ---------- */
static const int spd_num[7] = { 1, 2, 3, 4, 6, 8, 11 };

static void usb_toast(void) {                     /* signale les clés trouvées au démarrage (une fois) */
    static int done;
    if (done) return;
    done = 1;
    u16 all[8], r[8]; int na = vfs_roots(all, 8), n = 0;
    for (int i = 0; i < na; i++) {                 /* seulement les clés : pas les disques locaux */
        struct bdisk *b = &bdisks[fatvols_disk(all[i])];
        if (b->writable_hint && !b->installed) r[n++] = all[i];
    }
    if (!n) return;
    static char m[96];
    if (n == 1) sprintf(m, "Cl\xc3\xa9 USB \xc2\xab %s \xc2\xbb disponible dans Ce PC", FE(r[0])->name);
    else sprintf(m, "%d cl\xc3\xa9s USB disponibles dans Ce PC", n);
    notify(m);
}
/* affiche tout de suite ce qui a changé (pendant une opération longue : réseau, installation) */
void wm_flush(void) {
    now_ms = ms_now();
    if (!dirty_all && !ndirty) return;
    /* appelé depuis une application (fenêtre décalée sous sa barre de menus) : géométrie réelle le temps du dessin */
    struct window *aw = adj_w; int *py = adj_py, *ph = adj_ph;
    int p = aw ? adj_pause(aw) : 0;
    adj_w = NULL;
    flush();
    adj_w = aw; adj_py = py; adj_ph = ph;
    if (aw) adj_resume(aw, p);
}
void desktop_run(void) {
    theme_apply();
    wallpaper_build();
    mouse_x = scr_w / 2; mouse_y = scr_h / 2;
    lock_on = 0;
    if (ext_ok) xapps_init();                   /* applications installables (avant les épingles) */
    pins_load();
    cliphist_load();
    audio_volume = cfg.qs_vol ? MIN(100, cfg.qs_vol - 1) : 80;     /* réglages rapides enregistrés */
    audio_mute = cfg.qs_mute; net_off = cfg.qs_nonet;
    if (cfg.qs_dim > 80) cfg.qs_dim = 0;
    if (cfg.qs_dim || cfg.qs_night) video_filter(cfg.qs_dim, cfg.qs_night);
    if (cfg.lock || cfg.pw_set) lock_session();
    desk_refresh();
    invalidate_all();
    if (!lock_on) usb_toast();
    {                                               /* tests automatiques : le bureau est prêt */
        extern int ext_ok, uefi;
        char b[96];
        sprintf(b, "FARFAOS PRET %s module=%d uefi=%d ecran=%dx%d\n", OS_REF, ext_ok, uefi, scr_w, scr_h);
        serial_log(b);
    }
    u32 last_sec = 0, last_desk = 0;
    int rx = 0, ry = 0;
    int last_min = -1;
    u32 last_input = ms_now();
    int wake_move = 0, swallow = 0;
    for (;;) {
        now_ms = ms_now();
        int busy = 0;
        struct mouse_state m;
        if (saver_active()) {                   /* économiseur : la souris ou une touche le ferment */
            int wake = 0;
            if (mouse_take(&m)) {
                wake_move += ABS(m.dx) + ABS(m.dy);
                if (m.buttons || m.wheel || wake_move > 6) wake = 1;
                if (m.buttons & 3) swallow = 1;  /* le clic qui réveille n'est pas transmis */
            }
            struct key_event k;
            while (kbd_get(&k)) wake = 1;
            if (wake && saver_ignoring()) wake = 0;
            if (wake) {
                wake_move = 0; last_input = now_ms;
                if (saver_stop()) { lock_session(); if (start_open) start_toggle(); }
                cur_on = 0;
            } else if (saver_tick()) inval_all_scr();
        } else if (cfg.saver_min != 255 && now_ms - last_input > (u32)saver_delay_min() * 60000u && !install_busy()) {
            wake_move = 0;
            saver_start(0);
        }
        if (saver_active()) {
            if (dirty_all || ndirty) flush();
            i8042_poll(); usb_poll(); net_poll(); audio_poll();
            for (int i = 0; i < nz; i++) if (zord[i]->ops && zord[i]->ops->poll && zord[i]->app == APP_MEDIA) { struct window *w = zord[i]; int y0, h0; adj(w, &y0, &h0); w->ops->poll(w); unadj(w, y0, h0); }
            hlt();
            continue;
        }
        if (mouse_take(&m)) {
            busy = 1; last_input = now_ms;
            if (m.dx || m.dy) {
                int f = spd_num[cfg.mspeed];
                int tx = m.dx * f + rx, ty = m.dy * f + ry;
                int ax = tx >> 2, ay = ty >> 2;
                rx = tx - (ax << 2); ry = ty - (ay << 2);
                mouse_x = CLAMP(mouse_x + ax, 0, scr_w - 1);
                mouse_y = CLAMP(mouse_y + ay, 0, scr_h - 1);
                on_move();
            }
            int lb = m.buttons & 1, rb = (m.buttons >> 1) & 1;
            if (swallow) { if (!lb && !rb) swallow = 0; lb = mouse_btn & 1; rb = (mouse_btn >> 1) & 1; }
            if (lb && !(mouse_btn & 1)) { mouse_btn |= 1; on_down(0); }
            else if (!lb && (mouse_btn & 1)) { mouse_btn &= ~1; on_up(); }
            if (rb && !(mouse_btn & 2)) { mouse_btn |= 2; on_down(1); }
            else if (!rb && (mouse_btn & 2)) { mouse_btn &= ~2; if (!(mouse_btn & 1)) on_up(); }
            if (m.wheel && !lock_on && (tb_at(mouse_x, mouse_y) == 103 || (qs_open && qs_hit(mouse_x, mouse_y) == 10))) {
                audio_volume = CLAMP(audio_volume + m.wheel * 2, 0, 100); if (audio_volume) audio_mute = cfg.qs_mute = 0;
                qs_apply_vol(); qs_inval();
                qs_dirty = 1;
            } else if (m.wheel && !lock_on && cp_open && cp_hit(mouse_x, mouse_y) >= 0) {
                cp_scroll = CLAMP(cp_scroll + m.wheel, 0, MAX(0, cliphist_count() - cp_rows())); cp_inval();
            } else if (m.wheel && !lock_on) {
                struct window *w = win_at(mouse_x, mouse_y, 0);
                if (w && !modal_of(w)) send_mouse(w, EV_WHEEL, m.wheel * cfg.wheel);
            }
        }
        struct key_event k;
        while (kbd_get(&k)) { busy = 1; last_input = now_ms; on_key(&k); }
        { static u32 last_half; if (now_ms - last_half >= 500) { last_half = now_ms; term_blink(); } }
        install_step();
        cliphist_tick();
        /* une fois par seconde */
        if (now_ms - last_sec >= 1000) {
            last_sec = now_ms;
            tm_sample();
            struct datetime t; rtc_read(&t);
            if (qs_dirty) { qs_dirty = 0; cfg_save(); }
            { static int last_net = -1; int ns = net_off * 4 + netcfg.state; if (ns != last_net) { last_net = ns; inval_scr(scr_w - 320, scr_h - TASKBAR_H, 320, TASKBAR_H); if (qs_open) qs_inval(); } }
            if (t.min != last_min) { last_min = t.min; inval_scr(scr_w - 120, scr_h - TASKBAR_H, 120, TASKBAR_H); if (lock_on) inval_all_scr(); }
            for (int i = 0; i < nz; i++) if (zord[i]->ops && zord[i]->ops->tick && !zord[i]->min) { struct window *w = zord[i]; int y0, h0; adj(w, &y0, &h0); w->ops->tick(w); unadj(w, y0, h0); }
            if (lock_on && lock_wait_until) { inval_all_scr(); if (!lock_wait_left()) lock_wait_until = 0; }
            if (toast_text[0] && now_ms > toast_until) { toast_text[0] = 0; inval_all_scr(); }
            if (now_ms - last_desk > 3000) { last_desk = now_ms; int n = desk_n, t = desk_trash; desk_refresh(); if (n != desk_n || t != desk_trash) inval_all_scr(); }
        }
        if (tb_hover >= 0 && tb_hover < tb_count() && !tip_shown && !start_open && !menu_on && !mouse_btn && now_ms - tb_hover_since > 700) {
            tip_shown = 1; inval_scr(0, scr_h - TASKBAR_H - 50, scr_w, 50);
        }
        if (dirty_all || ndirty || cur_x != mouse_x || cur_y != mouse_y || !cur_on) { flush(); busy = 1; }
        i8042_poll();
        usb_poll();
        net_poll();
        audio_poll();
        for (int i = 0; i < nz; i++) if (zord[i]->ops && zord[i]->ops->poll) { struct window *w = zord[i]; int y0, h0; adj(w, &y0, &h0); w->ops->poll(w); unadj(w, y0, h0); }
        if (!busy) {
            u32 lo0, hi0, lo1, hi1;
            __asm__ volatile("rdtsc" : "=a"(lo0), "=d"(hi0));
            hlt();
            __asm__ volatile("rdtsc" : "=a"(lo1), "=d"(hi1));
            idle_cycles += (((u64)hi1 << 32) | lo1) - (((u64)hi0 << 32) | lo0);
        }
        (void)tb_hover_prev;
    }
}
