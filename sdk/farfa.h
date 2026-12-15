/* farfa.h - SDK des applications FarfaOS
 *
 * Une application FarfaOS est un petit programme C compilé à part (fichier .fapp),
 * installé et mis à jour sans recompiler le système. Elle ne touche pas directement
 * au noyau : elle passe par la table de fonctions « farfa » que FarfaOS lui donne
 * au démarrage. Toutes les coordonnées de dessin sont relatives à l'intérieur de
 * la fenêtre (0, 0 = coin en haut à gauche, sous la barre de titre et les menus).
 *
 * Le texte est en UTF-8 (enregistrez vos fichiers .c en UTF-8).
 *
 * Règle de compatibilité : FarfaOS n'enlève et ne déplace jamais une fonction de
 * cette table ; les nouvelles fonctions sont ajoutées à la fin. Une application
 * compilée pour la version N de l'API marche sur toutes les versions suivantes.
 */
#ifndef FARFA_H
#define FARFA_H

#define FARFA_API_VERSION 4                   /* 2 : ressources (v02.039) ; 3 : kit jeux (v02.040) ; 4 : JSON (v02.041) */

typedef unsigned int couleur;                 /* 0xAARRGGBB */
#define RVB(r, v, b)      (0xFF000000u | ((unsigned)(r) << 16) | ((unsigned)(v) << 8) | (unsigned)(b))
#define RVBA(r, v, b, a)  (((unsigned)(a) << 24) | ((unsigned)(r) << 16) | ((unsigned)(v) << 8) | (unsigned)(b))
#define HEXA(x)           (0xFF000000u | (unsigned)(x))

typedef struct window Fenetre;                /* fenêtre (opaque) */
typedef struct champ Champ;                   /* zone de saisie de texte (opaque) */

/* ---------- événements ---------- */
enum { SOURIS_APPUI = 1, SOURIS_RELACHE, SOURIS_DEPLACE, SOURIS_APPUI_DROIT, SOURIS_MOLETTE, SOURIS_SORTIE };
/* SOURIS_APPUI : arg = 1 (simple clic) ou 2 (double clic) ; SOURIS_MOLETTE : arg = +1 / -1 crans */

typedef struct {
    unsigned short code;                      /* TOUCHE_... pour les touches spéciales, sinon le caractère */
    unsigned char car;                        /* caractère tapé (Latin-1 : é = 0xE9), 0 si aucun */
    unsigned char mods;                       /* MOD_MAJ | MOD_CTRL | MOD_ALT ... */
} Touche;
enum {
    TOUCHE_ENTREE = 13, TOUCHE_RETOUR = 8, TOUCHE_TAB = 9, TOUCHE_ECHAP = 27,
    TOUCHE_HAUT = 0x100, TOUCHE_BAS, TOUCHE_GAUCHE, TOUCHE_DROITE, TOUCHE_DEBUT, TOUCHE_FIN,
    TOUCHE_PGPREC, TOUCHE_PGSUIV, TOUCHE_INSER, TOUCHE_SUPPR,
    TOUCHE_F1, TOUCHE_F2, TOUCHE_F3, TOUCHE_F4, TOUCHE_F5, TOUCHE_F6, TOUCHE_F7, TOUCHE_F8,
    TOUCHE_F9, TOUCHE_F10, TOUCHE_F11, TOUCHE_F12
};
/* touches pour touche_enfoncee() (en plus des TOUCHE_..., de ' ' et des lettres) */
enum { TOUCHE_MAJ = 0x200, TOUCHE_CTRL, TOUCHE_ALT };
#define MOD_MAJ   1
#define MOD_CTRL  2
#define MOD_ALT   4
#define MOD_ALTGR 8

/* ---------- polices ---------- */
enum { POLICE_NORMALE, POLICE_GRASSE, POLICE_PETITE, POLICE_TITRE, POLICE_GRANDE, POLICE_ENORME, POLICE_FIXE };
/* POLICE_ENORME (38 pixels) ne contient que les chiffres et « , . - + : % / » (scores, horloges) :
 * un autre texte est écrit avec POLICE_GRANDE. */

