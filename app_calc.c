/* app_calc.c - Calculatrice (style standard), calcul en double précision sur le FPU x87 */
#include "ui.h"

static double rint_(double x) { double r; __asm__("frndint" : "=t"(r) : "0"(x)); return r; }
static double floor_(double x) { double r = rint_(x); return r > x ? r - 1 : r; }
static double sqrt_(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
static int bad(double x) { return x != x || x > 1e300 || x < -1e300; }

/* formatage d'un nombre : 16 chiffres significatifs, virgule, groupes de 3 chiffres */
static void fmt_num(double v, char *out) {
    if (v == 0) { strcpy(out, "0"); return; }
    char *o = out;
    if (v < 0) { *o++ = '-'; v = -v; }
    int e = 0;
    double a = v;
    while (a >= 10) { a /= 10; e++; }
    while (a < 1) { a *= 10; e--; }
    double p = 1;                                   /* recalcule a = v / 10^e plus précisément */
    for (int i = 0; i < (e < 0 ? -e : e) && i < 22; i++) p *= 10;
    if (e >= -22 && e <= 22) a = e >= 0 ? v / p : v * p;
    double m = rint_(a * 1e15);
    if (m >= 1e16) { m = rint_(m / 10); e++; }
    if (m < 1e15) { m *= 10; e--; }
    char d[17];
    for (int i = 15; i >= 0; i--) { double q = floor_(m / 10); d[i] = '0' + (int)(m - q * 10); m = q; }
    int nd = 16;
    while (nd > 1 && d[nd - 1] == '0') nd--;
    if (e >= 16 || e < -7) {                        /* notation scientifique */
        *o++ = d[0];
        if (nd > 1) { *o++ = ','; for (int i = 1; i < nd; i++) *o++ = d[i]; }
        sprintf(o, "e%c%d", e < 0 ? '-' : '+', e < 0 ? -e : e);
        return;
    }
    if (e < 0) {
        *o++ = '0'; *o++ = ',';
        for (int i = 0; i < -e - 1; i++) *o++ = '0';
        for (int i = 0; i < nd; i++) *o++ = d[i];
    } else {
        for (int i = 0; i <= e; i++) {
            *o++ = i < nd ? d[i] : '0';
            if (i < e && (e - i) % 3 == 0) *o++ = ' ';
        }
        if (nd > e + 1) { *o++ = ','; for (int i = e + 1; i < nd; i++) *o++ = d[i]; }
    }
    *o = 0;
}

/* ---------- état ---------- */
#define NHIST 20
struct calc {
    struct window *win;
    char entry[40];             /* saisie en cours (chiffres et virgule) */
    int entering;
    double val, acc, last_b;
    int op, last_op, has_b;     /* '+', '-', '*', '/' ; has_b : 2e opérande fournie */
    char expr[96];
    char err[64];
    char hist_e[NHIST][96], hist_r[NHIST][40];
    double hist_v[NHIST];
    int nh;
    int hover, press;
};
static struct calc C;

static double entry_val(void) {
    double v = 0, f = 0;
    int neg = 0;
    for (const char *p = C.entry; *p; p++) {
        if (*p == '-') neg = 1;
        else if (*p == ',') f = 1;
        else if (*p >= '0' && *p <= '9') {
            if (f) { f /= 10; v += (*p - '0') * f; }
            else v = v * 10 + (*p - '0');
        }
    }
    if (f && f < 1) { /* corrige l'arrondi des décimales : relit en entier puis divise */
        double iv = 0, sc = 1; int fr = 0;
        for (const char *p = C.entry; *p; p++) {
            if (*p == ',') fr = 1;
            else if (*p >= '0' && *p <= '9') { iv = iv * 10 + (*p - '0'); if (fr) sc *= 10; }
        }
        v = iv / sc;
    }
    return neg ? -v : v;
}
static double cur(void) { return C.entering ? entry_val() : C.val; }
static const char *op_str(int op) {
    return op == '+' ? "+" : op == '-' ? "-" : op == '*' ? "\xc3\x97" : "\xc3\xb7";
}
static void set_err(const char *m) { strcpy(C.err, m); C.op = 0; C.last_op = 0; C.entering = 0; C.expr[0] = 0; }
static int apply(double a, int op, double b, double *r) {
    switch (op) {
    case '+': *r = a + b; break;
    case '-': *r = a - b; break;
    case '*': *r = a * b; break;
    case '/': if (b == 0) { set_err(a == 0 ? "R\xc3\xa9sultat ind\xc3\xa9termin\xc3\xa9" : "Impossible de diviser par z\xc3\xa9ro"); return 0; } *r = a / b; break;
    default: *r = b;
    }
    if (bad(*r)) { set_err("D\xc3\xa9passement de capacit\xc3\xa9"); return 0; }
    return 1;
}
static void add_hist(const char *e, double r) {
    if (C.nh < NHIST) C.nh++;
    for (int i = C.nh - 1; i > 0; i--) { strcpy(C.hist_e[i], C.hist_e[i - 1]); strcpy(C.hist_r[i], C.hist_r[i - 1]); C.hist_v[i] = C.hist_v[i - 1]; }
    C.hist_v[0] = r;
    strlcpy(C.hist_e[0], e, 96);
    fmt_num(r, C.hist_r[0]);
}

static void do_digit(int c) {
    if (C.err[0]) { C.err[0] = 0; C.acc = 0; }
    if (!C.entering) { strcpy(C.entry, "0"); C.entering = 1; if (!C.op) { C.expr[0] = 0; C.last_op = 0; } }
    C.has_b = 1;
    int nd = 0, comma = 0;
    for (char *p = C.entry; *p; p++) { if (*p >= '0' && *p <= '9') nd++; if (*p == ',') comma = 1; }
    int l = strlen(C.entry);
    if (c == ',') { if (!comma) { C.entry[l] = ','; C.entry[l + 1] = 0; } return; }
    if (nd >= 16) return;
    if (!strcmp(C.entry, "0")) l = 0;
    else if (!strcmp(C.entry, "-0")) l = 1;
    C.entry[l] = c; C.entry[l + 1] = 0;
}
static void do_op(int op) {
    if (C.err[0]) return;
    double b = cur();
    if (C.op && C.has_b) {
        double r;
        if (!apply(C.acc, C.op, b, &r)) return;
        C.acc = r;
    } else if (!C.op) C.acc = b;
    C.op = op; C.has_b = 0; C.entering = 0; C.val = C.acc;
    char s[40]; fmt_num(C.acc, s);
    sprintf(C.expr, "%s %s", s, op_str(op));
}
static void do_equals(void) {
    if (C.err[0]) { C.err[0] = 0; C.val = 0; C.entering = 0; return; }
    double a, b, r;
    int op;
    if (C.op) { a = C.acc; op = C.op; b = C.has_b ? cur() : C.acc; }
    else if (C.last_op) { a = cur(); op = C.last_op; b = C.last_b; }
    else { char s[40]; fmt_num(cur(), s); sprintf(C.expr, "%s =", s); C.val = cur(); C.entering = 0; return; }
    if (!apply(a, op, b, &r)) return;
    char sa[40], sb[40]; fmt_num(a, sa); fmt_num(b, sb);
    sprintf(C.expr, "%s %s %s =", sa, op_str(op), sb);
    add_hist(C.expr, r);
    C.last_op = op; C.last_b = b; C.op = 0;
    C.val = r; C.acc = r; C.entering = 0;
}
static void do_unary(int k) {
    if (C.err[0]) return;
    double v = cur(), r = v;
    char s[40]; fmt_num(v, s);
    char ex[64];
    switch (k) {
    case 'r': if (v == 0) { set_err("Impossible de diviser par z\xc3\xa9ro"); return; } r = 1 / v; sprintf(ex, "1/(%s)", s); break;
    case 's': r = v * v; sprintf(ex, "sqr(%s)", s); break;
    case 'q': if (v < 0) { set_err("Entr\xc3\xa9""e non valide"); return; } r = sqrt_(v); sprintf(ex, "sqrt(%s)", s); break;
    case '%': r = (C.op == '+' || C.op == '-') ? C.acc * v / 100 : v / 100; ex[0] = 0; break;
    case 'n':
        if (C.entering) {
            if (C.entry[0] == '-') memmove(C.entry, C.entry + 1, strlen(C.entry));
            else if (strcmp(C.entry, "0")) { memmove(C.entry + 1, C.entry, strlen(C.entry) + 1); C.entry[0] = '-'; }
            return;
        }
        r = -v; ex[0] = 0; break;
    }
    if (bad(r)) { set_err("D\xc3\xa9passement de capacit\xc3\xa9"); return; }
    if (ex[0]) {
        if (C.op) { char a[40]; fmt_num(C.acc, a); sprintf(C.expr, "%s %s %s", a, op_str(C.op), ex); }
        else strcpy(C.expr, ex);
    }
    C.val = r; C.entering = 0; C.has_b = 1;
    if (!C.op) C.last_op = 0;
}

/* ---------- boutons ---------- */
struct cbtn { const char *lbl; int kind; int arg; };
enum { B_DIG, B_OP, B_EQ, B_UN, B_CE, B_C, B_BS };
static const struct cbtn btns[24] = {
    { "%", B_UN, '%' }, { "CE", B_CE, 0 }, { "C", B_C, 0 }, { "", B_BS, 0 },
    { "1/x", B_UN, 'r' }, { "x\xc2\xb2", B_UN, 's' }, { "", B_UN, 'q' }, { "\xc3\xb7", B_OP, '/' },
    { "7", B_DIG, '7' }, { "8", B_DIG, '8' }, { "9", B_DIG, '9' }, { "\xc3\x97", B_OP, '*' },
    { "4", B_DIG, '4' }, { "5", B_DIG, '5' }, { "6", B_DIG, '6' }, { "-", B_OP, '-' },
    { "1", B_DIG, '1' }, { "2", B_DIG, '2' }, { "3", B_DIG, '3' }, { "+", B_OP, '+' },
    { "\xc2\xb1", B_UN, 'n' }, { "0", B_DIG, '0' }, { ",", B_DIG, ',' }, { "=", B_EQ, 0 } };

static void press(int i) {
    const struct cbtn *b = &btns[i];
    switch (b->kind) {
    case B_DIG: do_digit(b->arg); break;
    case B_OP: do_op(b->arg); break;
    case B_EQ: do_equals(); break;
    case B_UN: do_unary(b->arg); break;
    case B_CE: if (C.err[0]) { C.err[0] = 0; C.acc = 0; } strcpy(C.entry, "0"); C.entering = 1; break;
    case B_C:
        C.entering = 0; C.val = C.acc = C.last_b = 0; C.op = C.last_op = C.has_b = 0;
        C.expr[0] = C.err[0] = 0; strcpy(C.entry, "0"); break;
    case B_BS:
        if (C.err[0]) { C.err[0] = 0; C.val = 0; break; }
        if (C.entering) {
            int l = strlen(C.entry);
            if (l > 0) C.entry[--l] = 0;
            if (!l || !strcmp(C.entry, "-")) strcpy(C.entry, "0");
        } else if (!C.op) C.expr[0] = 0;
        break;
    }
}

/* ---------- géométrie ---------- */
#define HIST_W 260
static int has_hist(struct window *w) { return CW(w) >= 560; }
static int pad_w(struct window *w) { return has_hist(w) ? CW(w) - HIST_W : CW(w); }
static int calc_disp_h(struct window *w) { return MAX(130, (CH(w)) * 30 / 100); }
static void btn_rect(struct window *w, int i, int *x, int *y, int *bw, int *bh) {
    int gx = 4, gy = calc_disp_h(w), gw = pad_w(w) - 8, gh = CH(w) - gy - 4;
    int c = i % 4, r = i / 4;
    *bw = (gw - 3 * 2) / 4; *bh = (gh - 5 * 2) / 6;
    *x = gx + c * (*bw + 2); *y = gy + r * (*bh + 2);
}

static void glyph_bs(int cx, int cy, color c) {
    gfx_line(cx - 10, cy, cx - 4, cy - 6, 1.2f, c); gfx_line(cx - 10, cy, cx - 4, cy + 6, 1.2f, c);
    gfx_line(cx - 4, cy - 6, cx + 10, cy - 6, 1.2f, c); gfx_line(cx - 4, cy + 6, cx + 10, cy + 6, 1.2f, c);
    gfx_line(cx + 10, cy - 6, cx + 10, cy + 6, 1.2f, c);
    gfx_line(cx - 1, cy - 3, cx + 5, cy + 3, 1.2f, c); gfx_line(cx - 1, cy + 3, cx + 5, cy - 3, 1.2f, c);
}
static void glyph_sqrt(int cx, int cy, color c) {
    gfx_line(cx - 13, cy + 1, cx - 10, cy - 1, 1.1f, c);
    gfx_line(cx - 10, cy - 1, cx - 6, cy + 7, 1.1f, c);
    gfx_line(cx - 6, cy + 7, cx - 2, cy - 8, 1.1f, c);
    gfx_line(cx - 2, cy - 8, cx + 12, cy - 8, 1.1f, c);
    gfx_text(&font_ui, cx + 1, cy - 7, c, "x");
}

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.side, 12);
    int pw = pad_w(w);
    /* affichage */
    gfx_text(&font_title, x + 16, y + 10, T.text, "Standard");
    if (C.expr[0]) gfx_text_ul(&font_ui, x + pw - 16 - MIN(text_w(&font_ui, C.expr), pw - 32), y + 48, T.text2, C.expr, pw - 32);
    char s[48];
    const struct font *f = &font_huge;
    if (C.err[0]) {
        int tw = text_w(&font_title, C.err);
        gfx_text(&font_title, x + pw - 16 - tw, y + calc_disp_h(w) - 44, T.text, C.err);
    } else {
        if (C.entering) {                           /* saisie avec groupes de chiffres */
            const char *e = C.entry; char *o = s;
            if (*e == '-') *o++ = *e++;
            int ni = 0; for (const char *p = e; *p && *p != ','; p++) ni++;
            for (int i = 0; *e; e++, i++) {
                *o++ = *e;
                if (i < ni - 1 && (ni - 1 - i) % 3 == 0) *o++ = ' ';
            }
            *o = 0;
        } else fmt_num(C.val, s);
        int tw = text_w(f, s);
        if (tw > pw - 32) { f = &font_title; tw = text_w(f, s); }
        gfx_text(f, x + pw - 16 - tw, y + calc_disp_h(w) - f->height - 18, T.text, s);
    }
    /* touches */
    for (int i = 0; i < 24; i++) {
        int bx, by, bw, bh;
        btn_rect(w, i, &bx, &by, &bw, &bh);
        bx += x; by += y;
        const struct cbtn *b = &btns[i];
        color bg, fg = T.text;
        int num = b->kind == B_DIG || b->arg == 'n';
        if (b->kind == B_EQ) {
            bg = C.press == i ? T.accent_press : C.hover == i ? T.accent_hover : T.accent;
            fg = T.on_accent;
        } else if (num) bg = C.press == i ? T.ctl_press : C.hover == i ? T.ctl_hover : (T.dark ? HEX(0x3B3B3B) : HEX(0xFFFFFF));
        else bg = C.press == i ? T.ctl_press : C.hover == i ? T.ctl_hover : (T.dark ? HEX(0x323232) : HEX(0xF9F9F9));
        gfx_round(bx, by, bw, bh, 5, bg);
        if (b->kind != B_EQ) gfx_round_border(bx, by, bw, bh, 5, T.ctl_border);
        int cx = bx + bw / 2, cy = by + bh / 2;
        if (b->kind == B_BS) glyph_bs(cx, cy, fg);
        else if (b->arg == 'q' && b->kind == B_UN) glyph_sqrt(cx, cy, fg);
        else {
            const struct font *bf = num && b->arg != 'n' ? &font_big : &font_big;
            if (b->kind == B_UN && b->arg != 'n') bf = &font_ui;
            if (b->kind == B_CE || b->kind == B_C) bf = &font_ui;
            gfx_text(bf, cx - text_w(bf, b->lbl) / 2, cy - bf->height / 2 - 1, fg, b->lbl);
        }
    }
    /* historique */
    if (has_hist(w)) {
        int hx = x + pw, hw = HIST_W;
        gfx_text(&font_uib, hx + 12, y + 14, T.text, "Historique");
        if (!C.nh) gfx_text(&font_ui, hx + 12, y + 46, T.text2, "Aucun historique pour l'instant");
        int yy = y + 44;
        for (int i = 0; i < C.nh && yy + 52 < y + H - 40; i++) {
            if (C.hover == 100 + i) gfx_round(hx + 4, yy - 4, hw - 12, 54, 5, T.hover);
            gfx_text_ul(&font_ui, hx + hw - 16 - MIN(text_w(&font_ui, C.hist_e[i]), hw - 28), yy, T.text2, C.hist_e[i], hw - 28);
            gfx_text(&font_title, hx + hw - 16 - text_w(&font_title, C.hist_r[i]), yy + 20, T.text, C.hist_r[i]);
            yy += 58;
        }
        if (C.nh) {
            if (C.hover == 99) gfx_round(hx + hw - 44, y + H - 40, 32, 32, 5, T.hover);
            /* corbeille */
            int cx = hx + hw - 28, cy = y + H - 24;
            gfx_round_border(cx - 6, cy - 5, 12, 13, 2, T.text);
            gfx_fill(cx - 8, cy - 7, 16, 1, T.text);
            gfx_fill(cx - 3, cy - 9, 6, 2, T.text);
        }
    }
}

