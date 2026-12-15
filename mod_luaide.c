/* mod_luaide.c - Atelier Lua : écrire, essayer et emballer des applications FarfaOS en Lua
 *
 * Éditeur de code (coloration de Lua, numéros de ligne, indentation automatique, annuler,
 * rechercher), console (print et erreurs, un clic sur une erreur mène à sa ligne), bouton
 * Exécuter (le programme tourne comme une vraie application, sans être installé), propriétés de
 * l'application (lignes « -- @cle: valeur » au début du programme) et « Créer l'application »,
 * qui fabrique un fichier .fapp à partager : il s'installe d'un double-clic sur un autre FarfaOS.
 * Le texte est gardé en Latin-1 comme dans le reste du système, les fichiers .lua en UTF-8. */
#include "ui.h"
#include "version.h"
#include "lua_host.h"

unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *x, int *y, int *comp, int req);
void stbi_image_free(void *p);
int fs_resolve(int cwd, const char *path);
void fs_path(int dir, char *out, int max);
extern const char *const lua_example_names[];
extern const char *const lua_example_files[];
extern const char *const lua_examples[];
extern const int lua_nexamples;

#define ED_MAX (256 * 1024)
#define LMAX 32768
#define TOOL_H 50
#define STAT_H 26
#define CHEAD_H 30
#define CON_H 156
#define LH 19
#define IND 2
#define NUNDO 40
#define CON_N 400
#define CON_W 180
#define SB_W 12

enum { C_TEXT, C_KW, C_STR, C_COM, C_NUM, C_LIB };
enum { K_OUT, K_ERR, K_INFO, K_OK };
enum { B_NONE, B_RUN, B_STOP, B_PROPS, B_BUILD, B_HELP, B_CLEAR };
enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_BUILD, M_CLOSE,
       M_UNDO = 10, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_COMMENT, M_FIND, M_FINDNEXT, M_GOTO,
       M_RUN = 20, M_STOP, M_CHECK, M_PROPS, M_RES,
       M_EX = 30,
       M_HELP = 60, M_ABOUT };
enum { A_NONE, A_NEW, A_OPEN, A_EXAMPLE, A_FILE, A_CLOSE };

struct usnap { u8 *t; int len, caret; };
struct cline { char s[CON_W]; u8 kind; int line; };
static struct ide {
    int used;
    struct window *win;
    u8 *t; int len, caret, anchor, top, left, mod, drag, wantx;
    int *ls; u8 *lst; int nl;
    struct usnap und[NUNDO], red[NUNDO]; int nund, nred, ukind; u32 ulast;
    int entry, dir; char name[FS_NAME];
    struct cline *con; int chead, ccount, cscroll, copen;
    int err_line, had_error, stop_pending, focus_back;
    int hover, press;
    int action, action_arg;                         /* action qui attend « Enregistrer les modifications ? » */
    char find[64];
    struct menubar mb;
} I;
static int cw;                                      /* largeur d'un caractère (police à chasse fixe) */
static char *s_rchr(char *s, int c) { char *r = NULL; for (; *s; s++) if (*s == c) r = s; return r; }

/* ---------- couleurs ---------- */
static color c_kw(void) { return HEX(T.dark ? 0xD38CFF : 0x8E24AA); }
static color c_str(void) { return HEX(T.dark ? 0x9CD67C : 0x2E7D32); }
static color c_com(void) { return HEX(T.dark ? 0x8C98A4 : 0x8A8A8A); }
static color c_num(void) { return HEX(T.dark ? 0xFFAE57 : 0xC75000); }
static color c_lib(void) { return HEX(T.dark ? 0x60CDFF : 0x0067C0); }
static color c_err(void) { return HEX(T.dark ? 0xFF7B72 : 0xC42B1C); }
static color c_ok(void) { return HEX(T.dark ? 0x6CCB5F : 0x107C10); }
static color ed_bg(void) { return HEX(T.dark ? 0x1E1F22 : 0xFFFFFF); }
static color gut_bg(void) { return HEX(T.dark ? 0x26282C : 0xF5F6F8); }
static color cur_line(void) { return T.dark ? 0xFF2A2D32 : 0xFFF2F6FC; }
static color err_bg(void) { return T.dark ? 0xFF4A2222 : 0xFFFDE7E7; }

/* ---------- Latin-1 <-> UTF-8 ---------- */
static int put_utf8(u8 c, u8 *o) {                  /* 0x80 = € (comme le reste de FarfaOS) */
    if (c < 0x80) { o[0] = c; return 1; }
    if (c == 0x80) { o[0] = 0xE2; o[1] = 0x82; o[2] = 0xAC; return 3; }
    o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 63); return 2;
}
static int l1_of(u32 c) { return c == 0x20AC ? 0x80 : c < 256 && (c < 0x80 || c >= 0xA0) ? (int)c : '?'; }
static int to_utf8(const u8 *s, int n, u8 *o) { int k = 0; for (int i = 0; i < n; i++) k += put_utf8(s[i], o + k); return k; }
static void l1_to_utf8z(const char *s, char *o, int max) {
    int k = 0;
    for (; *s && k < max - 4; s++) k += put_utf8((u8)*s, (u8 *)o + k);
    o[k] = 0;
}

/* ---------- lignes et coloration ---------- */
static const char *const kws[] = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
    "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while", NULL };
static const char *const libs[] = { "fenetre", "dessin", "fichier", "champ", "image", "temps", "son", "presse_papiers", "reglage", "ressource", "clavier", "json",
    "systeme", "theme", "rvb", "message", "saisie", "choisir_fichier", "notification", "nouveau_lancement", "print", "math",
    "string", "table", "utf8", "coroutine", "pairs", "ipairs", "tostring", "tonumber", "type", "pcall", "xpcall", "error",
    "select", "assert", "setmetatable", "getmetatable", "rawget", "rawset", "rawequal", "rawlen", "next", "load",
    "collectgarbage", "self", "_G", "_VERSION", NULL };
static int isid(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0xC0; }
static int word_in(const u8 *s, int n, const char *const *l) {
    for (; *l; l++) if ((int)strlen(*l) == n && !memcmp(*l, s, n)) return 1;
    return 0;
}
static int long_open(const u8 *s, int n, int i, int *lvl) {   /* « [==[ » : longueur, sinon 0 */
    int k = i + 1, e = 0;
    while (k < n && s[k] == '=') { k++; e++; }
    if (k < n && s[k] == '[') { *lvl = MIN(e, 120); return k - i + 1; }
    return 0;
}
typedef void (*emit_fn)(int a, int b, int cls);
/* une ligne ; st : 0, ou commentaire long (1 + 2 × niveau), ou chaîne longue (2 + 2 × niveau) ; renvoie l'état à la fin */
static int lex(const u8 *s, int n, int st, emit_fn em) {
    int i = 0;
    while (i < n) {
        if (st) {
            int lvl = (st - 1) / 2, cls = (st & 1) ? C_COM : C_STR, end = -1;
            for (int j = i; j < n && end < 0; j++)
                if (s[j] == ']') {
                    int k = j + 1, e = 0;
                    while (k < n && s[k] == '=') { k++; e++; }
                    if (k < n && s[k] == ']' && e == lvl) end = k + 1;
                }
            if (end < 0) { if (em) em(i, n, cls); return st; }
            if (em) em(i, end, cls);
            i = end; st = 0;
            continue;
        }
        u8 c = s[i]; int a = i, lvl, o;
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            o = i + 2 < n && s[i + 2] == '[' ? long_open(s, n, i + 2, &lvl) : 0;
            if (o) { if (em) em(i, i + 2 + o, C_COM); i += 2 + o; st = 1 + 2 * lvl; continue; }
            if (em) em(i, n, C_COM);
            return 0;
        }
        if (c == '[' && (o = long_open(s, n, i, &lvl))) { if (em) em(i, i + o, C_STR); i += o; st = 2 + 2 * lvl; continue; }
        if (c == '"' || c == '\'') {
            i++;
            while (i < n && s[i] != c) { if (s[i] == '\\' && i + 1 < n) i++; i++; }
            if (i < n) i++;
            if (em) em(a, i, C_STR);
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9')) {
            i++;
            while (i < n && (isid(s[i]) || s[i] == '.' || ((s[i] == '+' || s[i] == '-') && (s[i - 1] | 32) == 'e'))) i++;
            if (em) em(a, i, C_NUM);
            continue;
        }
        if (isid(c)) {
            while (i < n && isid(s[i])) i++;
            int cls = C_TEXT, field = a > 0 && (s[a - 1] == '.' || s[a - 1] == ':');
            if (word_in(s + a, i - a, kws)) cls = C_KW;
            else if (!field && word_in(s + a, i - a, libs)) cls = C_LIB;
            if (em) em(a, i, cls);
            continue;
        }
        i++;
        if (em) em(a, i, C_TEXT);
    }
    return st;
}
static void relayout(void) {
    int st = 0, l = 0, a = 0;
    for (int i = 0; i <= I.len; i++) {
        if (i == I.len || I.t[i] == '\n') {
            if (l < LMAX) { I.ls[l] = a; I.lst[l] = st; l++; }
            st = lex(I.t + a, i - a, st, NULL);
            a = i + 1;
        }
    }
    I.nl = MAX(1, l);
}
static int line_of(int pos) {
    int lo = 0, hi = I.nl - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (I.ls[m] <= pos) lo = m; else hi = m - 1; }
    return lo;
}
static int lstart(int l) { return I.ls[CLAMP(l, 0, I.nl - 1)]; }
static int lend(int l) { return l + 1 < I.nl ? I.ls[l + 1] - 1 : I.len; }
static int indent_of(int l) { int a = lstart(l), e = lend(l), k = 0; while (a + k < e && I.t[a + k] == ' ') k++; return k; }
static int blank(int l) { return indent_of(l) == lend(l) - lstart(l); }

/* ---------- géométrie (coordonnées de la zone cliente) ---------- */
static int con_h(struct window *w) { return MAX(60, MIN(CON_H, CH(w) - TOOL_H - STAT_H - 140)); }
static int ed_h(struct window *w) { return CH(w) - TOOL_H - STAT_H - con_h(w); }
static int rows(struct window *w) { return MAX(1, (ed_h(w) - 8) / LH); }
static int gut_w(void) { int d = 1, n = I.nl; while (n >= 10) { d++; n /= 10; } return 22 + MAX(2, d) * cw; }
static int tx0(void) { return gut_w() + 8; }
static int tw(struct window *w) { return CW(w) - tx0() - SB_W - 4; }

static void scroll_caret(void) {
    struct window *w = I.win;
    int l = line_of(I.caret), r = rows(w);
    if (l < I.top) I.top = l;
    if (l >= I.top + r) I.top = l - r + 1;
    I.top = CLAMP(I.top, 0, MAX(0, I.nl - 1));
    int x = (I.caret - lstart(l)) * cw;
    if (x < I.left) I.left = MAX(0, x - 8 * cw);
    if (x > I.left + tw(w) - cw) I.left = x - tw(w) + 8 * cw;
}
static void update_title(void) {
    char t[96];
    sprintf(t, "%sAtelier Lua - %s", I.mod ? "*" : "", I.name[0] ? I.name : "sans titre");
    char u[96]; l1_to_utf8z(t, u, sizeof u);
    win_set_title(I.win, u);
}
static void changed(void) {
    I.mod = 1; I.err_line = 0;
    relayout(); scroll_caret(); update_title(); win_invalidate(I.win);
}

