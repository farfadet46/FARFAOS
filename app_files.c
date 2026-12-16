/* app_files.c - Explorateur de fichiers */
#include "ui.h"

#define NF 4
#define ROW 30
#define CMD_H 48
#define ADDR_H 44
#define NAV_W 190
#define STATUS_H 26

struct files {
    int used, dir, sel, top, hover, hbtn, nav_hover, new_kind;   /* new_kind : 1 dossier, 2 document */
    int hist[16], nhist;
    u16 items[FS_LISTMAX];
    int n;
    struct ledit search;
    int search_focus;
    struct window *win;
    struct menubar mb;
};
static struct files fls[NF];
static int clip_entry = -1, clip_cut;
static int clip_ok(void) { return clip_entry >= 0 && FE(clip_entry)->name[0]; }

/* boutons de la barre de commandes */
enum { B_NEW = 1, B_CUT, B_COPY, B_PASTE, B_RENAME, B_DELETE, B_EMPTY, B_RESTORE, B_PURGE, B_RESTORE_ALL, B_EJECT,
       B_BACK = 20, B_UP, B_SEARCH };
struct cmd { int id; const char *label; int w; };
static const struct cmd cmds_dir[] = {
    { B_NEW, "Nouveau", 106 }, { 0, NULL, 9 }, { B_CUT, "Couper", 70 }, { B_COPY, "Copier", 70 },
    { B_PASTE, "Coller", 66 }, { B_RENAME, "Renommer", 92 }, { B_DELETE, "Supprimer", 92 },
};
static const struct cmd cmds_trash[] = {
    { B_EMPTY, "Vider la corbeille", 140 }, { 0, NULL, 9 }, { B_RESTORE, "Restaurer", 90 },
    { B_RESTORE_ALL, "Tout restaurer", 120 }, { B_PURGE, "Supprimer d\xc3\xa9""finitivement", 180 },
};
static const struct cmd *cmds;
static int NCMDS;
static void set_cmds(int trash) {
    cmds = trash ? cmds_trash : cmds_dir;
    NCMDS = trash ? (int)(sizeof cmds_trash / sizeof cmds_trash[0]) : (int)(sizeof cmds_dir / sizeof cmds_dir[0]);
}

/* volet de navigation : Ce PC, dossiers de la racine (personnels d'abord), clés et disques */
static int nav_list(int *out, int max) {
    u16 roots[24];
    int nr = fs_list(FS_ROOT, roots, 24), k = 0;
    out[k++] = FS_ROOT;
    for (int i = 0; i < nr && k < max; i++) if (FE(roots[i])->flags & 1) out[k++] = roots[i];
    return k;
}
static int match(const char *name, const char *q) {
    int ln = strlen(name), lq = strlen(q);
    for (int p = 0; p + lq <= ln; p++) {
        int ok = 1;
        for (int i = 0; i < lq && ok; i++) if (to_lower((u8)name[p + i]) != to_lower((u8)q[i])) ok = 0;
        if (ok) return 1;
    }
    return !lq;
}

static void refresh(struct files *f) {
    if (f->dir != FS_ROOT && f->dir != FS_TRASHV && (!fs_is_dir(f->dir) || fs_in_trash(f->dir))) f->dir = FS_ROOT;
    u16 all[FS_LISTMAX];
    int n = f->dir == FS_TRASHV ? fs_list_trash(all, FS_LISTMAX) : fs_list(f->dir, all, FS_LISTMAX);
    f->n = 0;
    for (int i = 0; i < n; i++) if (match(FE(all[i])->name, f->search.buf)) f->items[f->n++] = all[i];
    if (f->sel >= f->n) f->sel = f->n - 1;
    char t[96], p[80];
    if (f->dir == FS_ROOT) strcpy(t, "Ce PC - Explorateur");
    else if (f->dir == FS_TRASHV) strcpy(t, "Corbeille");
    else { strlcpy(t, FE(f->dir)->name, 60); strlcat(t, " - Explorateur", 96); }
    (void)p;
    if (f->win) {
        u16 tmp[2];
        f->win->icon = f->dir == FS_TRASHV ? (fs_list_trash(tmp, 1) ? IC_TRASH_FULL : IC_TRASH) : IC_FILES;
        win_set_title(f->win, t);
    }
}

void files_refresh_all(void) {
    desktop_changed();
    for (int i = 0; i < NF; i++) if (fls[i].used && fls[i].win) { refresh(&fls[i]); win_invalidate(fls[i].win); }
}

static int list_y(struct window *w) { return CY(w) + CMD_H + ADDR_H; }
static int list_h(struct window *w) { return CH(w) - CMD_H - ADDR_H - STATUS_H; }
static int nav_shown(struct window *w) {           /* éléments du volet qui tiennent, Corbeille comprise */
    int nav[24], n = nav_list(nav, 24);
    return MIN(n, MAX(1, (list_h(w) - 8 - 52) / 34));
}
static int rows(struct window *w) { return MAX(1, (list_h(w) - 32) / ROW); }

static void go(struct files *f, int dir, int push) {
    if (push && f->nhist < 16) f->hist[f->nhist++] = f->dir;
    f->dir = dir; f->sel = -1; f->top = 0;
    ledit_set(&f->search, "");
    refresh(f);
    win_invalidate(f->win);
}

static void ensure_visible(struct window *w) {
    struct files *f = w->data;
    int r = rows(w);
    if (f->sel < 0) return;
    if (f->sel < f->top) f->top = f->sel;
    if (f->sel >= f->top + r) f->top = f->sel - r + 1;
}

/* ---------- actions ---------- */
static void err(struct window *w, const char *t) { msgbox(w, t, fs_errmsg(fs_err), MB_OK, NULL, NULL); }

