/* mod_lua.c - applications écrites en Lua
 *
 * Un programme Lua est une application FarfaOS comme une autre : il passe par la même table de
 * fonctions (sdk/farfa.h) que les applications en C, et ces fonctions sont présentées à Lua
 * sous des noms français : fenetre.ouvrir, dessin.*, fichier.*, champ.creer, image.*, temps.*,
 * son.bip, presse_papiers.*, reglage.*, message, saisie, notification...
 * Chaque programme a son propre état Lua (ext_lua.c), fermé quand sa dernière fenêtre se ferme.
 * Une erreur arrête le programme (message, ou console de l'Atelier Lua) ; une boucle qui ne rend
 * pas la main pendant 5 secondes est interrompue. */
#include "sdk/farfa.h"
#include "lib/lua/lua.h"
#include "lib/lua/lauxlib.h"
#include "lua_host.h"

lua_State *flua_new(void);
void flua_close(lua_State *L);

static const FarfaAPI *F;

struct lwin;
struct lcb;
struct lhost {
    lua_State *L;
    int dead, depth, close_later, drawing;
    unsigned t0;
    struct lua_sink sink;
    struct lcb *cbs;
    struct lwin *wins;
    char name[48];
    char errmsg[400]; int err_pending;              /* erreur pendant le dessin : message montré au tour suivant */
};
struct mblock { struct mblock *next; };
struct lwin { struct lwin *next; struct lhost *h; Fenetre *f; int ref; struct mblock *menus; Menu *cur; int nmenus; };
struct lcb { struct lcb *next; struct lhost *h; int ref; void *mem; };

static struct lhost *running;                       /* programme dont du code Lua s'exécute */
static void scopy(char *d, const char *s, int n) { int k = 0; while (s[k] && k < n - 1) { d[k] = s[k]; k++; } d[k] = 0; }

/* ---------- sortie (print) et erreurs ---------- */
void flua_write(const char *s, unsigned n) {
    if (!n) n = strlen(s);
    if (running && running->sink.print) running->sink.print(running->sink.ctx, s, n);
}
static void host_free(struct lhost *h) {
    while (h->cbs) { struct lcb *c = h->cbs; h->cbs = c->next; F->liberer(c->mem); F->liberer(c); }
    while (h->wins) {                               /* (normalement déjà fermées) */
        struct lwin *w = h->wins; h->wins = w->next;
        while (w->menus) { struct mblock *m = w->menus; w->menus = m->next; F->liberer(m); }
        F->liberer(w);
    }
    if (h->L) flua_close(h->L);
    if (h->sink.ended) h->sink.ended(h->sink.ctx);
    F->liberer(h);
}
static void close_all(struct lhost *h) {
    Fenetre *l[32]; int n = 0;
    for (struct lwin *w = h->wins; w && n < 32; w = w->next) l[n++] = w->f;
    for (int k = 0; k < n; k++) F->fenetre_fermer(l[k]);   /* h peut être libéré après la dernière */
}
static void err_ok(int r, void *ctx) { (void)r; close_all(ctx); }
/* messages d'erreur de Lua en français (remplacements simples, du plus précis au plus général) */
static const char *const tr[][2] = {
    { "C stack overflow", "trop d'appels imbriqu\xc3\xa9s" },
    { "stack overflow", "d\xc3\xa9""bordement de pile (r\xc3\xa9""cursion sans fin ?)" },
    { "not enough memory", "m\xc3\xa9moire insuffisante" },
    { "number has no integer representation", "ce nombre n'a pas de valeur enti\xc3\xa8re" },
    { "attempt to perform 'n//0'", "division enti\xc3\xa8re par z\xc3\xa9ro" },
    { "attempt to perform 'n%0'", "reste d'une division par z\xc3\xa9ro" },
    { "attempt to index a ", "indexation impossible d'une valeur " },
    { "attempt to call a ", "appel impossible d'une valeur " },
    { "attempt to perform arithmetic on a ", "calcul impossible avec une valeur " },
    { "attempt to perform bitwise operation on a ", "op\xc3\xa9ration binaire impossible avec une valeur " },
    { "attempt to concatenate a ", "concat\xc3\xa9nation impossible d'une valeur " },
    { "attempt to get length of a ", "longueur impossible d'une valeur " },
    { "attempt to compare two ", "comparaison impossible de deux " },
    { "attempt to compare ", "comparaison impossible : " },
    { " values", " valeurs" },
    { "nil value", "nil" }, { "number value", "nombre" }, { "string value", "texte" }, { "table value", "table" },
    { "boolean value", "bool\xc3\xa9""en" }, { "function value", "fonction" }, { "userdata value", "objet" },
    { "local '", "variable locale '" }, { "global '", "variable globale '" }, { "field '", "champ '" },
    { "method '", "m\xc3\xa9thode '" }, { "upvalue '", "variable '" }, { "constant '", "constante '" },
    { "bad argument #", "mauvais argument n\xc2\xb0" }, { " to '", " de '" },
    { "(number expected", "(nombre attendu" }, { "(string expected", "(texte attendu" }, { "(table expected", "(table attendue" },
    { "(integer expected", "(entier attendu" }, { "(boolean expected", "(bool\xc3\xa9""en attendu" },
    { "(function expected", "(fonction attendue" }, { "(value expected", "(valeur attendue" },
    { ", got no value)", ", rien re\xc3\xa7u)" }, { ", got nil)", ", re\xc3\xa7u nil)" }, { ", got number)", ", re\xc3\xa7u un nombre)" },
    { ", got string)", ", re\xc3\xa7u un texte)" }, { ", got table)", ", re\xc3\xa7u une table)" },
    { ", got boolean)", ", re\xc3\xa7u un bool\xc3\xa9""en)" }, { ", got function)", ", re\xc3\xa7u une fonction)" },
    { "invalid option ", "option inconnue " }, { "number expected", "nombre attendu" },
    { "unexpected symbol", "symbole inattendu" }, { "unfinished string", "texte non termin\xc3\xa9" },
    { "unfinished long string", "texte long non termin\xc3\xa9" }, { "unfinished long comment", "commentaire long non termin\xc3\xa9" },
    { "malformed number", "nombre mal form\xc3\xa9" }, { "(to close ", "(pour fermer " }, { " at line ", " de la ligne " },
    { " expected", " attendu" }, { " near ", " pr\xc3\xa8s de " }, { "<eof>", "<fin du programme>" },
    { "attempt to ", "tentative de " },
};
static void translate(const char *m, char *o, int max) {
    int n = 0;
    while (*m && n < max - 1) {
        int k, hit = 0;
        for (k = 0; k < (int)(sizeof tr / sizeof tr[0]); k++) {
            int l = strlen(tr[k][0]);
            if (!strncmp(m, tr[k][0], l)) {
                for (const char *t = tr[k][1]; *t && n < max - 1; t++) o[n++] = *t;
                m += l; hit = 1; break;
            }
        }
        if (!hit) o[n++] = *m++;
    }
    o[n] = 0;
}
static void report(struct lhost *h, const char *msg0) {
    if (h->dead) return;
    h->dead = 1;
    char msg[320];
    translate(msg0, msg, sizeof msg);
    if (h->sink.error) { h->sink.error(h->sink.ctx, msg); return; }
    int nl = strlen(h->name), j = nl + 1, line = 0;          /* « Nom:12: texte » -> « ligne 12 : texte » */
    if (!strncmp(msg, h->name, nl) && msg[nl] == ':' && msg[j] >= '0' && msg[j] <= '9') {
        while (msg[j] >= '0' && msg[j] <= '9') line = line * 10 + msg[j++] - '0';
        if (msg[j] == ':') {
            char t2[320];
            const char *r = msg + j + 1; while (*r == ' ') r++;
            scopy(t2, "ligne ", sizeof t2);
            int p = 6; char num[12]; int q = 0, v = line;
            do { num[q++] = '0' + v % 10; v /= 10; } while (v);
            while (q) t2[p++] = num[--q];
            t2[p++] = ' '; t2[p++] = ':'; t2[p++] = ' ';
            scopy(t2 + p, r, sizeof t2 - p);
            scopy(msg, t2, sizeof msg);
        }
    }
    char t[400];
    scopy(t, "Le programme s'est arr\xc3\xaat\xc3\xa9 \xc3\xa0 cause d'une erreur :\n\n", sizeof t);
    int k = strlen(t);
    scopy(t + k, msg, sizeof t - k);
    if (h->drawing) { scopy(h->errmsg, t, sizeof h->errmsg); h->err_pending = 1; return; }   /* pas de fenêtre créée pendant un dessin */
    F->message(NULL, h->name, t, MESSAGE_OK, err_ok, h);
}

/* appelle la fonction posée sous ses nargs arguments ; 0 si erreur (programme arrêté) */
static void hook(lua_State *L, lua_Debug *ar) {
    struct lhost *h = *(struct lhost **)lua_getextraspace(L);
    if (F->ms() - h->t0 > 5000) {
        h->t0 = F->ms();
        lua_getinfo(L, "Sl", ar);
        luaL_error(L, "%s:%d: le programme ne r\xc3\xa9pond plus depuis 5 secondes (boucle sans fin ?)", ar->short_src, ar->currentline);
    }
}
static int call(struct lhost *h, int nargs, int nres) {
    lua_State *L = h->L;
    struct lhost *save = running;
    running = h;
    if (h->depth++ == 0) h->t0 = F->ms();
    int st = lua_pcall(L, nargs, nres, 0);
    h->depth--;
    running = save;
    if (st != LUA_OK) {
        const char *m = lua_tostring(L, -1);
        report(h, m ? m : st == LUA_ERRMEM ? "m\xc3\xa9moire insuffisante" : "erreur (objet erreur qui n'est pas un texte)");
        lua_pop(L, 1);
        return 0;
    }
    return 1;
}
/* fin d'un rappel venu de FarfaOS : fermeture différée de l'état Lua */
static void done(struct lhost *h) { if (!h->depth && h->close_later) host_free(h); }