/* ---------- annuler / rétablir ---------- */
static void snap_free(struct usnap *s) { kfree(s->t); s->t = NULL; }
static int snap_take(struct usnap *s) {
    s->t = kalloc_try(I.len + 1);
    if (!s->t) return 0;
    memcpy(s->t, I.t, I.len); s->len = I.len; s->caret = I.caret;
    return 1;
}
static void snap_push(struct usnap *st, int *n, struct usnap s) {
    if (*n == NUNDO) { snap_free(&st[0]); memmove(st, st + 1, (NUNDO - 1) * sizeof *st); (*n)--; }
    st[(*n)++] = s;
}
static void undo_clear(void) {
    for (int k = 0; k < I.nund; k++) snap_free(&I.und[k]);
    for (int k = 0; k < I.nred; k++) snap_free(&I.red[k]);
    I.nund = I.nred = 0; I.ukind = -1;
}
static void snapshot(int kind) {                    /* kind : 0 toujours, sinon regroupe la frappe continue */
    if (kind && kind == I.ukind && now_ms - I.ulast < 1500) { I.ulast = now_ms; return; }
    struct usnap s;
    if (!snap_take(&s)) return;
    snap_push(I.und, &I.nund, s);
    for (int k = 0; k < I.nred; k++) snap_free(&I.red[k]);
    I.nred = 0; I.ukind = kind; I.ulast = now_ms;
}
static void undo(int redo) {
    struct usnap *from = redo ? I.red : I.und, *to = redo ? I.und : I.red;
    int *nf = redo ? &I.nred : &I.nund, *nt = redo ? &I.nund : &I.nred;
    if (!*nf) return;
    struct usnap cur;
    if (!snap_take(&cur)) return;
    snap_push(to, nt, cur);
    struct usnap s = from[--*nf];
    memcpy(I.t, s.t, s.len); I.len = s.len; I.caret = MIN(s.caret, I.len); I.anchor = -1;
    snap_free(&s);
    I.ukind = -1;
    changed();
}

/* ---------- modifications ---------- */
static int sel(int *a, int *b) {
    if (I.anchor < 0 || I.anchor == I.caret) return 0;
    *a = MIN(I.anchor, I.caret); *b = MAX(I.anchor, I.caret);
    return 1;
}
static int ins(int at, const u8 *s, int n) {
    if (I.len + n > ED_MAX) { show_toast("Le programme est trop long (256 Ko au plus)"); return 0; }
    memmove(I.t + at + n, I.t + at, I.len - at); memcpy(I.t + at, s, n); I.len += n;
    return 1;
}
static void del(int at, int n) { memmove(I.t + at, I.t + at + n, I.len - at - n); I.len -= n; }
static int del_sel(void) {
    int a, b;
    if (!sel(&a, &b)) { I.anchor = -1; return 0; }
    del(a, b - a); I.caret = a; I.anchor = -1;
    return 1;
}
static void type_str(const u8 *s, int n) { del_sel(); relayout(); if (ins(I.caret, s, n)) I.caret += n; }
static void copy_sel(void) { int a, b; if (sel(&a, &b)) clip_set((const char *)I.t + a, b - a); }
static void paste(void) {
    int n; const char *c = clip_get(&n);
    if (!n) return;
    snapshot(0);
    u8 *b = kalloc_try(n * IND + 1);
    if (!b) return;
    int k = 0;
    for (int i = 0; i < n; i++) {
        u8 ch = c[i];
        if (ch == '\r') continue;
        if (ch == '\t') { for (int j = 0; j < IND; j++) b[k++] = ' '; continue; }
        b[k++] = ch;
    }
    type_str(b, k);
    kfree(b);
    changed();
}
/* lignes touchées par la sélection (ou celle du curseur) */
static void sel_lines(int *l0, int *l1) {
    int a, b;
    if (sel(&a, &b)) { *l0 = line_of(a); *l1 = line_of(b); if (*l1 > *l0 && b == lstart(*l1)) (*l1)--; }
    else *l0 = *l1 = line_of(I.caret);
}
static void shift_lines(int dir) {                  /* Tab / Maj+Tab sur plusieurs lignes */
    int l0, l1; sel_lines(&l0, &l1);
    snapshot(0);
    static const u8 sp[8] = "        ";
    for (int l = l1; l >= l0; l--) {
        int a = lstart(l);
        if (dir > 0) { if (!blank(l)) ins(a, sp, IND); }
        else { int k = MIN(IND, indent_of(l)); del(a, k); }
        relayout();
    }
    I.anchor = lstart(l0); I.caret = l1 + 1 < I.nl ? lstart(l1 + 1) : I.len;
    changed();
}
static void toggle_comment(void) {
    int l0, l1; sel_lines(&l0, &l1);
    int all = 1, mi = 1 << 30;
    for (int l = l0; l <= l1; l++) {
        if (blank(l)) continue;
        int a = lstart(l) + indent_of(l);
        mi = MIN(mi, indent_of(l));
        if (a + 1 >= lend(l) + 1 || I.t[a] != '-' || I.t[a + 1] != '-') all = 0;
    }
    if (mi == 1 << 30) return;
    snapshot(0);
    for (int l = l1; l >= l0; l--) {
        if (blank(l)) continue;
        int a = lstart(l);
        if (all) { int p = a + indent_of(l); del(p, p + 2 < lend(l) && I.t[p + 2] == ' ' ? 3 : 2); }
        else ins(a + mi, (const u8 *)"-- ", 3);
        relayout();
    }
    I.anchor = -1; I.caret = lstart(l0) + indent_of(l0);
    changed();
}
static int ends_word(int a, int e, const char *w) {
    int n = strlen(w);
    return e - a >= n && !memcmp(I.t + e - n, w, n) && (e - n == a || !isid(I.t[e - n - 1]));
}
static int has_word(int a, int e, const char *w) {
    int n = strlen(w);
    for (int i = a; i + n <= e; i++)
        if (!memcmp(I.t + i, w, n) && (i == a || !isid(I.t[i - 1])) && (i + n == e || !isid(I.t[i + n]))) return 1;
    return 0;
}
static void newline(void) {                         /* Entrée : garde l'indentation, l'augmente après un début de bloc */
    del_sel(); relayout();
    int l = line_of(I.caret), a = lstart(l), ind = 0;
    while (a + ind < I.caret && I.t[a + ind] == ' ') ind++;
    int e = I.caret;
    while (e > a && I.t[e - 1] == ' ') e--;
    int open = ends_word(a, e, "then") || ends_word(a, e, "do") || ends_word(a, e, "else") || ends_word(a, e, "repeat")
            || (e > a && (I.t[e - 1] == '{' || I.t[e - 1] == '('))
            || (e > a && I.t[e - 1] == ')' && has_word(a, e, "function") && !has_word(a, e, "end"));
    if (open) ind += IND;
    u8 b[128]; int n = 0;
    b[n++] = '\n';
    for (int k = 0; k < ind && n < 120; k++) b[n++] = ' ';
    while (I.caret < I.len && I.t[I.caret] == ' ') del(I.caret, 1);    /* espaces déplacés au début de la ligne */
    if (ins(I.caret, b, n)) I.caret += n;
}
static void maybe_dedent(void) {                    /* « end », « else », « until », « } » tapés : un cran à gauche */
    static const char *const w[] = { "end", "else", "elseif", "until", "}", NULL };
    relayout();
    int l = line_of(I.caret), a = lstart(l), ci = indent_of(l), e = lend(l);
    if (ci < IND || I.caret != e) return;
    int ok = 0;
    for (int k = 0; w[k]; k++) if ((int)strlen(w[k]) == e - a - ci && !memcmp(I.t + a + ci, w[k], e - a - ci)) ok = 1;
    if (!ok) return;
    int p = l - 1;
    while (p >= 0 && blank(p)) p--;
    int pi = p >= 0 ? indent_of(p) : 0;
    if (ci > pi - IND) { del(a, IND); I.caret -= IND; }
}

/* ---------- console ---------- */
static struct cline *con_at(int k) { return &I.con[(I.chead + k) % CON_N]; }
static struct cline *con_new(int kind) {
    if (I.ccount == CON_N) { I.chead = (I.chead + 1) % CON_N; I.ccount--; }
    struct cline *c = con_at(I.ccount++);
    c->s[0] = 0; c->kind = kind; c->line = 0;
    I.cscroll = 0;
    return c;
}
static void con_add(const char *utf8, int n, int kind) {   /* texte UTF-8 ; « \n » commence une ligne */
    struct cline *c = I.copen && I.ccount && kind == K_OUT ? con_at(I.ccount - 1) : NULL;
    const char *s = utf8, *end = utf8 + n;
    while (s < end) {
        if (*s == '\n') { c = NULL; s++; I.copen = 0; continue; }
        if (!c) { c = con_new(kind); I.copen = kind == K_OUT; }
        u32 ch = (u8)*s < 0x80 ? (u8)*s++ : (u32)utf8_next(&s);
        int l = strlen(c->s);
        if (ch == '\t') { while (l < CON_W - 1 && (l % 8 || !l)) c->s[l++] = ' '; c->s[l] = 0; continue; }
        if (ch < 32) continue;
        if (l < CON_W - 1) { c->s[l] = l1_of(ch); c->s[l + 1] = 0; }
    }
    if (kind != K_OUT) I.copen = 0;
    if (I.win) win_invalidate(I.win);
}
static void con_line(int kind, const char *utf8) { con_add(utf8, strlen(utf8), kind); }
/* « programme:12: ... » : numéro de ligne d'une erreur */
static int err_lineno(const char *m) {
    const char *p = strstr(m, "programme:");
    if (!p) return 0;
    p += 10;
    int n = 0;
    while (*p >= '0' && *p <= '9') n = n * 10 + *p++ - '0';
    return *p == ':' ? n : 0;
}
static void goto_line(int n) {
    I.caret = lstart(CLAMP(n - 1, 0, I.nl - 1)); I.anchor = -1;
    int l = line_of(I.caret);
    I.top = MAX(0, l - rows(I.win) / 3);
    scroll_caret();
}
static void show_error(const char *msg, int kind) {
    char b[300];
    int l = err_lineno(msg);
    const char *p = strstr(msg, "programme:");
    if (l && p) {                                   /* « programme:12: texte » -> « Erreur ligne 12 : texte » */
        p += 10; while (*p >= '0' && *p <= '9') p++;
        p++; while (*p == ' ') p++;
        sprintf(b, "%s ligne %d : ", kind == 1 ? "Erreur de syntaxe" : "Erreur", l);
    } else { sprintf(b, "%s : ", kind == 1 ? "Erreur de syntaxe" : "Erreur"); p = msg; }
    int n = strlen(b);
    strlcpy(b + n, p, sizeof b - n);
    con_line(K_ERR, b);
    con_at(I.ccount - 1)->line = l;
    if (l) { I.err_line = l; goto_line(l); }
}