static void open_item(struct window *w, int i) {
    struct files *f = w->data;
    if (i < 0 || i >= f->n) return;
    int e = f->items[i];
    if (f->dir == FS_TRASHV) { show_toast("Restaurez l'\xc3\xa9l\xc3\xa9ment pour l'ouvrir"); return; }
    if (FE(e)->flags & 1) go(f, e, 1); else shell_open(e);
}

static void new_cb(int ok, const char *text, void *ctx) {
    struct files *f = ctx;
    if (!ok || !f->used) return;
    int kind = f->new_kind;
    int e = kind == 2 ? fs_write(f->dir, text, (const u8 *)"", 0) : fs_mkdir(f->dir, text);
    if (e < 0) { err(f->win, "Nouveau"); return; }
    refresh(f);
    for (int i = 0; i < f->n; i++) if (f->items[i] == e) f->sel = i;
    ensure_visible(f->win);
    files_refresh_all();
}
static void new_menu_cb(int id, void *ctx) {
    struct files *f = ctx;
    f->new_kind = id;
    if (id == 1) inputbox(f->win, "Nouveau dossier", "Nom du dossier :", "Nouveau dossier", new_cb, f);
    else inputbox(f->win, "Nouveau document", "Nom du fichier :", "Nouveau document.txt", new_cb, f);
}
static const struct menu_item new_items[] = { { "Dossier", 1, 0 }, { "Document texte", 2, 0 } };

static void rename_cb(int ok, const char *text, void *ctx) {
    struct files *f = ctx;
    if (!ok || !f->used || f->sel < 0) return;
    if (fs_rename(f->items[f->sel], text) < 0) err(f->win, "Renommer");
    files_refresh_all();
}
static void purge_cb(int r, void *ctx) {          /* suppression définitive */
    struct files *f = ctx;
    if (r != R_YES || !f->used || f->sel < 0) return;
    int e = f->items[f->sel];
    if (e == clip_entry) clip_entry = -1;
    if (fs_purge(e) < 0) err(f->win, "Supprimer");
    f->sel = -1;
    files_refresh_all();
}
static void empty_cb(int r, void *ctx) {
    struct files *f = ctx;
    if (r != R_YES) return;
    if (fs_empty_trash() < 0) err(f->win, "Vider la corbeille");
    clip_entry = -1;
    files_refresh_all();
}
static void ask_purge(struct window *w, int e);
static void to_trash(struct window *w, int e) {
    if (fs_on_volume(e)) { ask_purge(w, e); return; }     /* clé USB : pas de corbeille */
    if (e == clip_entry) clip_entry = -1;
    if (fs_trash(e) < 0) { err(w, "Supprimer"); return; }
    ((struct files *)w->data)->sel = -1;
    files_refresh_all();
}
static void ask_purge(struct window *w, int e) {
    static char q[200];
    if (FE(e)->flags & FS_F_VOLUME) return;
    sprintf(q, "Voulez-vous vraiment supprimer d\xc3\xa9""finitivement \xc2\xab %s \xc2\xbb ?%s", FE(e)->name,
            fs_on_volume(e) ? " Les fichiers d'une cl\xc3\xa9 USB ne vont pas dans la corbeille." : " Cette action est irr\xc3\xa9versible.");
    msgbox(w, "Supprimer d\xc3\xa9""finitivement", q, MB_YESNO, purge_cb, w->data);
}

static void fmt_kb(u32 kb, char *o) {
    if (kb < 10 * 1024) sprintf(o, "%u Ko", kb);
    else if (kb < 1024 * 1024) sprintf(o, "%u Mo", kb / 1024);
    else sprintf(o, "%u,%u Go", kb / 1048576, kb % 1048576 * 10 / 1048576);
}
static void eject(struct window *w, int e) {
    char nm[FS_NAME]; strlcpy(nm, FE(e)->name, FS_NAME);
    int root = vfs_root_of(e);
    for (int i = 0; i < NF; i++)                      /* les fenêtres ouvertes sur la clé reviennent à Ce PC */
        if (fls[i].used && vfs_range(fls[i].dir) && vfs_root_of(fls[i].dir) == root) { fls[i].dir = FS_ROOT; fls[i].nhist = 0; }
    if (vfs_range(clip_entry)) clip_entry = -1;
    vfs_eject(e);
    static char msg[96];
    sprintf(msg, "Vous pouvez retirer \xc2\xab %s \xc2\xbb en toute s\xc3\xa9""curit\xc3\xa9.", nm);
    show_toast(msg);
    (void)w;
    files_refresh_all();
}
static void do_cmd(struct window *w, int id) {
    struct files *f = w->data;
    int e = f->sel >= 0 ? f->items[f->sel] : -1;
    if (f->dir == FS_TRASHV && id >= B_NEW && id <= B_DELETE) return;
    switch (id) {
    case B_NEW: menu_open(CX(w) + 12, CY(w) + 44, new_items, 2, new_menu_cb, f); break;
    case B_CUT: case B_COPY: if (e >= 0) { clip_entry = e; clip_cut = id == B_CUT; files_refresh_all(); } break;
    case B_PASTE: {
        if (clip_entry < 0 || !FE(clip_entry)->name[0]) break;
        if (clip_cut) {
            if (FE(clip_entry)->parent == f->dir) break;
            if (fs_move(clip_entry, f->dir) < 0) err(w, "D\xc3\xa9placer");
            clip_entry = -1;
        } else {
            static char nm[260];
            strlcpy(nm, fs_name(clip_entry), sizeof nm);
            for (int k = 2; fs_find(f->dir, nm) >= 0 && k < 100; k++) {
                char base[250]; strlcpy(base, fs_name(clip_entry), sizeof base);
                char *dot = NULL;
                for (char *p = base; *p; p++) if (*p == '.') dot = p;
                char ext[250] = "";
                if (dot && dot != base && !(FE(clip_entry)->flags & 1)) { strlcpy(ext, dot, sizeof ext); *dot = 0; }
                sprintf(nm, "%s (%d)%s", base, k, ext);
            }
            if (fs_copy(clip_entry, f->dir, nm) < 0) err(w, "Coller");
        }
        files_refresh_all();
        break;
    }
    case B_RENAME: if (e >= 0 && !(FE(e)->flags & FS_F_VOLUME)) inputbox(w, "Renommer", "Nouveau nom :", fs_name(e), rename_cb, f); break;
    case B_EJECT: if (e >= 0 && (FE(e)->flags & FS_F_VOLUME)) eject(w, e); break;
    case B_DELETE: if (e >= 0) to_trash(w, e); break;
    case B_PURGE: if (e >= 0) ask_purge(w, e); break;
    case B_RESTORE: if (e >= 0) { if (fs_restore(e) < 0) err(w, "Restaurer"); f->sel = -1; files_refresh_all(); } break;
    case B_RESTORE_ALL: {
        u16 *t = kalloc_try(FS_NENT * 2); int n = t ? fs_list_trash(t, FS_NENT) : 0;
        for (int i = 0; i < n; i++) if (fs_restore(t[i]) < 0) { err(w, "Restaurer"); break; }
        kfree(t);
        f->sel = -1; files_refresh_all();
    } break;
    case B_EMPTY: if (f->n) msgbox(w, "Vider la corbeille", "Voulez-vous vraiment supprimer d\xc3\xa9""finitivement tous les \xc3\xa9l\xc3\xa9ments de la corbeille ?", MB_YESNO, empty_cb, f); break;
    case B_BACK: if (f->nhist) go(f, f->hist[--f->nhist], 0); break;
    case B_UP: if (f->dir == FS_TRASHV) go(f, FS_ROOT, 1);
               else if (f->dir != FS_ROOT) { int from = f->dir; go(f, FE(f->dir)->parent, 1);
                   for (int i = 0; i < f->n; i++) if (f->items[i] == from) f->sel = i; } break;
    }
    win_invalidate(w);
}