/* ---------- conversions ---------- */
static int rnd(lua_Number v) {                      /* coordonnées : les nombres à virgule sont arrondis */
    if (v > 1e9) return 1000000000;
    if (v < -1e9) return -1000000000;
    return (int)(v < 0 ? v - 0.5 : v + 0.5);
}
static int geti(lua_State *L, int i) { return lua_isinteger(L, i) ? (int)lua_tointeger(L, i) : rnd(luaL_checknumber(L, i)); }
static int opti(lua_State *L, int i, int d) { return lua_isnoneornil(L, i) ? d : geti(L, i); }
static couleur parse_hex(const char *s) {
    if (*s == '#') s++;
    unsigned v = 0; int n = 0;
    for (; *s; s++, n++) {
        int c = *s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) break;
        v = v << 4 | d;
    }
    return n <= 6 ? 0xFF000000u | v : v;
}
static couleur col(lua_State *L, int i) {
    if (lua_type(L, i) == LUA_TSTRING) return parse_hex(lua_tostring(L, i));
    unsigned v = (unsigned)luaL_checkinteger(L, i);
    return v <= 0xFFFFFF ? v | 0xFF000000u : v;
}
static couleur optcol(lua_State *L, int i, couleur d) { return lua_isnoneornil(L, i) ? d : col(L, i); }
static int police(lua_State *L, int i) {
    static const char *const n[] = { "normale", "grasse", "petite", "titre", "grande", "enorme", "fixe", NULL };
    if (lua_isnoneornil(L, i)) return POLICE_NORMALE;
    if (lua_isinteger(L, i)) return (int)lua_tointeger(L, i);
    return luaL_checkoption(L, i, NULL, n);
}
static int flags_of(lua_State *L, int i) {           /* « survol accent » ou nombre */
    if (lua_isnoneornil(L, i)) return 0;
    if (lua_isinteger(L, i)) return (int)lua_tointeger(L, i);
    const char *s = luaL_checkstring(L, i); int f = 0;
    static const char *const w[] = { "survol", "appui", "accent", "inactif" };
    for (int k = 0; k < 4; k++) {
        int l = strlen(w[k]);
        for (const char *p = s; *p; p++) if (!strncmp(p, w[k], l)) { f |= 1 << k; break; }
    }
    return f;
}
static int l1_to_utf8(int c, char *o) {             /* caractère Latin-1 de FarfaOS (0x80 = €) */
    if (c < 0x80) { o[0] = c; return 1; }
    if (c == 0x80) { o[0] = (char)0xE2; o[1] = (char)0x82; o[2] = (char)0xAC; return 3; }
    o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 63); return 2;
}
static struct lhost *H(lua_State *L) { return *(struct lhost **)lua_getextraspace(L); }
static void need_draw(lua_State *L) {
    if (!H(L)->drawing) luaL_error(L, "le dessin ne se fait que dans la fonction dessiner de la fen\xc3\xaatre");
}

