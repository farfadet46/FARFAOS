/* dialogs.c - boîtes de dialogue modales : message, saisie, Ouvrir / Enregistrer sous */
#include "ui.h"

/* découpe un texte en lignes d'au plus width pixels */
static int wrap(const struct font *f, const char *s, int width, char lines[][128], int max) {
    int n = 0;
    while (*s && n < max) {
        int len = 0, last_sp = -1, w = 0;
        while (s[len] && s[len] != '\n') {
            const char *p = s + len;
            int c = utf8_next(&p);
            int cw = f->g[c < 256 ? c : '?'].adv;
            if (w + cw > width && len) break;
            if (c == ' ') last_sp = len;
            w += cw;
            len = p - s;
            if (len >= 126) break;
        }
        int cut = len;
        if (s[len] && s[len] != '\n' && last_sp > 0) cut = last_sp;
        memcpy(lines[n], s, cut); lines[n][cut] = 0;
        n++;
        s += cut;
        while (*s == ' ') s++;
        if (*s == '\n') s++;
    }
    return n;
}

/* ---------- message ---------- */
struct mbox {
    char text[512];
    char lines[10][128];
    int nl, buttons, hover, press;
    void (*cb)(int, void *);
    void *ctx;
};
static struct mbox mboxes[4];

static const char *mb_labels(int b, int i) {
    static const char *l[4][3] = { { "OK" }, { "Oui", "Non" }, { "Oui", "Non", "Annuler" }, { "OK", "Annuler" } };
    return l[b][i];
}
static int mb_count(int b) { return b == MB_OK ? 1 : b == MB_YESNOCANCEL ? 3 : 2; }
static int mb_result(int b, int i) {
    if (b == MB_OK) return R_OK;
    if (b == MB_OKCANCEL) return i == 0 ? R_OK : R_CANCEL;
    return i == 0 ? R_YES : i == 1 ? R_NO : R_CANCEL;
}
static void mb_btn_rect(struct window *w, int i, int *x, int *y) {
    struct mbox *m = w->data;
    int n = mb_count(m->buttons), bw = 110;
    *x = CX(w) + CW(w) - 24 - (n - i) * (bw + 8) + 8;
    *y = CY(w) + CH(w) - 56;
}
static void mb_draw(struct window *w) {
    struct mbox *m = w->data;
    gfx_round_ex(CX(w), CY(w), CW(w), CH(w), 8, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF), 12);
    for (int i = 0; i < m->nl; i++) gfx_text(&font_ui, CX(w) + 24, CY(w) + 16 + i * 20, T.text, m->lines[i]);
    gfx_round_ex(CX(w), CY(w) + CH(w) - 80, CW(w), 80, 8, T.win, 12);
    gfx_fill(CX(w), CY(w) + CH(w) - 80, CW(w), 1, T.sep);
    for (int i = 0; i < mb_count(m->buttons); i++) {
        int x, y; mb_btn_rect(w, i, &x, &y);
        ui_button(x, y, 110, 32, mb_labels(m->buttons, i),
                  (i == 0 ? UI_ACCENT : 0) | (m->hover == i ? UI_HOVER : 0) | (m->press == i ? UI_PRESS : 0));
    }
}
static void mb_finish(struct window *w, int r) {
    struct mbox *m = w->data;
    void (*cb)(int, void *) = m->cb; void *ctx = m->ctx;
    m->cb = NULL;
    win_close(w);
    if (cb) cb(r, ctx);
}
static int mb_mouse(struct window *w, int ev, int x, int y, int arg) {
    struct mbox *m = w->data;
    int h = -1;
    for (int i = 0; i < mb_count(m->buttons); i++) {
        int bx, by; mb_btn_rect(w, i, &bx, &by);
        if (ui_hit(x + CX(w), y + CY(w), bx, by, 110, 32)) h = i;
    }
    if (ev == EV_DOWN) { m->press = h; return 1; }
    if (ev == EV_UP) { int p = m->press; m->press = -1; if (p >= 0 && p == h) mb_finish(w, mb_result(m->buttons, p)); return 1; }
    if (ev == EV_LEAVE) h = -1;
    if (h != m->hover) { m->hover = h; return 1; }
    return 0;
}
static void mb_key(struct window *w, struct key_event *k) {
    struct mbox *m = w->data;
    if (k->code == K_ENTER) mb_finish(w, mb_result(m->buttons, 0));
    else if (k->code == K_ESC) mb_finish(w, m->buttons == MB_OK ? R_OK : m->buttons == MB_YESNO ? R_NO : R_CANCEL);
}
static int mb_close(struct window *w) {
    struct mbox *m = w->data;
    m->nl = 0;                                  /* emplacement libre */
    if (m->cb) { void (*cb)(int, void *) = m->cb; m->cb = NULL; cb(m->buttons == MB_YESNO ? R_NO : R_CANCEL, m->ctx); }
    return 1;
}
static const struct winops mb_ops = { mb_draw, mb_mouse, mb_key, mb_close, NULL };

