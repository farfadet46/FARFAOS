/* jeu2048.c - 2048 : fusionner les tuiles jusqu'à 2048 */
#include "farfa.h"

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define TS 96                                   /* tuile */
#define TG 12                                   /* espace */
#define GHEAD 78
#define BOARD (4 * TS + 5 * TG)
static struct {
    Fenetre *win;
    int g[4][4], score, best, over, won, cont;
    int anim_from[4][4];                        /* 1 apparition, 2 fusion */
    unsigned anim_t;
    int animating;
} G;

static void center_text(int p, int x, int y, int w, couleur c, const char *s) { farfa->texte(p, x + (w - farfa->texte_largeur(p, s)) / 2, y, c, s); }
static void overlay(int x, int y, int W, int H, const char *big, const char *small) {
    const Theme *t = farfa->theme();
    farfa->rect(x, y, W, H, RVBA(0, 0, 0, 120));
    int bw = MAX(farfa->texte_largeur(POLICE_TITRE, big), farfa->texte_largeur(POLICE_NORMALE, small)) + 60;
    farfa->rect_arrondi(x + (W - bw) / 2, y + H / 2 - 50, bw, 100, 10, t->sombre ? HEXA(0x2B2B2B) : HEXA(0xFFFFFF));
    center_text(POLICE_TITRE, x, y + H / 2 - 34, W, t->texte, big);
    center_text(POLICE_NORMALE, x, y + H / 2 + 12, W, t->texte2, small);
}
static void g_add(void) {
    int free_[16], n = 0;
    for (int i = 0; i < 16; i++) if (!G.g[i / 4][i % 4]) free_[n++] = i;
    if (!n) return;
    int c = free_[farfa->hasard() % n];
    G.g[c / 4][c % 4] = farfa->hasard() % 10 ? 2 : 4;
    G.anim_from[c / 4][c % 4] = 1;
}
static void g_new(void) {
    memset(G.g, 0, sizeof G.g); memset(G.anim_from, 0, sizeof G.anim_from);
    G.score = G.over = G.won = G.cont = 0;
    g_add(); g_add();
    G.anim_t = farfa->ms();
}
static int g_can_move(void) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        if (!G.g[y][x]) return 1;
        if (x < 3 && G.g[y][x] == G.g[y][x + 1]) return 1;
        if (y < 3 && G.g[y][x] == G.g[y + 1][x]) return 1;
    }
    return 0;
}
static int g_move(int dir) {                    /* 0 gauche, 1 droite, 2 haut, 3 bas */
    int moved = 0;
    memset(G.anim_from, 0, sizeof G.anim_from);
    for (int l = 0; l < 4; l++) {
        int *cell[4];
        for (int i = 0; i < 4; i++) {
            int k = dir == 1 || dir == 3 ? 3 - i : i;
            cell[i] = dir < 2 ? &G.g[l][k] : &G.g[k][l];
        }
        int v[4], n = 0, out[4] = { 0 }, merged[4] = { 0 }, m = 0;
        for (int i = 0; i < 4; i++) if (*cell[i]) v[n++] = *cell[i];
        for (int i = 0; i < n; i++) {
            if (m > 0 && out[m - 1] == v[i] && !merged[m - 1]) { out[m - 1] *= 2; merged[m - 1] = 1; G.score += out[m - 1]; if (out[m - 1] == 2048 && !G.cont) G.won = 1; }
            else out[m++] = v[i];
        }
        for (int i = 0; i < 4; i++) {
            if (*cell[i] != out[i]) moved = 1;
            *cell[i] = out[i];
            if (merged[i]) {
                int k = dir == 1 || dir == 3 ? 3 - i : i;
                if (dir < 2) G.anim_from[l][k] = 2; else G.anim_from[k][l] = 2;
            }
        }
    }
    if (moved) {
        g_add();
        G.anim_t = farfa->ms();
        if (G.score > G.best) { G.best = G.score; farfa->reglage_ecrire("record", G.best); }
        if (!g_can_move()) G.over = 1;
    }
    return moved;
}
static couleur g_color(int v) {
    switch (v) {
    case 2: return HEXA(0xEEE4DA); case 4: return HEXA(0xEDE0C8); case 8: return HEXA(0xF2B179); case 16: return HEXA(0xF59563);
    case 32: return HEXA(0xF67C5F); case 64: return HEXA(0xF65E3B); case 128: return HEXA(0xEDCF72); case 256: return HEXA(0xEDCC61);
    case 512: return HEXA(0xEDC850); case 1024: return HEXA(0xEDC53F); case 2048: return HEXA(0xEDC22E);
    }
    return HEXA(0x3C3A32);
}
static void dessiner(Fenetre *f) {
    int W = farfa->fenetre_largeur(f), bxo = (W - BOARD) / 2;
    farfa->fond(HEXA(0xFAF8EF));
    farfa->texte(POLICE_ENORME, bxo, 14, HEXA(0x776E65), "2048");
    char s[32];
    int bx = W - bxo;
    for (int k = 0; k < 2; k++) {
        formater(s, "%d", k ? G.best : G.score);
        int bw = MAX(80, farfa->texte_largeur(POLICE_GRASSE, s) + 24);
        bx -= bw;
        farfa->rect_arrondi(bx, 16, bw, 50, 6, HEXA(0xBBADA0));
        center_text(POLICE_PETITE, bx, 21, bw, HEXA(0xEEE4DA), k ? "RECORD" : "SCORE");
        center_text(POLICE_GRASSE, bx, 39, bw, HEXA(0xFFFFFF), s);
        bx -= 8;
    }
    int ox = bxo, oy = GHEAD;
    farfa->rect_arrondi(ox, oy, BOARD, BOARD, 8, HEXA(0xBBADA0));
    unsigned t = farfa->ms() - G.anim_t;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            int cx = ox + TG + i * (TS + TG), cy = oy + TG + j * (TS + TG), v = G.g[j][i];
            farfa->rect_arrondi(cx, cy, TS, TS, 6, HEXA(0xCDC1B4));
            if (!v) continue;
            int s2 = TS;
            if (G.anim_from[j][i] == 1 && t < 140) s2 = TS * (40 + (int)t * 60 / 140) / 100;          /* apparition */
            else if (G.anim_from[j][i] == 2 && t < 140) s2 = TS + (int)(t < 70 ? t : 140 - t) * 12 / 70;   /* fusion */
            int d = (TS - s2) / 2;
            farfa->rect_arrondi(cx + d, cy + d, s2, s2, 6, g_color(v));
            formater(s, "%d", v);
            int p = v < 100 ? POLICE_ENORME : v < 1000 ? POLICE_GRANDE : POLICE_TITRE;
            couleur tc = v <= 4 ? HEXA(0x776E65) : HEXA(0xF9F6F2);
            if (s2 > TS / 2) farfa->texte(p, cx + (TS - farfa->texte_largeur(p, s)) / 2, cy + (TS - farfa->police_hauteur(p)) / 2 - 2, tc, s);
        }
    center_text(POLICE_PETITE, 0, oy + BOARD + 12, W, HEXA(0x8F7A66), "Flèches : déplacer les tuiles   •   N : nouvelle partie");
    if (G.over) overlay(ox, oy, BOARD, BOARD, "Partie terminée", "N ou clic : nouvelle partie");
    else if (G.won && !G.cont) overlay(ox, oy, BOARD, BOARD, "2048 !", "Clic : continuer   •   N : nouvelle partie");
}
static void clavier(Fenetre *f, const Touche *k) {
    int d = -1;
    if (k->code == TOUCHE_GAUCHE || k->car == 'q' || k->car == 'a') d = 0;
    else if (k->code == TOUCHE_DROITE || k->car == 'd') d = 1;
    else if (k->code == TOUCHE_HAUT || k->car == 'z' || k->car == 'w') d = 2;
    else if (k->code == TOUCHE_BAS || k->car == 's') d = 3;
    else if (k->car == 'n' || k->car == 'N' || k->code == TOUCHE_F2) { g_new(); farfa->fenetre_redessiner(f); return; }
    else if (k->code == TOUCHE_ECHAP) { farfa->fenetre_fermer(f); return; }
    if (d < 0 || G.over || (G.won && !G.cont)) return;
    if (g_move(d)) farfa->fenetre_redessiner(f);
}
static int souris(Fenetre *f, int ev, int mx, int my, int arg) {
    if (ev == SOURIS_APPUI) {
        if (G.over) { g_new(); return 1; }
        if (G.won && !G.cont) { G.cont = 1; return 1; }
    }
    (void)f; (void)mx; (void)my; (void)arg;
    return 0;
}
static void animer(Fenetre *f) {                /* animation des tuiles */
    int a = farfa->ms() - G.anim_t < 160;
    if (a || G.animating) farfa->fenetre_redessiner(f);
    G.animating = a;
}
static int fermer(Fenetre *f) { (void)f; G.win = 0; farfa->animation_rapide(0); return 1; }