/* ---------- boutons (état) et menus ---------- */
#define BOUTON_SURVOL  1
#define BOUTON_APPUI   2
#define BOUTON_ACCENT  4                      /* bouton principal, couleur d'accent */
#define BOUTON_INACTIF 8

typedef struct { const char *texte; int id; int drapeaux; } ElementMenu;
#define MENU_SEPARATEUR 1                     /* drapeaux */
#define MENU_INACTIF    2
#define MENU_COCHE      4                     /* « texte\tCtrl+N » : raccourci affiché à droite */
typedef struct { const char *titre; ElementMenu *elements; int n; } Menu;

/* ---------- boîtes de message ---------- */
#define MESSAGE_OK      0
#define MESSAGE_OUI_NON 2
#define MESSAGE_OK_ANNULER 3
enum { REPONSE_ANNULER = 0, REPONSE_OK = 1, REPONSE_OUI = 1, REPONSE_NON = 2 };

/* ---------- dossiers personnels ---------- */
enum { DOSSIER_BUREAU, DOSSIER_DOCUMENTS, DOSSIER_IMAGES, DOSSIER_MUSIQUE, DOSSIER_VIDEOS, DOSSIER_TELECHARGEMENTS };
#define DOSSIER_RACINE 0xFFFF                 /* Ce PC */

typedef struct { int annee, mois, jour, heure, minute, seconde; } Date;
typedef struct { int largeur, hauteur; couleur *pixels; } Image;

typedef struct {
    int sombre;                               /* thème sombre ? */
    couleur texte, texte2, texte3;            /* texte normal, secondaire, discret */
    couleur fond, cote, bordure;              /* fond de fenêtre, volets, bordures */
    couleur accent, accent_survol, sur_accent;/* couleur d'accent ; texte posé dessus */
    couleur selection, survol, separateur;
    couleur carte, bordure_carte;             /* cartes (comme dans les Paramètres) */
    couleur champ, bordure_champ;             /* zones de saisie */
    couleur controle, controle_survol, controle_appui, bordure_controle, accent_appui;   /* boutons */
} Theme;

/* ---------- JSON (API 4) ---------- */
enum { JSON_NUL, JSON_FAUX, JSON_VRAI, JSON_NOMBRE, JSON_TEXTE, JSON_TABLEAU, JSON_OBJET };
typedef struct Json {
    int type;                                 /* JSON_... */
    double nombre;                            /* JSON_NOMBRE (1 pour JSON_VRAI) */
    long long entier; int est_entier;         /* nombre entier écrit sans point : valeur exacte */
    char *texte;                              /* JSON_TEXTE : UTF-8 terminé par 0 */
    int n;                                    /* éléments d'un tableau ou d'un objet ; longueur d'un texte */
    struct Json **elements;                   /* JSON_TABLEAU et JSON_OBJET : elements[0 .. n-1] */
    char **cles;                              /* JSON_OBJET : cles[i] est le nom de elements[i] */
    int capacite;                             /* interne */
} Json;

/* Ce que FarfaOS appelle dans votre application (laissez NULL ce qui ne sert pas) */
typedef struct {
    void (*dessiner)(Fenetre *f);                             /* tout redessiner */
    int  (*souris)(Fenetre *f, int evt, int x, int y, int arg); /* renvoie 1 pour redessiner */
    void (*clavier)(Fenetre *f, const Touche *t);
    int  (*fermer)(Fenetre *f);                               /* 0 pour refuser la fermeture */
    void (*seconde)(Fenetre *f);                              /* chaque seconde */
    void (*animer)(Fenetre *f);                               /* très souvent (jeux, animations) */
    void (*menu)(Fenetre *f, int id);                         /* élément de la barre de menus choisi */
    void (*preparer_menu)(Fenetre *f);                        /* juste avant l'ouverture d'un menu */
} Rappels;

