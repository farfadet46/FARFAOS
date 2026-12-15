/* ui.h - bureau, fenêtres, thème, composants et applications de FarfaOS */
#ifndef UI_H
#define UI_H
#include "gfx.h"

/* ---------- configuration (enregistrée sur le disque) ---------- */
struct config {
    char magic[4];
    u16 w, h;                   /* résolution */
    u8 dark, accent, wallpaper, mspeed, cursize, dbl, wheel, lock;
    u8 saver;                   /* économiseur d'écran : modèle */
    u8 saver_min;               /* délai en minutes (0 : 5 min, 255 : jamais) */
    u8 saver_lock;              /* écran de verrouillage au retour */
    u8 tb_left;                 /* barre des tâches alignée à gauche */
    u32 best2048;               /* meilleurs scores des jeux */
    u16 best_mines[3];          /* secondes, par niveau (0 : aucun) */
    u16 best_snake;
    /* mot de passe de session (session.c) : empreinte salée, jamais le mot de passe lui-même */
    u8 pw_set;
    u8 pw_salt[16];
    u8 pw_hash[32];
    char pw_hint[64];
    /* historique du presse-papiers : désactivé, taille (0 : 25, 1 : 10, 2 : 50), conservé au redémarrage */
    u8 clip_off, clip_max, clip_keep;
    /* sons d'interface : activés par défaut, profil de tonalité (0 doux, 1 vif) */
    u8 ui_sounds, ui_sound_style;
    char ui_sound_wav[3][64];       /* WAV optionnel par type d’événement, chemin absolu */
    /* réglages rapides (à côté de l'horloge) : luminosité baissée de qs_dim %, éclairage nocturne,
     * ne pas déranger, réseau coupé, son coupé, volume (0 : 80 par défaut, sinon volume + 1) */
    u8 qs_dim, qs_night, qs_dnd, qs_nonet, qs_mute, qs_vol;
};
extern struct config cfg;
/* son (hda.c) */
extern int audio_volume, audio_mute;
extern int net_off;                     /* réseau désactivé (réglages rapides) */
void video_filter(int dim, int night);  /* luminosité baissée de dim %, éclairage nocturne */
void notify(const char *t);             /* notification du système (masquée en mode Ne pas déranger) */
extern char audio_name[64];
void audio_init(void);
int audio_present(void);
int audio_space(void);                  /* échantillons stéréo (48 kHz, 16 bits) qu'on peut écrire */
void audio_write(const s16 *lr, int frames);
void audio_poll(void);
void audio_flush(void);
u32 audio_queued_ms(void);
void audio_ui_event(int event);        /* 0 fenêtre, 1 notification, 2 erreur, 3 session */
void audio_tone(int hz, int ms);        /* note douce (bip des applications) */
const char *audio_log(void);
u32 clock_ms(void);                     /* millisecondes précises */
/* applications du module complémentaire (mod_*.c) */
void photos_open(int e);
void media_open(int e);
void mines_open(void);
void g2048_open(void);
void snake_open(void);
int is_image_name(const char *n);
int is_media_name(const char *n);
/* module complémentaire : images, son, vidéo (ext.c) */
extern int ext_ok;
extern const char *ext_err;
void ext_load(void);
/* mot de passe de session (session.c) */
int pw_check(const char *pw);
void pw_set(const char *pw, const char *hint);
void pw_clear(void);
/* économiseur d'écran (saver.c) */
#define NSAVERS 4
extern const char *saver_names[NSAVERS];
int saver_delay_min(void);
int saver_step_delay(int dir);
int saver_active(void);
int saver_ignoring(void);
void saver_start(int preview);
int saver_stop(void);
int saver_tick(void);
void saver_draw(void);
void saver_thumb(int kind, int x, int y, int w, int h);   /* vignette des Paramètres */
void cfg_load(void);
extern int cfg_found;
void cfg_save(void);

/* ---------- thème ---------- */
struct theme {
    int dark;
    color text, text2, text3, win, side, border, ctl, ctl_hover, ctl_press, ctl_border,
          field, field_border, accent, accent_hover, accent_press, on_accent, sel, hover,
          press, sep, taskbar, menu, card, card_border;
};
extern struct theme T;
#define NACCENTS 6
#define NWALLS 4
extern const char *accent_names[NACCENTS];
extern const char *wall_names[NWALLS];
color accent_color(int i, int dark);
void theme_apply(void);
void wallpaper_build(void);
void wallpaper_thumb(int idx, int dark, u32 *out, int w, int h);
extern u32 *wallpaper, *wall_blur;
extern int wall_gen;