static struct menu_item ctx_items[] = {
    { "Ouvrir", 100, 0 }, { "Extraire tout...", 102, 0 }, { "", 0, MI_SEP }, { "Couper", B_CUT, 0 }, { "Copier", B_COPY, 0 },
    { "Coller", B_PASTE, 0 }, { "", 0, MI_SEP }, { "Renommer", B_RENAME, 0 }, { "Supprimer", B_DELETE, 0 },
    { "", 0, MI_SEP }, { "Compresser en dossier ZIP", 103, 0 }, { "", 104, 0 },
    { "", 0, MI_SEP }, { "Propri\xc3\xa9t\xc3\xa9s", 105, 0 },
};
/* ---------- archives ZIP (module complémentaire) ---------- */
static void zip_done(int dir, const char *err, int open) {
    files_refresh_all(); desktop_changed();
    if (err[0]) msgbox(NULL, "Archive ZIP", err, MB_OK, NULL, NULL);
    if (dir >= 0 && open) {                          /* ouvre le dossier extrait */
        struct window *w = win_find_app(APP_FILES);
        if (w && w == win_focused()) go(w->data, dir, 1); else files_open(dir);
    }
}
static void zip_yes(int r, void *ctx) {
    int e = (int)ctx;
    if (r != R_YES || !FE(e)->name[0]) return;
    static char err[160];
    show_toast("Extraction en cours..."); wm_flush();
    int d = zip_extract(e, FE(e)->parent, err);
    if (d >= 0 && !err[0]) show_toast("Archive extraite");
    zip_done(d, err, 1);
}
void zip_prompt(int e) {
    if (vfs_range(FE(e)->parent) && !vfs_writable(FE(e)->parent)) { msgbox(NULL, "Archive ZIP", "Ce disque est en lecture seule : copiez d'abord l'archive ailleurs.", MB_OK, NULL, NULL); return; }
    static char q[160];
    char b[FS_NAME]; strlcpy(b, FE(e)->name, FS_NAME); int l = strlen(b); if (l > 4) b[l - 4] = 0;
    sprintf(q, "Extraire le contenu de \xc2\xab %s \xc2\xbb dans un nouveau dossier \xc2\xab %s \xc2\xbb ?", FE(e)->name, b);
    msgbox(NULL, "Extraire tout", q, MB_YESNO, zip_yes, (void *)e);
}
static void zip_compress(int e) {
    if (!need_ext()) return;
    static char err[160];
    show_toast("Compression en cours..."); wm_flush();
    int z = zip_create(e, FE(e)->parent, err);
    if (z >= 0) { static char m[96]; sprintf(m, "\xc2\xab %s \xc2\xbb cr\xc3\xa9\xc3\xa9", FE(z)->name); show_toast(m); }
    zip_done(-1, err, 0);
}
static struct menu_item vol_items[6];
static const struct menu_item trash_items[] = {
    { "Restaurer", B_RESTORE, 0 }, { "", 0, MI_SEP }, { "Supprimer d\xc3\xa9""finitivement", B_PURGE, 0 },
    { "", 0, MI_SEP }, { "Propri\xc3\xa9t\xc3\xa9s", 105, 0 },
};
static const struct menu_item trash_bg[] = { { "Vider la corbeille", B_EMPTY, 0 }, { "Tout restaurer", B_RESTORE_ALL, 0 } };
static struct menu_item bg_items[] = {
    { "Coller", B_PASTE, 0 }, { "", 0, MI_SEP }, { "Nouveau dossier", 201, 0 }, { "Nouveau document texte", 202, 0 },
    { "", 0, MI_SEP }, { "Ouvrir dans le Terminal", 203, 0 }, { "Actualiser", 204, 0 },
    { "", 0, MI_SEP }, { "Propri\xc3\xa9t\xc3\xa9s", 106, 0 },
};
static struct window *ctx_win;
static void ctx_cb(int id, void *ctx) {
    struct window *w = ctx_win;
    if (!w || !w->used) return;
    struct files *f = w->data;
    if (id == 100) open_item(w, f->sel);
    else if (id == 102 && f->sel >= 0 && f->sel < f->n) { if (need_ext()) zip_prompt(f->items[f->sel]); }
    else if (id == 103 && f->sel >= 0 && f->sel < f->n) zip_compress(f->items[f->sel]);
    else if (id == 104 && f->sel >= 0 && f->sel < f->n) taskbar_pin_toggle(f->items[f->sel]);
    else if (id == 105 && f->sel >= 0 && f->sel < f->n) fileprops_open(f->items[f->sel]);
    else if (id == 106 && f->dir != FS_ROOT && f->dir != FS_TRASHV) fileprops_open(f->dir);
    else if (id == 101 && f->sel >= 0 && f->sel < f->n) format_dialog(w, fatvols_disk(f->items[f->sel]));
    else if (id == 201 || id == 202) new_menu_cb(id - 200, f);
    else if (id == 203) term_open_at(f->dir);
    else if (id == 204) { if (f->dir == FS_ROOT) vfs_mount_all(); files_refresh_all(); }
    else do_cmd(w, id);
}