/* ---------- fenêtres ---------- */
static struct lwin *win_of(lua_State *L, int i) {
    luaL_checktype(L, i, LUA_TTABLE);
    lua_getfield(L, i, "__fenetre");
    struct lwin *w = lua_touserdata(L, -1);
    lua_pop(L, 1);
    return w;
}
static struct lwin *chk_win(lua_State *L, int i) {
    struct lwin *w = win_of(L, i);
    if (!w) luaL_error(L, "cette fen\xc3\xaatre est ferm\xc3\xa9""e");
    return w;
}
/* pose sur la pile la méthode « nom » de la fenêtre et la fenêtre ; 0 si absente */
static int method(struct lwin *w, const char *nom) {
    lua_State *L = w->h->L;
    lua_rawgeti(L, LUA_REGISTRYINDEX, w->ref);
    lua_getfield(L, -1, nom);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return 0; }
    lua_insert(L, -2);
    return 1;
}
static struct lwin *lw_of(Fenetre *f) { struct lwin *w = F->fenetre_donnees(f); return w && !w->h->dead ? w : NULL; }
static void r_draw(Fenetre *f) {
    struct lwin *w = lw_of(f);
    if (!w || !method(w, "dessiner")) return;
    struct lhost *h = w->h;
    h->drawing++;
    call(h, 1, 0);
    h->drawing--;
    done(h);
}
static int r_mouse(Fenetre *f, int ev, int x, int y, int arg) {
    static const char *const n[] = { "", "appui", "relache", "deplace", "droit", "molette", "sortie" };
    struct lwin *w = lw_of(f);
    if (!w || ev < 1 || ev > 6 || !method(w, "souris")) return 0;
    struct lhost *h = w->h; lua_State *L = h->L;
    lua_pushstring(L, n[ev]); lua_pushinteger(L, x); lua_pushinteger(L, y); lua_pushinteger(L, arg);
    int r = 0;
    if (call(h, 5, 1)) { r = lua_toboolean(L, -1); lua_pop(L, 1); }
    done(h);
    return r;
}
static const char *key_name(int code, char *buf) {
    static const char *const sp[] = { "haut", "bas", "gauche", "droite", "debut", "fin", "pgprec", "pgsuiv", "inser", "suppr",
        "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12" };
    switch (code) {
    case TOUCHE_ENTREE: return "entree";
    case TOUCHE_RETOUR: return "retour";
    case TOUCHE_TAB: return "tab";
    case TOUCHE_ECHAP: return "echap";
    case ' ': return "espace";
    }
    if (code >= TOUCHE_HAUT && code <= TOUCHE_F12) return sp[code - TOUCHE_HAUT];
    if (code > 32 && code < 256) { buf[l1_to_utf8(code, buf)] = 0; return buf; }
    return "";
}
static void push_key(lua_State *L, const Touche *t) {
    char b[8];
    lua_createtable(L, 0, 10);
    lua_pushstring(L, key_name(t->code, b)); lua_setfield(L, -2, "touche");
    if (t->car >= 32) { int n = l1_to_utf8(t->car, b); lua_pushlstring(L, b, n); lua_setfield(L, -2, "car"); }
    lua_pushboolean(L, t->mods & MOD_CTRL); lua_setfield(L, -2, "ctrl");
    lua_pushboolean(L, t->mods & MOD_MAJ); lua_setfield(L, -2, "maj");
    lua_pushboolean(L, t->mods & MOD_ALT); lua_setfield(L, -2, "alt");
    lua_pushinteger(L, t->code); lua_setfield(L, -2, "code");
    lua_pushinteger(L, t->mods); lua_setfield(L, -2, "mods");
    lua_pushinteger(L, t->car); lua_setfield(L, -2, "_car");
}
static void redraw_if(struct lhost *h, Fenetre *f, int ok) {
    if (ok) { if (lua_toboolean(h->L, -1)) F->fenetre_redessiner(f); lua_pop(h->L, 1); }
}
static void r_key(Fenetre *f, const Touche *t) {
    struct lwin *w = lw_of(f);
    if (!w || !method(w, "clavier")) return;
    struct lhost *h = w->h;
    push_key(h->L, t);
    redraw_if(h, f, call(h, 2, 1));
    done(h);
}
static void r_simple(Fenetre *f, const char *nom) {
    struct lwin *w = lw_of(f);
    if (!w || !method(w, nom)) return;
    struct lhost *h = w->h;
    redraw_if(h, f, call(h, 1, 1));
    done(h);
}
static void r_tick(Fenetre *f) { r_simple(f, "seconde"); }
static void r_anim(Fenetre *f) {
    struct lwin *w = F->fenetre_donnees(f);
    if (w && w->h->err_pending) { w->h->err_pending = 0; F->message(NULL, w->h->name, w->h->errmsg, MESSAGE_OK, err_ok, w->h); return; }
    r_simple(f, "animer");
}
static void r_prep(Fenetre *f) { r_simple(f, "avant_menu"); }
static void r_menu(Fenetre *f, int id) {
    struct lwin *w = lw_of(f);
    if (!w || !method(w, "menu")) return;
    struct lhost *h = w->h;
    lua_pushinteger(h->L, id);
    redraw_if(h, f, call(h, 2, 1));
    done(h);
}
static void lw_free(struct lwin *w) {
    struct lhost *h = w->h;
    for (struct lwin **p = &h->wins; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
    if (h->L) {
        lua_rawgeti(h->L, LUA_REGISTRYINDEX, w->ref);
        lua_pushnil(h->L); lua_setfield(h->L, -2, "__fenetre");
        lua_pop(h->L, 1);
        luaL_unref(h->L, LUA_REGISTRYINDEX, w->ref);
    }
    while (w->menus) { struct mblock *m = w->menus; w->menus = m->next; F->liberer(m); }
    F->liberer(w);
}
static int r_close(Fenetre *f) {
    struct lwin *w = F->fenetre_donnees(f);
    if (!w) return 1;
    struct lhost *h = w->h;
    if (!h->dead && method(w, "fermeture")) {
        int ok = call(h, 1, 1), r = 1;
        if (ok) { r = lua_isnil(h->L, -1) || lua_toboolean(h->L, -1); lua_pop(h->L, 1); }
        if (!r && !h->dead) { done(h); return 0; }
    }
    lw_free(w);
    return 1;                                       /* (l'état est fermé ensuite si c'était la dernière fenêtre) */
}
static const Rappels rappels = { r_draw, r_mouse, r_key, r_close, r_tick, r_anim, r_menu, r_prep };

static int l_fen_ouvrir(lua_State *L) {
    struct lhost *h = H(L);
    const char *t = luaL_checkstring(L, 1);
    int l = opti(L, 2, 400), ht = opti(L, 3, 300);
    struct lwin *w = F->allouer(sizeof *w);
    if (!w) return luaL_error(L, "m\xc3\xa9moire insuffisante");
    memset(w, 0, sizeof *w);
    w->h = h;
    lua_newtable(L);
    lua_pushlightuserdata(L, w); lua_setfield(L, -2, "__fenetre");
    luaL_setmetatable(L, "FarfaFenetre");
    lua_pushvalue(L, -1);
    w->ref = luaL_ref(L, LUA_REGISTRYINDEX);
    w->next = h->wins; h->wins = w;
    w->f = F->fenetre_ouvrir(t, l < 120 ? 120 : l, ht < 60 ? 60 : ht, &rappels, w);
    if (!w->f) { lw_free(w); return luaL_error(L, "impossible d'ouvrir la fen\xc3\xaatre (trop de fen\xc3\xaatres ?)"); }
    return 1;
}
static int l_fen_redessiner(lua_State *L) { F->fenetre_redessiner(chk_win(L, 1)->f); return 0; }
static int l_fen_titre(lua_State *L) { F->fenetre_titre(chk_win(L, 1)->f, luaL_checkstring(L, 2)); return 0; }
static int l_fen_taille(lua_State *L) {
    struct lwin *w = chk_win(L, 1);
    lua_pushinteger(L, F->fenetre_largeur(w->f)); lua_pushinteger(L, F->fenetre_hauteur(w->f));
    return 2;
}
static int l_fen_dimensions(lua_State *L) { F->fenetre_dimensions(chk_win(L, 1)->f, geti(L, 2), geti(L, 3)); return 0; }
static int l_fen_limites(lua_State *L) {
    F->fenetre_limites(chk_win(L, 1)->f, opti(L, 2, 200), opti(L, 3, 100), lua_isnoneornil(L, 4) ? 1 : lua_toboolean(L, 4));
    return 0;
}
static int l_fen_premier(lua_State *L) { F->fenetre_premier_plan(chk_win(L, 1)->f); return 0; }
static int l_fen_active(lua_State *L) { lua_pushboolean(L, F->fenetre_active(chk_win(L, 1)->f)); return 1; }
static int l_fen_fermer(lua_State *L) { struct lwin *w = win_of(L, 1); if (w) F->fenetre_fermer(w->f); return 0; }
static int l_fen_ouverte(lua_State *L) { lua_pushboolean(L, win_of(L, 1) != NULL); return 1; }

/* éléments de menu { "Texte", id, coche = bool, inactif = bool } ou { "-" } : comptés puis copiés dans m */
static int item_count(lua_State *L, int t, int *bytes) {
    int n = lua_rawlen(L, t);
    for (int k = 1; k <= n; k++) {
        lua_rawgeti(L, t, k);
        if (!lua_istable(L, -1)) luaL_error(L, "menu : chaque \xc3\xa9l\xc3\xa9ment est une table { \"texte\", num\xc3\xa9ro }");
        lua_rawgeti(L, -1, 1);
        size_t l; luaL_tolstring(L, -1, &l); *bytes += l + 1;
        lua_pop(L, 3);
    }
    return n;
}
static char *items_fill(lua_State *L, int t, ElementMenu *it, char *s) {
    int n = lua_rawlen(L, t);
    for (int k = 1; k <= n; k++) {
        lua_rawgeti(L, t, k);
        lua_rawgeti(L, -1, 1);
        size_t l; const char *x = luaL_tolstring(L, -1, &l);
        memcpy(s, x, l + 1);
        it[k - 1].texte = s; s += l + 1;
        lua_pop(L, 2);
        it[k - 1].drapeaux = !strcmp(it[k - 1].texte, "-") ? MENU_SEPARATEUR : 0;
        lua_rawgeti(L, -1, 2); it[k - 1].id = (int)lua_tointeger(L, -1); lua_pop(L, 1);
        lua_getfield(L, -1, "coche"); if (lua_toboolean(L, -1)) it[k - 1].drapeaux |= MENU_COCHE; lua_pop(L, 1);
        lua_getfield(L, -1, "inactif"); if (lua_toboolean(L, -1)) it[k - 1].drapeaux |= MENU_INACTIF; lua_pop(L, 1);
        lua_pop(L, 1);
    }
    return s;
}
/* f:menus { { "Fichier", { "Nouveau\tCtrl+N", 1 }, { "-" }, { "Quitter", 2 } }, { "Aide", ... } } */
static int l_fen_menus(lua_State *L) {
    struct lwin *w = chk_win(L, 1);
    if (lua_isnoneornil(L, 2)) { F->fenetre_menus(w->f, NULL, 0); w->cur = NULL; return 0; }
    luaL_checktype(L, 2, LUA_TTABLE);
    int nm = lua_rawlen(L, 2), ni = 0, bytes = 0;
    if (nm > 8) nm = 8;
    for (int m = 1; m <= nm; m++) {
        lua_rawgeti(L, 2, m);
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_rawgeti(L, -1, 1); size_t l; luaL_tolstring(L, -1, &l); bytes += l + 1; lua_pop(L, 2);
        int n = lua_rawlen(L, -1);
        for (int k = 2; k <= n; k++) {
            lua_rawgeti(L, -1, k);
            if (!lua_istable(L, -1)) luaL_error(L, "menu : chaque \xc3\xa9l\xc3\xa9ment est une table { \"texte\", num\xc3\xa9ro }");
            lua_rawgeti(L, -1, 1); luaL_tolstring(L, -1, &l); bytes += l + 1; lua_pop(L, 3);
            ni++;
        }
        lua_pop(L, 1);
    }
    struct mblock *b = F->allouer(sizeof *b + 16 + nm * sizeof(Menu) + ni * sizeof(ElementMenu) + bytes);
    if (!b) return luaL_error(L, "m\xc3\xa9moire insuffisante");
    Menu *menus = (Menu *)((char *)b + 16);
    ElementMenu *it = (ElementMenu *)(menus + nm);
    char *s = (char *)(it + ni);
    for (int m = 1; m <= nm; m++) {
        lua_rawgeti(L, 2, m);
        lua_rawgeti(L, -1, 1); size_t l; const char *x = luaL_tolstring(L, -1, &l);
        memcpy(s, x, l + 1); menus[m - 1].titre = s; s += l + 1; lua_pop(L, 2);
        int n = lua_rawlen(L, -1);
        menus[m - 1].elements = it; menus[m - 1].n = n > 1 ? n - 1 : 0;
        for (int k = 2; k <= n; k++) {
            lua_rawgeti(L, -1, k);
            lua_rawgeti(L, -1, 1); x = luaL_tolstring(L, -1, &l);
            memcpy(s, x, l + 1); it->texte = s; s += l + 1; lua_pop(L, 2);
            it->drapeaux = !strcmp(it->texte, "-") ? MENU_SEPARATEUR : 0;
            lua_rawgeti(L, -1, 2); it->id = (int)lua_tointeger(L, -1); lua_pop(L, 1);
            lua_getfield(L, -1, "coche"); if (lua_toboolean(L, -1)) it->drapeaux |= MENU_COCHE; lua_pop(L, 1);
            lua_getfield(L, -1, "inactif"); if (lua_toboolean(L, -1)) it->drapeaux |= MENU_INACTIF; lua_pop(L, 1);
            lua_pop(L, 1);
            it++;
        }
        lua_pop(L, 1);
    }
    b->next = w->menus; w->menus = b;               /* l'ancien bloc reste valable jusqu'à la fermeture */
    w->cur = menus; w->nmenus = nm;
    F->fenetre_menus(w->f, menus, nm);
    return 0;
}
static ElementMenu *find_item(struct lwin *w, int id) {
    for (int m = 0; w->cur && m < w->nmenus; m++)
        for (int k = 0; k < w->cur[m].n; k++) if (w->cur[m].elements[k].id == id && !(w->cur[m].elements[k].drapeaux & MENU_SEPARATEUR)) return &w->cur[m].elements[k];
    return NULL;
}
static int l_fen_cocher(lua_State *L) {
    ElementMenu *e = find_item(chk_win(L, 1), geti(L, 2));
    if (e) e->drapeaux = (e->drapeaux & ~MENU_COCHE) | (lua_isnoneornil(L, 3) || lua_toboolean(L, 3) ? MENU_COCHE : 0);
    return 0;
}
static int l_fen_activer(lua_State *L) {
    ElementMenu *e = find_item(chk_win(L, 1), geti(L, 2));
    if (e) e->drapeaux = (e->drapeaux & ~MENU_INACTIF) | (lua_isnoneornil(L, 3) || lua_toboolean(L, 3) ? 0 : MENU_INACTIF);
    return 0;
}

/* ---------- boîtes de dialogue (réponse dans une fonction) ---------- */
static struct lcb *cb_new(lua_State *L, int fi) {
    struct lhost *h = H(L);
    struct lcb *c = F->allouer(sizeof *c);
    if (!c) luaL_error(L, "m\xc3\xa9moire insuffisante");
    memset(c, 0, sizeof *c);
    c->h = h;
    if (lua_isfunction(L, fi)) { lua_pushvalue(L, fi); c->ref = luaL_ref(L, LUA_REGISTRYINDEX); } else c->ref = LUA_NOREF;
    c->next = h->cbs; h->cbs = c;
    return c;
}
/* retire le rappel ; pose sa fonction sur la pile (1) ou rien (0) */
static int cb_take(struct lcb *c) {
    struct lhost *h = c->h;
    for (struct lcb **p = &h->cbs; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    int r = 0;
    if (!h->dead && c->ref != LUA_NOREF) { lua_rawgeti(h->L, LUA_REGISTRYINDEX, c->ref); r = 1; }
    if (c->ref != LUA_NOREF) luaL_unref(h->L, LUA_REGISTRYINDEX, c->ref);
    F->liberer(c->mem); F->liberer(c);
    return r;
}
static Fenetre *owner(lua_State *L, int i) { struct lwin *w = i > 0 && lua_istable(L, i) ? win_of(L, i) : NULL; return w ? w->f : NULL; }
static void d_msg(int r, void *ctx) {
    struct lcb *c = ctx; struct lhost *h = c->h;
    if (!cb_take(c)) return;
    lua_pushstring(h->L, r == REPONSE_NON ? "non" : r == REPONSE_OK ? "oui" : "annuler");
    call(h, 1, 0); done(h);
}
static int msg_common(lua_State *L, int o) {        /* (fenêtre ou rien) titre, texte, [boutons], [rappel] */
    static const char *const b[] = { "ok", "oui_non", "ok_annuler", NULL };
    static const int bv[] = { MESSAGE_OK, MESSAGE_OUI_NON, MESSAGE_OK_ANNULER };
    const char *t = luaL_checkstring(L, o + 1), *s = luaL_checkstring(L, o + 2);
    int k = lua_isstring(L, o + 3) ? luaL_checkoption(L, o + 3, "ok", b) : 0;
    struct lcb *c = cb_new(L, lua_isfunction(L, o + 3) ? o + 3 : o + 4);
    F->message(owner(L, o), t, s, bv[k], d_msg, c);
    return 0;
}
static int l_message(lua_State *L) { return msg_common(L, lua_istable(L, 1) ? 1 : 0); }
static void d_input(int ok, const char *text, void *ctx) {
    struct lcb *c = ctx; struct lhost *h = c->h;
    if (!cb_take(c)) return;
    if (ok) lua_pushstring(h->L, text); else lua_pushnil(h->L);
    call(h, 1, 0); done(h);
}
static int l_saisie(lua_State *L) {                 /* (fenêtre) titre, invite, défaut, rappel(texte ou nil) */
    int o = lua_istable(L, 1) ? 1 : 0;
    const char *t = luaL_checkstring(L, o + 1), *p = luaL_optstring(L, o + 2, ""), *d = luaL_optstring(L, o + 3, "");
    struct lcb *c = cb_new(L, o + 4);
    F->saisie(owner(L, o), t, p, d, d_input, c);
    return 0;
}
static void d_file(int ok, int dir, const char *name, void *ctx) {
    struct lcb *c = ctx; struct lhost *h = c->h;
    if (!cb_take(c)) return;
    if (ok) { lua_pushinteger(h->L, dir); lua_pushstring(h->L, name); } else { lua_pushnil(h->L); lua_pushnil(h->L); }
    call(h, 2, 0); done(h);
}
static int dir_arg(lua_State *L, int i, int def);
static int l_choisir(lua_State *L) {                /* (fenêtre) { enregistrer =, dossier =, nom = }, rappel(dossier, nom) */
    int o = lua_istable(L, 1) && win_of(L, 1) ? 1 : 0, save = 0, dir = F->dossier_personnel(DOSSIER_DOCUMENTS);
    const char *nm = "";
    if (lua_istable(L, o + 1)) {
        lua_getfield(L, o + 1, "enregistrer"); save = lua_toboolean(L, -1); lua_pop(L, 1);
        lua_getfield(L, o + 1, "dossier"); if (!lua_isnil(L, -1)) dir = dir_arg(L, lua_gettop(L), dir); lua_pop(L, 1);
        lua_getfield(L, o + 1, "nom"); if (lua_isstring(L, -1)) nm = lua_tostring(L, -1); lua_pop(L, 1);
    }
    struct lcb *c = cb_new(L, o + 2);
    F->choisir_fichier(owner(L, o), save, dir, nm, d_file, c);
    return 0;
}
static void d_menu(int id, void *ctx) {
    struct lcb *c = ctx; struct lhost *h = c->h;
    if (!cb_take(c)) return;
    if (id > 0) lua_pushinteger(h->L, id); else lua_pushnil(h->L);
    call(h, 1, 0); done(h);
}
static int l_fen_menu_ctx(lua_State *L) {           /* f:menu_contextuel(x, y, { { "Copier", 1 }, ... }, rappel(id)) */
    struct lwin *w = chk_win(L, 1);
    int x = geti(L, 2), y = geti(L, 3), bytes = 0;
    luaL_checktype(L, 4, LUA_TTABLE);
    int n = item_count(L, 4, &bytes);
    if (n <= 0) return 0;
    struct lcb *c = cb_new(L, 5);
    c->mem = F->allouer(n * sizeof(ElementMenu) + bytes);
    if (!c->mem) return luaL_error(L, "m\xc3\xa9moire insuffisante");
    items_fill(L, 4, c->mem, (char *)c->mem + n * sizeof(ElementMenu));
    F->menu_contextuel(w->f, x, y, c->mem, n, d_menu, c);
    return 0;
}
static int l_notification(lua_State *L) { F->notification(luaL_checkstring(L, 1)); return 0; }

/* ---------- dessin ---------- */
static int l_fond(lua_State *L) { need_draw(L); F->fond(col(L, 1)); return 0; }
static int l_rect(lua_State *L) { need_draw(L); F->rect(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), col(L, 5)); return 0; }
static int l_rect_arrondi(lua_State *L) { need_draw(L); F->rect_arrondi(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), geti(L, 5), col(L, 6)); return 0; }
static int l_contour(lua_State *L) { need_draw(L); F->contour_arrondi(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), opti(L, 5, 0), col(L, 6)); return 0; }
static int l_cercle(lua_State *L) { need_draw(L); F->cercle(geti(L, 1), geti(L, 2), geti(L, 3), col(L, 4)); return 0; }
static int l_anneau(lua_State *L) { need_draw(L); F->anneau(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), col(L, 5)); return 0; }
static int l_ligne(lua_State *L) {
    need_draw(L);
    F->ligne(luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4), luaL_optnumber(L, 6, 1), col(L, 5));
    return 0;
}
static int l_texte(lua_State *L) {                  /* dessin.texte(x, y, texte, [couleur], [police]) → x après le texte */
    need_draw(L);
    int p = police(L, 5), x = geti(L, 1), y = geti(L, 2); couleur c = optcol(L, 4, F->theme()->texte);
    lua_pushinteger(L, F->texte(p, x, y, c, luaL_tolstring(L, 3, NULL)));
    return 1;
}
static int l_texte_centre(lua_State *L) {           /* dessin.texte_centre(x, y, largeur, texte, [couleur], [police]) */
    need_draw(L);
    int p = police(L, 6), x = geti(L, 1), y = geti(L, 2), w = geti(L, 3); couleur c = optcol(L, 5, F->theme()->texte);
    const char *s = luaL_tolstring(L, 4, NULL);
    F->texte(p, x + (w - F->texte_largeur(p, s)) / 2, y, c, s);
    return 0;
}
static int l_texte_tronque(lua_State *L) {          /* dessin.texte_tronque(x, y, texte, largeur_max, [couleur], [police]) */
    need_draw(L);
    int p = police(L, 6), x = geti(L, 1), y = geti(L, 2), w = geti(L, 4); couleur c = optcol(L, 5, F->theme()->texte);
    lua_pushinteger(L, F->texte_tronque(p, x, y, c, luaL_tolstring(L, 3, NULL), w));
    return 1;
}
static int l_largeur_texte(lua_State *L) { int p = police(L, 2); lua_pushinteger(L, F->texte_largeur(p, luaL_tolstring(L, 1, NULL))); return 1; }
static int l_hauteur_police(lua_State *L) { lua_pushinteger(L, F->police_hauteur(police(L, 1))); return 1; }
static int l_decoupe(lua_State *L) { need_draw(L); if (lua_isnoneornil(L, 1)) F->decoupe_fin(); else F->decoupe(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4)); return 0; }
static int l_bouton(lua_State *L) { need_draw(L); F->bouton(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), luaL_checkstring(L, 5), flags_of(L, 6)); return 0; }
static int l_case(lua_State *L) { need_draw(L); F->case_cocher(geti(L, 1), geti(L, 2), lua_toboolean(L, 3), lua_toboolean(L, 4)); return 0; }
static int l_inter(lua_State *L) { need_draw(L); F->interrupteur(geti(L, 1), geti(L, 2), lua_toboolean(L, 3), lua_toboolean(L, 4)); return 0; }
static int l_option(lua_State *L) { need_draw(L); F->option(geti(L, 1), geti(L, 2), lua_toboolean(L, 3), lua_toboolean(L, 4)); return 0; }
static int l_carte(lua_State *L) { need_draw(L); F->carte(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4)); return 0; }
static int l_defil(lua_State *L) { need_draw(L); F->barre_defilement(geti(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), geti(L, 5), geti(L, 6)); return 0; }