/* ---------- fenêtres ---------- */
#define TITLE_H 32
#define TASKBAR_H 48
enum { EV_DOWN = 1, EV_UP, EV_MOVE, EV_RDOWN, EV_WHEEL, EV_LEAVE };
struct window;
struct winops {
    void (*draw)(struct window *w);
    int (*mouse)(struct window *w, int ev, int x, int y, int arg);  /* 1 = à redessiner */
    void (*key)(struct window *w, struct key_event *k);
    int (*close)(struct window *w);         /* 0 = refuser la fermeture */
    void (*tick)(struct window *w);         /* chaque seconde */
    void (*poll)(struct window *w);         /* à chaque tour de la boucle (lecture, animation, jeux) */
    int (*drop)(struct window *w, int x, int y);   /* glisser-déposer : dossier de destination sous (x, y), -2 corbeille, -1 aucun */
};
struct window {
    int used, app, modal;
    int x, y, w, h, minw, minh;
    int max, min, resizable;
    int snapped;                            /* collée sur une moitié de l'écran (taille d'avant dans saved) */
    struct rect saved;
    char title[96];
    int icon;
    const struct winops *ops;
    void *data;
    struct window *owner;                   /* fenêtre parente d'une boîte modale */
    u32 *cache;                             /* image de la fenêtre (sans l'ombre), redessinée seulement si besoin */
    int cw, ch;                             /* taille de cette image */
    struct rect cd;                         /* partie à redessiner (coordonnées de la fenêtre ; w = 0 : rien) */
    struct menubar *mbar;                   /* barre de menus (ou NULL) */
};
/* zone cliente (coordonnées écran) */
#define CX(w) ((w)->x)
#define CY(w) ((w)->y + TITLE_H)
#define CW(win_) ((win_)->w)
#define CH(win_) ((win_)->h - TITLE_H)

struct window *win_create(int app, const char *title, int icon, int w, int h, const struct winops *ops, void *data);
void win_close(struct window *w);
void win_focus(struct window *w);
void win_invalidate(struct window *w);
void win_set_title(struct window *w, const char *t);
void win_maximize_toggle(struct window *w);
void win_set_client_size(struct window *w, int cw, int ch);   /* sans titre ni barre de menus */
void win_invalidate_frame(struct window *w);   /* fenêtre et ombre (après un changement de taille) */
struct window *win_focused(void);
struct window *win_find_app(int app);
int win_count_app(int app);
void invalidate(int x, int y, int w, int h);
void invalidate_all(void);
void invalidate_screen(void);           /* tout l'écran, sans redessiner le contenu des fenêtres */
extern int mouse_x, mouse_y, mouse_btn;
extern u32 now_ms;
void desktop_run(void);
void screen_resized(void);
void show_toast(const char *text);
void wm_flush(void);

/* menu contextuel */
struct menu_item { const char *label; int id; int flags; };
#define MI_SEP 1
#define MI_OFF 2
#define MI_CHECK 4                  /* coche devant l'élément ; « libellé\traccourci » : raccourci à droite */
/* barre de menus d'une fenêtre (Fichier, Édition, Affichage...) : dessinée par le gestionnaire de fenêtres
 * au-dessus de la zone cliente ; l'application voit une zone cliente plus petite (CY et CH décalés) */
#define MBAR_H 30
struct mbar_menu { const char *title; struct menu_item *items; int n; };
struct menubar {
    const struct mbar_menu *m; int nm;
    void (*cb)(int id, void *ctx);          /* élément choisi */
    void (*prepare)(void *ctx);             /* juste avant l'ouverture : griser, cocher */
    void *ctx;
    int hover, open;
};
void menu_open(int x, int y, const struct menu_item *items, int n, void (*cb)(int id, void *ctx), void *ctx);

/* boîtes de dialogue (fenêtres modales) */
#define MB_OK 0
#define MB_YESNO 1
#define MB_YESNOCANCEL 2
#define MB_OKCANCEL 3
enum { R_CANCEL = 0, R_OK = 1, R_YES = 1, R_NO = 2 };
void msgbox(struct window *owner, const char *title, const char *text, int buttons,
            void (*cb)(int r, void *ctx), void *ctx);
void inputbox_secret(struct window *owner, const char *title, const char *prompt,
                     void (*cb)(int, const char *, void *), void *ctx);   /* saisie masquée */
void inputbox(struct window *owner, const char *title, const char *prompt, const char *init,
              void (*cb)(int ok, const char *text, void *ctx), void *ctx);
void inputbox_long(struct window *owner, const char *title, const char *prompt, const char *init,
                   void (*cb)(int ok, const char *text, void *ctx), void *ctx);   /* texte jusqu'à 127 caractères */
