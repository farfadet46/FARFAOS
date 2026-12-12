/* serpent.c - Serpent : manger les pommes sans toucher les bords ni sa queue */
#include "farfa.h"

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define SW 26
#define SH 18
#define SC 24
#define SHEAD 44
static struct {
    Fenetre *win;
    unsigned char bx[SW * SH], by[SW * SH];    /* corps : tête en [0] */
    int len, dir, ndir, ax, ay, score, best, over, paused, started;
    unsigned next;
} S;

static void center_text(int p, int x, int y, int w, couleur c, const char *s) { farfa->texte(p, x + (w - farfa->texte_largeur(p, s)) / 2, y, c, s); }
static void overlay(int x, int y, int W, int H, const char *big, const char *small) {
    const Theme *t = farfa->theme();
    farfa->rect(x, y, W, H, RVBA(0, 0, 0, 120));
    int bw = MAX(farfa->texte_largeur(POLICE_TITRE, big), farfa->texte_largeur(POLICE_NORMALE, small)) + 60;
    farfa->rect_arrondi(x + (W - bw) / 2, y + H / 2 - 50, bw, 100, 10, t->sombre ? HEXA(0x2B2B2B) : HEXA(0xFFFFFF));
    center_text(POLICE_TITRE, x, y + H / 2 - 34, W, t->texte, big);
    center_text(POLICE_NORMALE, x, y + H / 2 + 12, W, t->texte2, small);
}
static void s_apple(void) {
    for (;;) {
        int x = farfa->hasard() % SW, y = farfa->hasard() % SH, ok = 1;
        for (int i = 0; i < S.len; i++) if (S.bx[i] == x && S.by[i] == y) { ok = 0; break; }
        if (ok) { S.ax = x; S.ay = y; return; }
    }
}
static void s_new(void) {
    S.len = 4; S.dir = S.ndir = 1;
    for (int i = 0; i < S.len; i++) { S.bx[i] = 8 - i; S.by[i] = SH / 2; }
    S.score = 0; S.over = 0; S.paused = 0; S.started = 0;
    s_apple();
    S.next = farfa->ms() + 400;
}
static int s_delay(void) { int d = 140 - S.score * 3; return d < 60 ? 60 : d; }
static void s_step(void) {
    static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };   /* haut, droite, bas, gauche */
    S.dir = S.ndir;
    int nx = S.bx[0] + dx[S.dir], ny = S.by[0] + dy[S.dir];
    int grow = nx == S.ax && ny == S.ay;
    if (nx < 0 || ny < 0 || nx >= SW || ny >= SH) S.over = 1;
    for (int i = 0; i < S.len - (grow ? 0 : 1) && !S.over; i++) if (S.bx[i] == nx && S.by[i] == ny) S.over = 1;
    if (S.over) {
        if (S.score > S.best) { S.best = S.score; farfa->reglage_ecrire("record", S.best); }
        return;
    }
    if (grow && S.len < SW * SH) S.len++;
    for (int i = S.len - 1; i > 0; i--) { S.bx[i] = S.bx[i - 1]; S.by[i] = S.by[i - 1]; }
    S.bx[0] = nx; S.by[0] = ny;
    if (grow) { S.score++; s_apple(); }
}
static void dessiner(Fenetre *f) {
    int W = farfa->fenetre_largeur(f);
    farfa->fond(HEXA(0x16202C));
    char s[64];
    formater(s, "Pommes : %d", S.score);
    farfa->texte(POLICE_GRASSE, 16, 12, HEXA(0xE8EEF4), s);
    formater(s, "Record : %d", S.best);
    farfa->texte(POLICE_NORMALE, W - 16 - farfa->texte_largeur(POLICE_NORMALE, s), 13, HEXA(0x9AA8B8), s);
    int ox = (W - SW * SC) / 2, oy = SHEAD;
    farfa->rect(ox, oy, SW * SC, SH * SC, HEXA(0x1C2A38));
    for (int j = 0; j < SH; j++) for (int i = (j & 1); i < SW; i += 2) farfa->rect(ox + i * SC, oy + j * SC, SC, SC, HEXA(0x1F2E3D));
    farfa->cercle(ox + S.ax * SC + SC / 2, oy + S.ay * SC + SC / 2, SC / 2 - 3, HEXA(0xEB463C));
    farfa->rect(ox + S.ax * SC + SC / 2, oy + S.ay * SC + 2, 2, 5, HEXA(0x6B8E23));
    for (int i = S.len - 1; i >= 0; i--) {
        int t = i * 60 / MAX(1, S.len);
        farfa->rect_arrondi(ox + S.bx[i] * SC + 1, oy + S.by[i] * SC + 1, SC - 2, SC - 2, i ? 6 : 8, RVB(80 - t / 2, 210 - t, 110 - t / 2));
    }
    int hx = ox + S.bx[0] * SC, hy = oy + S.by[0] * SC;          /* yeux */
    farfa->cercle(hx + SC / 2 - 4, hy + SC / 2 - 3, 2, HEXA(0x16202C));
    farfa->cercle(hx + SC / 2 + 4, hy + SC / 2 - 3, 2, HEXA(0x16202C));
    if (S.over) overlay(ox, oy, SW * SC, SH * SC, "Perdu !", "Espace : rejouer");
    else if (!S.started) overlay(ox, oy, SW * SC, SH * SC, "Serpent", "Flèches pour diriger, Espace pour commencer ou faire une pause");
    else if (S.paused) overlay(ox, oy, SW * SC, SH * SC, "Pause", "Espace : reprendre");
}
static void clavier(Fenetre *f, const Touche *k) {
    int d = -1;
    if (k->code == TOUCHE_HAUT) d = 0; else if (k->code == TOUCHE_DROITE) d = 1; else if (k->code == TOUCHE_BAS) d = 2; else if (k->code == TOUCHE_GAUCHE) d = 3;
    if (k->code == TOUCHE_ECHAP) { farfa->fenetre_fermer(f); return; }
    if (k->code == TOUCHE_F2) { s_new(); farfa->fenetre_redessiner(f); return; }
    if (k->car == ' ') {
        if (S.over) s_new();
        else if (!S.started) { S.started = 1; S.next = farfa->ms() + s_delay(); }
        else S.paused = !S.paused;
        farfa->fenetre_redessiner(f);
        return;
    }
    if (d >= 0) {
        if (!S.started && !S.over) { S.started = 1; S.next = farfa->ms() + s_delay(); }
        if ((d + 2) % 4 != S.dir) S.ndir = d;          /* pas de demi-tour */
    }
}
static void animer(Fenetre *f) {
    if (!S.started || S.over || S.paused || !farfa->fenetre_active(f)) return;
    unsigned now = farfa->ms();
    if ((int)(now - S.next) < 0) return;
    S.next = now + s_delay();
    s_step();
    farfa->fenetre_redessiner(f);
}
static int fermer(Fenetre *f) { (void)f; S.win = 0; farfa->animation_rapide(0); return 1; }