/* ---------- manifeste (lignes « -- @cle: valeur » au début) ---------- */
/* ligne d'en-tête de cette clé : début de la valeur et fin de ligne ; -1 si absente */
static int hdr_find(const char *key, int *v0, int *v1, int *line) {
    int kl = strlen(key);
    for (int l = 0; l < I.nl; l++) {
        int a = lstart(l), e = lend(l);
        while (a < e && I.t[a] == ' ') a++;
        if (a == e) continue;
        if (e - a < 2 || I.t[a] != '-' || I.t[a + 1] != '-') return -1;   /* fin des commentaires du début */
        a += 2;
        while (a < e && I.t[a] == ' ') a++;
        if (a < e && I.t[a] == '@' && e - a > kl + 1 && !memcmp(I.t + a + 1, key, kl) && I.t[a + 1 + kl] == ':') {
            a += kl + 2;
            while (a < e && I.t[a] == ' ') a++;
            int b = e;
            while (b > a && I.t[b - 1] == ' ') b--;
            *v0 = a; *v1 = b; if (line) *line = l;
            return 0;
        }
    }
    return -1;
}
static void hdr_get(const char *key, char *out, int max) {   /* valeur en Latin-1 */
    int a, b;
    out[0] = 0;
    if (hdr_find(key, &a, &b, NULL) < 0) return;
    int n = MIN(b - a, max - 1);
    memcpy(out, I.t + a, n); out[n] = 0;
}
static void hdr_set(const char *key, const char *val) {    /* remplace, ajoute ou retire la ligne */
    int a, b, l;
    char line[200];
    sprintf(line, "-- @%s: %s", key, val);
    if (hdr_find(key, &a, &b, &l) == 0) {
        if (!*val) { int s = lstart(l), e = lend(l); del(s, MIN(e + 1, I.len) - s); }
        else { del(a, b - a); ins(a, (const u8 *)val, strlen(val)); }
        relayout();
        return;
    }
    if (!*val) return;
    int at = 0;                                     /* après les dernières lignes d'en-tête */
    for (int k = 0; k < I.nl; k++) {
        int s = lstart(k), e = lend(k);
        if (e - s >= 4 && !memcmp(I.t + s, "-- @", 4)) at = MIN(e + 1, I.len);
        else if (e > s) break;
    }
    if (at == I.len && at > 0 && I.t[at - 1] != '\n') ins(at++, (const u8 *)"\n", 1);
    int n = strlen(line);
    line[n++] = '\n';
    ins(at, (const u8 *)line, n);
    if (I.caret >= at) I.caret += n;
    relayout();
}
/* manifeste en UTF-8 ; strict = 0 : valeurs par défaut pour un essai */
static void manifest(struct lua_manifest *m, int strict) {
    char v[160];
    memset(m, 0, sizeof *m);
    hdr_get("id", v, 32); l1_to_utf8z(v, m->id, sizeof m->id);
    hdr_get("nom", v, 48); l1_to_utf8z(v, m->name, sizeof m->name);
    hdr_get("version", v, 16); l1_to_utf8z(v, m->version, sizeof m->version);
    hdr_get("auteur", v, 48); l1_to_utf8z(v, m->author, sizeof m->author);
    hdr_get("categorie", v, 16); l1_to_utf8z(v, m->cat, sizeof m->cat);
    for (char *c = m->cat; *c; c++) *c = to_lower((u8)*c);
    hdr_get("extensions", v, 48); l1_to_utf8z(v, m->exts, sizeof m->exts);
    hdr_get("description", v, 160); l1_to_utf8z(v, m->desc, sizeof m->desc);
    hdr_get("icone", m->icon, sizeof m->icon);     /* chemin : Latin-1, comme les noms de fichiers */
    hdr_get("ressources", m->res, sizeof m->res);
    if (strict) return;
    int ok = m->id[0] != 0;
    for (char *c = m->id; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) ok = 0;
    if (!ok) strcpy(m->id, "atelier-essai");
    if (!m->name[0]) {
        if (I.name[0]) { char n[48]; strlcpy(n, I.name, sizeof n); char *d = s_rchr(n, '.'); if (d) *d = 0; l1_to_utf8z(n, m->name, sizeof m->name); }
        else strcpy(m->name, "Programme Lua");
    }
    strcpy(m->version, "1.0");
    static const char *cats[5] = { "bureautique", "multimedia", "internet", "jeux", "systeme" };
    ok = 0;
    for (int k = 0; k < 5; k++) if (!strcmp(m->cat, cats[k])) ok = 1;
    if (!ok) strcpy(m->cat, "bureautique");
    m->exts[0] = 0;
}
/* icône : chemin absolu (/Images/x.png) ou relatif au dossier du programme ; NULL : icône par défaut */
static u8 *load_icon(const char *path, int *n, char *err) {
    *n = 0;
    if (!path[0]) return NULL;
    char d[160]; strlcpy(d, path, sizeof d);
    char *sl = s_rchr(d, '/'), *name = d;
    int dir = I.entry >= 0 ? I.dir : user_dir(UD_DOCS);
    if (sl) { *sl = 0; name = sl + 1; dir = fs_resolve(sl == d ? FS_ROOT : dir, sl == d ? "/" : d); }
    int e = dir >= 0 ? fs_find(dir, name) : -1;
    u8 *b = e >= 0 ? fs_load(e, 512 * 1024, n) : NULL;
    int w, h, c;
    u8 *px = b ? stbi_load_from_memory(b, *n, &w, &h, &c, 4) : NULL;
    if (px) { stbi_image_free(px); return b; }
    kfree(b);
    sprintf(err, "L'ic\xc3\xb4ne \xc2\xab %s \xc2\xbb est introuvable ou n'est pas une image (PNG ou JPEG, 512 Ko au plus).", path);
    return NULL;
}
/* dossier des ressources (« -- @ressources: dossier », relatif au dossier du programme) ; -1 si absent */
static int res_dir(const char *path) {
    if (!path[0]) return -1;
    int base = I.entry >= 0 ? I.dir : user_dir(UD_DOCS);
    return fs_resolve(path[0] == '/' ? FS_ROOT : base, path);
}
/* bloc de ressources du programme : NULL sans ressources ; *bad = 1 (et err) si le dossier pose problème */
static u8 *load_res(const struct lua_manifest *m, u32 *len, int *count, int *bad, char *err) {
    *len = 0; *count = 0; *bad = 0;
    if (!m->res[0]) return NULL;
    int d = res_dir(m->res);
    if (d < 0) {
        char u[200]; l1_to_utf8z(m->res, u, sizeof u);
        sprintf(err, "Le dossier des ressources \xc2\xab %s \xc2\xbb est introuvable (ligne \xc2\xab -- @ressources: \xc2\xbb).", u);
        *bad = 1; return NULL;
    }
    u8 *b = xapp_res_from_dir(d, len, count, err);
    if (!b && err[0]) *bad = 1;
    return b;
}
static void res_info(int count, u32 len) {
    if (!count) return;
    char b[96]; sprintf(b, "Ressources : %d fichier%s (%u Ko)", count, count > 1 ? "s" : "", (len + 1023) / 1024);
    con_line(K_INFO, b);
}
static u8 *script_utf8(u32 *n) {
    u8 *s = kalloc_try(I.len * 2 + 4);
    if (!s) return NULL;
    *n = to_utf8(I.t, I.len, s);
    return s;
}

/* ---------- exécuter ---------- */
static void sk_print(void *ctx, const char *s, int n) { (void)ctx; if (I.used) con_add(s, n, K_OUT); }
static void sk_error(void *ctx, const char *msg) {
    (void)ctx;
    if (!I.used) return;
    I.had_error = 1;
    show_error(msg, 0);
    I.stop_pending = 1;                             /* fenêtres fermées au prochain tour (pas pendant le rappel) */
    win_invalidate(I.win);
}
static void sk_ended(void *ctx) {
    (void)ctx;
    if (!I.used) return;
    if (!I.had_error) con_line(K_INFO, "Programme termin\xc3\xa9.");
    win_invalidate(I.win);
}
static void run(void) {
    if (xapp_temp_running()) xapp_temp_stop();
    struct lua_manifest m;
    manifest(&m, 0);
    char err[200];
    int il = 0;
    u8 *ic = load_icon(m.icon, &il, err);
    u32 sn, pn, rl; int rc, bad;
    char rerr[200];
    u8 *res = load_res(&m, &rl, &rc, &bad, rerr);
    if (bad) { kfree(ic); con_line(K_ERR, rerr); return; }
    u8 *src = script_utf8(&sn);
    if (!src) { kfree(ic); kfree(res); return; }
    u8 *pkg = xapp_make_lua_pkg(&m, ic ? ic : lua_icon_png, ic ? il : lua_icon_png_len, src, sn, res, rl, &pn, err);
    kfree(ic); kfree(src); kfree(res);
    if (!pkg) { con_line(K_ERR, err); return; }
    char b[96]; sprintf(b, "Ex\xc3\xa9""cution de \xc2\xab %s \xc2\xbb", m.name);
    con_line(K_INFO, b);
    res_info(rc, rl);
    I.err_line = 0; I.had_error = 0;
    struct lua_sink sk = { sk_print, sk_error, sk_ended, &I };
    if (xapp_run_temp(pkg, pn, &sk, err) < 0) con_line(K_ERR, err);
    win_invalidate(I.win);
}
static void stop(void) {
    if (!xapp_temp_running()) return;
    I.had_error = 1;
    con_line(K_INFO, "Programme arr\xc3\xaat\xc3\xa9.");
    xapp_temp_stop();
}
static int check_syntax(int quiet) {
    u32 n; u8 *s = script_utf8(&n);
    if (!s) return -1;
    char err[300];
    int r = lua_check((const char *)s, n, "=programme", err, sizeof err);
    kfree(s);
    if (r) show_error(err, 1);
    else if (!quiet) con_line(K_OK, "Syntaxe correcte.");
    win_invalidate(I.win);
    return r;
}