void filedlg(struct window *owner, int save, int dir, const char *name,
             void (*cb)(int ok, int dir, const char *name, void *ctx), void *ctx);

/* ---------- composants ---------- */
#define UI_HOVER 1
#define UI_PRESS 2
#define UI_ACCENT 4
#define UI_OFF 8
#define UI_FOCUS 16
void ui_button(int x, int y, int w, int h, const char *label, int flags);
void ui_icon_button(int x, int y, int w, int h, int icon, const char *label, int flags);
void ui_field(int x, int y, int w, int h, const char *text, int focused, int caret, const char *hint);
void ui_toggle(int x, int y, int on, int hover);
void ui_radio(int x, int y, int on, int hover);
void ui_check(int x, int y, int on, int hover);
void ui_scrollbar(int x, int y, int h, int total, int visible, int pos);
void ui_card(int x, int y, int w, int h);
void ui_glyph_chevron(int x, int y, int dir, color c);
void ui_glyph_x(int cx, int cy, int s, color c);
int ui_hit(int mx, int my, int x, int y, int w, int h);

/* champ de saisie d'une ligne (Latin-1) */
struct ledit { char buf[128]; int len, caret, max, sel, secret; };   /* secret : mot de passe (caractères masqués) */   /* sel : caractères sélectionnés depuis le début */
void ledit_set(struct ledit *e, const char *s);
/* Ctrl sans Alt (Ctrl+Alt vaut AltGr, comme sous Windows) */
#define CTRL_ONLY(k) (((k)->mods & MOD_CTRL) && !((k)->mods & (MOD_ALT | MOD_ALTGR)))
int ledit_key(struct ledit *e, struct key_event *k);
void ledit_paste(struct ledit *e);
void clip_set(const char *s, int n);          /* presse-papiers texte commun (n < 0 : chaîne) */
const char *clip_get(int *n);
extern int clip_seq;
/* historique du presse-papiers (clipboard.c) */
int cliphist_enabled(void), cliphist_limit(void), cliphist_count(void);
const char *cliphist_get(int i, int *n, struct datetime *when);
void cliphist_add(const char *s, int n), cliphist_del(int i), cliphist_clear(void), cliphist_trim(void);
void cliphist_load(void), cliphist_save(void), cliphist_tick(void);
void clip_panel_toggle(void);
/* glisser-déposer de fichiers (wm.c) : une application commence un glisser sur un élément */
void dnd_begin(int entry);
int dnd_active(void);
int kbd_mods(void);                     /* touches Maj, Ctrl, Alt enfoncées maintenant */   /* 1 si modifié */
int word_class(u8 c);
int word_left(const char *s, int p);
int word_right(const char *s, int len, int p);
void ledit_select_stem(struct ledit *e);                /* sélectionne le nom sans l'extension */
void ui_ledit(int x, int y, int w, int h, struct ledit *e, int focused);

/* ---------- applications ---------- */
enum { APP_FILES, APP_NOTEPAD, APP_PAINT, APP_TERM, APP_CALC, APP_CALENDAR, APP_CLOCK, APP_TASKMGR, APP_SETTINGS,
       APP_INSTALL, APP_WEB, APP_PHOTOS, APP_MEDIA, APP_MINES, APP_2048, APP_SNAKE, APP_MAIL, APP_APPS, APP_LUAIDE, APP_PDF, NAPPS, APP_DIALOG = 999 };   /* boîtes de dialogue : hors des numéros d'applications */
/* Calculatrice, Horloge, Démineur, 2048 et Serpent sont devenues des applications installables :
 * leurs anciens numéros (APP_CALC...) restent pour les épingles et le Terminal, et lancent l'application. */