/* ---------- dessin ---------- */
static int cmd_x(int k) { int x = 12; for (int i = 0; i < k; i++) x += cmds[i].w + 4; return x; }

static void draw(struct window *w) {
    struct files *f = w->data;
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w);
    int tv = f->dir == FS_TRASHV;
    set_cmds(tv);
    gfx_fill(x, y, cw, CMD_H + ADDR_H, T.win);
    /* barre de commandes */
    for (int i = 0; i < NCMDS; i++) {
        int bx = x + cmd_x(i);
        if (!cmds[i].id) { gfx_fill(bx + 4, y + 14, 1, 20, T.sep); continue; }
        int id = cmds[i].id;
        int off = tv ? ((id == B_RESTORE || id == B_PURGE) && f->sel < 0) || ((id == B_EMPTY || id == B_RESTORE_ALL) && !f->n)
                     : (id != B_NEW && id != B_PASTE && f->sel < 0) || (id == B_PASTE && !clip_ok()) ||
                       (vfs_range(f->dir) && !vfs_writable(f->dir) && id != B_COPY) ||
                       (f->sel >= 0 && (FE(f->items[f->sel])->flags & FS_F_VOLUME) && id != B_NEW && id != B_PASTE && id != B_COPY);
        ui_icon_button(bx, y + 8, cmds[i].w, 32, i == 0 ? (tv ? IC_TRASH : IC_DOC) : -1, cmds[i].label,
                       (f->hbtn == id && !off ? UI_HOVER : 0) | (off ? UI_OFF : 0));
        if (i == 0 && !tv) ui_glyph_chevron(bx + cmds[i].w - 10, y + 24, 1, T.text2);
    }
    gfx_fill(x, y + CMD_H - 1, cw, 1, T.sep);
    /* adresse */
    int ay = y + CMD_H + 6;
    ui_icon_button(x + 8, ay, 32, 32, -1, NULL, f->hbtn == B_BACK ? UI_HOVER : 0);
    ui_glyph_chevron(x + 24, ay + 16, 2, f->nhist ? T.text : T.text3);
    ui_icon_button(x + 44, ay, 32, 32, -1, NULL, f->hbtn == B_UP ? UI_HOVER : 0);
    ui_glyph_chevron(x + 60, ay + 16, 3, f->dir != FS_ROOT ? T.text : T.text3);
    int sw = MIN(220, cw / 4);
    int axw = cw - 92 - sw - 12;
    gfx_round(x + 84, ay, axw, 32, 4, T.field);
    gfx_round_border(x + 84, ay, axw, 32, 4, T.field_border);
    gfx_blit(icon(tv ? IC_TRASH : f->dir == FS_ROOT ? IC_FILES : vfs_range(f->dir) ? file_icon(vfs_root_of(f->dir)) : IC_FOLDER, 16), 16, 16, x + 94, ay + 8, 255);
    /* fil d'Ariane : Ce PC > a > b */
    int stack[16], ns = 0;
    for (int d = f->dir; d != FS_ROOT && d != FS_TRASHV && ns < 16; d = FE(d)->parent) stack[ns++] = d;
    int tx = gfx_text(&font_ui, x + 118, ay + 8, T.text, tv ? "Corbeille" : "Ce PC");
    for (int i = ns - 1; i >= 0 && tx < x + 84 + axw - 40; i--) {
        ui_glyph_chevron(tx + 10, ay + 16, 0, T.text2);
        tx = gfx_text_ul(&font_ui, tx + 20, ay + 8, T.text, FE(stack[i])->name, x + 84 + axw - tx - 30);
    }
    ui_field(x + cw - sw - 8, ay, sw, 32, f->search.buf, f->search_focus, f->search.caret, "Rechercher");
    /* volet de navigation */
    int ly = list_y(w), lh = list_h(w);
    gfx_fill(x, ly, NAV_W, lh, T.side);
    int nav[24], nn = nav_list(nav, 24), k = 0;
    int cur_root = tv ? -2 : f->dir;
    while (cur_root >= 0 && cur_root != FS_ROOT && FE(cur_root)->parent != FS_ROOT) cur_root = FE(cur_root)->parent;
    for (k = 0; k < nn; k++) {
        int e = nav[k], ny = ly + 8 + k * 34;
        if (k >= nav_shown(w)) break;
        int act = (k == 0 && f->dir == FS_ROOT) || (k > 0 && cur_root == e);
        if (act) { gfx_round(x + 6, ny, NAV_W - 12, 32, 4, T.hover); gfx_round(x + 6, ny + 9, 3, 14, 1, T.accent); }
        else if (f->nav_hover == k) gfx_round(x + 6, ny, NAV_W - 12, 32, 4, T.hover);
        gfx_blit(icon(k == 0 ? IC_FILES : file_icon(e), 16), 16, 16, x + (k == 0 ? 18 : 30), ny + 8, 255);
        if (k == 0) gfx_text(&font_ui, x + 44, ny + 8, T.text, "Ce PC");
        else gfx_text_ul(&font_ui, x + 56, ny + 8, T.text, FE(e)->name, NAV_W - 66);
    }
    {                                               /* Corbeille, séparée */
        int ny = ly + 8 + k * 34 + 10;
        gfx_fill(x + 14, ny - 6, NAV_W - 28, 1, T.sep);
        if (tv) { gfx_round(x + 6, ny, NAV_W - 12, 32, 4, T.hover); gfx_round(x + 6, ny + 9, 3, 14, 1, T.accent); }
        else if (f->nav_hover == k) gfx_round(x + 6, ny, NAV_W - 12, 32, 4, T.hover);
        u16 tmp[4];
        gfx_blit(icon(fs_list_trash(tmp, 1) ? IC_TRASH_FULL : IC_TRASH, 16), 16, 16, x + 18, ny + 8, 255);
        gfx_text(&font_ui, x + 44, ny + 8, T.text, "Corbeille");
    }
    /* liste */
    int lx = x + NAV_W, lw = cw - NAV_W;
    gfx_fill(lx, ly, lw, lh, T.dark ? HEX(0x191919) : HEX(0xFFFFFF));
    /* colonnes : celles qui ne tiennent pas sont masquées (fenêtre étroite, moitié d'écran) */
    int c_size = lx + lw - 100;
    int show_type = lw >= (tv ? 480 : 420), show_date = lw >= (tv ? 720 : 600);
    int c_type = show_type ? c_size - (tv ? 160 : 120) : c_size;
    int c_date = show_date ? c_type - (tv ? 240 : 160) : c_type;
    gfx_text(&font_sm, lx + 44, ly + 9, T.text2, "Nom");
    if (show_date) { gfx_text(&font_sm, c_date, ly + 9, T.text2, tv ? "Emplacement d'origine" : "Modifi\xc3\xa9 le"); gfx_fill(c_date - 10, ly + 6, 1, 20, T.sep); }
    if (show_type) { gfx_text(&font_sm, c_type, ly + 9, T.text2, tv ? "Date de suppression" : "Type"); gfx_fill(c_type - 10, ly + 6, 1, 20, T.sep); }
    gfx_text(&font_sm, c_size, ly + 9, T.text2, "Taille");
    gfx_fill(c_size - 10, ly + 6, 1, 20, T.sep);
    int r = rows(w);
    for (int i = 0; i < r && f->top + i < f->n; i++) {
        int idx = f->top + i, e = f->items[idx];
        int ry = ly + 32 + i * ROW;
        if (idx == f->sel) gfx_round(lx + 4, ry, lw - 12, ROW - 2, 4, T.sel);
        else if (idx == f->hover) gfx_round(lx + 4, ry, lw - 12, ROW - 2, 4, T.hover);
        int dir = FE(e)->flags & 1;
        int faded = (e == clip_entry && clip_cut) || (FE(e)->flags & FS_F_HIDDEN);
        gfx_blit(icon(file_icon(e), 16), 16, 16, lx + 16, ry + 6, faded ? 110 : 255);
        gfx_text_ul(&font_ui, lx + 44, ry + 6, faded ? T.text3 : T.text, FE(e)->name, c_date - lx - 60);
        char s[160];
        if (tv) {
            char p[150]; fs_path(FE(e)->parent, p, sizeof p);
            strcpy(s, "Ce PC");
            if (FE(e)->parent != FS_ROOT) {
                int l = strlen(s);
                for (const char *q = p; *q && l < 150; q++) {
                    if (*q == '/') { s[l++] = ' '; s[l++] = 0xC2; s[l++] = 0xBB; s[l++] = ' '; }
                    else s[l++] = *q;
                }
                s[l] = 0;
            }
            if (show_date) gfx_text_ul(&font_ui, c_date, ry + 6, T.text2, s, c_type - c_date - 16);
            fs_fmt_deleted(e, s);
            if (show_type) gfx_text(&font_ui, c_type, ry + 6, T.text2, s);
        } else {
            fs_fmt_date(e, s);
            if (show_date) gfx_text(&font_ui, c_date, ry + 6, T.text2, s);
            if (show_type) gfx_text_ul(&font_ui, c_type, ry + 6, T.text2, file_type(e), c_size - c_type - 16);
        }
        if (FE(e)->flags & FS_F_VOLUME) {
            fmt_kb(vfs_total_kb(e), s);
            gfx_text(&font_ui, c_size, ry + 6, T.text2, s);
        } else if (!dir || tv) {
            u32 sz = fs_size_of(e);
            if (sz < 1024) sprintf(s, "%u o", sz); else fmt_kb((sz + 1023) / 1024, s);
            gfx_text(&font_ui, c_size, ry + 6, T.text2, s);
        }
    }
    if (!f->n) gfx_text(&font_ui, lx + 44, ly + 48, T.text3, f->search.len ? "Aucun \xc3\xa9l\xc3\xa9ment ne correspond \xc3\xa0 la recherche." :
                        tv ? "La corbeille est vide." : "Ce dossier est vide.");
    ui_scrollbar(lx + lw - 8, ly + 34, lh - 38, f->n, r, f->top);
    /* barre d'état */
    int sy = y + ch - STATUS_H;
    gfx_round_ex(x, sy, cw, STATUS_H, w->max ? 0 : 8, T.win, 12);
    char st[96];
    if (f->sel >= 0) sprintf(st, "%d \xc3\xa9l\xc3\xa9ment(s)    1 \xc3\xa9l\xc3\xa9ment s\xc3\xa9lectionn\xc3\xa9", f->n);
    else sprintf(st, "%d \xc3\xa9l\xc3\xa9ment(s)", f->n);
    gfx_text(&font_sm, x + 14, sy + 6, T.text2, st);
    {
        char a[24], b[24];
        fmt_kb(fs_vol_free_kb(f->dir), a); fmt_kb(fs_vol_total_kb(f->dir), b);
        sprintf(st, "%s%s libres sur %s", vfs_range(f->dir) && !vfs_writable(f->dir) ? "Lecture seule    " : "", a, b);
    }
    gfx_text(&font_sm, x + cw - 14 - text_w(&font_sm, st), sy + 6, T.text2, st);
}