static int btn_at(struct window *w, int mx, int my) {
    for (int i = 0; i < 24; i++) {
        int bx, by, bw, bh;
        btn_rect(w, i, &bx, &by, &bw, &bh);
        if (ui_hit(mx, my, bx, by, bw, bh)) return i;
    }
    if (has_hist(w)) {
        int hx = pad_w(w);
        if (C.nh && ui_hit(mx, my, hx + HIST_W - 44, CH(w) - 40, 32, 32)) return 99;
        int yy = 44;
        for (int i = 0; i < C.nh && yy + 52 < CH(w) - 40; i++, yy += 58)
            if (ui_hit(mx, my, hx + 4, yy - 4, HIST_W - 12, 54)) return 100 + i;
    }
    return -1;
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int h = btn_at(w, mx, my);
    if (ev == EV_LEAVE) h = -1;
    if (ev == EV_DOWN && h >= 0) {
        if (h == 99) { C.nh = 0; return 1; }
        if (h >= 100) {                             /* rappelle un résultat */
            C.val = C.hist_v[h - 100]; C.entering = 0; C.has_b = 1;
            C.err[0] = 0;
            return 1;
        }
        C.press = h; press(h);
        return 1;
    }
    if (ev == EV_UP && C.press >= 0) { C.press = -1; return 1; }
    if (h != C.hover) { C.hover = h; return 1; }
    return 0;
}

