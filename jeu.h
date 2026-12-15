/* jeu.h - « kit jeux » des applications (mod_jeu.c) */
#ifndef JEU_H
#define JEU_H
#define JEU_MIROIR_H 1
#define JEU_MIROIR_V 2
#define JEU_LISSE    4
#define JEU_SANS  0
#define JEU_SERIF 1
#define JEU_MONO  2
#define JEU_GRAS  4
int  jeu_son_charger(int owner, const void *data, int n);       /* WAV ou MP3 -> numéro (> 0), 0 si illisible */
void jeu_son_liberer(int owner, int id);
int  jeu_son_jouer(int owner, int id, int vol, int loop);       /* -> voix (> 0) */
void jeu_son_arreter(int owner, int voix);                      /* 0 : toutes */
void jeu_son_regler(int owner, int voix, int vol);
int  jeu_son_joue(int owner, int voix);
int  jeu_musique(int owner, const void *data, int n, int loop, int vol, int copy);
void jeu_musique_arreter(int owner);
void jeu_musique_volume(int owner, int vol);
int  jeu_musique_joue(int owner);
void jeu_sprite(const unsigned *px, int iw, int ih, int sx, int sy, int sl, int sh,
                float cx, float cy, float dw, float dh, float angle, int flags, int opacity);
int  jeu_cible(unsigned *px, int w, int h);
void jeu_cible_fin(void);
int  jeu_cible_active(void);
int  jeu_texte(int x, int y, unsigned col, const char *s, int size, int style);
int  jeu_texte_largeur(const char *s, int size, int style);
int  jeu_texte_hauteur(int size, int style);
void jeu_fin_appli(int owner);
#endif