/* ---------- images ---------- */
struct limg { Image im; int loaded; Image *src; };
static struct limg *chk_img(lua_State *L, int i) {
    struct limg *m = luaL_checkudata(L, i, "FarfaImage");
    if (!m->im.pixels) luaL_error(L, "image lib\xc3\xa9r\xc3\xa9""e");
    return m;
}
static int img_gc(lua_State *L) {
    struct limg *m = luaL_checkudata(L, 1, "FarfaImage");
    if (m->src) F->image_liberer(m->src); else if (m->im.pixels) F->liberer(m->im.pixels);
    m->src = NULL; m->im.pixels = NULL;
    return 0;
}
static struct limg *img_push(lua_State *L) {
    struct limg *m = lua_newuserdatauv(L, sizeof *m, 0);
    memset(m, 0, sizeof *m);
    luaL_setmetatable(L, "FarfaImage");
    return m;
}
static int l_img_charger(lua_State *L) {            /* image.charger(dossier, nom) → image ou nil */
    int d = dir_arg(L, 1, 0);
    Image *im = F->image_charger(d, luaL_checkstring(L, 2));
    if (!im) { lua_pushnil(L); lua_pushstring(L, "image illisible ou introuvable"); return 2; }
    struct limg *m = img_push(L);
    m->im = *im; m->src = im;
    return 1;
}
static int l_img_creer(lua_State *L) {              /* image.creer(largeur, hauteur, [couleur]) */
    int w = geti(L, 1), h = geti(L, 2);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return luaL_error(L, "image.creer : taille incorrecte");
    couleur c = lua_isnoneornil(L, 3) ? 0 : col(L, 3);
    struct limg *m = img_push(L);
    m->im.pixels = F->allouer(w * h * 4);
    if (!m->im.pixels) return luaL_error(L, "m\xc3\xa9moire insuffisante");
    m->im.largeur = w; m->im.hauteur = h;
    for (int k = 0; k < w * h; k++) m->im.pixels[k] = c;
    return 1;
}
/* ---------- kit jeux : clavier, sons, sprites, dessin dans une image, grand texte ---------- */
static int key_code(const char *n) {                /* nom de touche (comme t.touche) -> code */
    static const char *const sp[] = { "haut", "bas", "gauche", "droite", "debut", "fin", "pgprec", "pgsuiv", "inser", "suppr",
        "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12", NULL };
    for (int k = 0; sp[k]; k++) if (!strcmp(n, sp[k])) return TOUCHE_HAUT + k;
    if (!strcmp(n, "entree")) return TOUCHE_ENTREE;
    if (!strcmp(n, "echap")) return TOUCHE_ECHAP;
    if (!strcmp(n, "tab")) return TOUCHE_TAB;
    if (!strcmp(n, "retour")) return TOUCHE_RETOUR;
    if (!strcmp(n, "espace")) return ' ';
    if (!strcmp(n, "maj")) return TOUCHE_MAJ;
    if (!strcmp(n, "ctrl")) return TOUCHE_CTRL;
    if (!strcmp(n, "alt")) return TOUCHE_ALT;
    const unsigned char *u = (const unsigned char *)n;
    if (u[0] && !u[1]) return u[0] >= 'A' && u[0] <= 'Z' ? u[0] + 32 : u[0];
    if (u[0] == 0xC3 && u[1] >= 0x80 && !u[2]) return 0xC0 + (u[1] & 0x3F);      /* é, è, à, ç, ù (UTF-8) */
    return 0;
}
static int l_enfoncee(lua_State *L) {               /* clavier.enfoncee("gauche", ...) : vrai si l'une est enfoncée */
    int n = lua_gettop(L), r = 0;
    for (int i = 1; i <= n && !r; i++) { int c = key_code(luaL_checkstring(L, i)); if (c) r = F->touche_enfoncee(c); }
    lua_pushboolean(L, r);
    return 1;
}
static const luaL_Reg clavier_f[] = { { "enfoncee", l_enfoncee }, { NULL, NULL } };