/* ---------- souris ---------- */
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    struct files *f = w->data;
    int cw = CW(w);
    int hb = 0, hi = -1, hn = -1;
    int tv = f->dir == FS_TRASHV;
    set_cmds(tv);
    if (my < CMD_H) {
        for (int i = 0; i < NCMDS; i++) if (cmds[i].id && ui_hit(mx, my, cmd_x(i), 8, cmds[i].w, 32)) hb = cmds[i].id;
    } else if (my < CMD_H + ADDR_H) {
        int sw = MIN(220, cw / 4);
        if (ui_hit(mx, my, 8, CMD_H + 6, 32, 32)) hb = B_BACK;
        if (ui_hit(mx, my, 44, CMD_H + 6, 32, 32)) hb = B_UP;
        if (ui_hit(mx, my, cw - sw - 8, CMD_H + 6, sw, 32)) hb = B_SEARCH;
    } else if (my < CH(w) - STATUS_H) {
        int ly = CMD_H + ADDR_H;
        if (mx < NAV_W) {
            hn = (my - ly - 8) / 34;
            int nk = nav_shown(w);
            if (my >= ly + 8 + nk * 34 + 10 && my < ly + 8 + nk * 34 + 42) hn = nk;
            else if (hn >= nk) hn = -1;
        }
        else if (my >= ly + 32) {
            int r = (my - ly - 32) / ROW;
            if (r < rows(w) && f->top + r < f->n) hi = f->top + r;
        }
    }
    switch (ev) {
    case EV_WHEEL:
        f->top = CLAMP(f->top - arg, 0, MAX(0, f->n - rows(w)));
        return 1;
    case EV_DOWN:
        f->search_focus = hb == B_SEARCH;
        if (hb && hb != B_SEARCH) { do_cmd(w, hb); return 1; }
        if (hn >= 0) {
            int nav[24], nk = nav_shown(w);
            nav_list(nav, 24);
            if (hn < nk) go(f, nav[hn], 1); else go(f, FS_TRASHV, 1);
            return 1;
        }
        if (my >= CMD_H + ADDR_H && mx >= NAV_W) {
            f->sel = hi;
            if (hi >= 0 && arg == 2) open_item(w, hi);
            else if (hi >= 0 && !tv && !(FE(f->items[hi])->flags & FS_F_VOLUME)) dnd_begin(f->items[hi]);   /* glisser-déposer */
        }
        return 1;
    case EV_RDOWN:
        if (mx >= NAV_W && my >= CMD_H + ADDR_H) {
            ctx_win = w;
            f->sel = hi;
            int ro = vfs_range(f->dir) && !vfs_writable(f->dir);
            ctx_items[5].flags = bg_items[0].flags = clip_ok() && !ro ? 0 : MI_OFF;
            ctx_items[3].flags = ctx_items[7].flags = ctx_items[8].flags = ctx_items[10].flags = ro ? MI_OFF : 0;
            ctx_items[1].flags = hi >= 0 && !ro && name_has_ext(FE(f->items[hi])->name, "zip") ? 0 : MI_OFF;
            bg_items[2].flags = bg_items[3].flags = ro ? MI_OFF : 0;
            if (hi >= 0 && (FE(f->items[hi])->flags & FS_F_VOLUME)) {   /* disque local : pas d'« Éjecter » */
                int d = fatvols_disk(f->items[hi]), nv = 0;
                vol_items[nv++] = (struct menu_item){ "Ouvrir", 100, 0 };
                if (!bdisks[d].installed && d != 0) {          /* pas la clé de démarrage elle-même */
                    vol_items[nv++] = (struct menu_item){ "", 0, MI_SEP };
                    vol_items[nv++] = (struct menu_item){ "\xc3\x89jecter", B_EJECT, 0 };
                    if (disk_formattable(d)) vol_items[nv++] = (struct menu_item){ "Formater...", 101, 0 };
                }
                vol_items[nv++] = (struct menu_item){ "", 0, MI_SEP };
                vol_items[nv++] = (struct menu_item){ "Propri\xc3\xa9t\xc3\xa9s", 105, 0 };
                menu_open(mouse_x, mouse_y, vol_items, nv, ctx_cb, w);
            } else if (tv) {
                if (hi >= 0) menu_open(mouse_x, mouse_y, trash_items, 5, ctx_cb, w);
                else if (f->n) menu_open(mouse_x, mouse_y, trash_bg, 2, ctx_cb, w);
            } else if (hi >= 0) {
                ctx_items[11].label = pin_find_entry(f->items[hi]) >= 0 ? "D\xc3\xa9tacher de la barre des t\xc3\xa2""ches" : "\xc3\x89pingler \xc3\xa0 la barre des t\xc3\xa2""ches";
                menu_open(mouse_x, mouse_y, ctx_items, 14, ctx_cb, w);
            }
            else menu_open(mouse_x, mouse_y, bg_items, f->dir == FS_ROOT ? 7 : 9, ctx_cb, w);
        }
        return 1;
    case EV_LEAVE: hb = 0; hi = -1; hn = -1; break;
    }
    if (hb != f->hbtn || hi != f->hover || hn != f->nav_hover) { f->hbtn = hb; f->hover = hi; f->nav_hover = hn; return 1; }
    return 0;
}