static struct window *make_modal(struct window *owner, const char *title, int ic, int w, int h, const struct winops *ops, void *data) {
    struct window *win = win_create(APP_DIALOG, title, ic, w, h, ops, data);
    if (!win) return NULL;
    win->modal = 1; win->owner = owner; win->resizable = 0;
    if (owner && owner->used) {                     /* centrée sur la fenêtre parente */
        win->x = CLAMP(owner->x + (owner->w - win->w) / 2, 0, scr_w - win->w);
        win->y = CLAMP(owner->y + (owner->h - win->h) / 2, 0, scr_h - TASKBAR_H - win->h);
    } else {
        win->x = (scr_w - win->w) / 2; win->y = (scr_h - TASKBAR_H - win->h) / 2;
    }
    win_focus(win);
    invalidate_all();
    return win;
}

void msgbox(struct window *owner, const char *title, const char *text, int buttons, void (*cb)(int, void *), void *ctx) {
    audio_ui_event(2);
    struct mbox *m = NULL;
    for (int i = 0; i < 4; i++) if (!mboxes[i].nl) { m = &mboxes[i]; break; }
    if (!m) m = &mboxes[3];
    memset(m, 0, sizeof *m);
    strlcpy(m->text, text, sizeof m->text);
    m->buttons = buttons; m->cb = cb; m->ctx = ctx; m->hover = m->press = -1;
    m->nl = wrap(&font_ui, m->text, 400, m->lines, 10);
    if (!m->nl) m->nl = 1;
    int h = TITLE_H + 32 + m->nl * 20 + 96;
    struct window *w = make_modal(owner, title, buttons == MB_OK ? IC_INFO : IC_INFO, 460, h, &mb_ops, m);
    if (!w) { m->nl = 0; if (cb) cb(R_CANCEL, ctx); }
}

/* ---------- saisie ---------- */
struct ibox {
    int used;
    char prompt[128];
    struct ledit e;
    int hover, press;
    void (*cb)(int, const char *, void *);
    void *ctx;
};
static struct ibox iboxes[2];