/* ---------- créer l'application (.fapp) ---------- */
static u8 *bpkg; static u32 bn; static char bname[48];
static void install_cb(int r, void *ctx) { if (r == R_YES) xapp_install_prompt((int)(u32)ctx); }
static void build_save_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !bpkg) { kfree(bpkg); bpkg = NULL; return; }
    int e = fs_write(dir, name, bpkg, bn);
    kfree(bpkg); bpkg = NULL;
    if (e < 0) { msgbox(I.win, "Cr\xc3\xa9""er l'application", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    files_refresh_all();
    char p[160], pu[200], b[400];
    fs_path(dir, p, sizeof p); l1_to_utf8z(p, pu, sizeof pu);
    char nu[80]; l1_to_utf8z(name, nu, sizeof nu);
    sprintf(b, "\xc2\xab %s \xc2\xbb est pr\xc3\xaate : %s%s%s\n\nCe fichier s'installe d'un double-clic sur n'importe quel FarfaOS "
               "(cl\xc3\xa9 USB, courrier, t\xc3\xa9l\xc3\xa9""chargement...).\n\nL'installer maintenant sur cet ordinateur ?",
            bname, pu, strcmp(pu, "/") ? "/" : "", nu);
    con_line(K_OK, "Application cr\xc3\xa9\xc3\xa9""e.");
    msgbox(I.win, "Application cr\xc3\xa9\xc3\xa9""e", b, MB_YESNO, install_cb, (void *)(u32)e);
}
static void build_app(void) {
    struct lua_manifest m;
    manifest(&m, 1);
    char err[300];
    if (check_syntax(1)) {
        msgbox(I.win, "Cr\xc3\xa9""er l'application", "Le programme contient une erreur (voir la console) : corrigez-la d'abord.", MB_OK, NULL, NULL);
        return;
    }
    int il = 0;
    u8 *ic = load_icon(m.icon, &il, err);
    if (!ic && m.icon[0]) { msgbox(I.win, "Cr\xc3\xa9""er l'application", err, MB_OK, NULL, NULL); return; }
    u32 rl; int rc, bad;
    u8 *res = load_res(&m, &rl, &rc, &bad, err);
    if (bad) { kfree(ic); msgbox(I.win, "Cr\xc3\xa9""er l'application", err, MB_OK, NULL, NULL); return; }
    u32 sn; u8 *src = script_utf8(&sn);
    if (!src) { kfree(ic); kfree(res); return; }
    kfree(bpkg);
    bpkg = xapp_make_lua_pkg(&m, ic ? ic : lua_icon_png, ic ? il : lua_icon_png_len, src, sn, res, rl, &bn, err);
    kfree(ic); kfree(src); kfree(res);
    if (bpkg) res_info(rc, rl);
    if (!bpkg) {
        char b[400];
        sprintf(b, "%s\n\nCompl\xc3\xa9tez les propri\xc3\xa9t\xc3\xa9s de l'application (menu Programme).", err);
        msgbox(I.win, "Cr\xc3\xa9""er l'application", b, MB_OK, NULL, NULL);
        return;
    }
    strlcpy(bname, m.name, sizeof bname);
    char nm[48]; sprintf(nm, "%s.fapp", m.id);
    filedlg(I.win, 1, I.entry >= 0 ? I.dir : user_dir(UD_DOCS), nm, build_save_cb, NULL);
}

/* ---------- fichiers ---------- */
static const char *tmpl =
    "-- @nom: Mon application\n-- @id: mon-application\n-- @version: 1.0\n-- @auteur: \n-- @categorie: bureautique\n"
    "-- @description: \n\nlocal f = fenetre.ouvrir(\"Mon application\", 400, 300)\n\n"
    "function f:dessiner()\n  local t = theme()\n  dessin.fond(t.fond)\n  dessin.texte(20, 20, \"Bonjour !\", t.texte, \"titre\")\nend\n\n"
    "function f:souris(evt, x, y)\nend\n\nfunction f:clavier(t)\nend\n";
static void set_text_utf8(const u8 *b, int n) {     /* UTF-8 (ou Latin-1 si le texte n'est pas de l'UTF-8) */
    int i = 0, utf = 1;
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;
    for (int k = i; k < n && utf; k++) {
        if (b[k] < 0x80) continue;
        int m = (b[k] & 0xE0) == 0xC0 ? 1 : (b[k] & 0xF0) == 0xE0 ? 2 : (b[k] & 0xF8) == 0xF0 ? 3 : -1;
        if (m < 0) { utf = 0; break; }
        for (int j = 1; j <= m; j++) if (k + j >= n || (b[k + j] & 0xC0) != 0x80) utf = 0;
        k += m;
    }
    I.len = 0;
    while (i < n && I.len < ED_MAX - IND) {
        u32 c = b[i];
        if (c == '\r') { i++; continue; }
        if (c == '\t') { for (int k = 0; k < IND; k++) I.t[I.len++] = ' '; i++; continue; }
        if (c >= 0x80 && utf) { const char *s = (const char *)b + i; c = utf8_next(&s); i = (const u8 *)s - b; I.t[I.len++] = l1_of(c); continue; }
        I.t[I.len++] = c; i++;
    }
    I.caret = 0; I.anchor = -1; I.top = 0; I.left = 0; I.mod = 0; I.err_line = 0;
    undo_clear();
    relayout(); update_title(); win_invalidate(I.win);
}
static void do_new(void) {
    set_text_utf8((const u8 *)tmpl, strlen(tmpl));
    I.entry = -1; I.dir = user_dir(UD_DOCS); I.name[0] = 0;
    goto_line(8);
    update_title();
}
static void do_example(int k) {
    if (k < 0 || k >= lua_nexamples) return;
    set_text_utf8((const u8 *)lua_examples[k], strlen(lua_examples[k]));
    I.entry = -1; I.dir = user_dir(UD_DOCS);
    strlcpy(I.name, lua_example_files[k], sizeof I.name);
    update_title();
    char b[120]; sprintf(b, "Exemple \xc2\xab %s \xc2\xbb : appuyez sur F5 pour l'essayer.", lua_example_names[k]);
    con_line(K_INFO, b);
}
static void do_load(int e) {
    int n;
    u8 *b = fs_load(e, ED_MAX, &n);
    if (!b) { msgbox(I.win, "Atelier Lua", fs_err == E_BIG ? "Ce fichier est trop grand (256 Ko au plus)." : fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    set_text_utf8(b, n);
    kfree(b);
    I.entry = e; I.dir = FE(e)->parent;
    strlcpy(I.name, FE(e)->name, sizeof I.name);
    update_title();
}
static int save_to(int dir, const char *name) {
    u32 n; u8 *s = script_utf8(&n);
    if (!s) return 0;
    int e = fs_write(dir, name, s, n);
    kfree(s);
    if (e < 0) { msgbox(I.win, "Enregistrer", fs_errmsg(fs_err), MB_OK, NULL, NULL); return 0; }
    I.entry = e; I.dir = dir; strlcpy(I.name, name, sizeof I.name); I.mod = 0;
    files_refresh_all();
    update_title(); win_invalidate(I.win);
    return 1;
}
static void after_save(void);
static void saveas_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok) { I.action = A_NONE; return; }
    char nm[FS_NAME]; strlcpy(nm, name, sizeof nm);
    if (!name_has_ext(nm, "lua")) strlcat(nm, ".lua", sizeof nm);
    if (save_to(dir, nm)) after_save(); else I.action = A_NONE;
}
static void save_as(void) {
    char nm[FS_NAME];
    if (I.name[0]) strlcpy(nm, I.name, sizeof nm);
    else { char id[32]; hdr_get("id", id, sizeof id); sprintf(nm, "%s.lua", id[0] ? id : "programme"); }
    filedlg(I.win, 1, I.entry >= 0 ? I.dir : user_dir(UD_DOCS), nm, saveas_cb, NULL);
}
static void save(void) {
    if (I.entry >= 0 && FE(I.entry)->name[0]) { if (save_to(I.dir, I.name)) after_save(); else I.action = A_NONE; }
    else save_as();
}
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok) return;
    int e = fs_find(dir, name);
    if (e >= 0) do_load(e);
}
/* actions qui remplacent le texte : on propose d'abord d'enregistrer */
static void act(void) {
    int a = I.action, arg = I.action_arg;
    I.action = A_NONE;
    switch (a) {
    case A_NEW: do_new(); break;
    case A_OPEN: filedlg(I.win, 0, I.entry >= 0 ? I.dir : user_dir(UD_DOCS), "", open_cb, NULL); break;
    case A_EXAMPLE: do_example(arg); break;
    case A_FILE: do_load(arg); break;
    case A_CLOSE: I.mod = 0; win_close(I.win); break;
    }
}
static void after_save(void) { if (I.action) act(); }
static void ask_cb(int r, void *ctx) {
    (void)ctx;
    if (r == R_YES) save();
    else if (r == R_NO) act();
    else I.action = A_NONE;
}
static void request(int a, int arg) {
    I.action = a; I.action_arg = arg;
    if (!I.mod) { act(); return; }
    char b[160], n[80];
    l1_to_utf8z(I.name[0] ? I.name : "sans titre", n, sizeof n);
    sprintf(b, "Enregistrer les modifications de \xc2\xab %s \xc2\xbb ?", n);
    msgbox(I.win, "Atelier Lua", b, MB_YESNOCANCEL, ask_cb, NULL);
}

/* ---------- rechercher ---------- */
static u8 lc(u8 c) { return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? c + 32 : c; }
static int find_from(int from) {
    int n = strlen(I.find);
    if (!n) return -1;
    for (int k = 0; k <= I.len; k++) {
        int i = (from + k) % (I.len + 1), j = 0;
        if (i + n > I.len) continue;
        while (j < n && lc(I.t[i + j]) == lc((u8)I.find[j])) j++;
        if (j == n) return i;
    }
    return -1;
}
static void find_next(void) {
    int a, b, from = sel(&a, &b) ? b : I.caret;
    int i = find_from(from);
    if (i < 0) { show_toast("Texte introuvable"); return; }
    I.anchor = i; I.caret = i + strlen(I.find);
    scroll_caret(); win_invalidate(I.win);
}
static void find_cb(int ok, const char *text, void *ctx) { (void)ctx; if (ok && text[0]) { strlcpy(I.find, text, sizeof I.find); find_next(); } }
static void goto_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok) return;
    int n = 0;
    for (const char *p = text; *p >= '0' && *p <= '9'; p++) n = n * 10 + *p - '0';
    if (n > 0) { goto_line(n); win_invalidate(I.win); }
}

/* ---------- propriétés de l'application ---------- */
enum { P_NOM, P_ID, P_VER, P_AUT, P_DESC, P_EXT, P_ICON, NPF };
static struct { struct window *win; struct ledit f[NPF]; int focus, cat, hover; } PP;
static const char *pf_label[NPF] = { "Nom", "Identifiant", "Version", "Auteur", "Description", "Fichiers ouverts", "Ic\xc3\xb4ne" };
static const char *pf_key[NPF] = { "nom", "id", "version", "auteur", "description", "extensions", "icone" };
static const char *pf_hint[NPF] = { "affich\xc3\xa9 dans le menu D\xc3\xa9marrer", "minuscules, chiffres et tirets : mon-jeu",
    "1.0, puis 1.1, 2.0...", "", "une phrase", "extensions, ex. : txt,md (facultatif)", "image PNG ou JPEG (facultatif)" };
