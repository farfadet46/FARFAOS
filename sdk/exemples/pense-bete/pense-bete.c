/* pense-bete.c - deuxième exemple : zone de saisie, liste, fichier, menu contextuel */
#include "farfa.h"

#define MAXN 30                         /* nombre de notes au plus */
#define LIGNE 34                        /* hauteur d'une ligne de la liste */
static char notes[MAXN][128];
static int n, survol = -1, bouton_survol;
static Champ *champ;

/* --- enregistrement : une note par ligne dans le dossier de l'application --- */
static void enregistrer(void) {
    char *b = farfa->allouer(MAXN * 130), *p = b;
    if (!b) return;
    for (int i = 0; i < n; i++) { strcpy(p, notes[i]); p += strlen(p); *p++ = '\n'; }
    farfa->fichier_ecrire(farfa->dossier_donnees(), "notes.txt", b, p - b);
    farfa->liberer(b);
}
static void charger(void) {
    int t;
    char *b = farfa->fichier_lire(farfa->dossier_donnees(), "notes.txt", &t);
    if (!b) return;                     /* premier lancement : pas encore de fichier */
    for (int i = 0, d = 0; i <= t && n < MAXN; i++)
        if (i == t || b[i] == '\n') {
            int l = i - d < 127 ? i - d : 127;
            if (l > 0) { memcpy(notes[n], b + d, l); notes[n][l] = 0; n++; }
            d = i + 1;
        }
    farfa->liberer(b);
}
static void ajouter(void) {
    const char *t = farfa->champ_texte(champ);
    if (!t[0] || n >= MAXN) return;
    copier_chaine(notes[n++], t, 128);
    farfa->champ_definir(champ, "");
    enregistrer();
}
static void supprimer(int i) {
    for (int k = i; k < n - 1; k++) strcpy(notes[k], notes[k + 1]);
    n--;
    enregistrer();
}

/* --- dessin : zone de saisie et bouton en haut, liste dessous --- */
static void dessiner(Fenetre *f) {
    const Theme *t = farfa->theme();
    int l = farfa->fenetre_largeur(f);
    farfa->champ_dessiner(champ, 16, 16, l - 140, 34, 1);
    farfa->bouton(l - 112, 16, 96, 34, "Ajouter", BOUTON_ACCENT | (bouton_survol ? BOUTON_SURVOL : 0));
    if (!n) farfa->texte(POLICE_NORMALE, 16, 72, t->texte3, "Aucune note. Écrivez-en une puis appuyez sur Entrée.");
    for (int i = 0; i < n; i++) {
        int y = 66 + i * LIGNE;
        if (i == survol) farfa->rect_arrondi(8, y, l - 16, LIGNE - 2, 4, t->survol);
        farfa->cercle(24, y + LIGNE / 2, 3, t->accent);
        farfa->texte_tronque(POLICE_NORMALE, 38, y + 8, t->texte, notes[i], l - 60);
    }
}

/* --- menu du clic droit sur une note --- */
static int note_menu;
static ElementMenu elements[] = { { "Copier", 1, 0 }, { "Supprimer", 2, 0 } };
static void choix(int id, void *ctx) {
    Fenetre *f = ctx;
    if (id == 1) farfa->copier(notes[note_menu], -1);
    if (id == 2) supprimer(note_menu);
    farfa->fenetre_redessiner(f);
}
static int souris(Fenetre *f, int evt, int x, int y, int arg) {
    int l = farfa->fenetre_largeur(f);
    int i = y >= 66 ? (y - 66) / LIGNE : -1;
    if (i >= n) i = -1;
    int b = x >= l - 112 && x < l - 16 && y >= 16 && y < 50;
    if (evt == SOURIS_APPUI && b) { ajouter(); return 1; }
    if (evt == SOURIS_APPUI_DROIT && i >= 0) { note_menu = i; farfa->menu_contextuel(f, x, y, elements, 2, choix, f); return 0; }
    if (evt == SOURIS_SORTIE) { i = -1; b = 0; }
    if (i != survol || b != bouton_survol) { survol = i; bouton_survol = b; return 1; }
    (void)arg;
    return 0;
}
static void clavier(Fenetre *f, const Touche *t) {
    if (t->code == TOUCHE_ENTREE) ajouter();
    else farfa->champ_clavier(champ, t);
    farfa->fenetre_redessiner(f);
}
static int fermer(Fenetre *f) { (void)f; farfa->champ_liberer(champ); champ = 0; return 1; }
static const Rappels rappels = { .dessiner = dessiner, .souris = souris, .clavier = clavier, .fermer = fermer };

void principal(int fichier) {
    (void)fichier;
    n = 0;
    charger();
    champ = farfa->champ_creer(120);
    Fenetre *f = farfa->fenetre_ouvrir("Pense-bête", 420, 420, &rappels, 0);
    if (f) farfa->fenetre_limites(f, 320, 200, 1);
}