/* ---------- la table de fonctions ---------- */
typedef struct farfa_api {
    unsigned taille, version;                 /* taille de la table, version de l'API */

    /* fenêtres */
    Fenetre *(*fenetre_ouvrir)(const char *titre, int largeur, int hauteur, const Rappels *r, void *donnees);
    void (*fenetre_fermer)(Fenetre *f);
    void (*fenetre_redessiner)(Fenetre *f);
    void (*fenetre_titre)(Fenetre *f, const char *titre);
    void *(*fenetre_donnees)(Fenetre *f);
    int (*fenetre_largeur)(Fenetre *f);
    int (*fenetre_hauteur)(Fenetre *f);
    void (*fenetre_dimensions)(Fenetre *f, int largeur, int hauteur);
    void (*fenetre_limites)(Fenetre *f, int largeur_min, int hauteur_min, int redimensionnable);
    void (*fenetre_menus)(Fenetre *f, const Menu *menus, int n);
    void (*fenetre_premier_plan)(Fenetre *f);
    int (*fenetre_active)(Fenetre *f);

    /* dessin (pendant dessiner) */
    void (*rect)(int x, int y, int l, int h, couleur c);
    void (*rect_arrondi)(int x, int y, int l, int h, int rayon, couleur c);
    void (*contour_arrondi)(int x, int y, int l, int h, int rayon, couleur c);
    void (*cercle)(int cx, int cy, int rayon, couleur c);
    void (*anneau)(int cx, int cy, int rayon, int epaisseur, couleur c);
    void (*ligne)(float x0, float y0, float x1, float y1, float epaisseur, couleur c);
    int (*texte)(int police, int x, int y, couleur c, const char *s);          /* renvoie x après le texte */
    int (*texte_largeur)(int police, const char *s);
    int (*texte_tronque)(int police, int x, int y, couleur c, const char *s, int largeur_max);
    int (*police_hauteur)(int police);
    void (*image)(const couleur *pixels, int l, int h, int x, int y, int opacite); /* opacité 0 à 255 */
    void (*decoupe)(int x, int y, int l, int h);  /* ne dessiner que dans ce rectangle */
    void (*decoupe_fin)(void);
    const Theme *(*theme)(void);
    void (*fond)(couleur c);                  /* remplit l'intérieur de la fenêtre (coins arrondis respectés) */

    /* composants */
    void (*bouton)(int x, int y, int l, int h, const char *texte, int etat);
    void (*case_cocher)(int x, int y, int cochee, int survol);
    void (*interrupteur)(int x, int y, int actif, int survol);
    void (*option)(int x, int y, int choisie, int survol);
    void (*carte)(int x, int y, int l, int h);
    void (*barre_defilement)(int x, int y, int h, int total, int visible, int position);
    Champ *(*champ_creer)(int longueur_max);
    void (*champ_liberer)(Champ *c);
    void (*champ_dessiner)(Champ *c, int x, int y, int l, int h, int actif);
    int (*champ_clavier)(Champ *c, const Touche *t);                         /* 1 si le texte a changé */
    const char *(*champ_texte)(Champ *c);
    void (*champ_definir)(Champ *c, const char *texte);

    /* boîtes de dialogue (les réponses arrivent dans le rappel) */
    void (*message)(Fenetre *f, const char *titre, const char *texte, int boutons,
                    void (*rappel)(int reponse, void *ctx), void *ctx);
    void (*saisie)(Fenetre *f, const char *titre, const char *invite, const char *defaut,
                   void (*rappel)(int ok, const char *texte, void *ctx), void *ctx);
    void (*choisir_fichier)(Fenetre *f, int enregistrer, int dossier, const char *nom,
                            void (*rappel)(int ok, int dossier, const char *nom, void *ctx), void *ctx);
    void (*menu_contextuel)(Fenetre *f, int x, int y, const ElementMenu *elements, int n,
                            void (*rappel)(int id, void *ctx), void *ctx);
    void (*notification)(const char *texte);

    /* fichiers : un élément (fichier ou dossier) est désigné par un numéro */
    int (*dossier_personnel)(int quel);       /* DOSSIER_DOCUMENTS... */
    int (*dossier_donnees)(void);             /* dossier caché propre à l'application */
    int (*element_trouver)(int dossier, const char *nom);        /* -1 si absent */
    int (*dossier_lister)(int dossier, int *elements, int max);
    const char *(*element_nom)(int e);
    int (*element_est_dossier)(int e);
    unsigned (*element_taille)(int e);
    int (*element_parent)(int e);
    void *(*fichier_lire)(int dossier, const char *nom, int *taille);  /* à libérer ; NULL si erreur */
    int (*fichier_ecrire)(int dossier, const char *nom, const void *donnees, int taille); /* -1 si erreur */
    int (*dossier_creer)(int dossier, const char *nom);
    int (*element_supprimer)(int e);          /* va dans la Corbeille */
    const char *(*erreur_fichier)(void);      /* message de la dernière erreur */
    void (*ouvrir)(int e);                    /* comme un double-clic dans l'Explorateur */

    /* réglages de l'application (nombres gardés entre deux démarrages) */
    int (*reglage_lire)(const char *cle, int defaut);
    void (*reglage_ecrire)(const char *cle, int valeur);

    /* mémoire, texte */
    void *(*allouer)(unsigned taille);        /* NULL si la mémoire manque */
    void (*liberer)(void *p);
    int (*formater_va)(char *tampon, const char *format, __builtin_va_list args);

    /* temps, hasard */
    unsigned (*ms)(void);                     /* millisecondes (précises) */
    void (*date)(Date *d);
    unsigned (*hasard)(void);
    void (*animation_rapide)(int oui);        /* horloge à 182 Hz pour les jeux (pensez à remettre 0) */

    /* presse-papiers */
    void (*copier)(const char *texte, int n); /* n = -1 : jusqu'au zéro final */
    const char *(*coller)(int *n);

    /* images (PNG, JPEG, GIF, BMP) */
    Image *(*image_charger)(int dossier, const char *nom);
    void (*image_liberer)(Image *im);

    /* son */
    void (*son_bip)(int frequence, int duree_ms);

    /* système */
    const char *(*version_systeme)(void);
    int (*ecran_largeur)(void);
    int (*ecran_hauteur)(void);

    /* ---------- API 2 (FarfaOS v02.039) ---------- */
    /* ressources : fichiers rangés dans le paquet (ligne « ressources = dossier » de application.txt).
     * Le nom est le chemin dans ce dossier, avec « / » : "images/heros.png" (majuscules indifférentes).
     * ressource() ne recopie rien : le pointeur reste valable tant que l'application est ouverte. */
    const void *(*ressource)(const char *nom, int *taille);   /* NULL si absente */
    Image *(*ressource_image)(const char *nom);               /* PNG, JPEG, GIF, BMP ; à libérer (image_liberer) */
    int (*ressource_nombre)(void);
    const char *(*ressource_nom)(int i);                      /* 0 <= i < ressource_nombre() */

    /* ---------- API 3 (FarfaOS v02.040) : kit jeux ---------- */
    /* clavier : la touche est-elle maintenue enfoncée ? (0 si la fenêtre de l'application n'est pas
     * au premier plan). code : TOUCHE_HAUT..., ' ', une lettre ('z' : touche Z de l'AZERTY),
     * TOUCHE_MAJ, TOUCHE_CTRL, TOUCHE_ALT. À lire dans animer() pour déplacer un personnage. */
    int (*touche_enfoncee)(int code);
    /* sons : WAV (PCM 8, 16, 24 bits ou flottant) ou MP3, décodés au chargement ; jusqu'à 12 en même
     * temps, mélangés. Volume 0 à 100. Les sons s'arrêtent à la fermeture de l'application. */
    int (*son_charger)(const void *donnees, int taille);      /* -> numéro du son (> 0), 0 si illisible */
    void (*son_liberer)(int son);
    int (*son_jouer)(int son, int volume, int boucle);        /* -> numéro de voix (> 0), 0 si impossible */
    void (*son_arreter)(int voix);                            /* 0 : toutes les voix de l'application */
    void (*son_volume)(int voix, int volume);
    int (*son_en_cours)(int voix);
    /* musique : MP3 ou WAV lu au fil de l'eau (les données doivent rester valables : une ressource) */
    int (*musique_jouer)(const void *donnees, int taille, int boucle, int volume);  /* 0 si illisible */
    void (*musique_arreter)(void);
    void (*musique_volume)(int volume);
    /* sprite : partie (sx, sy, sl, sh) d'une image (sl = 0 : toute l'image), dessinée centrée sur
     * (cx, cy), en largeur x hauteur pixels, tournée de angle degrés (sens des aiguilles d'une montre) */
    void (*sprite)(const Image *im, int sx, int sy, int sl, int sh, float cx, float cy,
                   float largeur, float hauteur, float angle, int drapeaux, int opacite);
    /* dessiner dans une image (décor préparé une fois, carte d'un niveau...) : entre ces deux appels,
     * les fonctions de dessin écrivent dans l'image ((0, 0) = son coin). Les pixels touchés deviennent
     * opaques ; les autres gardent leur transparence. */
    int (*dessiner_dans)(Image *im);
    void (*dessiner_dans_fin)(void);
    /* grand texte : polices TrueType (Liberation) de 6 à 200 pixels ; style TEXTE_SANS, TEXTE_SERIF
     * ou TEXTE_MONO, + TEXTE_GRAS ; y = haut du texte ; renvoie x après le texte */
    int (*grand_texte)(int x, int y, couleur c, const char *s, int taille, int style);
    int (*grand_texte_largeur)(const char *s, int taille, int style);
    int (*grand_texte_hauteur)(int taille, int style);

    /* ---------- API 4 (FarfaOS v02.041) : JSON ---------- */
    /* lire : taille -1 = jusqu'au zéro final ; NULL si le texte est incorrect, avec la raison en
     * français dans erreur (« JSON, ligne 3, colonne 12 : virgule ou } attendue »). À libérer. */
    Json *(*json_lire)(const char *texte, int taille, char *erreur, int taille_erreur);
    void (*json_liberer)(Json *j);
    Json *(*json_champ)(const Json *objet, const char *cle);   /* NULL si absent */
    /* écrire : texte à libérer (liberer) ; indentation : espaces par niveau, 0 = sur une ligne */
    char *(*json_ecrire)(const Json *j, int indentation);
    /* construire : json_ajouter donne la valeur au conteneur (qui la libérera) ; cle ignorée pour un tableau */
    Json *(*json_nouveau)(int type);                          /* JSON_NUL, _VRAI, _FAUX, _TABLEAU, _OBJET */
    Json *(*json_nombre)(double v);
    Json *(*json_entier)(long long v);
    Json *(*json_texte)(const char *s);
    int (*json_ajouter)(Json *conteneur, const char *cle, Json *valeur);   /* 0, ou -1 si impossible */
} FarfaAPI;
#define SPRITE_MIROIR_H 1                     /* drapeaux de sprite() */
#define SPRITE_MIROIR_V 2
#define SPRITE_LISSE    4                     /* agrandissement lissé (sinon : gros pixels nets) */
#define TEXTE_SANS  0
#define TEXTE_SERIF 1
#define TEXTE_MONO  2
#define TEXTE_GRAS  4

/* Fourni par farfa_rt.c : la table donnée par FarfaOS */
extern const FarfaAPI *farfa;

/* Écrite par vous : appelée au lancement de l'application.
 * fichier : élément à ouvrir (double-clic sur un fichier associé), ou -1 */
void principal(int fichier);

/* ---------- petites fonctions de chaînes (farfa_rt.c) ---------- */
typedef unsigned int taille_t;
void *memcpy(void *d, const void *s, taille_t n);
void *memmove(void *d, const void *s, taille_t n);
void *memset(void *d, int c, taille_t n);
int memcmp(const void *a, const void *b, taille_t n);
taille_t strlen(const char *s);
char *strcpy(char *d, const char *s);
char *strcat(char *d, const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, taille_t n);
void copier_chaine(char *d, const char *s, int taille);   /* copie sûre, toujours terminée */
int formater(char *tampon, const char *format, ...);       /* comme sprintf : %d %u %x %X %s %c %% */
int nombre(const char *s);                                 /* comme atoi */

#endif