struct lson { int id; };
static int son_gc(lua_State *L) { struct lson *s = luaL_checkudata(L, 1, "FarfaSon"); if (s->id) F->son_liberer(s->id); s->id = 0; return 0; }
static int son_push(lua_State *L, const void *d, int n, const char *nom) {
    int id = d ? F->son_charger(d, n) : 0;
    if (!id) {
        lua_pushnil(L);
        if (!d) lua_pushfstring(L, "ressource \xc2\xab %s \xc2\xbb introuvable", nom);
        else lua_pushfstring(L, "\xc2\xab %s \xc2\xbb : son illisible (WAV ou MP3 attendu)", nom);
        return 2;
    }
    struct lson *s = lua_newuserdatauv(L, sizeof *s, 0);
    s->id = id;
    luaL_setmetatable(L, "FarfaSon");
    return 1;
}
static int l_son_charger(lua_State *L) {            /* son.charger("sons/saut.wav") : ressource du paquet */
    const char *nm = luaL_checkstring(L, 1); int n;
    const void *d = F->ressource(nm, &n);
    return son_push(L, d, n, nm);
}
static int l_son_donnees(lua_State *L) {            /* son.depuis_donnees(texte) : WAV ou MP3 lu ailleurs (fichier.lire) */
    size_t n; const char *d = luaL_checklstring(L, 1, &n);
    return son_push(L, d, (int)n, "donn\xc3\xa9""es");
}
static int son_jouer(lua_State *L) {                /* s:jouer([volume], [boucle]) -> voix */
    struct lson *s = luaL_checkudata(L, 1, "FarfaSon");
    if (!s->id) return luaL_error(L, "son lib\xc3\xa9r\xc3\xa9");
    lua_pushinteger(L, F->son_jouer(s->id, opti(L, 2, 100), lua_toboolean(L, 3)));
    return 1;
}
static int l_son_arreter(lua_State *L) { F->son_arreter(opti(L, 1, 0)); return 0; }
static int l_son_volume(lua_State *L) { F->son_volume(geti(L, 1), geti(L, 2)); return 0; }
static int l_son_en_cours(lua_State *L) { lua_pushboolean(L, F->son_en_cours(geti(L, 1))); return 1; }
static int l_musique(lua_State *L) {                /* son.musique("musique.mp3", [boucle = vrai], [volume = 100]) */
    const char *nm = luaL_checkstring(L, 1); int n;
    const void *d = F->ressource(nm, &n);
    int loop = lua_isnoneornil(L, 2) ? 1 : lua_toboolean(L, 2);
    if (!d) { lua_pushnil(L); lua_pushfstring(L, "ressource \xc2\xab %s \xc2\xbb introuvable", nm); return 2; }
    if (!F->musique_jouer(d, n, loop, opti(L, 3, 100))) { lua_pushnil(L); lua_pushfstring(L, "\xc2\xab %s \xc2\xbb : musique illisible (MP3 ou WAV attendu)", nm); return 2; }
    lua_pushboolean(L, 1);
    return 1;
}
static int l_musique_arreter(lua_State *L) { (void)L; F->musique_arreter(); return 0; }
static int l_musique_volume(lua_State *L) { F->musique_volume(geti(L, 1)); return 0; }

/* dessin.sprite(img, x, y, { partie = { x, y, l, h }, echelle = 2, largeur = , hauteur = , angle = 30,
 *               miroir = "h" | "v" | "hv", lisse = true, opacite = 255 }) ; x, y : coin en haut à gauche */