static const char *cat_key[5] = { "bureautique", "multimedia", "internet", "jeux", "systeme" };
static const char *cat_lbl[5] = { "Bureautique", "Multim\xc3\xa9""dia", "Internet", "Jeux", "Syst\xc3\xa8me" };
#define PP_W 620
#define PP_H 590
static int pp_y(int k) { return 20 + k * 52; }
static int cat_x(int k) { int x = 150; for (int i = 0; i < k; i++) x += 24 + text_w(&font_sm, cat_lbl[i]) + 18; return x; }
static void pp_draw(struct window *w) {
    int x = CX(w), y = CY(w);
    gfx_round_ex(x, y, CW(w), CH(w), 8, T.win, 12);
    for (int k = 0; k < NPF; k++) {
        gfx_text(&font_ui, x + 20, y + pp_y(k) + 9, T.text, pf_label[k]);
        int fw = k == P_ICON ? 300 : 440;
        ui_ledit(x + 150, y + pp_y(k), fw, 34, &PP.f[k], PP.focus == k);
        if (!PP.f[k].len && pf_hint[k][0] && PP.focus != k) gfx_text(&font_ui, x + 160, y + pp_y(k) + 9, T.text3, pf_hint[k]);
    }
    ui_button(x + 460, y + pp_y(P_ICON), 130, 34, "Choisir...", PP.hover == 20 ? UI_HOVER : 0);
    int cy = pp_y(NPF) + 6;
    gfx_text(&font_ui, x + 20, y + cy + 2, T.text, "Cat\xc3\xa9gorie");
    for (int k = 0; k < 5; k++) {
        int cx = x + cat_x(k);
        ui_radio(cx, y + cy, PP.cat == k, PP.hover == 10 + k);
        gfx_text(&font_sm, cx + 24, y + cy + 2, T.text, cat_lbl[k]);
    }
    gfx_text(&font_sm, x + 20, y + CH(w) - 86, T.text3, "Ces r\xc3\xa9glages sont rang\xc3\xa9s au d\xc3\xa9""but du programme (lignes \xc2\xab -- @nom: ... \xc2\xbb).");
    ui_button(x + CW(w) - 280, y + CH(w) - 56, 130, 36, "Enregistrer", UI_ACCENT | (PP.hover == 1 ? UI_HOVER : 0));
    ui_button(x + CW(w) - 140, y + CH(w) - 56, 120, 36, "Annuler", PP.hover == 2 ? UI_HOVER : 0);
}
static void pp_save(void) {
    if (!I.used) return;
    snapshot(0);
    for (int k = 0; k < NPF; k++) hdr_set(pf_key[k], PP.f[k].buf);
    hdr_set("categorie", cat_key[PP.cat]);
    changed();
    win_close(PP.win);
}
static void pp_icon_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !PP.win) return;
    char p[160];
    if (I.entry >= 0 && dir == I.dir) strlcpy(p, name, sizeof p);
    else { fs_path(dir, p, sizeof p); if (strcmp(p, "/")) strlcat(p, "/", sizeof p); strlcat(p, name, sizeof p); }
    ledit_set(&PP.f[P_ICON], p);
    win_invalidate(PP.win);
}
static int pp_hit(int mx, int my, struct window *w) {
    if (ui_hit(mx, my, CW(w) - 280, CH(w) - 56, 130, 36)) return 1;
    if (ui_hit(mx, my, CW(w) - 140, CH(w) - 56, 120, 36)) return 2;
    if (ui_hit(mx, my, 460, pp_y(P_ICON), 130, 34)) return 20;
    for (int k = 0; k < 5; k++) if (ui_hit(mx, my, cat_x(k), pp_y(NPF) + 6, 24 + text_w(&font_sm, cat_lbl[k]), 22)) return 10 + k;
    for (int k = 0; k < NPF; k++) if (ui_hit(mx, my, 150, pp_y(k), k == P_ICON ? 300 : 440, 34)) return 30 + k;
    return 0;
}
static int pp_mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int h = pp_hit(mx, my, w);
    if (ev == EV_MOVE) { int o = PP.hover; PP.hover = h; return o != h; }
    if (ev == EV_LEAVE) { PP.hover = 0; return 1; }
    if (ev != EV_DOWN) return 0;
    if (h == 1) pp_save();
    else if (h == 2) win_close(w);
    else if (h == 20) filedlg(w, 0, I.entry >= 0 ? I.dir : user_dir(UD_PICS), "", pp_icon_cb, NULL);
    else if (h >= 10 && h < 15) PP.cat = h - 10;
    else if (h >= 30) PP.focus = h - 30;
    return 1;
}
static void pp_key(struct window *w, struct key_event *k) {
    if (k->code == K_ESC) { win_close(w); return; }
    if (k->code == K_ENTER) { pp_save(); return; }
    if (k->code == K_TAB) { PP.focus = (PP.focus + (k->mods & MOD_SHIFT ? NPF - 1 : 1)) % NPF; win_invalidate(w); return; }
    if (ledit_key(&PP.f[PP.focus], k)) win_invalidate(w);
}
static int pp_close(struct window *w) { (void)w; PP.win = NULL; return 1; }
static const struct winops pp_ops = { pp_draw, pp_mouse, pp_key, pp_close, NULL, NULL, NULL };
static void props_open(void) {
    if (PP.win) { win_focus(PP.win); return; }
    static const int maxl[NPF] = { 47, 31, 15, 47, 127, 47, 127 };
    for (int k = 0; k < NPF; k++) {
        char v[160]; hdr_get(pf_key[k], v, sizeof v);
        memset(&PP.f[k], 0, sizeof PP.f[k]);
        PP.f[k].max = maxl[k];
        ledit_set(&PP.f[k], v);
    }
    char c[20]; hdr_get("categorie", c, sizeof c);
    PP.cat = 0;
    for (int k = 0; k < 5; k++) if (!stricmp(c, cat_key[k])) PP.cat = k;
    PP.focus = 0; PP.hover = 0;
    PP.win = win_create(APP_LUAIDE, "Propri\xc3\xa9t\xc3\xa9s de l'application", IC_LUA, PP_W, PP_H, &pp_ops, NULL);
}