enum { GA_NEW = 1, GA_CLOSE, GA_PAUSE, GA_HELP };
static ElementMenu m_game[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "Pause\tEspace", GA_PAUSE, 0 }, { "", 0, MENU_SEPARATEUR }, { "Quitter\tÉchap", GA_CLOSE, 0 } };
static ElementMenu m_help[] = { { "Règles du jeu", GA_HELP, 0 } };
static const Menu barre[] = { { "Partie", m_game, 4 }, { "Aide", m_help, 1 } };
static void preparer_menu(Fenetre *f) { m_game[1].drapeaux = S.started && !S.over ? (S.paused ? MENU_COCHE : 0) : MENU_INACTIF; (void)f; }
static void menu(Fenetre *f, int id) {
    switch (id) {
    case GA_CLOSE: farfa->fenetre_fermer(f); return;
    case GA_NEW: s_new(); break;
    case GA_PAUSE: if (S.started && !S.over) S.paused = !S.paused; break;
    case GA_HELP:
        farfa->message(f, "Serpent", "Guidez le serpent avec les flèches et mangez les pommes.\nNe touchez ni les bords ni votre queue.\nEspace : pause.", MESSAGE_OK, 0, 0);
        return;
    }
    farfa->fenetre_redessiner(f);
}
static const Rappels rappels = { dessiner, 0, clavier, fermer, 0, animer, menu, preparer_menu };

void principal(int fichier) {
    (void)fichier;
    if (S.win) { farfa->fenetre_premier_plan(S.win); return; }
    S.best = farfa->reglage_lire("record", 0);
    S.win = farfa->fenetre_ouvrir("Serpent", SW * SC + 40, SHEAD + SH * SC + 20, &rappels, 0);
    if (!S.win) return;
    farfa->fenetre_menus(S.win, barre, 2);
    farfa->fenetre_limites(S.win, SW * SC + 40, SHEAD + SH * SC + 20, 0);
    farfa->animation_rapide(1);
    s_new();
}