static void key(struct window *w, struct key_event *k) {
    struct files *f = w->data;
    if (f->search_focus) {
        if (k->code == K_ESC) { f->search_focus = 0; ledit_set(&f->search, ""); refresh(f); win_invalidate(w); return; }
        if (k->code == K_ENTER || k->code == K_DOWN) { f->search_focus = 0; if (f->n) f->sel = 0; win_invalidate(w); return; }
        if (ledit_key(&f->search, k)) { f->sel = -1; f->top = 0; refresh(f); win_invalidate(w); }
        return;
    }
    int tv = f->dir == FS_TRASHV;
    if (k->code == K_DEL) {
        int e = f->sel >= 0 ? f->items[f->sel] : -1;
        if (e >= 0) { if (tv || (k->mods & MOD_SHIFT)) ask_purge(w, e); else to_trash(w, e); }
        return;
    }
    if (tv && (k->mods & MOD_CTRL)) return;
    if (k->mods & MOD_CTRL) {
        if (k->ch == 'c') do_cmd(w, B_COPY);
        else if (k->ch == 'x') do_cmd(w, B_CUT);
        else if (k->ch == 'v') do_cmd(w, B_PASTE);
        else if (k->ch == 'f') { f->search_focus = 1; win_invalidate(w); }
        else if (k->ch == 'n') files_open(f->dir);
        return;
    }
    switch (k->code) {
    case K_UP: if (f->n) f->sel = f->sel <= 0 ? 0 : f->sel - 1; break;
    case K_DOWN: if (f->n) f->sel = MIN(f->sel + 1, f->n - 1); break;
    case K_HOME: if (f->n) f->sel = 0; break;
    case K_END: if (f->n) f->sel = f->n - 1; break;
    case K_PGUP: if (f->n) f->sel = MAX(0, f->sel - rows(w)); break;
    case K_PGDN: if (f->n) f->sel = MIN(f->n - 1, f->sel + rows(w)); break;
    case K_ENTER:
        if (k->mods & MOD_ALT) { if (f->sel >= 0 && f->sel < f->n) fileprops_open(f->items[f->sel]); else if (f->dir != FS_ROOT && !tv) fileprops_open(f->dir); }
        else open_item(w, f->sel);
        return;
    case K_BACK: do_cmd(w, B_UP); return;
    case K_F2: if (!tv) do_cmd(w, B_RENAME); return;
    case K_F5: refresh(f); break;
    default:
        if (k->ch > 32) {                       /* saut à l'initiale */
            for (int i = 0; i < f->n; i++) {
                int j = (f->sel + 1 + i) % f->n;
                if (to_lower((u8)FE(f->items[j])->name[0]) == to_lower(k->ch)) { f->sel = j; break; }
            }
        } else return;
    }
    ensure_visible(w);
    win_invalidate(w);
}