/* ---------- aide ---------- */
static const char *const help[] = {
    "#Atelier Lua",
    "Un programme Lua devient une application FarfaOS : F5 l'essaie, \xc2\xab Cr\xc3\xa9""er l'application \xc2\xbb en fait un fichier .fapp",
    "que l'on partage (cl\xc3\xa9 USB, courrier...) et qui s'installe d'un double-clic. Menu Exemples : sept programmes complets.",
    "Attention : comme toutes les applications FarfaOS, un programme Lua peut lire et modifier vos fichiers.",
    "#Fen\xc3\xaatres",
    ">local f = fenetre.ouvrir(\"Titre\", largeur, hauteur)",
    "M\xc3\xa9thodes : f:redessiner()  f:titre(t)  f:taille() -> l, h  f:dimensions(l, h)  f:limites(lmin, hmin)",
    "f:premier_plan()  f:active()  f:fermer()  f:ouverte()  f:menus{...}  f:cocher_menu(id, oui)  f:activer_menu(id, oui)",
    "Fonctions que FarfaOS appelle (\xc3\xa0 \xc3\xa9""crire) ; renvoyer true redessine la fen\xc3\xaatre :",
    ">function f:dessiner() ... end          -- tout redessiner (seul endroit o\xc3\xb9 dessiner)",
    ">function f:souris(evt, x, y, n) ... end -- \"appui\" (n = 2 : double-clic), \"relache\", \"deplace\",",
    ">                                         -- \"droit\", \"molette\" (n = +1 / -1), \"sortie\"",
    ">function f:clavier(t) ... end          -- t.touche (\"a\", \"entree\", \"echap\", \"haut\", \"f1\"...),",
    ">                                         -- t.car (caract\xc3\xa8re tap\xc3\xa9), t.ctrl, t.maj, t.alt",
    ">function f:seconde() ... end   function f:animer() ... end   -- chaque seconde, tr\xc3\xa8s souvent",
    ">function f:menu(id) ... end    function f:avant_menu() ... end",
    ">function f:fermeture() return true end -- false : refuser la fermeture",
    ">function nouveau_lancement(fichier) ... end -- relanc\xc3\xa9 alors qu'il tourne d\xc3\xa9j\xc3\xa0",
    "Le fichier \xc3\xa0 ouvrir (double-clic sur un fichier associ\xc3\xa9, @extensions) arrive dans  local fichier = ...",
    "Menus : f:menus{ { \"Fichier\", { \"Nouveau\\tCtrl+N\", 1 }, { \"-\" }, { \"Quitter\", 2, inactif = true } } }",
    "#Dessin (dans f:dessiner)",
    ">dessin.fond(c)  dessin.rect(x, y, l, h, c)  dessin.rect_arrondi(x, y, l, h, rayon, c)",
    ">dessin.contour(x, y, l, h, rayon, c)  dessin.cercle(x, y, r, c)  dessin.anneau(x, y, r, ep, c)",
    ">dessin.ligne(x0, y0, x1, y1, c, ep)  dessin.image(img, x, y, opacite)  dessin.decoupe(x, y, l, h)",
    ">dessin.texte(x, y, texte, c, police) -> x  dessin.texte_centre(x, y, l, texte, c, police)",
    ">dessin.texte_tronque(x, y, texte, lmax, c, police)  dessin.largeur_texte(t, police)  dessin.hauteur_police(p)",
    ">dessin.bouton(x, y, l, h, texte, \"accent survol\")  dessin.case(x, y, coche, survol)",
    ">dessin.interrupteur(x, y, actif, survol)  dessin.option(x, y, choisi, survol)  dessin.carte(x, y, l, h)",
    "Polices : \"normale\", \"grasse\", \"petite\", \"titre\", \"grande\", \"enorme\" (chiffres seulement), \"fixe\".",
    "Couleurs : 0xRRVVBB, \"#RRVVBB\" ou rvb(r, v, b, opacite) ; theme() donne celles du th\xc3\xa8me : t.fond, t.texte,",
    "t.texte2, t.texte3, t.accent, t.carte, t.bordure, t.survol, t.selection, t.sombre (vrai en th\xc3\xa8me sombre)...",
    "#Zones de saisie et images",
    ">local c = champ.creer(longueur_max, texte)   c:dessiner(x, y, l, h, actif)",
    ">c:clavier(t) -> true si le texte change     c:texte()   c:definir(\"...\")",
    ">local img = image.creer(l, h, couleur)   image.charger(dossier, nom)   img:pixel(x, y [, c])",
    ">img:rect(x, y, l, h, c)  img:remplir(c)  img:largeur()  img:hauteur()",
    "#Ressources (images, sons, niveaux rang\xc3\xa9s dans l'application)",
    "Programme > Dossier des ressources : cr\xc3\xa9""e le dossier (ligne -- @ressources: dossier) et l'ouvre ; copiez-y vos fichiers.",
    "Ils sont rang\xc3\xa9s dans le .fapp : l'application les retrouve o\xc3\xb9 qu'elle soit install\xc3\xa9""e. Noms avec / : \"images/heros.png\".",
    ">ressource.image(nom) -> image   ressource.lire(nom) -> texte (ou donn\xc3\xa9""es)   ressource.existe(nom)",
    ">ressource.taille(nom)   ressource.liste(\"images/\") -> { \"images/a.png\", ... }",
    "Exemple complet : Documents > Exemples > Attrape les \xc3\xa9toiles (ouvrez attrape-etoiles.lua).",
    "#Kit jeux",
    ">clavier.enfoncee(\"gauche\", \"q\") -> vrai si l'une est maintenue (dans f:animer) ; aussi \"espace\", \"maj\", \"ctrl\"",
    ">local s = son.charger(\"sons/saut.wav\")  s:jouer(volume, boucle) -> voix  son.arreter([voix])  son.volume(voix, v)",
    ">son.musique(\"musique.mp3\", boucle, volume)  son.arreter_musique()  son.volume_musique(v)   -- WAV ou MP3",
    ">dessin.sprite(img, x, y, { partie = { x, y, l, h }, echelle = 2, angle = 45, miroir = \"h\", lisse = true, opacite = 200 })",
    ">img:dessiner(function() dessin.rect(...) end)   -- dessiner dans une image (d\xc3\xa9""cor pr\xc3\xa9par\xc3\xa9 une fois)",
    ">dessin.grand_texte(x, y, texte, taille, c, \"serif gras\") -> x   dessin.grand_texte_centre(x, y, l, texte, taille, c, style)",
    "Styles : \"sans\", \"serif\", \"mono\", avec \" gras\" ; tailles 6 \xc3\xa0 200. Jusqu'\xc3\xa0 12 sons en m\xc3\xaame temps, plus la musique.",
    "#JSON",
    ">local t, err = json.lire(texte)   -- table Lua, ou nil et l'erreur (\"JSON, ligne 3, colonne 12 : ...\")",
    ">json.ecrire(t, 2) -> texte (2 : indent\xc3\xa9 de 2 espaces ; rien : sur une ligne)   json.nul : la valeur null",
    ">json.tableau({}) -> [ ]   json.objet({}) -> { }   (une table vide s'\xc3\xa9""crit { } sinon)",
    "Exemple : Carnet d'adresses (menu Exemples), enregistr\xc3\xa9 en JSON dans le dossier \"donnees\".",
    "#Bo\xc3\xaetes de dialogue (la r\xc3\xa9ponse arrive dans une fonction)",
    ">f:message(titre, texte, \"oui_non\", function(r) ... end)   -- r : \"oui\", \"non\", \"annuler\"",
    ">f:saisie(titre, invite, defaut, function(texte) ... end)   -- texte nil si Annuler",
    ">f:choisir_fichier({ enregistrer = true, nom = \"a.txt\" }, function(dossier, nom) ... end)",
    ">f:menu_contextuel(x, y, { { \"Copier\", 1 } }, function(id) ... end)   notification(texte)",
    "#Fichiers",
    "Dossiers : \"documents\", \"bureau\", \"images\", \"musique\", \"videos\", \"telechargements\", \"donnees\" (propre",
    "\xc3\xa0 l'application), \"racine\", ou un num\xc3\xa9ro d'\xc3\xa9l\xc3\xa9ment.",
    ">fichier.lire(dossier, nom) -> texte   fichier.ecrire(dossier, nom, texte)   fichier.trouver(dossier, nom)",
    ">fichier.lister(dossier)  fichier.nom(e)  fichier.est_dossier(e)  fichier.taille(e)  fichier.parent(e)",
    ">fichier.creer_dossier(dossier, nom)  fichier.supprimer(e)  fichier.ouvrir(e)  fichier.dossier(\"images\")",
    ">reglage.lire(cle, defaut)  reglage.ecrire(cle, nombre)        -- nombres gard\xc3\xa9s entre deux lancements",
    "#Divers",
    ">temps.ms()  temps.date() -> { annee, mois, jour, heure, minute, seconde }  temps.rapide(oui)",
    ">son.bip(frequence, duree_ms)  presse_papiers.copier(t)  presse_papiers.coller()",
    ">systeme.version()  systeme.ecran() -> l, h  systeme.quitter()   print(...) -> console",
    "Lua 5.4 : math, string, table, utf8, coroutine (pas de io ni de os). Les accents s'affichent ; les autres",
    "symboles (\xcf\x80, \xe2\x82\xbd...) deviennent \xc2\xab ? \xc2\xbb. Une boucle qui bloque plus de 5 secondes arr\xc3\xaate le programme.",
    "#Raccourcis",
    "F5 ex\xc3\xa9""cuter, Maj+F5 arr\xc3\xaater, Ctrl+B cr\xc3\xa9""er l'application, Ctrl+K commenter, Ctrl+F rechercher, F3 suivant,",
    "Ctrl+G aller \xc3\xa0 la ligne, Tab / Maj+Tab indenter, Ctrl+Z / Ctrl+Y annuler / r\xc3\xa9tablir.",
};
#define NHELP ((int)(sizeof help / sizeof help[0]))
static struct { struct window *win; int top; } HW;
static int help_lh(int k) { return help[k][0] == '#' ? 38 : 22; }
static void hw_draw(struct window *w) {
    int x = CX(w), y = CY(w);
    gfx_round_ex(x, y, CW(w), CH(w), w->max ? 0 : 8, T.win, 12);
    struct rect old = gfx_get_clip(), r = { x, y, CW(w), CH(w) };
    if (rect_intersect(&r, old)) gfx_clip_rect(r);
    int yy = y + 14;
    for (int k = HW.top; k < NHELP && yy < y + CH(w); k++) {
        const char *s = help[k];
        if (*s == '#') gfx_text(&font_title, x + 20, yy + 8, T.accent, s + 1);
        else if (*s == '>') gfx_text(&font_mono, x + 28, yy + 2, T.text, s + 1);
        else gfx_text(&font_ui, x + 20, yy + 1, T.text2, s);
        yy += help_lh(k);
    }
    gfx_clip_rect(old);
}
static int hw_mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)w; (void)mx; (void)my;
    if (ev == EV_WHEEL) { HW.top = CLAMP(HW.top - arg * 3, 0, NHELP - 5); return 1; }
    return 0;
}
static void hw_key(struct window *w, struct key_event *k) {
    if (k->code == K_ESC) win_close(w);
    else if (k->code == K_DOWN || k->code == K_PGDN) HW.top = CLAMP(HW.top + (k->code == K_DOWN ? 1 : 10), 0, NHELP - 5);
    else if (k->code == K_UP || k->code == K_PGUP) HW.top = CLAMP(HW.top - (k->code == K_UP ? 1 : 10), 0, NHELP - 5);
    else return;
    win_invalidate(w);
}
static int hw_close(struct window *w) { (void)w; HW.win = NULL; return 1; }
static const struct winops hw_ops = { hw_draw, hw_mouse, hw_key, hw_close, NULL, NULL, NULL };
static void help_open(void) {
    if (HW.win) { win_focus(HW.win); return; }
    HW.top = 0;
    HW.win = win_create(APP_LUAIDE, "Atelier Lua - aide", IC_LUA, 860, 600, &hw_ops, NULL);
    if (HW.win) { HW.win->resizable = 1; HW.win->minw = 400; HW.win->minh = 240; }
}

/* ---------- menus ---------- */
static struct menu_item m_file[] = {
    { "Nouveau\tCtrl+N", M_NEW, 0 }, { "Ouvrir...\tCtrl+O", M_OPEN, 0 }, { "Enregistrer\tCtrl+S", M_SAVE, 0 },
    { "Enregistrer sous...", M_SAVEAS, 0 }, { "", 0, MI_SEP }, { "Cr\xc3\xa9""er l'application...\tCtrl+B", M_BUILD, 0 },
    { "", 0, MI_SEP }, { "Fermer\tCtrl+W", M_CLOSE, 0 } };
static struct menu_item m_edit[] = {
    { "Annuler\tCtrl+Z", M_UNDO, 0 }, { "R\xc3\xa9tablir\tCtrl+Y", M_REDO, 0 }, { "", 0, MI_SEP },
    { "Couper\tCtrl+X", M_CUT, 0 }, { "Copier\tCtrl+C", M_COPY, 0 }, { "Coller\tCtrl+V", M_PASTE, 0 },
    { "Tout s\xc3\xa9lectionner\tCtrl+A", M_ALL, 0 }, { "", 0, MI_SEP }, { "Commenter / d\xc3\xa9""commenter\tCtrl+K", M_COMMENT, 0 },
    { "", 0, MI_SEP }, { "Rechercher...\tCtrl+F", M_FIND, 0 }, { "Suivant\tF3", M_FINDNEXT, 0 },
    { "Aller \xc3\xa0 la ligne...\tCtrl+G", M_GOTO, 0 } };
static struct menu_item m_prog[] = {
    { "Ex\xc3\xa9""cuter\tF5", M_RUN, 0 }, { "Arr\xc3\xaater\tMaj+F5", M_STOP, 0 }, { "", 0, MI_SEP },
    { "V\xc3\xa9rifier la syntaxe", M_CHECK, 0 }, { "Propri\xc3\xa9t\xc3\xa9s de l'application...", M_PROPS, 0 },
    { "Dossier des ressources...", M_RES, 0 },
    { "Cr\xc3\xa9""er l'application...\tCtrl+B", M_BUILD, 0 } };
static struct menu_item m_ex[12];
static struct menu_item m_help[] = { { "Fonctions de FarfaOS\tF1", M_HELP, 0 }, { "\xc3\x80 propos de l'Atelier Lua", M_ABOUT, 0 } };
static struct mbar_menu bar[] = { { "Fichier", m_file, 8 }, { "\xc3\x89""dition", m_edit, 13 }, { "Programme", m_prog, 7 },
    { "Exemples", m_ex, 0 }, { "Aide", m_help, 2 } };

/* ---------- dossier des ressources ---------- */
static void res_create_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !text[0] || !I.used) return;
    int base = I.entry >= 0 ? I.dir : user_dir(UD_DOCS);
    int d = fs_find(base, text);
    if (d < 0) d = fs_mkdir(base, text);
    if (d < 0 || !fs_is_dir(d)) { msgbox(I.win, "Ressources", d < 0 ? fs_errmsg(fs_err) : "Un fichier porte d\xc3\xa9j\xc3\xa0 ce nom.", MB_OK, NULL, NULL); return; }
    snapshot(0);
    hdr_set("ressources", text);
    changed();
    files_refresh_all();
    con_line(K_OK, "Dossier des ressources pr\xc3\xaat : copiez-y vos images, sons et fichiers de donn\xc3\xa9""es.");
    files_open(d);
}
static void res_menu(void) {
    struct lua_manifest m;
    manifest(&m, 1);
    int d = res_dir(m.res);
    if (d >= 0) { files_open(d); return; }
    char def[48];
    if (m.res[0]) strlcpy(def, m.res, sizeof def);
    else {
        strlcpy(def, I.name[0] ? I.name : m.id[0] ? m.id : "programme", 26);
        char *dot = s_rchr(def, '.'); if (dot) *dot = 0;
        strlcat(def, " - ressources", sizeof def);
    }
    con_line(K_INFO, "Les fichiers du dossier des ressources (images, sons, niveaux...) sont rang\xc3\xa9s dans l'application.");
    inputbox(I.win, "Dossier des ressources", "Nom du dossier (\xc3\xa0 c\xc3\xb4t\xc3\xa9 du programme) :", def, res_create_cb, NULL);
}