/* ---------- presse-papiers et menus ---------- */
static void calc_copy(void) {
    char s[48], o[48]; int n = 0;
    if (C.err[0]) return;
    if (C.entering) strlcpy(s, C.entry, sizeof s); else fmt_num(C.val, s);
    for (char *p = s; *p; p++) if (*p != ' ') o[n++] = *p;
    clip_set(o, n);
}
static void calc_paste(void) {
    int n; const char *c = clip_get(&n);
    char e[40]; int l = 0, comma = 0, nd = 0;
    for (int i = 0; i < n && l < 38; i++) {
        char ch = c[i];
        if (ch == '-' && !l) e[l++] = '-';
        else if ((ch == ',' || ch == '.') && !comma) { if (!nd) { e[l++] = '0'; nd++; } e[l++] = ','; comma = 1; }
        else if (ch >= '0' && ch <= '9' && nd < 16) { e[l++] = ch; nd++; }
        else if (ch == ' ' || ch == '\xa0' || (ch == '\n' && i == n - 1)) continue;
        else if (nd) break;
    }
    e[l] = 0;
    if (!nd) { show_toast("Le presse-papiers ne contient pas de nombre"); return; }
    if (C.err[0]) { C.err[0] = 0; C.acc = 0; }
    if (!C.op) { C.expr[0] = 0; C.last_op = 0; }
    strcpy(C.entry, e); C.entering = 1; C.has_b = 1;
}
enum { CM_COPY = 1, CM_PASTE, CM_HIST, CM_CLRH, CM_CLOSE, CM_KEYS };
static struct menu_item cm_edit[] = { { "Copier\tCtrl+C", CM_COPY, 0 }, { "Coller\tCtrl+V", CM_PASTE, 0 }, { "", 0, MI_SEP }, { "Fermer\tAlt+F4", CM_CLOSE, 0 } };
static struct menu_item cm_view[] = { { "Historique", CM_HIST, 0 }, { "Effacer l'historique", CM_CLRH, 0 } };
static struct menu_item cm_help[] = { { "Raccourcis clavier", CM_KEYS, 0 } };
static const struct mbar_menu cm_bar[] = { { "\xc3\x89""dition", cm_edit, 4 }, { "Affichage", cm_view, 2 }, { "Aide", cm_help, 1 } };
static struct menubar cm_mb;
static void cm_prepare(void *ctx) {
    (void)ctx; int n; clip_get(&n);
    cm_edit[0].flags = C.err[0] ? MI_OFF : 0;
    cm_edit[1].flags = n ? 0 : MI_OFF;
    cm_view[0].flags = (C.win->max ? MI_OFF : 0) | (C.win->w >= 560 ? MI_CHECK : 0);
    cm_view[1].flags = C.nh ? 0 : MI_OFF;
}
static void cm_cb(int id, void *ctx) {
    (void)ctx;
    if (!C.win) return;
    struct window *w = C.win;
    switch (id) {
    case CM_COPY: calc_copy(); return;
    case CM_PASTE: calc_paste(); break;
    case CM_CLOSE: win_close(w); return;
    case CM_CLRH: C.nh = 0; break;
    case CM_HIST: if (!w->max) win_set_client_size(w, w->w >= 560 ? 340 : MAX(w->w, 340) + HIST_W, CH(w)); break;
    case CM_KEYS: msgbox(w, "Calculatrice", "0-9 , + - * / : saisie\nEntr\xc3\xa9""e ou = : r\xc3\xa9sultat\n% : pourcentage, r : inverse, @ : racine carr\xc3\xa9""e\nRetour arri\xc3\xa8re : efface un chiffre\nSuppr : CE, \xc3\x89""chap : C\nCtrl+C / Ctrl+V : copier / coller", MB_OK, NULL, NULL); return;
    }
    win_invalidate(w);
}