static int close(struct window *w) { ((struct files *)w->data)->used = 0; return 1; }
/* glisser-déposer : dossier sous le pointeur (volet, dossier de la liste) ou dossier affiché */
static int drop(struct window *w, int mx, int my) {
    struct files *f = w->data;
    int ly = CMD_H + ADDR_H;
    if (my < ly || my >= CH(w) - STATUS_H) return -1;
    if (mx < NAV_W) {
        int hn = (my - ly - 8) / 34, nav[24], nk = nav_shown(w);
        nav_list(nav, 24);
        if (my >= ly + 8 + nk * 34 + 10 && my < ly + 8 + nk * 34 + 42) return -2;
        if (hn >= 1 && hn < nk) return nav[hn];
        return -1;
    }
    if (f->dir == FS_TRASHV) return -2;
    if (my >= ly + 32) {
        int r = (my - ly - 32) / ROW;
        if (r < rows(w) && f->top + r < f->n) { int e = f->items[f->top + r]; if (FE(e)->flags & (FS_F_DIR | FS_F_VOLUME)) return e; }
    }
    return f->dir == FS_ROOT ? -1 : f->dir;
}
static const struct winops ops = { draw, mouse, key, close, NULL, NULL, drop };

/* ---------- barre de menus ---------- */
enum { MF_NEWWIN = 300, MF_CLOSE, MF_FIND, MF_PC, MF_TRASH, MF_HELP, MF_UD = 320 };
static struct menu_item mf_file[] = {
    { "Nouvelle fen\xc3\xaatre\tCtrl+N", MF_NEWWIN, 0 }, { "Nouveau dossier", 201, 0 }, { "Nouveau document texte", 202, 0 },
    { "", 0, MI_SEP }, { "Ouvrir\tEntr\xc3\xa9""e", 100, 0 }, { "Ouvrir dans le Terminal", 203, 0 },
    { "", 0, MI_SEP }, { "Renommer\tF2", B_RENAME, 0 }, { "Supprimer\tSuppr", B_DELETE, 0 },
    { "Vider la corbeille", B_EMPTY, 0 }, { "Tout restaurer", B_RESTORE_ALL, 0 },
    { "", 0, MI_SEP }, { "Compresser en dossier ZIP", 103, 0 }, { "Extraire tout...", 102, 0 },
    { "", 0, MI_SEP }, { "Propri\xc3\xa9t\xc3\xa9s\tAlt+Entr\xc3\xa9""e", 105, 0 },
    { "", 0, MI_SEP }, { "Fermer\tAlt+F4", MF_CLOSE, 0 } };
static struct menu_item mf_edit[] = {
    { "Couper\tCtrl+X", B_CUT, 0 }, { "Copier\tCtrl+C", B_COPY, 0 }, { "Coller\tCtrl+V", B_PASTE, 0 },
    { "", 0, MI_SEP }, { "Rechercher\tCtrl+F", MF_FIND, 0 } };