static void do_menu(int id) {
    switch (id) {
    case M_NEW: request(A_NEW, 0); break;
    case M_OPEN: request(A_OPEN, 0); break;
    case M_SAVE: save(); break;
    case M_SAVEAS: save_as(); break;
    case M_BUILD: build_app(); break;
    case M_CLOSE: win_close(I.win); break;
    case M_UNDO: undo(0); break;
    case M_REDO: undo(1); break;
    case M_CUT: { int a, b; if (sel(&a, &b)) { copy_sel(); snapshot(0); del_sel(); changed(); } break; }
    case M_COPY: copy_sel(); break;
    case M_PASTE: paste(); break;
    case M_ALL: I.anchor = 0; I.caret = I.len; win_invalidate(I.win); break;
    case M_COMMENT: toggle_comment(); break;
    case M_FIND: inputbox(I.win, "Rechercher", "Texte \xc3\xa0 rechercher :", I.find, find_cb, NULL); break;
    case M_FINDNEXT: if (I.find[0]) find_next(); else do_menu(M_FIND); break;
    case M_GOTO: inputbox(I.win, "Aller \xc3\xa0 la ligne", "Num\xc3\xa9ro de ligne :", "", goto_cb, NULL); break;
    case M_RUN: run(); break;
    case M_STOP: stop(); break;
    case M_CHECK: check_syntax(0); break;
    case M_PROPS: props_open(); break;
    case M_RES: res_menu(); break;
    case M_HELP: help_open(); break;
    case M_ABOUT:
        msgbox(I.win, "Atelier Lua", "Atelier Lua - FarfaOS " OS_REF "\n\nLua 5.4.7, Copyright \xc2\xa9 1994-2024 Lua.org, PUC-Rio "
               "(licence MIT, lib/lua/LICENSE-lua.txt).\n\n\xc3\x89""crivez une application, essayez-la avec F5, puis "
               "\xc2\xab Cr\xc3\xa9""er l'application \xc2\xbb pour la partager.", MB_OK, NULL, NULL);
        break;
    default:
        if (id >= M_EX && id < M_EX + lua_nexamples) request(A_EXAMPLE, id - M_EX);
    }
}
static void menu_cb(int id, void *ctx) { (void)ctx; if (I.used) do_menu(id); }
static void prep_cb(void *ctx) {
    (void)ctx;
    int a, b, s = sel(&a, &b), run = xapp_temp_running();
    m_edit[0].flags = I.nund ? 0 : MI_OFF; m_edit[1].flags = I.nred ? 0 : MI_OFF;
    m_edit[3].flags = m_edit[4].flags = s ? 0 : MI_OFF;
    m_prog[1].flags = run ? 0 : MI_OFF;
}

/* ---------- dessin ---------- */
static int dr_x0, dr_y, dr_ls, dr_minx, dr_maxx;
static void emit_draw(int a, int b, int cls) {
    color c = cls == C_KW ? c_kw() : cls == C_STR ? c_str() : cls == C_COM ? c_com() : cls == C_NUM ? c_num() : cls == C_LIB ? c_lib() : T.text;
    int x = dr_x0 + a * cw;                         /* a, b : positions dans la ligne */
    if (x > dr_maxx || x + (b - a) * cw < dr_minx) return;
    const char *s = (const char *)I.t + dr_ls + a;
    gfx_text_l1(&font_mono, x, dr_y, c, s, b - a);
    if (cls == C_KW) gfx_text_l1(&font_mono, x + 1, dr_y, c, s, b - a);   /* mots-clés en gras */
}
static const char *btn_label[] = { "", "Ex\xc3\xa9""cuter  F5", "Arr\xc3\xaater", "Propri\xc3\xa9t\xc3\xa9s", "Cr\xc3\xa9""er l'application", "Aide" };
static int btn_x(int b) { static const int x[] = { 0, 12, 140, 246, 368, 0 }; return x[b]; }
static int btn_w(int b) { static const int w[] = { 0, 120, 98, 114, 170, 70 }; return w[b]; }
static int btn_hit(struct window *w, int mx, int my) {
    if (my >= 8 && my < 42) {
        for (int b = B_RUN; b <= B_BUILD; b++) if (mx >= btn_x(b) && mx < btn_x(b) + btn_w(b)) return b;
        if (mx >= CW(w) - 82 && mx < CW(w) - 12) return B_HELP;
    }
    int cy = TOOL_H + ed_h(w);
    if (my >= cy && my < cy + CHEAD_H && mx >= CW(w) - 90 && mx < CW(w) - 12) return B_CLEAR;
    return B_NONE;
}
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    int running = xapp_temp_running();
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.win, 12);
    /* barre d'outils */
    for (int b = B_RUN; b <= B_BUILD; b++) {
        int f = I.hover == b ? UI_HOVER : 0;
        if (b == B_RUN) f |= UI_ACCENT;
        if (b == B_STOP && !running) f = UI_OFF;
        ui_button(x + btn_x(b), y + 8, btn_w(b), 34, btn_label[b], f);
    }
    ui_button(x + W - 82, y + 8, 70, 34, btn_label[B_HELP], I.hover == B_HELP ? UI_HOVER : 0);
    if (running) {
        int tx = x + btn_x(B_BUILD) + btn_w(B_BUILD) + 16;
        gfx_circle(tx + 5, y + 25, 5, c_ok());
        gfx_text(&font_ui, tx + 16, y + 16, T.text2, "programme en cours");
    }
    /* éditeur */
    int ey = y + TOOL_H, eh = ed_h(w), gw = gut_w(), x0 = x + tx0();
    gfx_fill(x, ey, W, eh, ed_bg());
    gfx_fill(x, ey, gw, eh, gut_bg());
    gfx_fill(x, ey, W, 1, T.sep);
    struct rect old = gfx_get_clip(), r = { x, ey + 1, W - SB_W - 2, eh - 1 };
    if (rect_intersect(&r, old)) gfx_clip_rect(r); else r.w = 0;
    int sa = -1, sb = -1, cl = line_of(I.caret), nr = rows(w) + 1;
    if (!sel(&sa, &sb)) sa = sb = -1;
    for (int k = 0; k < nr && I.top + k < I.nl && r.w; k++) {
        int l = I.top + k, ly = ey + 4 + k * LH, a = lstart(l), e = lend(l);
        if (l + 1 == I.err_line) gfx_fill(x + gw, ly, W - gw, LH, err_bg());
        else if (l == cl && sa < 0) gfx_fill(x + gw, ly, W - gw, LH, cur_line());
        char num[12]; sprintf(num, "%d", l + 1);
        gfx_text(&font_mono, x + gw - 10 - text_w(&font_mono, num), ly + 1, l == cl ? T.text2 : T.text3, num);
        if (l + 1 == I.err_line) gfx_circle(x + 9, ly + LH / 2, 4, c_err());
        struct rect tr = { x0 - 2, ey + 1, W - tx0() - SB_W, eh - 1 };
        if (!rect_intersect(&tr, r)) continue;
        gfx_clip_rect(tr);
        if (sa >= 0 && sb > a && sa <= e) {
            int s0 = MAX(sa, a), s1 = MIN(sb, e);
            int sx = x0 + (s0 - a) * cw - I.left, swd = (s1 - s0) * cw + (sb > e ? cw / 2 : 0);
            gfx_fill(sx, ly, swd, LH, T.sel);
        }
        dr_x0 = x0 - I.left; dr_y = ly + 1; dr_ls = a; dr_minx = tr.x; dr_maxx = tr.x + tr.w;
        lex(I.t + a, e - a, I.lst[l], emit_draw);
        if (l == cl && win_focused() == w) gfx_fill(x0 + (I.caret - a) * cw - I.left, ly + 1, 2, LH - 2, T.accent);
        gfx_clip_rect(r);
    }
    gfx_clip_rect(old);
    ui_scrollbar(x + W - SB_W - 1, ey + 2, eh - 4, I.nl + rows(w) - 1, rows(w), I.top);
    /* console */
    int cy = ey + eh, ch = con_h(w);
    gfx_fill(x, cy, W, 1, T.sep);
    gfx_text(&font_uib, x + 14, cy + 7, T.text, "Console");
    gfx_text(&font_sm, x + 90, cy + 9, T.text3, "print() et erreurs ; cliquez sur une erreur pour aller \xc3\xa0 sa ligne");
    ui_button(x + W - 90, cy + 3, 78, 24, "Effacer", I.hover == B_CLEAR ? UI_HOVER : 0);
    int by = cy + CHEAD_H, bh = ch - CHEAD_H, lhc = font_mono.height + 1, vis = MAX(1, (bh - 6) / lhc);
    gfx_fill(x + 8, by, W - 16, bh - 4, ed_bg());
    struct rect cr = { x + 8, by, W - 16, bh - 4 };
    if (rect_intersect(&cr, old)) {
        gfx_clip_rect(cr);
        int first = MAX(0, I.ccount - vis - I.cscroll);
        for (int k = 0; k < vis && first + k < I.ccount; k++) {
            struct cline *c = con_at(first + k);
            color col = c->kind == K_ERR ? c_err() : c->kind == K_INFO ? T.text3 : c->kind == K_OK ? c_ok() : T.text;
            gfx_text_l1(&font_mono, x + 16, by + 3 + k * lhc, col, c->s, strlen(c->s));
        }
        if (!I.ccount) gfx_text(&font_sm, x + 16, by + 6, T.text3, "Appuyez sur F5 (Ex\xc3\xa9""cuter) pour essayer le programme.");
        gfx_clip_rect(old);
    }
    /* barre d'état */
    int sy = y + H - STAT_H;
    char st[64]; sprintf(st, "Ligne %d, colonne %d", cl + 1, I.caret - lstart(cl) + 1);
    gfx_text(&font_sm, x + 14, sy + 5, T.text2, st);
    const char *rt = "Lua 5.4  \xc2\xb7  UTF-8";
    gfx_text(&font_sm, x + W - 14 - text_w(&font_sm, rt), sy + 5, T.text3, rt);
}

