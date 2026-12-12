/* demineur.c - Démineur : trois niveaux, drapeaux, records */
#include "farfa.h"

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ABS(a) ((a) < 0 ? -(a) : (a))
#define MC 26                                   /* taille d'une case */
#define MHEAD 84
static const struct { int w, h, n; const char *name, *rec; } levels[3] = {
    { 9, 9, 10, "Débutant", "record_debutant" }, { 16, 16, 40, "Intermédiaire", "record_intermediaire" }, { 30, 16, 99, "Expert", "record_expert" } };
static struct {
    Fenetre *win;
    int lv, W, H, N;
    unsigned char mine[30 * 16], open[30 * 16], flag[30 * 16], num[30 * 16];
    int started, over, won, boom, flags, opened, secs, hover, hb, best;
} D;

static void center_text(int p, int x, int y, int w, couleur c, const char *s) { farfa->texte(p, x + (w - farfa->texte_largeur(p, s)) / 2, y, c, s); }
static int CW(void) { return farfa->fenetre_largeur(D.win); }
static int CH(void) { return farfa->fenetre_hauteur(D.win); }
static int lv_x0(void) {
    int t = 12;
    for (int i = 0; i < 3; i++) t += farfa->texte_largeur(POLICE_PETITE, levels[i].name) + 26;
    return (CW() - t) / 2 + 6;
}
static void mines_new(void) {
    memset(D.mine, 0, sizeof D.mine); memset(D.open, 0, sizeof D.open); memset(D.flag, 0, sizeof D.flag);
    D.started = D.over = D.won = 0; D.boom = -1; D.flags = D.opened = D.secs = 0;
    D.W = levels[D.lv].w; D.H = levels[D.lv].h; D.N = levels[D.lv].n;
    D.best = farfa->reglage_lire(levels[D.lv].rec, 0);
    if (D.win) farfa->fenetre_dimensions(D.win, MAX(D.W * MC + 32, 320), MHEAD + D.H * MC + 24);
}
static void mines_place(int safe) {             /* après le premier clic : jamais de mine autour */
    int sx = safe % D.W, sy = safe / D.W, n = 0;
    while (n < D.N) {
        int c = farfa->hasard() % (D.W * D.H), x = c % D.W, y = c / D.W;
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
    static unsigned short stack[30 * 16];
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
        if (!D.best || D.secs < D.best) { D.best = MAX(1, D.secs); farfa->reglage_ecrire(levels[D.lv].rec, D.best); }
    }
}
static void dessiner(Fenetre *f) {
    const Theme *t = farfa->theme();
    int W = CW(), H = CH();
    farfa->fond(t->sombre ? HEXA(0x202020) : HEXA(0xF3F3F3));
    char s[48];
    int bx = lv_x0();
    for (int i = 0; i < 3; i++) {
        int tw = farfa->texte_largeur(POLICE_PETITE, levels[i].name) + 20;
        if (i == D.lv) farfa->rect_arrondi(bx, 10, tw, 28, 4, t->accent);
        else if (D.hb == i) farfa->rect_arrondi(bx, 10, tw, 28, 4, t->survol);
        farfa->texte(POLICE_PETITE, bx + 10, 17, i == D.lv ? t->sur_accent : t->texte, levels[i].name);
        bx += tw + 6;
    }
    int gx = (W - D.W * MC) / 2, gy = MHEAD;
    formater(s, "%d", D.N - D.flags);
    farfa->cercle(gx + 8, 59, 6, t->texte);
    farfa->texte(POLICE_GRASSE, gx + 22, 50, t->texte, s);
    formater(s, "%d s", D.secs);
    farfa->texte(POLICE_GRASSE, gx + D.W * MC - farfa->texte_largeur(POLICE_GRASSE, s), 50, t->texte, s);
    static const couleur ncol[9] = { 0, HEXA(0x1976D2), HEXA(0x388E3C), HEXA(0xD32F2F), HEXA(0x283593), HEXA(0x8E2424), HEXA(0x00838F), HEXA(0x222222), HEXA(0x757575) };
    for (int j = 0; j < D.H; j++)
        for (int i = 0; i < D.W; i++) {
            int c = j * D.W + i, cx = gx + i * MC, cy = gy + j * MC;
            if (D.open[c] || (D.over && D.mine[c])) {
                farfa->rect(cx, cy, MC - 1, MC - 1, c == D.boom ? HEXA(0xE53935) : t->sombre ? HEXA(0x2E2E2E) : HEXA(0xE4E7EC));
                if (D.mine[c]) { farfa->cercle(cx + MC / 2, cy + MC / 2, 6, HEXA(0x222222)); farfa->cercle(cx + MC / 2 - 2, cy + MC / 2 - 2, 1, HEXA(0xFFFFFF)); }
                else if (D.num[c]) { char d[2] = { '0' + D.num[c], 0 }; center_text(POLICE_GRASSE, cx, cy + 4, MC - 1, t->sombre && D.num[c] == 7 ? HEXA(0xDDDDDD) : ncol[D.num[c]], d); }
            } else {
                couleur top = D.hover == c && !D.over ? (t->sombre ? HEXA(0x5A5A5A) : HEXA(0xC9D6E8)) : (t->sombre ? HEXA(0x4A4A4A) : HEXA(0xB8C4D6));
                farfa->rect_arrondi(cx, cy, MC - 1, MC - 1, 3, top);
                if (D.flag[c]) {
                    farfa->rect(cx + 9, cy + 6, 2, 14, HEXA(0x333333));
                    for (int k = 0; k < 7; k++) farfa->rect(cx + 11, cy + 6 + k, 8 - k, 1, HEXA(0xE53935));
                    if (D.over && !D.mine[c]) { farfa->ligne(cx + 6, cy + 6, cx + 20, cy + 20, 1.5f, HEXA(0)); farfa->ligne(cx + 20, cy + 6, cx + 6, cy + 20, 1.5f, HEXA(0)); }
                }
            }
        }
    if (D.over) {
        char m[80];
        if (D.won) formater(m, "Gagné en %d s ! (record : %d s)  Cliquez pour rejouer.", D.secs, D.best);
        else strcpy(m, "Boum ! Cliquez pour rejouer.");
        int mw = farfa->texte_largeur(POLICE_NORMALE, m) + 24;
        farfa->rect_arrondi((W - mw) / 2, H - 26, mw, 24, 12, D.won ? HEXA(0x2E7D32) : HEXA(0x8E2424));
        center_text(POLICE_NORMALE, 0, H - 24, W, HEXA(0xFFFFFF), m);
    }
    (void)f;
}
static int cell_at(int mx, int my) {
    int gx = (CW() - D.W * MC) / 2, i = (mx - gx) / MC, j = (my - MHEAD) / MC;
    if (mx < gx || my < MHEAD || i >= D.W || j >= D.H) return -1;
    return j * D.W + i;
}
static int level_at(int mx, int my) {
    if (my < 10 || my >= 38) return -1;
    int bx = lv_x0();
    for (int i = 0; i < 3; i++) { int tw = farfa->texte_largeur(POLICE_PETITE, levels[i].name) + 20; if (mx >= bx && mx < bx + tw) return i; bx += tw + 6; }
    return -1;
}
static int souris(Fenetre *f, int ev, int mx, int my, int arg) {
    int c = cell_at(mx, my), b = level_at(mx, my);
    if (ev == SOURIS_SORTIE) { c = -1; b = -1; }
    if (ev == SOURIS_APPUI || ev == SOURIS_APPUI_DROIT) {
        if (b >= 0 && ev == SOURIS_APPUI) { D.lv = b; mines_new(); return 1; }
        if (D.over) { if (c >= 0 || my > MHEAD) mines_new(); return 1; }
        if (c < 0) return 0;
        if (ev == SOURIS_APPUI_DROIT) {
            if (!D.open[c]) { D.flag[c] = !D.flag[c]; D.flags += D.flag[c] ? 1 : -1; }
            return 1;
        }
        if (D.flag[c]) return 0;
        if (!D.started) mines_place(c);
        if (D.open[c] && D.num[c]) {             /* clic sur un chiffre : ouvre autour si les drapeaux sont posés */
            int x = c % D.W, y = c / D.W, fl = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                int xx = x + i, yy = y + j;
                if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H && D.flag[yy * D.W + xx]) fl++;
            }
            if (fl == D.num[c])
                for (int j = -1; j <= 1 && !D.over; j++) for (int i = -1; i <= 1 && !D.over; i++) {
                    int xx = x + i, yy = y + j;
                    if (xx >= 0 && yy >= 0 && xx < D.W && yy < D.H) mines_reveal(yy * D.W + xx);
                }
        } else mines_reveal(c);
        mines_check();
        return 1;
    }
    if (c != D.hover || b != D.hb) { D.hover = c; D.hb = b; return 1; }
    (void)f; (void)arg;
    return 0;
}
static void clavier(Fenetre *f, const Touche *k) {
    if (k->code == TOUCHE_F2 || k->car == 'n' || k->car == 'N') { mines_new(); farfa->fenetre_redessiner(f); }
    if (k->code == TOUCHE_ECHAP) farfa->fenetre_fermer(f);
}
static void seconde(Fenetre *f) { if (D.started && !D.over && D.secs < 999) { D.secs++; farfa->fenetre_redessiner(f); } }
static int fermer(Fenetre *f) { (void)f; D.win = 0; return 1; }

