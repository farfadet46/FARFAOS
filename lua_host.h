/* lua_host.h - programmes Lua (mod_lua.c) : lancement par mod_apps.c, console de l'Atelier Lua */
#ifndef LUA_HOST_H
#define LUA_HOST_H
struct farfa_api;
struct lua_sink {                                   /* où vont print, les erreurs et la fin du programme */
    void (*print)(void *ctx, const char *s, int n);
    void (*error)(void *ctx, const char *msg);      /* NULL : boîte de message, puis fermeture des fenêtres */
    void (*ended)(void *ctx);                       /* état Lua fermé */
    void *ctx;
};
/* compile et exécute le programme (src : UTF-8) ; file : élément à ouvrir ou -1 ; chunk : « =nom ».
 * *out reçoit le programme dès sa création (avant l'exécution du code principal), NULL si la mémoire manque */
void lua_app_start(const struct farfa_api *api, const char *name, const char *src, int len, int file,
                   const struct lua_sink *sink, const char *chunk, void **out);
void lua_app_again(void *h, int file);              /* relancé alors qu'il tourne : nouveau_lancement(fichier) */
void lua_app_stop(void *h);                         /* l'application n'a plus de fenêtre */
void lua_app_kill(void *h);                         /* plus aucun appel Lua (arrêt forcé) */
/* manifeste d'un programme Lua (lignes « -- @cle: valeur » au début du programme), en UTF-8 */
struct lua_manifest { char id[32], name[48], version[16], author[48], cat[16], exts[48], desc[256], icon[128], res[128]; };
unsigned char *xapp_make_lua_pkg(const struct lua_manifest *m, const unsigned char *icon, unsigned iconlen,
                                 const unsigned char *code, unsigned codelen, const unsigned char *res, unsigned reslen,
                                 unsigned *outn, char *err);
/* bloc de ressources fait du contenu d'un dossier (sous-dossiers compris) ; NULL et err rempli si erreur.
 * *count : nombre de fichiers (0 : dossier vide, renvoie NULL sans erreur) */
unsigned char *xapp_res_from_dir(int dir, unsigned *len, int *count, char *err);
/* vérifie la syntaxe (0 si correct, sinon message en français dans err) */
int lua_check(const char *src, int len, const char *chunk, char *err, int max);
/* mod_apps.c : essais de l'Atelier Lua (paquet en mémoire, pris en charge par FarfaOS) */
int xapp_run_temp(unsigned char *pkg, unsigned n, const struct lua_sink *sink, char *err);
void xapp_temp_stop(void);
int xapp_temp_running(void);
extern const unsigned char lua_icon_png[];
extern const unsigned lua_icon_png_len;
void luaide_open(int e);
#endif