static void ib_draw(struct window *w) {
    struct ibox *b = w->data;
    gfx_round_ex(CX(w), CY(w), CW(w), CH(w), 8, T.dark ? HEX(0x2B2B2B) : HEX(0xFFFFFF), 12);
    gfx_text(&font_ui, CX(w) + 24, CY(w) + 18, T.text, b->prompt);
    ui_ledit(CX(w) + 24, CY(w) + 44, CW(w) - 48, 32, &b->e, 1);
    gfx_round_ex(CX(w), CY(w) + CH(w) - 80, CW(w), 80, 8, T.win, 12);
    gfx_fill(CX(w), CY(w) + CH(w) - 80, CW(w), 1, T.sep);
    int y = CY(w) + CH(w) - 56;
    ui_button(CX(w) + CW(w) - 252, y, 110, 32, "OK", UI_ACCENT | (b->hover == 0 ? UI_HOVER : 0) | (b->press == 0 ? UI_PRESS : 0));
    ui_button(CX(w) + CW(w) - 134, y, 110, 32, "Annuler", (b->hover == 1 ? UI_HOVER : 0) | (b->press == 1 ? UI_PRESS : 0));
}
static void ib_finish(struct window *w, int ok) {
    struct ibox *b = w->data;
    void (*cb)(int, const char *, void *) = b->cb; void *ctx = b->ctx;
    static char result[128];
    int secret = b->e.secret;
    strlcpy(result, b->e.buf, sizeof result);
    memset(b->e.buf, 0, sizeof b->e.buf);
    b->cb = NULL;
    win_close(w);
    if (cb) cb(ok, result, ctx);
    if (secret) memset(result, 0, sizeof result);   /* le mot de passe ne reste pas en mémoire */
}
static int ib_mouse(struct window *w, int ev, int x, int y, int arg) {
    struct ibox *b = w->data;
    int by = CH(w) - 56, h = -1;
    if (ui_hit(x, y, CW(w) - 252, by, 110, 32)) h = 0;
    if (ui_hit(x, y, CW(w) - 134, by, 110, 32)) h = 1;
    if (ev == EV_DOWN) { b->press = h; return 1; }
    if (ev == EV_UP) { int p = b->press; b->press = -1; if (p >= 0 && p == h) ib_finish(w, p == 0); return 1; }
    if (ev == EV_LEAVE) h = -1;
    if (h != b->hover) { b->hover = h; return 1; }
    return 0;
}
static void ib_key(struct window *w, struct key_event *k) {
    struct ibox *b = w->data;
    if (k->code == K_ENTER) { ib_finish(w, 1); return; }
    if (k->code == K_ESC) { ib_finish(w, 0); return; }
    if (ledit_key(&b->e, k)) win_invalidate(w);
}
static int ib_close(struct window *w) {
    struct ibox *b = w->data;
    if (b->cb) { void (*cb)(int, const char *, void *) = b->cb; b->cb = NULL; cb(0, "", b->ctx); }
    b->used = 0;
    return 1;
}
static const struct winops ib_ops = { ib_draw, ib_mouse, ib_key, ib_close, NULL };

static void inputbox_ex(struct window *owner, const char *title, const char *prompt, const char *init,
                        void (*cb)(int, const char *, void *), void *ctx, int secret, int max) {
    struct ibox *b = !iboxes[0].used ? &iboxes[0] : &iboxes[1];
    memset(b, 0, sizeof *b);
    b->used = 1;
    strlcpy(b->prompt, prompt, sizeof b->prompt);
    b->e.max = max ? max : secret ? 63 : FS_NAME - 1;
    b->e.secret = secret;
    ledit_set(&b->e, init ? init : "");
    if (!secret && !max) ledit_select_stem(&b->e);
    b->cb = cb; b->ctx = ctx; b->hover = b->press = -1;
    if (!make_modal(owner, title, IC_DOC, 440, TITLE_H + 180, &ib_ops, b)) { b->used = 0; if (cb) cb(0, "", ctx); }
}
void inputbox(struct window *owner, const char *title, const char *prompt, const char *init,
              void (*cb)(int, const char *, void *), void *ctx) { inputbox_ex(owner, title, prompt, init, cb, ctx, 0, 0); }
void inputbox_long(struct window *owner, const char *title, const char *prompt, const char *init,
                   void (*cb)(int, const char *, void *), void *ctx) { inputbox_ex(owner, title, prompt, init, cb, ctx, 0, 127); }

void inputbox_secret(struct window *owner, const char *title, const char *prompt,
                     void (*cb)(int, const char *, void *), void *ctx) {
    inputbox_ex(owner, title, prompt, "", cb, ctx, 1, 0);
}

/* ---------- Ouvrir / Enregistrer sous ---------- */
struct fdlg {
    int used, save, dir, sel, top, hover, press, hbtn;
    u16 items[FS_LISTMAX];
    int n;
    struct ledit name;
    void (*cb)(int, int, const char *, void *);
    void *ctx;
    struct window *win;
};
static struct fdlg fdlgs[1];
#define FD_ROW 30
#define FD_LIST_Y 52
#define FD_SIDE 184                       /* volet : Ce PC et dossiers personnels */

static void fd_refresh(struct fdlg *d) {
    d->n = fs_list(d->dir, d->items, FS_LISTMAX);
    d->sel = -1; d->top = 0;
}
static int fd_rows(struct window *w) { return (CH(w) - FD_LIST_Y - 128) / FD_ROW; }