static void key(struct window *w, struct key_event *k) {
    int c = k->ch, i = -1;
    if (CTRL_ONLY(k) && (c == 'c' || c == 'v')) { if (c == 'c') calc_copy(); else { calc_paste(); win_invalidate(w); } return; }
    if (k->mods & MOD_CTRL) return;
    if (c >= '0' && c <= '9') do_digit(c);
    else if (c == ',' || c == '.') do_digit(',');
    else if (c == '+' || c == '-' || c == '*' || c == '/') do_op(c);
    else if (c == '=' || k->code == K_ENTER) do_equals();
    else if (c == '%') do_unary('%');
    else if (c == 'r') do_unary('r');
    else if (c == '@') do_unary('q');
    else if (k->code == K_BACK) i = 3;
    else if (k->code == K_ESC) i = 2;
    else if (k->code == K_DEL) i = 1;
    else return;
    if (i >= 0) press(i);
    win_invalidate(w);
}
static int close(struct window *w) { (void)w; C.win = NULL; return 1; }
static const struct winops ops = { draw, mouse, key, close, NULL };

void calc_open(void) {
    if (C.win) { win_focus(C.win); return; }
    memset(&C, 0, sizeof C);
    C.hover = C.press = -1;
    C.win = win_create(APP_CALC, "Calculatrice", IC_CALC, 340, 540 + MBAR_H, &ops, NULL);
    if (C.win) {
        C.win->minw = 300; C.win->minh = 460 + MBAR_H;
        cm_mb = (struct menubar){ cm_bar, 3, cm_cb, cm_prepare, NULL, -1, -1 };
        C.win->mbar = &cm_mb;
    }
}