extern const char *app_names[NAPPS];
extern const int app_icons[NAPPS];
/* applications installables (mod_apps.c, module) : numéros APP_X0 + i, icônes IC_EXT + i */
#define APP_X0 64
#define XAPP_MAX 48
#define NAPPS_ALL (APP_X0 + XAPP_MAX)
const char *app_name(int a);            /* NULL si ce numéro n'est pas une application */
int app_icon(int a);
const char *app_moved(int a);           /* identifiant de l'application installable qui remplace a, ou NULL */
struct xapp_pkg { const u8 *p; u32 n; };     /* applications intégrées (mod_apps_data.c, produit par build.sh) */
void xapps_init(void);
int xapp_n(void);
const char *xapp_label(int i);          /* NULL si désinstallée */
const char *xapp_ident(int i);          /* NULL aussi pour les essais de l'Atelier Lua */
int xapp_listed(int i);                 /* à montrer dans le menu Démarrer et le gestionnaire */
int xapp_category(int i);               /* 1 bureautique ... 5 système */
int xapp_find(const char *id);
void xapp_run(int i, int file);
int xapp_for_file(int e);
void xapp_install_prompt(int e);
void apps_open(void);
void luaide_open(int e);                /* Atelier Lua (module) : e = fichier .lua ou -1 */
void pdfview_open(int e);               /* Lecteur PDF (module) : e = fichier .pdf ou -1 */
void app_launch(int app);
void files_open(int dir);
void notepad_open(int entry);           /* -1 = nouveau document */
void notepad_open_name(int dir, const char *name);
int notepad_unsaved(void);
void term_open(void);
void term_open_at(int dir);
void term_blink(void);
void clock_fast(void);
void calc_open(void);
void settings_open(int page);
void clock_open(void);
void paint_open(int entry);             /* -1 = nouvelle image */
int paint_unsaved(void);
u32 paint_mem(void), notepad_mem(void), term_mem(void), settings_mem(void);   /* octets réservés */
void taskmgr_open(void);
void calendar_open(void);
void install_open(void);
void disk_describe(int d, char *o);            /* « Disque 2 — 14,9 Go (USB) \n contenu » */
int disk_formattable(int d);
int disk_format(int d, const char *label, void (*prog)(int pct), char *err, int errmax);
void format_dialog(struct window *parent, int d);
void vfs_disk_labels(int d, char *out, int max);
void web_open(const char *url);
/* éléments épinglés à la barre des tâches (pins.c) */
#define PIN_MAX 16
#define PIN_PATH 200
enum { PIN_APP, PIN_FILE, PIN_XAPP };            /* PIN_XAPP : application installable (path = identifiant) */
struct pin { u8 kind, app; char path[PIN_PATH]; int e; u32 at; };
int pin_count(void);
struct pin *pin_get(int i);
int pin_resolve(int i);
void pins_touch(void);
const char *pin_label(int i);
void pins_save(void), pins_load(void), pins_reset(void);
int pin_find_app(int app), pin_find_entry(int e), pin_add_app(int app), pin_add_entry(int e);
void pin_remove(int i);
void pin_move(int from, int to);
void entry_path(int e, char *out, int max);
void taskbar_pin_toggle(int e);         /* épingler ou détacher un fichier ou un dossier */
void taskbar_changed(void);
int png_save(int dir, const char *name, const u32 *px, int w, int h);   /* module */
int zip_extract(int zip, int parent, char *err);   /* mod_zip.c : nouveau dossier, ou -1 */
int zip_create(int e, int dir, char *err);         /* « nom.zip » dans dir, ou -1 */
void zip_prompt(int e);                             /* « Extraire tout ? » puis ouvre le dossier */
int need_ext(void);                                 /* module complémentaire chargé (sinon message) */
void mail_open(void);
u32 mail_mem(void);
void install_step(void);              /* installation en cours : une étape (boucle du bureau) */
int install_busy(void);
void tm_sample(void);                  /* mesures du Gestionnaire des tâches (chaque seconde) */
extern u64 idle_cycles;                 /* cycles passés en attente (hlt) */
void desktop_changed(void);
void files_refresh_all(void);

