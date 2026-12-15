/* calculatrice.c - Calculatrice (style standard), calcul en double précision sur le FPU x87 */
#include "farfa.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
static double rint_(double x) { double r; __asm__("frndint" : "=t"(r) : "0"(x)); return r; }
static double floor_(double x) { double r = rint_(x); return r > x ? r - 1 : r; }
static double sqrt_(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
static int bad(double x) { return x != x || x > 1e300 || x < -1e300; }
static int hit(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }

/* formatage d'un nombre : 16 chiffres significatifs, virgule, groupes de 3 chiffres */
static void fmt_num(double v, char *out) {
    if (v == 0) { strcpy(out, "0"); return; }
    char *o = out;
    if (v < 0) { *o++ = '-'; v = -v; }
    int e = 0;
    double a = v;
    while (a >= 10) { a /= 10; e++; }
    while (a < 1) { a *= 10; e--; }
    double p = 1;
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
        formater(o, "e%c%d", e < 0 ? '-' : '+', e < 0 ? -e : e);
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
static struct {
    Fenetre *win;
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
} C;

static double entry_val(void) {
    double iv = 0, sc = 1; int fr = 0, neg = 0;
    for (const char *p = C.entry; *p; p++) {
        if (*p == '-') neg = 1;
        else if (*p == ',') fr = 1;
        else if (*p >= '0' && *p <= '9') { iv = iv * 10 + (*p - '0'); if (fr) sc *= 10; }
    }
    return neg ? -iv / sc : iv / sc;
}
static double cur(void) { return C.entering ? entry_val() : C.val; }
static const char *op_str(int op) { return op == '+' ? "+" : op == '-' ? "-" : op == '*' ? "×" : "÷"; }
static void set_err(const char *m) { strcpy(C.err, m); C.op = 0; C.last_op = 0; C.entering = 0; C.expr[0] = 0; }
static int apply(double a, int op, double b, double *r) {
    switch (op) {
    case '+': *r = a + b; break;
    case '-': *r = a - b; break;
    case '*': *r = a * b; break;
    case '/': if (b == 0) { set_err(a == 0 ? "Résultat indéterminé" : "Impossible de diviser par zéro"); return 0; } *r = a / b; break;
    default: *r = b;
    }
    if (bad(*r)) { set_err("Dépassement de capacité"); return 0; }
    return 1;
}
static void add_hist(const char *e, double r) {
    if (C.nh < NHIST) C.nh++;
    for (int i = C.nh - 1; i > 0; i--) { strcpy(C.hist_e[i], C.hist_e[i - 1]); strcpy(C.hist_r[i], C.hist_r[i - 1]); C.hist_v[i] = C.hist_v[i - 1]; }
    C.hist_v[0] = r;
    copier_chaine(C.hist_e[0], e, 96);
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
    formater(C.expr, "%s %s", s, op_str(op));
}
static void do_equals(void) {
    if (C.err[0]) { C.err[0] = 0; C.val = 0; C.entering = 0; return; }
    double a, b, r;
    int op;
    if (C.op) { a = C.acc; op = C.op; b = C.has_b ? cur() : C.acc; }
    else if (C.last_op) { a = cur(); op = C.last_op; b = C.last_b; }
    else { char s[40]; fmt_num(cur(), s); formater(C.expr, "%s =", s); C.val = cur(); C.entering = 0; return; }
    if (!apply(a, op, b, &r)) return;
    char sa[40], sb[40]; fmt_num(a, sa); fmt_num(b, sb);
    formater(C.expr, "%s %s %s =", sa, op_str(op), sb);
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
    case 'r': if (v == 0) { set_err("Impossible de diviser par zéro"); return; } r = 1 / v; formater(ex, "1/(%s)", s); break;
    case 's': r = v * v; formater(ex, "sqr(%s)", s); break;
    case 'q': if (v < 0) { set_err("Entrée non valide"); return; } r = sqrt_(v); formater(ex, "sqrt(%s)", s); break;
    case '%': r = (C.op == '+' || C.op == '-') ? C.acc * v / 100 : v / 100; ex[0] = 0; break;
    case 'n':
        if (C.entering) {
            if (C.entry[0] == '-') memmove(C.entry, C.entry + 1, strlen(C.entry));
            else if (strcmp(C.entry, "0")) { memmove(C.entry + 1, C.entry, strlen(C.entry) + 1); C.entry[0] = '-'; }
            return;
        }
        r = -v; ex[0] = 0; break;
    }
    if (bad(r)) { set_err("Dépassement de capacité"); return; }
    if (ex[0]) {
        if (C.op) { char a[40]; fmt_num(C.acc, a); formater(C.expr, "%s %s %s", a, op_str(C.op), ex); }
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
    { "1/x", B_UN, 'r' }, { "x²", B_UN, 's' }, { "", B_UN, 'q' }, { "÷", B_OP, '/' },
    { "7", B_DIG, '7' }, { "8", B_DIG, '8' }, { "9", B_DIG, '9' }, { "×", B_OP, '*' },
    { "4", B_DIG, '4' }, { "5", B_DIG, '5' }, { "6", B_DIG, '6' }, { "-", B_OP, '-' },
    { "1", B_DIG, '1' }, { "2", B_DIG, '2' }, { "3", B_DIG, '3' }, { "+", B_OP, '+' },
    { "±", B_UN, 'n' }, { "0", B_DIG, '0' }, { ",", B_DIG, ',' }, { "=", B_EQ, 0 } };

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
static int W(void) { return farfa->fenetre_largeur(C.win); }
static int H(void) { return farfa->fenetre_hauteur(C.win); }
static int has_hist(void) { return W() >= 560; }
static int pad_w(void) { return has_hist() ? W() - HIST_W : W(); }
static int disp_h(void) { return MAX(130, H() * 30 / 100); }
static void btn_rect(int i, int *x, int *y, int *bw, int *bh) {
    int gx = 4, gy = disp_h(), gw = pad_w() - 8, gh = H() - gy - 4;
    int c = i % 4, r = i / 4;
    *bw = (gw - 3 * 2) / 4; *bh = (gh - 5 * 2) / 6;
    *x = gx + c * (*bw + 2); *y = gy + r * (*bh + 2);
}
static void glyph_bs(int cx, int cy, couleur c) {
    farfa->ligne(cx - 10, cy, cx - 4, cy - 6, 1.2f, c); farfa->ligne(cx - 10, cy, cx - 4, cy + 6, 1.2f, c);
    farfa->ligne(cx - 4, cy - 6, cx + 10, cy - 6, 1.2f, c); farfa->ligne(cx - 4, cy + 6, cx + 10, cy + 6, 1.2f, c);
    farfa->ligne(cx + 10, cy - 6, cx + 10, cy + 6, 1.2f, c);
    farfa->ligne(cx - 1, cy - 3, cx + 5, cy + 3, 1.2f, c); farfa->ligne(cx - 1, cy + 3, cx + 5, cy - 3, 1.2f, c);
}
static void glyph_sqrt(int cx, int cy, couleur c) {
    farfa->ligne(cx - 13, cy + 1, cx - 10, cy - 1, 1.1f, c);
    farfa->ligne(cx - 10, cy - 1, cx - 6, cy + 7, 1.1f, c);
    farfa->ligne(cx - 6, cy + 7, cx - 2, cy - 8, 1.1f, c);
    farfa->ligne(cx - 2, cy - 8, cx + 12, cy - 8, 1.1f, c);
    farfa->texte(POLICE_NORMALE, cx + 1, cy - 7, c, "x");
}

static void dessiner(Fenetre *f) {
    const Theme *t = farfa->theme();
    int w = W(), h = H(), pw = pad_w();
    farfa->fond(t->cote);
    farfa->texte(POLICE_TITRE, 16, 10, t->texte, "Standard");
    if (C.expr[0]) farfa->texte_tronque(POLICE_NORMALE, pw - 16 - MIN(farfa->texte_largeur(POLICE_NORMALE, C.expr), pw - 32), 48, t->texte2, C.expr, pw - 32);
    char s[48];
    if (C.err[0]) {
        int tw = farfa->texte_largeur(POLICE_TITRE, C.err);
        farfa->texte(POLICE_TITRE, pw - 16 - tw, disp_h() - 44, t->texte, C.err);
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
        int fp = POLICE_ENORME, tw = farfa->texte_largeur(fp, s);
        if (tw > pw - 32) { fp = POLICE_TITRE; tw = farfa->texte_largeur(fp, s); }
        farfa->texte(fp, pw - 16 - tw, disp_h() - farfa->police_hauteur(fp) - 18, t->texte, s);
    }
    for (int i = 0; i < 24; i++) {
        int bx, by, bw, bh;
        btn_rect(i, &bx, &by, &bw, &bh);
        const struct cbtn *b = &btns[i];
        couleur bg, fg = t->texte;
        int num = b->kind == B_DIG || b->arg == 'n';
        if (b->kind == B_EQ) {
            bg = C.press == i ? t->accent_appui : C.hover == i ? t->accent_survol : t->accent;
            fg = t->sur_accent;
        } else if (num) bg = C.press == i ? t->controle_appui : C.hover == i ? t->controle_survol : (t->sombre ? HEXA(0x3B3B3B) : HEXA(0xFFFFFF));
        else bg = C.press == i ? t->controle_appui : C.hover == i ? t->controle_survol : (t->sombre ? HEXA(0x323232) : HEXA(0xF9F9F9));
        farfa->rect_arrondi(bx, by, bw, bh, 5, bg);
        if (b->kind != B_EQ) farfa->contour_arrondi(bx, by, bw, bh, 5, t->bordure_controle);
        int cx = bx + bw / 2, cy = by + bh / 2;
        if (b->kind == B_BS) glyph_bs(cx, cy, fg);
        else if (b->arg == 'q' && b->kind == B_UN) glyph_sqrt(cx, cy, fg);
        else {
            int bf = (b->kind == B_UN && b->arg != 'n') || b->kind == B_CE || b->kind == B_C ? POLICE_NORMALE : POLICE_GRANDE;
            farfa->texte(bf, cx - farfa->texte_largeur(bf, b->lbl) / 2, cy - farfa->police_hauteur(bf) / 2 - 1, fg, b->lbl);
        }
    }
    if (has_hist()) {
        int hx = pw, hw = HIST_W;
        farfa->texte(POLICE_GRASSE, hx + 12, 14, t->texte, "Historique");
        if (!C.nh) farfa->texte(POLICE_NORMALE, hx + 12, 46, t->texte2, "Aucun historique pour l'instant");
        int yy = 44;
        for (int i = 0; i < C.nh && yy + 52 < h - 40; i++) {
            if (C.hover == 100 + i) farfa->rect_arrondi(hx + 4, yy - 4, hw - 12, 54, 5, t->survol);
            farfa->texte_tronque(POLICE_NORMALE, hx + hw - 16 - MIN(farfa->texte_largeur(POLICE_NORMALE, C.hist_e[i]), hw - 28), yy, t->texte2, C.hist_e[i], hw - 28);
            farfa->texte(POLICE_TITRE, hx + hw - 16 - farfa->texte_largeur(POLICE_TITRE, C.hist_r[i]), yy + 20, t->texte, C.hist_r[i]);
            yy += 58;
        }
        if (C.nh) {                                 /* corbeille : effacer l'historique */
            if (C.hover == 99) farfa->rect_arrondi(hx + hw - 44, h - 40, 32, 32, 5, t->survol);
            int cx = hx + hw - 28, cy = h - 24;
            farfa->contour_arrondi(cx - 6, cy - 5, 12, 13, 2, t->texte);
            farfa->rect(cx - 8, cy - 7, 16, 1, t->texte);
            farfa->rect(cx - 3, cy - 9, 6, 2, t->texte);
        }
    }
    (void)f; (void)w;
}

static int btn_at(int mx, int my) {
    for (int i = 0; i < 24; i++) {
        int bx, by, bw, bh;
        btn_rect(i, &bx, &by, &bw, &bh);
        if (hit(mx, my, bx, by, bw, bh)) return i;
    }
    if (has_hist()) {
        int hx = pad_w();
        if (C.nh && hit(mx, my, hx + HIST_W - 44, H() - 40, 32, 32)) return 99;
        int yy = 44;
        for (int i = 0; i < C.nh && yy + 52 < H() - 40; i++, yy += 58)
            if (hit(mx, my, hx + 4, yy - 4, HIST_W - 12, 54)) return 100 + i;
    }
    return -1;
}
static int souris(Fenetre *f, int ev, int mx, int my, int arg) {
    int h = btn_at(mx, my);
    if (ev == SOURIS_SORTIE) h = -1;
    if (ev == SOURIS_APPUI && h >= 0) {
        if (h == 99) { C.nh = 0; return 1; }
        if (h >= 100) { C.val = C.hist_v[h - 100]; C.entering = 0; C.has_b = 1; C.err[0] = 0; return 1; }
        C.press = h; press(h);
        return 1;
    }
    if (ev == SOURIS_RELACHE && C.press >= 0) { C.press = -1; return 1; }
    if (h != C.hover) { C.hover = h; return 1; }
    (void)f; (void)arg;
    return 0;
}

/* ---------- presse-papiers et menus ---------- */
static void calc_copy(void) {
    char s[48], o[48]; int n = 0;
    if (C.err[0]) return;
    if (C.entering) copier_chaine(s, C.entry, sizeof s); else fmt_num(C.val, s);
    for (char *p = s; *p; p++) if (*p != ' ') o[n++] = *p;
    farfa->copier(o, n);
}
static void calc_paste(void) {
    int n; const char *c = farfa->coller(&n);
    char e[40]; int l = 0, comma = 0, nd = 0;
    for (int i = 0; i < n && l < 38; i++) {
        char ch = c[i];
        if (ch == '-' && !l) e[l++] = '-';
        else if ((ch == ',' || ch == '.') && !comma) { if (!nd) { e[l++] = '0'; nd++; } e[l++] = ','; comma = 1; }
        else if (ch >= '0' && ch <= '9' && nd < 16) { e[l++] = ch; nd++; }
        else if (ch == ' ' || (ch == '\n' && i == n - 1)) continue;
        else if (nd) break;
    }
    e[l] = 0;
    if (!nd) { farfa->notification("Le presse-papiers ne contient pas de nombre"); return; }
    if (C.err[0]) { C.err[0] = 0; C.acc = 0; }
    if (!C.op) { C.expr[0] = 0; C.last_op = 0; }
    strcpy(C.entry, e); C.entering = 1; C.has_b = 1;
}
enum { CM_COPY = 1, CM_PASTE, CM_HIST, CM_CLRH, CM_CLOSE, CM_KEYS };
static ElementMenu cm_edit[] = { { "Copier\tCtrl+C", CM_COPY, 0 }, { "Coller\tCtrl+V", CM_PASTE, 0 }, { "", 0, MENU_SEPARATEUR }, { "Fermer\tAlt+F4", CM_CLOSE, 0 } };
static ElementMenu cm_view[] = { { "Historique", CM_HIST, 0 }, { "Effacer l'historique", CM_CLRH, 0 } };
static ElementMenu cm_help[] = { { "Raccourcis clavier", CM_KEYS, 0 } };
static const Menu cm_bar[] = { { "Édition", cm_edit, 4 }, { "Affichage", cm_view, 2 }, { "Aide", cm_help, 1 } };
static void preparer_menu(Fenetre *f) {
    int n; farfa->coller(&n);
    cm_edit[0].drapeaux = C.err[0] ? MENU_INACTIF : 0;
    cm_edit[1].drapeaux = n ? 0 : MENU_INACTIF;
    cm_view[0].drapeaux = has_hist() ? MENU_COCHE : 0;
    cm_view[1].drapeaux = C.nh ? 0 : MENU_INACTIF;
    (void)f;
}
static void menu(Fenetre *f, int id) {
    switch (id) {
    case CM_COPY: calc_copy(); return;
    case CM_PASTE: calc_paste(); break;
    case CM_CLOSE: farfa->fenetre_fermer(f); return;
    case CM_CLRH: C.nh = 0; break;
    case CM_HIST: farfa->fenetre_dimensions(f, has_hist() ? 340 : MAX(W(), 340) + HIST_W, H()); break;
    case CM_KEYS:
        farfa->message(f, "Calculatrice", "0-9 , + - * / : saisie\nEntrée ou = : résultat\n% : pourcentage, r : inverse, @ : racine carrée\n"
                       "Retour arrière : efface un chiffre\nSuppr : CE, Échap : C\nCtrl+C / Ctrl+V : copier / coller", MESSAGE_OK, 0, 0);
        return;
    }
    farfa->fenetre_redessiner(f);
}
static void clavier(Fenetre *f, const Touche *k) {
    int c = k->car, i = -1, ctrl = (k->mods & MOD_CTRL) && !(k->mods & (MOD_ALT | MOD_ALTGR));
    if (ctrl && (c == 'c' || c == 'v')) { if (c == 'c') calc_copy(); else { calc_paste(); farfa->fenetre_redessiner(f); } return; }
    if (k->mods & MOD_CTRL) return;
    if (c >= '0' && c <= '9') do_digit(c);
    else if (c == ',' || c == '.') do_digit(',');
    else if (c == '+' || c == '-' || c == '*' || c == '/') do_op(c);
    else if (c == '=' || k->code == TOUCHE_ENTREE) do_equals();
    else if (c == '%') do_unary('%');
    else if (c == 'r') do_unary('r');
    else if (c == '@') do_unary('q');
    else if (k->code == TOUCHE_RETOUR) i = 3;
    else if (k->code == TOUCHE_ECHAP) i = 2;
    else if (k->code == TOUCHE_SUPPR) i = 1;
    else return;
    if (i >= 0) press(i);
    farfa->fenetre_redessiner(f);
}
static int fermer(Fenetre *f) { (void)f; C.win = 0; return 1; }
static const Rappels rappels = { dessiner, souris, clavier, fermer, 0, 0, menu, preparer_menu };

void principal(int fichier) {
    (void)fichier;
    if (C.win) { farfa->fenetre_premier_plan(C.win); return; }
    memset(&C, 0, sizeof C);
    C.hover = C.press = -1;
    strcpy(C.entry, "0");
    C.win = farfa->fenetre_ouvrir("Calculatrice", 340, 540, &rappels, 0);
    if (C.win) {
        farfa->fenetre_menus(C.win, cm_bar, 3);
        farfa->fenetre_limites(C.win, 300, 460, 1);
    }
}