enum { GA_NEW = 1, GA_CLOSE, GA_HELP };
static ElementMenu m_game[] = { { "Nouvelle partie\tF2", GA_NEW, 0 }, { "", 0, MENU_SEPARATEUR }, { "Quitter\tÉchap", GA_CLOSE, 0 } };
static ElementMenu m_help[] = { { "Règles du jeu", GA_HELP, 0 } };
static const Menu barre[] = { { "Partie", m_game, 3 }, { "Aide", m_help, 1 } };
static void menu(Fenetre *f, int id) {
    if (id == GA_CLOSE) { farfa->fenetre_fermer(f); return; }
    if (id == GA_HELP) {
        farfa->message(f, "2048", "Faites glisser les tuiles avec les flèches (ou Z Q S D).\nDeux tuiles identiques fusionnent.\nAtteignez la tuile 2048 !", MESSAGE_OK, 0, 0);
        return;
    }
    g_new(); farfa->fenetre_redessiner(f);
}
static const Rappels rappels = { dessiner, souris, clavier, fermer, 0, animer, menu, 0 };

void principal(int fichier) {
    (void)fichier;
    if (G.win) { farfa->fenetre_premier_plan(G.win); return; }
    G.best = farfa->reglage_lire("record", 0);
    G.win = farfa->fenetre_ouvrir("2048", BOARD + 64, GHEAD + BOARD + 44, &rappels, 0);
    if (!G.win) return;
    farfa->fenetre_menus(G.win, barre, 2);
    farfa->fenetre_limites(G.win, BOARD + 64, GHEAD + BOARD + 44, 0);
    farfa->animation_rapide(1);
    g_new();
}