static float optf(lua_State *L, int t, const char *k, float d) {
    lua_getfield(L, t, k);
    float v = lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : d;
    lua_pop(L, 1);
    return v;
}
static struct limg *chk_img(lua_State *L, int i);
static int l_sprite(lua_State *L) {
    need_draw(L);
    struct limg *m = chk_img(L, 1);
    float x = (float)luaL_checknumber(L, 2), y = (float)luaL_checknumber(L, 3);
    int sx = 0, sy = 0, sl = m->im.largeur, sh = m->im.hauteur, fl = 0, op = 255;
    float ech = 1, ang = 0, w = -1, h = -1;
    if (lua_istable(L, 4)) {
        lua_getfield(L, 4, "partie");
        if (lua_istable(L, -1)) {
            for (int k = 1; k <= 4; k++) {
                lua_rawgeti(L, -1, k);
                int v = (int)lua_tointeger(L, -1);
                if (k == 1) sx = v; else if (k == 2) sy = v; else if (k == 3) sl = v; else sh = v;
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        ech = optf(L, 4, "echelle", 1); ang = optf(L, 4, "angle", 0);
        w = optf(L, 4, "largeur", -1); h = optf(L, 4, "hauteur", -1);
        op = (int)optf(L, 4, "opacite", 255);
        lua_getfield(L, 4, "miroir");
        const char *mi = lua_tostring(L, -1);
        if (mi) { for (; *mi; mi++) { if (*mi == 'h') fl |= SPRITE_MIROIR_H; if (*mi == 'v') fl |= SPRITE_MIROIR_V; } }
        lua_pop(L, 1);
        lua_getfield(L, 4, "lisse"); if (lua_toboolean(L, -1)) fl |= SPRITE_LISSE; lua_pop(L, 1);
    } else if (lua_isnumber(L, 4)) ech = (float)lua_tonumber(L, 4);
    if (w < 0) w = sl * ech;
    if (h < 0) h = sh * ech;
    F->sprite(&m->im, sx, sy, sl, sh, x + w / 2, y + h / 2, w, h, ang, fl, op);
    return 0;
}
static int img_dessiner(lua_State *L) {             /* img:dessiner(function() dessin.rect(...) end) */
    struct limg *m = chk_img(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    struct lhost *h = H(L);
    if (!F->dessiner_dans(&m->im)) return luaL_error(L, "img:dessiner : d\xc3\xa9j\xc3\xa0 en train de dessiner dans une image");
    h->drawing++;
    lua_pushvalue(L, 2);
    int st = lua_pcall(L, 0, 0, 0);
    h->drawing--;
    F->dessiner_dans_fin();
    if (st != LUA_OK) return lua_error(L);
    return 0;
}
static int has_sub(const char *s, const char *w) {
    for (; *s; s++) { int k = 0; while (w[k] && s[k] == w[k]) k++; if (!w[k]) return 1; }
    return 0;
}
static int style_of(lua_State *L, int i) {          /* "sans", "serif", "mono", avec " gras" */
    const char *s = luaL_optstring(L, i, "sans");
    int st = TEXTE_SANS;
    if (has_sub(s, "serif")) st = TEXTE_SERIF;
    if (has_sub(s, "mono")) st = TEXTE_MONO;
    if (has_sub(s, "gras")) st |= TEXTE_GRAS;
    return st;
}
static int l_grand_texte(lua_State *L) {            /* dessin.grand_texte(x, y, texte, taille, [couleur], [style]) -> x après */
    need_draw(L);
    lua_pushinteger(L, F->grand_texte(geti(L, 1), geti(L, 2), optcol(L, 5, F->theme()->texte), luaL_tolstring(L, 3, NULL), geti(L, 4), style_of(L, 6)));
    return 1;
}
static int l_grand_texte_centre(lua_State *L) {     /* dessin.grand_texte_centre(x, y, largeur, texte, taille, [couleur], [style]) */
    need_draw(L);
    const char *t = luaL_tolstring(L, 4, NULL);
    int sz = geti(L, 5), st = style_of(L, 7);
    F->grand_texte(geti(L, 1) + (geti(L, 3) - F->grand_texte_largeur(t, sz, st)) / 2, geti(L, 2), optcol(L, 6, F->theme()->texte), t, sz, st);
    return 0;
}
static int l_largeur_grand(lua_State *L) { lua_pushinteger(L, F->grand_texte_largeur(luaL_tolstring(L, 1, NULL), geti(L, 2), style_of(L, 3))); return 1; }
static int l_hauteur_grand(lua_State *L) { lua_pushinteger(L, F->grand_texte_hauteur(geti(L, 1), style_of(L, 2))); return 1; }

/* ---------- JSON ---------- */
/* json.nul : valeur null (garde la clé dans un objet, la place dans un tableau) ; les tables lues
 * portent une marque (métatable) « tableau » ou « objet » pour être réécrites pareil, même vides */
static void push_json(lua_State *L, const Json *j, int depth) {
    luaL_checkstack(L, 6, "JSON trop profond");
    switch (j->type) {
    case JSON_NUL: lua_getfield(L, LUA_REGISTRYINDEX, "FarfaJsonNul"); break;
    case JSON_VRAI: lua_pushboolean(L, 1); break;
    case JSON_FAUX: lua_pushboolean(L, 0); break;
    case JSON_NOMBRE: if (j->est_entier) lua_pushinteger(L, j->entier); else lua_pushnumber(L, j->nombre); break;
    case JSON_TEXTE: lua_pushlstring(L, j->texte, j->n); break;
    case JSON_TABLEAU:
        lua_createtable(L, j->n, 0);
        for (int i = 0; i < j->n; i++) { push_json(L, j->elements[i], depth + 1); lua_rawseti(L, -2, i + 1); }
        luaL_setmetatable(L, "FarfaJsonTableau");
        break;
    default:
        lua_createtable(L, 0, j->n);
        for (int i = 0; i < j->n; i++) { push_json(L, j->elements[i], depth + 1); lua_setfield(L, -2, j->cles[i]); }
        luaL_setmetatable(L, "FarfaJsonObjet");
    }
}
static int l_json_lire(lua_State *L) {              /* json.lire(texte) -> valeur ou nil, erreur */
    size_t n; const char *t = luaL_checklstring(L, 1, &n);
    char err[160];
    Json *j = F->json_lire(t, (int)n, err, sizeof err);
    if (!j) { lua_pushnil(L); lua_pushstring(L, err); return 2; }
    push_json(L, j, 0);                             /* une erreur de mémoire Lua ici fuirait l'arbre : rare */
    F->json_liberer(j);
    return 1;
}
static int is_mark(lua_State *L, int i, const char *mt) {
    if (!lua_getmetatable(L, i)) return 0;
    luaL_getmetatable(L, mt);
    int r = lua_rawequal(L, -1, -2);
    lua_pop(L, 2);
    return r;
}
static Json *to_json(lua_State *L, int i, int depth, const char **err);
static int key_cmp(const char *a, const char *b) { return strcmp(a, b); }
static Json *to_json(lua_State *L, int i, int depth, const char **err) {
    i = lua_absindex(L, i);
    if (depth > 200) { *err = "tables imbriqu\xc3\xa9""es trop profond\xc3\xa9ment (une table se contient elle-m\xc3\xaame ?)"; return NULL; }
    switch (lua_type(L, i)) {
    case LUA_TNIL: case LUA_TNONE: return F->json_nouveau(JSON_NUL);
    case LUA_TBOOLEAN: return F->json_nouveau(lua_toboolean(L, i) ? JSON_VRAI : JSON_FAUX);
    case LUA_TNUMBER:
        if (lua_isinteger(L, i)) return F->json_entier(lua_tointeger(L, i));
        { double v = lua_tonumber(L, i); if (v != v || v - v != 0) { *err = "nombre impossible en JSON (infini ou NaN)"; return NULL; } return F->json_nombre(v); }
    case LUA_TSTRING: { size_t n; const char *s = lua_tolstring(L, i, &n); (void)n; return F->json_texte(s); }
    case LUA_TUSERDATA:
        lua_getfield(L, LUA_REGISTRYINDEX, "FarfaJsonNul");
        if (lua_rawequal(L, -1, i)) { lua_pop(L, 1); return F->json_nouveau(JSON_NUL); }
        lua_pop(L, 1);
        /* fallthrough */
    default:
        if (lua_type(L, i) != LUA_TTABLE) { *err = "valeur impossible en JSON (fonction, image...)"; return NULL; }
    }
    luaL_checkstack(L, 8, "JSON trop profond");
    lua_Integer n = (lua_Integer)lua_rawlen(L, i);
    int count = 0, arr;
    lua_pushnil(L);
    while (lua_next(L, i)) { count++; lua_pop(L, 1); }
    if (is_mark(L, i, "FarfaJsonTableau")) arr = 1;
    else if (is_mark(L, i, "FarfaJsonObjet")) arr = 0;
    else arr = count > 0 && count == n;             /* clés 1..n : tableau ; vide : objet {} */
    Json *j = F->json_nouveau(arr ? JSON_TABLEAU : JSON_OBJET);
    if (!j) { *err = "m\xc3\xa9moire insuffisante"; return NULL; }
    if (arr) {
        for (lua_Integer k = 1; k <= n; k++) {
            lua_rawgeti(L, i, k);
            Json *v = to_json(L, -1, depth + 1, err);
            lua_pop(L, 1);
            if (!v || F->json_ajouter(j, NULL, v) < 0) { if (v) F->json_liberer(v); F->json_liberer(j); if (!*err) *err = "m\xc3\xa9moire insuffisante"; return NULL; }
        }
        return j;
    }
    /* objet : clés triées (texte identique d'une fois sur l'autre) */
    char **keys = count ? F->allouer(count * sizeof *keys) : NULL;
    if (count && !keys) { F->json_liberer(j); *err = "m\xc3\xa9moire insuffisante"; return NULL; }
    int nk = 0;
    lua_pushnil(L);
    while (lua_next(L, i)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) != LUA_TSTRING && lua_type(L, -1) != LUA_TNUMBER) {
            for (int k = 0; k < nk; k++) F->liberer(keys[k]);
            F->liberer(keys); F->json_liberer(j); lua_pop(L, 1);
            *err = "cl\xc3\xa9 d'objet impossible en JSON (texte ou nombre attendu)"; return NULL;
        }
        lua_pushvalue(L, -1);
        size_t l; const char *ks = lua_tolstring(L, -1, &l);   /* copie : tolstring sur un nombre le change */
        char *c = F->allouer(l + 1);
        if (c) { memcpy(c, ks, l); c[l] = 0; keys[nk++] = c; }
        lua_pop(L, 1);
    }
    for (int a = 1; a < nk; a++) { char *t = keys[a]; int b = a; while (b > 0 && key_cmp(keys[b - 1], t) > 0) { keys[b] = keys[b - 1]; b--; } keys[b] = t; }
    for (int k = 0; k < nk; k++) {
        lua_getfield(L, i, keys[k]);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_Integer v; const char *q = keys[k]; v = 0; int ok = *q != 0;   /* clé numérique */
            for (; *q && ok; q++) { if (*q < '0' || *q > '9') ok = 0; else v = v * 10 + (*q - '0'); }
            if (ok) lua_rawgeti(L, i, v); else lua_pushnil(L); }
        Json *v = to_json(L, -1, depth + 1, err);
        lua_pop(L, 1);
        if (!v || F->json_ajouter(j, keys[k], v) < 0) {
            if (v) F->json_liberer(v);
            for (int q = 0; q < nk; q++) F->liberer(keys[q]);
            F->liberer(keys); F->json_liberer(j);
            if (!*err) *err = "m\xc3\xa9moire insuffisante";
            return NULL;
        }
    }
    for (int k = 0; k < nk; k++) F->liberer(keys[k]);
    F->liberer(keys);
    return j;
}
static int l_json_ecrire(lua_State *L) {            /* json.ecrire(valeur, [indentation]) -> texte ou nil, erreur */
    const char *err = NULL;
    int ind = lua_isboolean(L, 2) ? (lua_toboolean(L, 2) ? 2 : 0) : opti(L, 2, 0);
    Json *j = to_json(L, 1, 0, &err);
    if (!j) { lua_pushnil(L); lua_pushfstring(L, "json.ecrire : %s", err ? err : "m\xc3\xa9moire insuffisante"); return 2; }
    char *t = F->json_ecrire(j, ind);
    F->json_liberer(j);
    if (!t) { lua_pushnil(L); lua_pushstring(L, "json.ecrire : m\xc3\xa9moire insuffisante"); return 2; }
    lua_pushstring(L, t);
    F->liberer(t);
    return 1;
}
static int mark_as(lua_State *L, const char *mt) {
    if (lua_isnoneornil(L, 1)) lua_newtable(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    luaL_setmetatable(L, mt);
    return 1;
}
static int l_json_tableau(lua_State *L) { return mark_as(L, "FarfaJsonTableau"); }   /* json.tableau(t) : écrit [ ] même vide */
static int l_json_objet(lua_State *L) { return mark_as(L, "FarfaJsonObjet"); }       /* json.objet(t) : écrit { } */
static int nul_tostring(lua_State *L) { lua_pushliteral(L, "null"); return 1; }
static const luaL_Reg json_f[] = { { "lire", l_json_lire }, { "ecrire", l_json_ecrire }, { "tableau", l_json_tableau },
    { "objet", l_json_objet }, { NULL, NULL } };
static void json_open(lua_State *L) {
    luaL_newmetatable(L, "FarfaJsonTableau"); lua_pushliteral(L, "tableau JSON"); lua_setfield(L, -2, "__name"); lua_pop(L, 1);
    luaL_newmetatable(L, "FarfaJsonObjet"); lua_pushliteral(L, "objet JSON"); lua_setfield(L, -2, "__name"); lua_pop(L, 1);
    lua_newtable(L); luaL_setfuncs(L, json_f, 0);
    lua_newuserdatauv(L, 1, 0);                     /* json.nul : une seule valeur, comparable avec == */
    lua_newtable(L); lua_pushcfunction(L, nul_tostring); lua_setfield(L, -2, "__tostring");
    lua_pushliteral(L, "null"); lua_setfield(L, -2, "__name");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1); lua_setfield(L, LUA_REGISTRYINDEX, "FarfaJsonNul");
    lua_setfield(L, -2, "nul");
    lua_setglobal(L, "json");
}

/* ---------- ressources du paquet ---------- */
static int l_res_lire(lua_State *L) {               /* ressource.lire(nom) → données (texte) ou nil, erreur */
    int n; const char *nm = luaL_checkstring(L, 1);
    const void *b = F->ressource(nm, &n);
    if (!b) { lua_pushnil(L); lua_pushfstring(L, "ressource \xc2\xab %s \xc2\xbb introuvable", nm); return 2; }
    lua_pushlstring(L, b, n);
    return 1;
}
static int l_res_image(lua_State *L) {              /* ressource.image(nom) → image ou nil, erreur */
    const char *nm = luaL_checkstring(L, 1);
    Image *im = F->ressource_image(nm);
    if (!im) {
        lua_pushnil(L);
        lua_pushfstring(L, F->ressource(nm, NULL) ? "ressource \xc2\xab %s \xc2\xbb : image illisible" : "ressource \xc2\xab %s \xc2\xbb introuvable", nm);
        return 2;
    }
    struct limg *m = img_push(L);
    m->im = *im; m->src = im;
    return 1;
}
static int l_res_existe(lua_State *L) { lua_pushboolean(L, F->ressource(luaL_checkstring(L, 1), NULL) != NULL); return 1; }
static int l_res_taille(lua_State *L) {
    int n; const void *b = F->ressource(luaL_checkstring(L, 1), &n);
    if (b) lua_pushinteger(L, n); else lua_pushnil(L);
    return 1;
}
static int l_res_liste(lua_State *L) {              /* ressource.liste([début du chemin]) → { "images/a.png", ... } */
    const char *pre = luaL_optstring(L, 1, "");
    int pl = (int)strlen(pre), k = 0;
    lua_newtable(L);
    for (int i = 0, n = F->ressource_nombre(); i < n; i++) {
        const char *nm = F->ressource_nom(i);
        int ok = 1;
        for (int j = 0; j < pl && ok; j++) {
            int a = (unsigned char)nm[j], b = (unsigned char)pre[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) ok = 0;
        }
        if (ok) { lua_pushstring(L, nm); lua_rawseti(L, -2, ++k); }
    }
    return 1;
}
static const luaL_Reg res_f[] = { { "lire", l_res_lire }, { "image", l_res_image }, { "existe", l_res_existe },
    { "taille", l_res_taille }, { "liste", l_res_liste }, { NULL, NULL } };