/* ---------- système de fichiers (fs.c) ---------- */
#define FS_ROOT 0xFFFF
#define FS_NAME 40
#define FS_NENT 4000
struct fs_entry {
    char name[FS_NAME];
    u16 parent;
    u8 flags;                   /* FS_F_* */
    u8 pad;
    u32 first;                  /* premier bloc */
    u32 size;
    u8 date[6];                 /* année-2000, mois, jour, heure, minute, seconde */
    u8 pad3[6];                 /* date de suppression (corbeille) */
};
#define FS_F_DIR    1
#define FS_F_TRASH  2           /* dans la corbeille */
#define FS_F_HIDDEN 4           /* fichier système caché */
#define FS_TRASHV   0xFFFE      /* « dossier » Corbeille dans l'Explorateur */
#define FS_F_VOLUME 8           /* racine d'une clé USB (ou d'un autre disque) */
#define FS_F_RO     16          /* lecture seule */
#define VBASE       0x1000      /* numéros des éléments des clés USB (nœuds virtuels) */
#define NVN         8192
#define FS_LISTMAX  1024        /* éléments au plus dans une liste de dossier */
extern struct fs_entry *fs_dir;
extern int fs_ok, fs_err;
extern int fs_show_hidden;              /* fs_list() montre aussi les éléments cachés */
enum { E_OK, E_FULL, E_BIG, E_DISK, E_NF, E_EXIST, E_NOTEMPTY, E_NAME, E_SPACE, E_ISDIR, E_NOTDIR, E_LOOP, E_RO, E_NOMEM };
int fs_mount(void);
/* dossiers personnels, à la racine : créés au démarrage s'ils manquent */
enum { UD_DESK, UD_DOCS, UD_PICS, UD_MUSIC, UD_VIDEOS, UD_DL, NUD };
const char *user_dir_name(int k);       /* nom dans le système de fichiers */
int user_dir(int k);                    /* son numéro (recréé si besoin) */
int user_dir_kind(int e);               /* UD_... si e est un dossier personnel, sinon -1 */
void user_dirs_init(void);
int fs_find(int parent, const char *name);
int fs_list(int dir, u16 *out, int max);        /* triés : dossiers puis noms */
int fs_read(int idx, u8 *buf, u32 max);         /* renvoie la taille ou -1 */
int fs_read_head(int idx, u8 *buf, u32 n);     /* début d'un fichier de FarfaFS ; octets lus ou -1 */
int fs_write(int parent, const char *name, const u8 *data, u32 size);   /* index ou -1 */
int fs_mkdir(int parent, const char *name);
void samples_install(void);             /* fichiers d'exemple au premier démarrage (samples.c) */
int fs_delete(int idx);
int fs_rename(int idx, const char *name);
int fs_move(int idx, int parent);
int fs_copy(int idx, int parent, const char *name);
int fs_valid_name(const char *n);
u32 fs_free_kb(void);
u32 fs_total_kb(void);
void fs_path(int dir, char *out, int max);
int fs_resolve(int cwd, const char *path);       /* dossier, -1 si introuvable */
const char *fs_errmsg(int e);
int fs_is_dir(int idx);
void fs_fmt_date(int idx, char *out);
#define FS_MAXFILE (256u * 1024 * 1024)
u8 *fs_load(int idx, u32 limit, int *len);    /* fichier entier dans un tampon alloué (+16 octets), NULL si erreur */
void fs_layout(u32 *nblocks, u32 *fathw, const u32 **table);
int fs_trash(int idx);                  /* mettre à la corbeille */
int fs_restore(int idx);
int fs_purge(int idx);                  /* suppression définitive (récursive) */
int fs_empty_trash(void);
int fs_list_trash(u16 *out, int max);
int fs_in_trash(int idx);
u32 fs_size_of(int idx);
void fs_fmt_deleted(int idx, char *out);
int fs_created(int idx, u8 *out);
int fs_deleted(int idx, u8 *out);       /* date de suppression (corbeille) ; 0 si inconnue */       /* date de création (année-2000, mois, jour, heure, minute) ; 0 si inconnue */
void fs_ent_set_created(struct fs_entry *e, int y, int mo, int d, int h, int mi);
u32 fs_alloc_unit(int idx);             /* taille d'un bloc (FarfaFS) ou d'un cluster (FAT) */
void fileprops_open(int e);                 /* fenêtre Propriétés (props.c) */
const char *file_opener(int entry);     /* application qui ouvre ce fichier (main.c) */
int fs_set_hidden(int idx, int hidden);
struct fs_entry *FE(int idx);           /* infos d'un élément : FarfaFS ou clé USB */
const char *fs_name(int idx);           /* nom complet (les noms longs des clés peuvent dépasser 39 caractères) */
int fs_find_root_minifs(const char *name);
int fs_on_volume(int idx);              /* sur une clé USB ? */
u32 fs_vol_free_kb(int dir), fs_vol_total_kb(int dir);
/* vfs.c */
int vfs_range(int id), vfs_vol(int id), vfs_mount_all(void), vfs_roots(u16 *out, int max), vfs_eject(int id);
int vfs_list(int dir, u16 *out, int max), vfs_find(int dir, const char *name), vfs_read(int id, u8 *buf, u32 max);
int vfs_write(int dir, const char *name, const u8 *data, u32 size), vfs_mkdir(int dir, const char *name);
int vfs_purge(int id), vfs_rename(int id, const char *name), vfs_move(int id, int dst);
const char *vfs_label(int id);
u32 vfs_total_kb(int id), vfs_free_kb(int id);
int vfs_type(int id), vfs_writable(int id), vfs_root_of(int id), fatvols_disk(int id);

/* ouverture des fichiers selon leur type (main.c) */
void shell_open(int entry);
int file_icon(int entry);
const char *file_type(int entry);
int name_has_ext(const char *name, const char *ext);

#endif