/* ---------- souris ---------- */
static int pos_at(struct window *w, int mx, int my) {
    int l = I.top + (my - TOOL_H - 4) / LH;
    if (my < TOOL_H + 4) l = I.top - 1;
    l = CLAMP(l, 0, I.nl - 1);
    (void)w;
    int col = (mx - tx0() + I.left + cw / 2) / cw;
    return lstart(l) + CLAMP(col, 0, lend(l) - lstart(l));
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    int ey = TOOL_H, eh = ed_h(w), cy = ey + eh;
    if (ev == EV_MOVE) {
        int h = btn_hit(w, mx, my);
        int r = h != I.hover; I.hover = h;
        if (I.drag && (arg & 1)) {
            if (my < ey + 4 && I.top > 0) I.top--;
            if (my > cy - 4 && I.top < I.nl - 1) I.top++;
            I.caret = pos_at(w, mx, my);
            scroll_caret();
            return 1;
        }
        if (!(arg & 1)) I.drag = 0;
        return r;
    }
    if (ev == EV_LEAVE) { I.hover = 0; return 1; }
    if (ev == EV_UP) { I.drag = 0; return 0; }
    if (ev == EV_WHEEL) {
        if (my >= cy) {
            int vis = MAX(1, (con_h(w) - CHEAD_H - 6) / (font_mono.height + 1));
            I.cscroll = CLAMP(I.cscroll + arg * 2, 0, MAX(0, I.ccount - vis));
        } else I.top = CLAMP(I.top - arg * 3, 0, MAX(0, I.nl - 1));
        return 1;
    }
    if (ev == EV_RDOWN && my >= ey && my < cy) {
        static struct menu_item cm[] = { { "Couper", M_CUT, 0 }, { "Copier", M_COPY, 0 }, { "Coller", M_PASTE, 0 },
            { "", 0, MI_SEP }, { "Commenter / d\xc3\xa9""commenter", M_COMMENT, 0 }, { "Tout s\xc3\xa9lectionner", M_ALL, 0 } };
        int a, b, s = sel(&a, &b);
        cm[0].flags = cm[1].flags = s ? 0 : MI_OFF;
        menu_open(CX(w) + mx, CY(w) + my, cm, 6, menu_cb, NULL);
        return 0;
    }
    if (ev != EV_DOWN) return 0;
    switch (btn_hit(w, mx, my)) {
    case B_RUN: run(); return 1;
    case B_STOP: stop(); return 1;
    case B_PROPS: props_open(); return 1;
    case B_BUILD: build_app(); return 1;
    case B_HELP: help_open(); return 1;
    case B_CLEAR: I.ccount = 0; I.chead = 0; I.cscroll = 0; I.copen = 0; return 1;
    }
    if (my >= ey && my < cy) {
        if (mx >= CW(w) - SB_W - 2) {                   /* barre de défilement */
            I.top = CLAMP((my - ey) * I.nl / MAX(1, eh), 0, MAX(0, I.nl - 1));
            return 1;
        }
        int p = pos_at(w, mx, my);
        if (mx < gut_w()) {                             /* numéro de ligne : toute la ligne */
            int l = line_of(p);
            I.anchor = lstart(l); I.caret = l + 1 < I.nl ? lstart(l + 1) : I.len;
            return 1;
        }
        if (arg == 2) {                                  /* double-clic : le mot */
            int a = p, b = p;
            while (a > 0 && isid(I.t[a - 1])) a--;
            while (b < I.len && isid(I.t[b])) b++;
            I.anchor = a; I.caret = b; I.drag = 0;
            return 1;
        }
        if (kbd_mods() & MOD_SHIFT) { if (I.anchor < 0) I.anchor = I.caret; }
        else I.anchor = p;
        I.caret = p; I.drag = 1; I.wantx = -1;
        return 1;
    }
    if (my >= cy + CHEAD_H && my < CH(w) - STAT_H) {   /* console : aller à la ligne d'une erreur */
        int lhc = font_mono.height + 1, vis = MAX(1, (con_h(w) - CHEAD_H - 6) / lhc);
        int first = MAX(0, I.ccount - vis - I.cscroll), k = first + (my - cy - CHEAD_H - 3) / lhc;
        if (k >= 0 && k < I.ccount && con_at(k)->line) { I.err_line = con_at(k)->line; goto_line(I.err_line); }
        return 1;
    }
    return 0;
}

/* ---------- clavier ---------- */
static void move_vert(int d) {
    int l = line_of(I.caret);
    if (I.wantx < 0) I.wantx = I.caret - lstart(l);
    l = CLAMP(l + d, 0, I.nl - 1);
    I.caret = lstart(l) + MIN(I.wantx, lend(l) - lstart(l));
}
static void key(struct window *w, struct key_event *k) {
    int shift = k->mods & MOD_SHIFT, old = I.caret;
    if (k->code == K_F5) { if (shift) stop(); else run(); return; }
    if (k->code == K_F1) { help_open(); return; }
    if (k->code == K_F3) { do_menu(M_FINDNEXT); return; }
    if (CTRL_ONLY(k)) {
        switch (k->ch) {
        case 'a': do_menu(M_ALL); return;
        case 'c': do_menu(M_COPY); return;
        case 'x': do_menu(M_CUT); return;
        case 'v': do_menu(M_PASTE); return;
        case 'z': do_menu(M_UNDO); return;
        case 'y': do_menu(M_REDO); return;
        case 's': do_menu(M_SAVE); return;
        case 'o': do_menu(M_OPEN); return;
        case 'n': do_menu(M_NEW); return;
        case 'b': do_menu(M_BUILD); return;
        case 'k': do_menu(M_COMMENT); return;
        case 'f': do_menu(M_FIND); return;
        case 'g': do_menu(M_GOTO); return;
        case 'w': win_close(w); return;
        }
        if (k->code == K_LEFT || k->code == K_RIGHT || k->code == K_HOME || k->code == K_END) {
            if (k->code == K_LEFT) I.caret = word_left((const char *)I.t, I.caret);
            else if (k->code == K_RIGHT) I.caret = word_right((const char *)I.t, I.len, I.caret);
            else I.caret = k->code == K_HOME ? 0 : I.len;
            if (shift) { if (I.anchor < 0) I.anchor = old; } else I.anchor = -1;
            I.wantx = -1; scroll_caret(); win_invalidate(w);
        }
        return;
    }
    int nav = 1, keepx = 0;
    switch (k->code) {
    case K_LEFT: { int a, b; if (!shift && sel(&a, &b)) I.caret = a; else if (I.caret > 0) I.caret--; break; }
    case K_RIGHT: { int a, b; if (!shift && sel(&a, &b)) I.caret = b; else if (I.caret < I.len) I.caret++; break; }
    case K_UP: move_vert(-1); keepx = 1; break;
    case K_DOWN: move_vert(1); keepx = 1; break;
    case K_PGUP: move_vert(-rows(w)); I.top = MAX(0, I.top - rows(w)); keepx = 1; break;
    case K_PGDN: move_vert(rows(w)); I.top = MIN(MAX(0, I.nl - 1), I.top + rows(w)); keepx = 1; break;
    case K_HOME: {                                      /* début du texte de la ligne, puis début de la ligne */
        int l = line_of(I.caret), a = lstart(l) + indent_of(l);
        I.caret = I.caret == a ? lstart(l) : a;
        break;
    }
    case K_END: I.caret = lend(line_of(I.caret)); break;
    default: nav = 0;
    }
    if (nav) {
        if (shift) { if (I.anchor < 0) I.anchor = old; }
        else I.anchor = -1;
        if (!keepx) I.wantx = -1;
        scroll_caret(); win_invalidate(w);
        return;
    }
    I.wantx = -1;
    if (k->code == K_ESC) { I.anchor = -1; win_invalidate(w); return; }
    int a, b, hs = sel(&a, &b);
    if (k->code == K_TAB) {
        if (shift || (hs && line_of(a) != line_of(b))) { shift_lines(shift ? -1 : 1); return; }
        snapshot(1);
        u8 sp[8] = "        ";
        int col = I.caret - lstart(line_of(I.caret));
        type_str(sp, IND - col % IND);
    } else if (k->code == K_BACK) {
        snapshot(2);
        if (!del_sel() && I.caret > 0) {
            int l = line_of(I.caret), s = lstart(l), col = I.caret - s, n = 1;
            if (col > 0 && indent_of(l) >= col) n = (col - 1) % IND + 1;   /* dans l'indentation : un cran */
            I.caret -= n; del(I.caret, n);
        }
    } else if (k->code == K_DEL) {
        snapshot(3);
        if (!del_sel() && I.caret < I.len) del(I.caret, 1);
    } else if (k->code == K_ENTER) {
        snapshot(0);
        newline();
    } else if (k->ch >= 32 && k->ch != 127) {
        snapshot(k->ch == ' ' ? 4 : 1);
        u8 c = k->ch;
        type_str(&c, 1);
        if (isid(c) || c == '}') maybe_dedent();
    } else return;
    changed();
}

/* ---------- fenêtre ---------- */
static void tick(struct window *w) { (void)w; }
static void poll(struct window *w) {
    (void)w;
    if (I.stop_pending) {                           /* erreur pendant l'essai : fermer ses fenêtres, revenir ici */
        I.stop_pending = 0;
        xapp_temp_stop();
        if (I.win) win_focus(I.win);
    }
}
static int close(struct window *w) {
    if (I.mod) { request(A_CLOSE, 0); return 0; }
    xapp_temp_stop();
    if (PP.win) win_close(PP.win);
    if (HW.win) win_close(HW.win);
    undo_clear();
    kfree(I.t); kfree(I.ls); kfree(I.lst); kfree(I.con);
    I.t = NULL; I.ls = NULL; I.lst = NULL; I.con = NULL;
    I.used = 0; I.win = NULL;
    (void)w;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, tick, poll, NULL };

/* ouvre l'Atelier Lua (e : fichier .lua à ouvrir, ou -1) */
void luaide_open(int e) {
    if (I.used) {
        win_focus(I.win);
        if (e >= 0 && e != I.entry) request(A_FILE, e);
        return;
    }
    memset(&I, 0, sizeof I);
    I.t = kalloc_try(ED_MAX + 16); I.ls = kalloc_try(LMAX * sizeof(int)); I.lst = kalloc_try(LMAX);
    I.con = kalloc_try(CON_N * sizeof(struct cline));
    if (!I.t || !I.ls || !I.lst || !I.con) {
        kfree(I.t); kfree(I.ls); kfree(I.lst); kfree(I.con);
        msgbox(NULL, "Atelier Lua", "M\xc3\xa9moire insuffisante.", MB_OK, NULL, NULL);
        return;
    }
    cw = font_mono.g['M'].adv;
    for (int k = 0; k < lua_nexamples && k < 12; k++) m_ex[k] = (struct menu_item){ lua_example_names[k], M_EX + k, 0 };
    bar[3].n = MIN(lua_nexamples, 12);
    I.used = 1; I.entry = -1; I.anchor = -1; I.wantx = -1; I.ukind = -1;
    I.win = win_create(APP_LUAIDE, "Atelier Lua", IC_LUA, MIN(980, scr_w - 40), MIN(700, scr_h - TASKBAR_H - 20 - MBAR_H), &ops, &I);
    if (!I.win) { close(NULL); return; }
    I.win->resizable = 1; I.win->minw = 560; I.win->minh = 420;
    I.mb = (struct menubar){ bar, 5, menu_cb, prep_cb, NULL, -1, -1 };
    I.win->mbar = &I.mb; I.win->h += MBAR_H; I.win->minh += MBAR_H;
    if (e >= 0) do_load(e); else do_new();
}