static int img_largeur(lua_State *L) { lua_pushinteger(L, chk_img(L, 1)->im.largeur); return 1; }
static int img_hauteur(lua_State *L) { lua_pushinteger(L, chk_img(L, 1)->im.hauteur); return 1; }
static int img_pixel(lua_State *L) {                /* img:pixel(x, y) → couleur ; img:pixel(x, y, couleur) */
    struct limg *m = chk_img(L, 1);
    int x = geti(L, 2), y = geti(L, 3);
    if (x < 0 || y < 0 || x >= m->im.largeur || y >= m->im.hauteur) { lua_pushnil(L); return 1; }
    couleur *p = &m->im.pixels[y * m->im.largeur + x];
    if (lua_isnoneornil(L, 4)) { lua_pushinteger(L, *p); return 1; }
    *p = col(L, 4);
    return 0;
}
static int img_remplir(lua_State *L) {
    struct limg *m = chk_img(L, 1); couleur c = col(L, 2);
    for (int k = 0; k < m->im.largeur * m->im.hauteur; k++) m->im.pixels[k] = c;
    return 0;
}
static int img_rect(lua_State *L) {                 /* img:rect(x, y, l, h, couleur) */
    struct limg *m = chk_img(L, 1);
    int x0 = geti(L, 2), y0 = geti(L, 3), x1 = x0 + geti(L, 4), y1 = y0 + geti(L, 5); couleur c = col(L, 6);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > m->im.largeur) x1 = m->im.largeur;
    if (y1 > m->im.hauteur) y1 = m->im.hauteur;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) m->im.pixels[y * m->im.largeur + x] = c;
    return 0;
}
static int l_dessin_image(lua_State *L) {           /* dessin.image(img, x, y, [opacité 0-255]) */
    need_draw(L);
    struct limg *m = chk_img(L, 1);
    F->image(m->im.pixels, m->im.largeur, m->im.hauteur, geti(L, 2), geti(L, 3), opti(L, 4, 255));
    return 0;
}