enum { GA_NEW = 1, GA_CLOSE, GA_HELP, GA_LV = 10 };
static ElementMenu m_game[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "", 0, MENU_SEPARATEUR },
    { "Débutant", GA_LV, 0 }, { "Intermédiaire", GA_LV + 1, 0 }, { "Expert", GA_LV + 2, 0 },
    { "", 0, MENU_SEPARATEUR }, { "Quitter\tÉchap", GA_CLOSE, 0 } };
static ElementMenu m_help[] = { { "Règles du jeu", GA_HELP, 0 } };
static const Menu barre[] = { { "Partie", m_game, 7 }, { "Aide", m_help, 1 } };
static void preparer_menu(Fenetre *f) { for (int i = 0; i < 3; i++) m_game[2 + i].drapeaux = D.lv == i ? MENU_COCHE : 0; (void)f; }
static void menu(Fenetre *f, int id) {
    if (id == GA_CLOSE) { farfa->fenetre_fermer(f); return; }
    if (id == GA_HELP) {
        farfa->message(f, "Démineur", "Ouvrez toutes les cases sans mine.\nUn chiffre indique le nombre de mines voisines.\n"
                       "Clic droit : poser un drapeau. Clic sur un chiffre : ouvrir autour.\nLe premier clic ne tombe jamais sur une mine.", MESSAGE_OK, 0, 0);
        return;
    }
    if (id == GA_NEW) mines_new();
    if (id >= GA_LV && id < GA_LV + 3) { D.lv = id - GA_LV; mines_new(); }
    farfa->fenetre_redessiner(f);
}
static const Rappels rappels = { dessiner, souris, clavier, fermer, seconde, 0, menu, preparer_menu };

void principal(int fichier) {
    (void)fichier;
    if (D.win) { farfa->fenetre_premier_plan(D.win); return; }
    D.hover = D.hb = -1;
    D.win = farfa->fenetre_ouvrir("Démineur", 320, MHEAD + 9 * MC + 24, &rappels, 0);
    if (!D.win) return;
    farfa->fenetre_menus(D.win, barre, 2);
    farfa->fenetre_limites(D.win, 320, MHEAD + 9 * MC + 24, 0);
    mines_new();
}