static void fd_draw(struct window *w) {
    struct fdlg *d = w->data;
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w);
    gfx_round_ex(x, y, cw, ch, 8, T.win, 12);
    /* barre d'adresse */
    ui_button(x + 12, y + 8, 36, 32, "", d->hbtn == 10 ? UI_HOVER : 0);
    ui_glyph_chevron(x + 30, y + 24, 3, d->dir == FS_ROOT ? T.text3 : T.text);
    gfx_round(x + 56, y + 8, cw - 68, 32, 4, T.field);
    gfx_round_border(x + 56, y + 8, cw - 68, 32, 4, T.field_border);
    char path[160] = "Ce PC";
    char p2[150]; fs_path(d->dir, p2, sizeof p2);
    if (d->dir != FS_ROOT) {
        int l = strlen(path);
        for (const char *p = p2; *p && l < 150; p++) {
            if (*p == '/') { if (l < 146) { path[l++] = ' '; path[l++] = 0xC2; path[l++] = 0xBB; path[l++] = ' '; } }
            else path[l++] = *p;
        }
        path[l] = 0;
    }
    gfx_blit(icon(d->dir == FS_ROOT ? IC_FILES : file_icon(d->dir), 16), 16, 16, x + 66, y + 16, 255);
    for (int i = 0; i <= NUD; i++) {             /* volet */
        int py = y + FD_LIST_Y + i * 34, pe = i ? user_dir(i - 1) : FS_ROOT;
        if (py + 32 > y + FD_LIST_Y + fd_rows(w) * FD_ROW + 32) break;
        int act = d->dir == pe;
        if (act || d->hbtn == 20 + i) gfx_round(x + 8, py, FD_SIDE - 12, 32, 4, act ? T.sel : T.hover);
        gfx_blit(icon(i ? IC_F_DESK + i - 1 : IC_FILES, 16), 16, 16, x + 18, py + 8, 255);
        if (i) gfx_text_ul(&font_ui, x + 42, py + 8, T.text, FE(pe)->name, FD_SIDE - 52);
        else gfx_text(&font_ui, x + 42, py + 8, T.text, "Ce PC");
    }
    gfx_text_ul(&font_ui, x + 90, y + 16, T.text, path, cw - 110);
    /* liste */
    int lx = x + 12 + FD_SIDE, ly = y + FD_LIST_Y, lw = cw - 24 - FD_SIDE, rows = fd_rows(w);
    gfx_round(lx, ly, lw, rows * FD_ROW + 32, 4, T.dark ? HEX(0x1C1C1C) : HEX(0xFFFFFF));
    gfx_round_border(lx, ly, lw, rows * FD_ROW + 32, 4, T.card_border);
    gfx_text(&font_sm, lx + 44, ly + 9, T.text2, "Nom");
    gfx_text(&font_sm, lx + lw - 260, ly + 9, T.text2, "Modifi\xc3\xa9 le");
    gfx_text(&font_sm, lx + lw - 100, ly + 9, T.text2, "Taille");
    gfx_fill(lx + 8, ly + 30, lw - 16, 1, T.sep);
    for (int r = 0; r < rows && d->top + r < d->n; r++) {
        int i = d->top + r, e = d->items[i];
        int ry = ly + 32 + r * FD_ROW;
        if (i == d->sel) gfx_round(lx + 4, ry, lw - 8, FD_ROW - 2, 4, T.sel);
        else if (i == d->hover) gfx_round(lx + 4, ry, lw - 8, FD_ROW - 2, 4, T.hover);
        int dir = FE(e)->flags & 1;
        gfx_blit(icon(file_icon(e), 16), 16, 16, lx + 16, ry + 6, 255);
        gfx_text_ul(&font_ui, lx + 44, ry + 6, T.text, FE(e)->name, lw - 330);
        char s[32]; fs_fmt_date(e, s);
        gfx_text(&font_ui, lx + lw - 260, ry + 6, T.text2, s);
        if (!dir) {
            u32 sz = FE(e)->size;
            if (sz < 1024) sprintf(s, "%u o", sz); else sprintf(s, "%u Ko", (sz + 1023) / 1024);
            gfx_text(&font_ui, lx + lw - 100, ry + 6, T.text2, s);
        }
    }
    if (!d->n) gfx_text(&font_ui, lx + 44, ly + 44, T.text3, "Ce dossier est vide.");
    ui_scrollbar(lx + lw - 8, ly + 34, rows * FD_ROW - 4, d->n, rows, d->top);
    /* nom et boutons */
    int by = y + ch - 76;
    gfx_text(&font_ui, x + 16, by + 8, T.text, "Nom du fichier :");
    ui_ledit(x + 130, by, cw - 142, 32, &d->name, 1);
    int bx = x + cw - 244;
    if (d->save) ui_button(x + 12, by + 40, 150, 32, "Nouveau dossier", d->hbtn == 3 ? UI_HOVER : 0);
    ui_button(bx, by + 40, 110, 32, d->save ? "Enregistrer" : "Ouvrir", UI_ACCENT | (d->hbtn == 1 ? UI_HOVER : 0));
    ui_button(bx + 118, by + 40, 110, 32, "Annuler", d->hbtn == 2 ? UI_HOVER : 0);
}