enum { MF_HIDDEN = 330 };
static struct menu_item mf_view[] = { { "Actualiser\tF5", 204, 0 }, { "", 0, MI_SEP }, { "\xc3\x89l\xc3\xa9ments masqu\xc3\xa9s", MF_HIDDEN, 0 } };
static struct menu_item mf_go[] = {
    { "Pr\xc3\xa9""c\xc3\xa9""dent", B_BACK, 0 }, { "Dossier parent\tRetour arri\xc3\xa8re", B_UP, 0 }, { "", 0, MI_SEP },
    { "Ce PC", MF_PC, 0 }, { "Bureau", MF_UD + UD_DESK, 0 }, { "Documents", MF_UD + UD_DOCS, 0 }, { "Images", MF_UD + UD_PICS, 0 },
    { "Musique", MF_UD + UD_MUSIC, 0 }, { "Vid\xc3\xa9os", MF_UD + UD_VIDEOS, 0 }, { "T\xc3\xa9l\xc3\xa9""chargements", MF_UD + UD_DL, 0 },
    { "Corbeille", MF_TRASH, 0 } };
static struct menu_item mf_help[] = { { "Raccourcis clavier", MF_HELP, 0 } };
static const struct mbar_menu mf_bar[] = {
    { "Fichier", mf_file, 18 }, { "\xc3\x89""dition", mf_edit, 5 }, { "Affichage", mf_view, 3 }, { "Aller \xc3\xa0", mf_go, 11 }, { "Aide", mf_help, 1 } };
static void set_off(struct menu_item *it, int n, int id, int off) {
    for (int i = 0; i < n; i++) if (it[i].id == id) it[i].flags = (it[i].flags & ~MI_OFF) | (off ? MI_OFF : 0);
}
static void mf_prepare(void *ctx) {
    struct window *w = ctx; struct files *f = w->data;
    int tv = f->dir == FS_TRASHV, sel = f->sel >= 0, root = f->dir == FS_ROOT;
    int vol = sel && (FE(f->items[f->sel])->flags & FS_F_VOLUME);
    set_off(mf_file, 18, 201, tv || root); set_off(mf_file, 18, 202, tv || root); set_off(mf_file, 18, 203, tv);
    set_off(mf_file, 18, 100, !sel); set_off(mf_file, 18, B_RENAME, !sel || tv || vol); set_off(mf_file, 18, B_DELETE, !sel || vol);
    set_off(mf_file, 18, B_EMPTY, !tv || !f->n); set_off(mf_file, 18, B_RESTORE_ALL, !tv || !f->n);
    int ro = vfs_range(f->dir) && !vfs_writable(f->dir);
    set_off(mf_file, 18, 103, !sel || tv || vol || ro);
    set_off(mf_file, 18, 102, !sel || tv || ro || !name_has_ext(FE(f->items[f->sel])->name, "zip"));
    set_off(mf_file, 18, 105, !sel && (root || tv));
    set_off(mf_edit, 5, B_CUT, !sel || tv || vol); set_off(mf_edit, 5, B_COPY, !sel || tv || vol);
    set_off(mf_edit, 5, B_PASTE, !clip_ok() || tv || root); set_off(mf_edit, 5, MF_FIND, tv);
    mf_view[2].flags = fs_show_hidden ? MI_CHECK : 0;
    set_off(mf_go, 11, B_BACK, !f->nhist); set_off(mf_go, 11, B_UP, root);
}
static void mf_cb(int id, void *ctx) {
    struct window *w = ctx;
    if (!w->used) return;
    struct files *f = w->data;
    switch (id) {
    case MF_NEWWIN: files_open(f->dir == FS_TRASHV ? FS_ROOT : f->dir); return;
    case MF_CLOSE: win_close(w); return;
    case MF_FIND: f->search_focus = 1; win_invalidate(w); return;
    case MF_PC: go(f, FS_ROOT, 1); win_invalidate(w); return;
    case MF_UD + UD_DESK: case MF_UD + UD_DOCS: case MF_UD + UD_PICS: case MF_UD + UD_MUSIC: case MF_UD + UD_VIDEOS: case MF_UD + UD_DL:
        go(f, user_dir(id - MF_UD), 1); win_invalidate(w); return;
    case MF_TRASH: go(f, FS_TRASHV, 1); win_invalidate(w); return;
    case MF_HIDDEN: fs_show_hidden = !fs_show_hidden; files_refresh_all(); return;
    case MF_HELP:
        msgbox(w, "Explorateur", "Entr\xc3\xa9""e : ouvrir   \xe2\x80\xa2   Retour arri\xc3\xa8re : dossier parent   \xe2\x80\xa2   F2 : renommer\n"
               "Suppr : corbeille   \xe2\x80\xa2   Maj+Suppr : supprimer d\xc3\xa9""finitivement\n"
               "Ctrl+C, Ctrl+X, Ctrl+V : copier, couper, coller   \xe2\x80\xa2   Ctrl+F : rechercher   \xe2\x80\xa2   F5 : actualiser\n"
               "Alt+Entr\xc3\xa9""e : propri\xc3\xa9t\xc3\xa9s", MB_OK, NULL, NULL);
        return;
    }
    if (id == B_BACK || id == B_UP || (id >= B_NEW && id <= B_EJECT)) { do_cmd(w, id); win_invalidate(w); return; }
    if (id == 105 && f->sel < 0) id = 106;              /* rien de sélectionné : le dossier affiché */
    ctx_win = w; ctx_cb(id, NULL);
    win_invalidate(w);
}

void files_open(int dir) {
    struct files *f = NULL;
    for (int i = 0; i < NF; i++) if (!fls[i].used) { f = &fls[i]; break; }
    if (!f) { struct window *w = win_find_app(APP_FILES); if (w) { win_focus(w); go(w->data, dir, 1); } return; }
    memset(f, 0, sizeof *f);
    f->used = 1; f->sel = -1; f->hover = -1; f->nav_hover = -1;
    f->dir = dir;
    f->search.max = 40;
    f->win = win_create(APP_FILES, "Explorateur", IC_FILES, 900, 560 + MBAR_H, &ops, f);
    if (!f->win) { f->used = 0; return; }
    f->win->minw = 520; f->win->minh = 300 + MBAR_H;
    f->mb = (struct menubar){ mf_bar, 5, mf_cb, mf_prepare, f->win, -1, -1 };
    f->win->mbar = &f->mb;
    refresh(f);
}