/* ---------- zones de saisie ---------- */
struct lchamp { Champ *c; };
static Champ *chk_champ(lua_State *L, int i) {
    struct lchamp *c = luaL_checkudata(L, i, "FarfaChamp");
    if (!c->c) luaL_error(L, "zone de saisie lib\xc3\xa9r\xc3\xa9""e");
    return c->c;
}
static int champ_gc(lua_State *L) { struct lchamp *c = luaL_checkudata(L, 1, "FarfaChamp"); if (c->c) F->champ_liberer(c->c); c->c = NULL; return 0; }
static int l_champ_creer(lua_State *L) {            /* champ.creer([longueur max], [texte]) */
    int max = opti(L, 1, 100);
    struct lchamp *c = lua_newuserdatauv(L, sizeof *c, 0);
    c->c = F->champ_creer(max < 1 ? 1 : max > 120 ? 120 : max);
    luaL_setmetatable(L, "FarfaChamp");
    if (!c->c) return luaL_error(L, "m\xc3\xa9moire insuffisante");
    if (lua_isstring(L, 2)) F->champ_definir(c->c, lua_tostring(L, 2));
    return 1;
}
static int champ_dessiner(lua_State *L) {
    need_draw(L);
    F->champ_dessiner(chk_champ(L, 1), geti(L, 2), geti(L, 3), geti(L, 4), opti(L, 5, 32), lua_toboolean(L, 6));
    return 0;
}
static int champ_clavier(lua_State *L) {            /* c:clavier(t) avec la touche reçue par f:clavier(t) → vrai si le texte change */
    Champ *c = chk_champ(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    Touche t;
    lua_getfield(L, 2, "code"); t.code = (unsigned short)lua_tointeger(L, -1);
    lua_getfield(L, 2, "_car"); t.car = (unsigned char)lua_tointeger(L, -1);
    lua_getfield(L, 2, "mods"); t.mods = (unsigned char)lua_tointeger(L, -1);
    lua_pop(L, 3);
    lua_pushboolean(L, F->champ_clavier(c, &t));
    return 1;
}
static int champ_texte(lua_State *L) { lua_pushstring(L, F->champ_texte(chk_champ(L, 1))); return 1; }
static int champ_definir(lua_State *L) { F->champ_definir(chk_champ(L, 1), luaL_checkstring(L, 2)); return 0; }

/* ---------- fichiers ---------- */
static int dir_arg(lua_State *L, int i, int def) {
    static const char *const n[] = { "bureau", "documents", "images", "musique", "videos", "telechargements", "racine", "donnees", NULL };
    if (lua_isnoneornil(L, i)) return def;
    if (lua_isinteger(L, i)) return (int)lua_tointeger(L, i);
    int k = luaL_checkoption(L, i, NULL, n);
    return k == 6 ? DOSSIER_RACINE : k == 7 ? F->dossier_donnees() : F->dossier_personnel(k);
}
static int l_f_dossier(lua_State *L) { lua_pushinteger(L, dir_arg(L, 1, F->dossier_personnel(DOSSIER_DOCUMENTS))); return 1; }
static int fail(lua_State *L) { lua_pushnil(L); lua_pushstring(L, F->erreur_fichier()); return 2; }
static int l_f_lire(lua_State *L) {                 /* fichier.lire(dossier, nom) → texte ou nil, erreur */
    int d = dir_arg(L, 1, 0), n = 0;
    void *b = F->fichier_lire(d, luaL_checkstring(L, 2), &n);
    if (!b) return fail(L);
    lua_pushlstring(L, b, n);
    F->liberer(b);
    return 1;
}
static int l_f_ecrire(lua_State *L) {               /* fichier.ecrire(dossier, nom, texte) → vrai ou nil, erreur */
    int d = dir_arg(L, 1, 0); size_t n;
    const char *nm = luaL_checkstring(L, 2), *s = luaL_checklstring(L, 3, &n);
    if (F->fichier_ecrire(d, nm, s, (int)n) < 0) return fail(L);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_f_trouver(lua_State *L) { int e = F->element_trouver(dir_arg(L, 1, 0), luaL_checkstring(L, 2)); if (e < 0) lua_pushnil(L); else lua_pushinteger(L, e); return 1; }
static int l_f_lister(lua_State *L) {
    static int t[256];
    int n = F->dossier_lister(dir_arg(L, 1, 0), t, 256);
    lua_createtable(L, n > 0 ? n : 0, 0);
    for (int k = 0; k < n; k++) { lua_pushinteger(L, t[k]); lua_rawseti(L, -2, k + 1); }
    return 1;
}
static int l_f_nom(lua_State *L) { lua_pushstring(L, F->element_nom(geti(L, 1))); return 1; }
static int l_f_estdossier(lua_State *L) { lua_pushboolean(L, F->element_est_dossier(geti(L, 1))); return 1; }
static int l_f_taille(lua_State *L) { lua_pushinteger(L, F->element_taille(geti(L, 1))); return 1; }
static int l_f_parent(lua_State *L) { lua_pushinteger(L, F->element_parent(geti(L, 1))); return 1; }
static int l_f_creer(lua_State *L) { int e = F->dossier_creer(dir_arg(L, 1, 0), luaL_checkstring(L, 2)); if (e < 0) return fail(L); lua_pushinteger(L, e); return 1; }
static int l_f_suppr(lua_State *L) { if (F->element_supprimer(geti(L, 1)) < 0) return fail(L); lua_pushboolean(L, 1); return 1; }
static int l_f_ouvrir(lua_State *L) { F->ouvrir(geti(L, 1)); return 0; }

/* ---------- divers ---------- */
static int l_reg_lire(lua_State *L) { lua_pushinteger(L, F->reglage_lire(luaL_checkstring(L, 1), opti(L, 2, 0))); return 1; }
static int l_reg_ecrire(lua_State *L) {
    int v = lua_isboolean(L, 2) ? lua_toboolean(L, 2) : (int)luaL_checkinteger(L, 2);
    F->reglage_ecrire(luaL_checkstring(L, 1), v);
    return 0;
}
static int l_ms(lua_State *L) { lua_pushinteger(L, F->ms()); return 1; }
static int l_date(lua_State *L) {
    Date d; F->date(&d);
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, d.annee); lua_setfield(L, -2, "annee");
    lua_pushinteger(L, d.mois); lua_setfield(L, -2, "mois");
    lua_pushinteger(L, d.jour); lua_setfield(L, -2, "jour");
    lua_pushinteger(L, d.heure); lua_setfield(L, -2, "heure");
    lua_pushinteger(L, d.minute); lua_setfield(L, -2, "minute");
    lua_pushinteger(L, d.seconde); lua_setfield(L, -2, "seconde");
    return 1;
}
static int l_rapide(lua_State *L) { F->animation_rapide(lua_toboolean(L, 1)); return 0; }
static int l_bip(lua_State *L) { F->son_bip(opti(L, 1, 880), opti(L, 2, 120)); return 0; }
static int l_copier(lua_State *L) { size_t n; const char *s = luaL_checklstring(L, 1, &n); F->copier(s, (int)n); return 0; }
static int l_coller(lua_State *L) { int n = 0; const char *s = F->coller(&n); lua_pushlstring(L, s ? s : "", s ? n : 0); return 1; }
static int l_version(lua_State *L) { lua_pushstring(L, F->version_systeme()); return 1; }
static int l_ecran(lua_State *L) { lua_pushinteger(L, F->ecran_largeur()); lua_pushinteger(L, F->ecran_hauteur()); return 2; }
static int l_quitter(lua_State *L) { close_all(H(L)); return 0; }
static int l_rvb(lua_State *L) {                    /* rvb(rouge, vert, bleu, [opacité]) : composantes 0 à 255 */
    int r = geti(L, 1) & 255, v = geti(L, 2) & 255, b = geti(L, 3) & 255, a = opti(L, 4, 255) & 255;
    lua_pushinteger(L, RVBA(r, v, b, a));
    return 1;
}
static int l_theme(lua_State *L) {
    const Theme *t = F->theme();
    static const char *const n[] = { "texte", "texte2", "texte3", "fond", "cote", "bordure", "accent", "accent_survol", "sur_accent",
        "selection", "survol", "separateur", "carte", "bordure_carte", "champ", "bordure_champ", "controle", "controle_survol",
        "controle_appui", "bordure_controle", "accent_appui" };
    const couleur *c = &t->texte;
    lua_createtable(L, 0, 22);
    for (int k = 0; k < 21; k++) { lua_pushinteger(L, c[k]); lua_setfield(L, -2, n[k]); }
    lua_pushboolean(L, t->sombre); lua_setfield(L, -2, "sombre");
    return 1;
}

static const luaL_Reg fen_m[] = {
    { "redessiner", l_fen_redessiner }, { "titre", l_fen_titre }, { "taille", l_fen_taille }, { "dimensions", l_fen_dimensions },
    { "limites", l_fen_limites }, { "premier_plan", l_fen_premier }, { "active", l_fen_active }, { "fermer", l_fen_fermer },
    { "ouverte", l_fen_ouverte }, { "menus", l_fen_menus }, { "cocher_menu", l_fen_cocher }, { "activer_menu", l_fen_activer },
    { "menu_contextuel", l_fen_menu_ctx }, { "message", l_message }, { "saisie", l_saisie }, { "choisir_fichier", l_choisir },
    { NULL, NULL } };
static const luaL_Reg fen_f[] = { { "ouvrir", l_fen_ouvrir }, { NULL, NULL } };
static const luaL_Reg dessin_f[] = {
    { "fond", l_fond }, { "rect", l_rect }, { "rect_arrondi", l_rect_arrondi }, { "contour", l_contour }, { "cercle", l_cercle },
    { "anneau", l_anneau }, { "ligne", l_ligne }, { "texte", l_texte }, { "texte_centre", l_texte_centre },
    { "texte_tronque", l_texte_tronque }, { "largeur_texte", l_largeur_texte }, { "hauteur_police", l_hauteur_police },
    { "decoupe", l_decoupe }, { "bouton", l_bouton }, { "case", l_case }, { "interrupteur", l_inter }, { "option", l_option },
    { "carte", l_carte }, { "defilement", l_defil }, { "image", l_dessin_image }, { "sprite", l_sprite },
    { "grand_texte", l_grand_texte }, { "grand_texte_centre", l_grand_texte_centre }, { "largeur_grand_texte", l_largeur_grand },
    { "hauteur_grand_texte", l_hauteur_grand }, { NULL, NULL } };
static const luaL_Reg img_m[] = { { "largeur", img_largeur }, { "hauteur", img_hauteur }, { "pixel", img_pixel },
    { "remplir", img_remplir }, { "rect", img_rect }, { "liberer", img_gc }, { "dessiner", img_dessiner }, { NULL, NULL } };
static const luaL_Reg img_f[] = { { "charger", l_img_charger }, { "creer", l_img_creer }, { NULL, NULL } };
static const luaL_Reg champ_m[] = { { "dessiner", champ_dessiner }, { "clavier", champ_clavier }, { "texte", champ_texte },
    { "definir", champ_definir }, { NULL, NULL } };
static const luaL_Reg champ_f[] = { { "creer", l_champ_creer }, { NULL, NULL } };
static const luaL_Reg fichier_f[] = {
    { "dossier", l_f_dossier }, { "lire", l_f_lire }, { "ecrire", l_f_ecrire }, { "trouver", l_f_trouver }, { "lister", l_f_lister },
    { "nom", l_f_nom }, { "est_dossier", l_f_estdossier }, { "taille", l_f_taille }, { "parent", l_f_parent },
    { "creer_dossier", l_f_creer }, { "supprimer", l_f_suppr }, { "ouvrir", l_f_ouvrir }, { NULL, NULL } };
static const luaL_Reg reglage_f[] = { { "lire", l_reg_lire }, { "ecrire", l_reg_ecrire }, { NULL, NULL } };
static const luaL_Reg temps_f[] = { { "ms", l_ms }, { "date", l_date }, { "rapide", l_rapide }, { NULL, NULL } };
static const luaL_Reg son_f[] = { { "bip", l_bip }, { "charger", l_son_charger }, { "depuis_donnees", l_son_donnees },
    { "arreter", l_son_arreter }, { "volume", l_son_volume }, { "en_cours", l_son_en_cours }, { "musique", l_musique },
    { "arreter_musique", l_musique_arreter }, { "volume_musique", l_musique_volume }, { NULL, NULL } };
static const luaL_Reg son_m[] = { { "jouer", son_jouer }, { "liberer", son_gc }, { NULL, NULL } };
static const luaL_Reg pp_f[] = { { "copier", l_copier }, { "coller", l_coller }, { NULL, NULL } };
static const luaL_Reg sys_f[] = { { "version", l_version }, { "ecran", l_ecran }, { "quitter", l_quitter }, { NULL, NULL } };
static const luaL_Reg glob_f[] = { { "message", l_message }, { "saisie", l_saisie }, { "choisir_fichier", l_choisir },
    { "notification", l_notification }, { "rvb", l_rvb }, { "theme", l_theme }, { NULL, NULL } };

static void newlib(lua_State *L, const char *name, const luaL_Reg *f) {
    lua_newtable(L); luaL_setfuncs(L, f, 0); lua_setglobal(L, name);
}
static void newclass(lua_State *L, const char *name, const luaL_Reg *m, lua_CFunction gc) {
    luaL_newmetatable(L, name);
    lua_newtable(L); luaL_setfuncs(L, m, 0); lua_setfield(L, -2, "__index");
    if (gc) { lua_pushcfunction(L, gc); lua_setfield(L, -2, "__gc"); }
    lua_pop(L, 1);
}

/* ---------- lancement, arrêt ---------- */
void lua_app_start(const struct farfa_api *api, const char *name, const char *src, int len, int file, const struct lua_sink *sink, const char *chunk, void **out) {
    F = api;
    *out = NULL;
    struct lhost *h = F->allouer(sizeof *h);
    if (!h) return;
    memset(h, 0, sizeof *h);
    scopy(h->name, name, sizeof h->name);
    if (sink) h->sink = *sink;
    lua_State *L = h->L = flua_new();
    if (!L) { F->liberer(h); return; }
    *(struct lhost **)lua_getextraspace(L) = h;
    *out = h;
    lua_sethook(L, hook, LUA_MASKCOUNT, 20000);
    newclass(L, "FarfaFenetre", fen_m, NULL);
    lua_getfield(L, LUA_REGISTRYINDEX, "FarfaFenetre");
    lua_pushstring(L, "fen\xc3\xaatre"); lua_setfield(L, -2, "__name");
    lua_pop(L, 1);
    newclass(L, "FarfaImage", img_m, img_gc);
    newclass(L, "FarfaChamp", champ_m, champ_gc);
    newclass(L, "FarfaSon", son_m, son_gc);
    newlib(L, "fenetre", fen_f); newlib(L, "dessin", dessin_f); newlib(L, "image", img_f); newlib(L, "champ", champ_f);
    newlib(L, "fichier", fichier_f); newlib(L, "reglage", reglage_f); newlib(L, "temps", temps_f); newlib(L, "son", son_f);
    newlib(L, "presse_papiers", pp_f); newlib(L, "systeme", sys_f); newlib(L, "ressource", res_f); newlib(L, "clavier", clavier_f); json_open(L);
    lua_pushglobaltable(L); luaL_setfuncs(L, glob_f, 0); lua_pop(L, 1);
    /* hasard : graine différente à chaque lancement */
    lua_getglobal(L, "math"); lua_getfield(L, -1, "randomseed");
    lua_pushinteger(L, F->hasard()); lua_pushinteger(L, F->ms());
    lua_call(L, 2, 0); lua_pop(L, 1);
    if (len > 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) { src += 3; len -= 3; }
    int st = luaL_loadbufferx(L, src, len, chunk, "t");    /* texte seulement : pas de code précompilé */
    if (st != LUA_OK) {
        struct lhost *save = running; running = h;
        report(h, lua_tostring(L, -1));
        running = save;
        lua_pop(L, 1);
    } else {
        if (file >= 0) lua_pushinteger(L, file); else lua_pushnil(L);
        call(h, 1, 0);
    }
    done(h);
}
void lua_app_again(void *p, int file) {
    struct lhost *h = p;
    if (!h || h->dead) return;
    lua_getglobal(h->L, "nouveau_lancement");
    if (lua_isfunction(h->L, -1)) {
        if (file >= 0) lua_pushinteger(h->L, file); else lua_pushnil(h->L);
        call(h, 1, 0);
        done(h);
        return;
    }
    lua_pop(h->L, 1);
    if (h->wins) F->fenetre_premier_plan(h->wins->f);
}
/* plus aucune fenêtre : l'état Lua est fermé (après le rappel en cours s'il y en a un) */
void lua_app_stop(void *p) {
    struct lhost *h = p;
    if (!h) return;
    h->dead = 1;
    if (h->depth) h->close_later = 1;
    else host_free(h);
}
void lua_app_kill(void *p) { struct lhost *h = p; if (h) h->dead = 1; }

/* vérification de la syntaxe (Atelier Lua : « Créer l'application ») */
int lua_check(const char *src, int len, const char *chunk, char *err, int max) {
    lua_State *L = flua_new();
    if (!L) { scopy(err, "m\xc3\xa9moire insuffisante", max); return -1; }
    int st = luaL_loadbufferx(L, src, len, chunk, "t");
    if (st != LUA_OK) translate(lua_tostring(L, -1), err, max);
    flua_close(L);
    return st == LUA_OK ? 0 : -1;
}