static void fd_finish(struct window *w, int ok, int dir, const char *name) {
    struct fdlg *d = w->data;
    void (*cb)(int, int, const char *, void *) = d->cb; void *ctx = d->ctx;
    static char nm[FS_NAME];
    strlcpy(nm, name, FS_NAME);
    d->cb = NULL;
    win_close(w);
    if (cb) cb(ok, dir, nm, ctx);
}
static void fd_replace_cb(int r, void *ctx) {
    struct fdlg *d = ctx;
    if (r == R_YES && d->win && d->win->used) fd_finish(d->win, 1, d->dir, d->name.buf);
}
static void fd_select(struct window *w, int i) {
    struct fdlg *d = w->data;
    d->sel = i;
    if (i >= 0 && !(FE(d->items[i])->flags & 1)) ledit_set(&d->name, FE(d->items[i])->name);
    int rows = fd_rows(w);
    if (i >= 0 && i < d->top) d->top = i;
    if (i >= d->top + rows) d->top = i - rows + 1;
}
static void fd_enter(struct fdlg *d, int e) {
    d->dir = e; fd_refresh(d);
    if (!d->save) ledit_set(&d->name, "");
}
static void fd_confirm(struct window *w) {
    struct fdlg *d = w->data;
    if (!d->name.len) {
        if (d->sel >= 0 && (FE(d->items[d->sel])->flags & 1)) { fd_enter(d, d->items[d->sel]); win_invalidate(w); }
        return;
    }
    int e = fs_find(d->dir, d->name.buf);
    if (e >= 0 && (FE(e)->flags & 1)) { fd_enter(d, e); ledit_set(&d->name, ""); win_invalidate(w); return; }
    if (!d->save) {
        if (e < 0) { msgbox(w, "Ouvrir", "Ce fichier est introuvable.", MB_OK, NULL, NULL); return; }
        fd_finish(w, 1, d->dir, d->name.buf);
        return;
    }
    if (!fs_valid_name(d->name.buf)) { msgbox(w, "Enregistrer sous", fs_errmsg(E_NAME), MB_OK, NULL, NULL); return; }
    if (e >= 0) {
        static char q[160];
        sprintf(q, "\xc2\xab %s \xc2\xbb existe d\xc3\xa9j\xc3\xa0. Voulez-vous le remplacer ?", d->name.buf);
        msgbox(w, "Confirmer l'enregistrement", q, MB_YESNO, fd_replace_cb, d);
        return;
    }
    fd_finish(w, 1, d->dir, d->name.buf);
}
static void fd_newdir_cb(int ok, const char *text, void *ctx) {
    struct fdlg *d = ctx;
    if (!ok || !d->win || !d->win->used) return;
    int e = fs_mkdir(d->dir, text);
    if (e < 0) { msgbox(d->win, "Nouveau dossier", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    fd_refresh(d);
    for (int i = 0; i < d->n; i++) if (d->items[i] == e) fd_select(d->win, i);
    files_refresh_all();
    win_invalidate(d->win);
}
static int fd_mouse(struct window *w, int ev, int x, int y, int arg) {
    struct fdlg *d = w->data;
    int cw = CW(w), ch = CH(w), rows = fd_rows(w);
    int by = ch - 76, bx = cw - 244;
    int hb = -1, hi = -1;
    if (ui_hit(x, y, 12, 8, 36, 32)) hb = 10;
    if (ui_hit(x, y, bx, by + 40, 110, 32)) hb = 1;
    if (ui_hit(x, y, bx + 118, by + 40, 110, 32)) hb = 2;
    if (d->save && ui_hit(x, y, 12, by + 40, 150, 32)) hb = 3;
    if (x >= 8 && x < FD_SIDE - 4 && y >= FD_LIST_Y) {
        int i = (y - FD_LIST_Y) / 34;
        if (i <= NUD && (y - FD_LIST_Y) % 34 < 32 && FD_LIST_Y + i * 34 + 32 <= FD_LIST_Y + rows * FD_ROW + 32) hb = 20 + i;
    }
    if (ui_hit(x, y, 12 + FD_SIDE, FD_LIST_Y + 32, cw - 24 - FD_SIDE, rows * FD_ROW)) {
        int r = (y - FD_LIST_Y - 32) / FD_ROW;
        if (d->top + r < d->n) hi = d->top + r;
    }
    if (ev == EV_WHEEL) { d->top = CLAMP(d->top - arg, 0, MAX(0, d->n - rows)); return 1; }
    if (ev == EV_DOWN) {
        if (hb == 10) { if (d->dir != FS_ROOT) { int from = d->dir; fd_enter(d, FE(d->dir)->parent);
                            for (int i = 0; i < d->n; i++) if (d->items[i] == from) fd_select(w, i); } return 1; }
        if (hb == 1) { fd_confirm(w); return 1; }
        if (hb == 2) { fd_finish(w, 0, d->dir, ""); return 0; }
        if (hb >= 20) { fd_enter(d, hb == 20 ? FS_ROOT : user_dir(hb - 21)); return 1; }
        if (hb == 3) { inputbox(w, "Nouveau dossier", "Nom du dossier :", "Nouveau dossier", fd_newdir_cb, d); return 1; }
        if (hi >= 0) {
            fd_select(w, hi);
            if (arg == 2) {
                int e = d->items[hi];
                if (FE(e)->flags & 1) fd_enter(d, e);
                else { ledit_set(&d->name, FE(e)->name); fd_confirm(w); }
            }
            return 1;
        }
        return 0;
    }
    if (ev == EV_LEAVE) { hb = -1; hi = -1; }
    if (hb != d->hbtn || hi != d->hover) { d->hbtn = hb; d->hover = hi; return 1; }
    return 0;
}
static void fd_key(struct window *w, struct key_event *k) {
    struct fdlg *d = w->data;
    switch (k->code) {
    case K_ESC: fd_finish(w, 0, d->dir, ""); return;
    case K_ENTER: fd_confirm(w); return;
    case K_UP: if (d->n) fd_select(w, d->sel <= 0 ? 0 : d->sel - 1); win_invalidate(w); return;
    case K_DOWN: if (d->n) fd_select(w, MIN(d->sel + 1, d->n - 1)); win_invalidate(w); return;
    case K_BACK:
        if (!d->name.len && d->dir != FS_ROOT) { fd_enter(d, FE(d->dir)->parent); win_invalidate(w); return; }
    }
    if (ledit_key(&d->name, k)) win_invalidate(w);
}
static int fd_close(struct window *w) {
    struct fdlg *d = w->data;
    if (d->cb) { void (*cb)(int, int, const char *, void *) = d->cb; d->cb = NULL; cb(0, d->dir, "", d->ctx); }
    d->used = 0;
    return 1;
}
static const struct winops fd_ops = { fd_draw, fd_mouse, fd_key, fd_close, NULL };

void filedlg(struct window *owner, int save, int dir, const char *name,
             void (*cb)(int, int, const char *, void *), void *ctx) {
    struct fdlg *d = &fdlgs[0];
    if (d->used && d->win && d->win->used) { win_focus(d->win); return; }
    memset(d, 0, sizeof *d);
    d->used = 1; d->save = save; d->cb = cb; d->ctx = ctx;
    d->dir = (dir == FS_ROOT || fs_is_dir(dir)) ? dir : FS_ROOT;
    d->hover = d->hbtn = -1;
    d->name.max = FS_NAME - 1;
    ledit_set(&d->name, name ? name : "");
    if (save) ledit_select_stem(&d->name);
    fd_refresh(d);
    d->win = make_modal(owner, save ? "Enregistrer sous" : "Ouvrir", IC_FILES, MIN(820, scr_w - 40),
                        MIN(500, scr_h - TASKBAR_H - 30), &fd_ops, d);
    if (!d->win) { d->used = 0; if (cb) cb(0, dir, "", ctx); }
}

