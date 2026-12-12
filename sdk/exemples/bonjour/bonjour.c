/* bonjour.c - premier exemple d'application FarfaOS */
#include "farfa.h"

static int clics;                       /* nombre de clics sur le bouton */
static int survol;                      /* la souris est-elle sur le bouton ? */

/* le bouton : x, y, largeur, hauteur */
#define BX 24
#define BY 90
#define BL 160
#define BH 36

static void dessiner(Fenetre *f) {
    const Theme *t = farfa->theme();
    farfa->fond(t->fond);                   /* fond de la fenêtre (coins arrondis respectés) */
    farfa->texte(POLICE_TITRE, 24, 20, t->texte, "Bonjour !");
    char s[64];
    formater(s, "Vous avez cliqué %d fois.", clics);
    farfa->texte(POLICE_NORMALE, 24, 58, t->texte2, s);
    farfa->bouton(BX, BY, BL, BH, "Cliquez ici", BOUTON_ACCENT | (survol ? BOUTON_SURVOL : 0));
}

static int souris(Fenetre *f, int evt, int x, int y, int arg) {
    int dessus = x >= BX && x < BX + BL && y >= BY && y < BY + BH;
    if (evt == SOURIS_APPUI && dessus) {
        clics++;
        if (clics == 10) farfa->notification("Dix clics !");
        return 1;                       /* 1 : FarfaOS redessine la fenêtre */
    }
    if (dessus != survol) { survol = dessus; return 1; }
    return 0;
}

static const Rappels rappels = { .dessiner = dessiner, .souris = souris };

void principal(int fichier) {
    farfa->fenetre_ouvrir("Bonjour", 360, 160, &rappels, 0);
}
