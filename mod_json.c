/* mod_json.c - JSON (RFC 8259) pour les applications : lecture en arbre, écriture compacte ou
 * indentée, construction d'un arbre. Utilisé par l'API C (mod_apps.c) et par Lua (mod_lua.c).
 *
 * Lecture stricte : pas de virgule finale ni de commentaire ; \uXXXX (paires de substitution
 * comprises) donne de l'UTF-8 ; un entier écrit sans point ni exposant et qui tient sur 64 bits est
 * gardé exactement (identifiants), en plus de sa valeur en double. Profondeur 256 au plus.
 * Fait partie du module complémentaire (ext.c). */
#include <stddef.h>
#include <stdarg.h>
#include "ui.h"
#include "sdk/farfa.h"

double lc_strtod(const char *s, char **end);
int lc_vsnprintf(char *b, size_t n, const char *f, va_list ap);
static int fmt(char *b, int n, const char *f, ...) { va_list ap; va_start(ap, f); int r = lc_vsnprintf(b, n, f, ap); va_end(ap); return r; }

#define JMAXDEPTH 256

/* ---------- construction ---------- */
Json *json_nouveau(int type) {
    if (type < JSON_NUL || type > JSON_OBJET) return NULL;
    Json *j = kalloc_try(sizeof *j);
    if (!j) return NULL;
    memset(j, 0, sizeof *j);
    j->type = type;
    if (type == JSON_VRAI) j->nombre = 1;
    return j;
}
Json *json_nombre_nouveau(double v) {
    Json *j = json_nouveau(JSON_NOMBRE);
    if (j) j->nombre = v;
    return j;
}
Json *json_entier_nouveau(long long v) {
    Json *j = json_nouveau(JSON_NOMBRE);
    if (j) { j->nombre = (double)v; j->entier = v; j->est_entier = 1; }
    return j;
}
Json *json_texte_nouveau_n(const char *s, int n) {
    Json *j = json_nouveau(JSON_TEXTE);
    if (!j) return NULL;
    if (!s) n = 0;
    j->texte = kalloc_try(n + 1);
    if (!j->texte) { kfree(j); return NULL; }
    if (n) memcpy(j->texte, s, n);
    j->texte[n] = 0; j->n = n;
    return j;
}
Json *json_texte_nouveau(const char *s) { return json_texte_nouveau_n(s, s ? (int)strlen(s) : 0); }
void json_liberer(Json *j) {
    if (!j) return;
    for (int i = 0; i < (j->type >= JSON_TABLEAU ? j->n : 0); i++) {
        json_liberer(j->elements[i]);
        if (j->cles) kfree(j->cles[i]);
    }
    kfree(j->elements); kfree(j->cles);
    if (j->type == JSON_TEXTE) kfree(j->texte);
    kfree(j);
}
/* ajoute valeur (qui appartient ensuite au conteneur) ; cle : nom dans un objet, ignoré dans un tableau */
int json_ajouter(Json *c, const char *cle, Json *v) {
    if (!c || !v || (c->type != JSON_TABLEAU && c->type != JSON_OBJET) || (c->type == JSON_OBJET && !cle)) return -1;
    if (c->n >= c->capacite) {
        int nc = c->capacite ? c->capacite * 2 : 4;
        Json **e = kalloc_try(nc * sizeof *e);
        char **k = c->type == JSON_OBJET ? kalloc_try(nc * sizeof *k) : NULL;
        if (!e || (c->type == JSON_OBJET && !k)) { kfree(e); kfree(k); return -1; }
        if (c->n) { memcpy(e, c->elements, c->n * sizeof *e); if (k) memcpy(k, c->cles, c->n * sizeof *k); }
        kfree(c->elements); kfree(c->cles);
        c->elements = e; c->cles = k; c->capacite = nc;
    }
    if (c->type == JSON_OBJET) {
        int l = strlen(cle);
        char *k = kalloc_try(l + 1);
        if (!k) return -1;
        memcpy(k, cle, l + 1);
        c->cles[c->n] = k;
    }
    c->elements[c->n++] = v;
    return 0;
}
/* valeur de la clé dans un objet (la dernière si elle est répétée), NULL si absente */
Json *json_champ(const Json *o, const char *cle) {
    if (!o || o->type != JSON_OBJET || !cle) return NULL;
    for (int i = o->n - 1; i >= 0; i--) if (!strcmp(o->cles[i], cle)) return o->elements[i];
    return NULL;
}

/* ---------- lecture ---------- */
struct jp { const char *s, *e, *p; char *err; int errmax, depth; };
static void jerr(struct jp *P, const char *msg) {
    if (P->err[0]) return;
    int line = 1, col = 1;
    for (const char *q = P->s; q < P->p && q < P->e; q++) { if (*q == '\n') { line++; col = 1; } else if ((*q & 0xC0) != 0x80) col++; }
    fmt(P->err, P->errmax, "JSON, ligne %d, colonne %d : %s", line, col, msg);
}
static void ws(struct jp *P) { while (P->p < P->e && (*P->p == ' ' || *P->p == '\t' || *P->p == '\n' || *P->p == '\r')) P->p++; }
static int utf8_put(char *o, u32 c) {
    if (c < 0x80) { o[0] = c; return 1; }
    if (c < 0x800) { o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 63); return 2; }
    if (c < 0x10000) { o[0] = 0xE0 | c >> 12; o[1] = 0x80 | (c >> 6 & 63); o[2] = 0x80 | (c & 63); return 3; }
    o[0] = 0xF0 | c >> 18; o[1] = 0x80 | (c >> 12 & 63); o[2] = 0x80 | (c >> 6 & 63); o[3] = 0x80 | (c & 63); return 4;
}
static int hex4(const char *p, u32 *v) {
    *v = 0;
    for (int i = 0; i < 4; i++) {
        int c = p[i], d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return 0;
        *v = *v << 4 | d;
    }
    return 1;
}
/* texte entre guillemets (P->p sur le guillemet) -> chaîne UTF-8 allouée */
static char *jstring(struct jp *P, int *len) {
    const char *q = ++P->p;
    int n = 0;                                      /* la chaîne décodée n'est jamais plus longue */
    while (q < P->e && *q != '"') { if (*q == '\\' && q + 1 < P->e) q++; q++; n++; }
    if (q >= P->e) { jerr(P, "guillemet fermant manquant"); return NULL; }
    char *o = kalloc_try((q - P->p) + 4), *w = o;
    if (!o) { jerr(P, "m\xc3\xa9moire insuffisante"); return NULL; }
    while (*P->p != '"') {
        u8 c = *P->p;
        if (c < 0x20) { jerr(P, "caract\xc3\xa8re de contr\xc3\xb4le dans un texte (\\n attendu)"); kfree(o); return NULL; }
        if (c != '\\') { *w++ = c; P->p++; continue; }
        P->p++;
        switch (*P->p) {
        case '"': *w++ = '"'; break;
        case '\\': *w++ = '\\'; break;
        case '/': *w++ = '/'; break;
        case 'b': *w++ = 8; break;
        case 'f': *w++ = 12; break;
        case 'n': *w++ = '\n'; break;
        case 'r': *w++ = '\r'; break;
        case 't': *w++ = '\t'; break;
        case 'u': {
            u32 v;
            if (P->e - P->p < 5 || !hex4(P->p + 1, &v)) { jerr(P, "\\u doit \xc3\xaatre suivi de 4 chiffres hexad\xc3\xa9""cimaux"); kfree(o); return NULL; }
            P->p += 4;
            if (v >= 0xD800 && v < 0xDC00) {         /* paire de substitution */
                u32 v2;
                if (P->e - P->p >= 7 && P->p[1] == '\\' && P->p[2] == 'u' && hex4(P->p + 3, &v2) && v2 >= 0xDC00 && v2 < 0xE000) {
                    v = 0x10000 + ((v - 0xD800) << 10) + (v2 - 0xDC00); P->p += 6;
                } else v = 0xFFFD;
            } else if (v >= 0xDC00 && v < 0xE000) v = 0xFFFD;
            w += utf8_put(w, v);
            break;
        }
        default: jerr(P, "s\xc3\xa9quence d'\xc3\xa9""chappement inconnue apr\xc3\xa8s \\"); kfree(o); return NULL;
        }
        P->p++;
    }
    P->p++;
    *w = 0;
    *len = w - o;
    (void)n;
    return o;
}
static Json *jvalue(struct jp *P);
static Json *jnumber(struct jp *P) {
    const char *a = P->p, *q = a;
    if (q < P->e && *q == '-') q++;
    if (q >= P->e || *q < '0' || *q > '9') { jerr(P, "valeur attendue (texte, nombre, objet, tableau, true, false ou null)"); return NULL; }
    if (*q == '0' && q + 1 < P->e && q[1] >= '0' && q[1] <= '9') { P->p = q + 1; jerr(P, "un nombre ne commence pas par 0"); return NULL; }
    while (q < P->e && *q >= '0' && *q <= '9') q++;
    int frac = 0;
    if (q < P->e && *q == '.') {
        frac = 1; q++;
        if (q >= P->e || *q < '0' || *q > '9') { P->p = q; jerr(P, "chiffre attendu apr\xc3\xa8s le point"); return NULL; }
        while (q < P->e && *q >= '0' && *q <= '9') q++;
    }
    if (q < P->e && (*q == 'e' || *q == 'E')) {
        frac = 1; q++;
        if (q < P->e && (*q == '+' || *q == '-')) q++;
        if (q >= P->e || *q < '0' || *q > '9') { P->p = q; jerr(P, "chiffre attendu dans l'exposant"); return NULL; }
        while (q < P->e && *q >= '0' && *q <= '9') q++;
    }
    char buf[64];
    int l = q - a;
    Json *j = json_nouveau(JSON_NOMBRE);
    if (!j) { jerr(P, "m\xc3\xa9moire insuffisante"); return NULL; }
    if (l < (int)sizeof buf) { memcpy(buf, a, l); buf[l] = 0; j->nombre = lc_strtod(buf, NULL); }
    else {                                          /* nombre très long : copie temporaire */
        char *t = kalloc_try(l + 1);
        if (t) { memcpy(t, a, l); t[l] = 0; j->nombre = lc_strtod(t, NULL); kfree(t); }
    }
    if (!frac) {                                    /* entier exact s'il tient sur 64 bits */
        const char *d = a; int neg = *d == '-'; if (neg) d++;
        unsigned long long v = 0; int ok = 1;
        for (; d < q && ok; d++) { if (v > (0x7FFFFFFFFFFFFFFFull - (*d - '0')) / 10) ok = 0; else v = v * 10 + (*d - '0'); }
        if (ok) { j->est_entier = 1; j->entier = neg ? -(long long)v : (long long)v; }
    }
    P->p = q;
    return j;
}
static int word(struct jp *P, const char *w) {
    int l = strlen(w);
    if (P->e - P->p >= l && !memcmp(P->p, w, l)) { P->p += l; return 1; }
    return 0;
}
static Json *jvalue(struct jp *P) {
    ws(P);
    if (P->p >= P->e) { jerr(P, "fin du texte inattendue"); return NULL; }
    char c = *P->p;
    if (c == '{' || c == '[') {
        if (++P->depth > JMAXDEPTH) { jerr(P, "trop de niveaux imbriqu\xc3\xa9s (256 au plus)"); return NULL; }
        int obj = c == '{';
        Json *j = json_nouveau(obj ? JSON_OBJET : JSON_TABLEAU);
        if (!j) { jerr(P, "m\xc3\xa9moire insuffisante"); return NULL; }
        P->p++; ws(P);
        if (P->p < P->e && *P->p == (obj ? '}' : ']')) { P->p++; P->depth--; return j; }
        for (;;) {
            char *key = NULL; int kl;
            if (obj) {
                ws(P);
                if (P->p >= P->e || *P->p != '"') { jerr(P, P->p < P->e && *P->p == '}' ? "virgule en trop avant }" : "nom de champ entre guillemets attendu"); json_liberer(j); return NULL; }
                key = jstring(P, &kl);
                if (!key) { json_liberer(j); return NULL; }
                ws(P);
                if (P->p >= P->e || *P->p != ':') { jerr(P, "deux-points attendus apr\xc3\xa8s le nom du champ"); kfree(key); json_liberer(j); return NULL; }
                P->p++;
            }
            ws(P);
            if (!obj && P->p < P->e && *P->p == ']') { jerr(P, "virgule en trop avant ]"); json_liberer(j); return NULL; }
            Json *v = jvalue(P);
            if (!v) { kfree(key); json_liberer(j); return NULL; }
            if (json_ajouter(j, key, v) < 0) { jerr(P, "m\xc3\xa9moire insuffisante"); kfree(key); json_liberer(v); json_liberer(j); return NULL; }
            kfree(key);
            ws(P);
            if (P->p < P->e && *P->p == ',') { P->p++; continue; }
            if (P->p < P->e && *P->p == (obj ? '}' : ']')) { P->p++; break; }
            jerr(P, obj ? "virgule ou } attendue" : "virgule ou ] attendue");
            json_liberer(j);
            return NULL;
        }
        P->depth--;
        return j;
    }
    if (c == '"') {
        int l; char *s = jstring(P, &l);
        if (!s) return NULL;
        Json *j = json_nouveau(JSON_TEXTE);
        if (!j) { kfree(s); jerr(P, "m\xc3\xa9moire insuffisante"); return NULL; }
        j->texte = s; j->n = l;
        return j;
    }
    if (word(P, "true")) return json_nouveau(JSON_VRAI);
    if (word(P, "false")) return json_nouveau(JSON_FAUX);
    if (word(P, "null")) return json_nouveau(JSON_NUL);
    return jnumber(P);
}
/* taille < 0 : jusqu'au zéro final ; NULL et erreur remplie (en français) si le texte est incorrect */
Json *json_lire(const char *s, int n, char *err, int errmax) {
    static char dummy[4];
    if (!err || errmax <= 0) { err = dummy; errmax = sizeof dummy; }
    err[0] = 0;
    if (!s) { fmt(err, errmax, "JSON : texte absent"); return NULL; }
    if (n < 0) n = strlen(s);
    struct jp P = { s, s + n, s, err, errmax, 0 };
    if (n >= 3 && (u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF) P.p += 3;   /* BOM UTF-8 */
    Json *j = jvalue(&P);
    if (!j) { if (!err[0]) fmt(err, errmax, "JSON incorrect"); return NULL; }
    ws(&P);
    if (P.p < P.e) { jerr(&P, "texte en trop apr\xc3\xa8s la valeur"); json_liberer(j); return NULL; }
    return j;
}

/* ---------- écriture ---------- */
struct jw { char *b; int n, cap, fail; };
static void put(struct jw *W, const char *s, int l) {
    if (W->fail) return;
    if (W->n + l + 1 > W->cap) {
        int nc = W->cap ? W->cap : 256;
        while (W->n + l + 1 > nc) nc *= 2;
        char *b = kalloc_try(nc);
        if (!b) { W->fail = 1; return; }
        if (W->n) memcpy(b, W->b, W->n);
        kfree(W->b); W->b = b; W->cap = nc;
    }
    memcpy(W->b + W->n, s, l); W->n += l; W->b[W->n] = 0;
}
static void puts_(struct jw *W, const char *s) { put(W, s, strlen(s)); }
static void wstr(struct jw *W, const char *s, int l) {
    put(W, "\"", 1);
    int a = 0;
    for (int i = 0; i < l; i++) {
        u8 c = s[i];
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        put(W, s + a, i - a);
        char e[8];
        switch (c) {
        case '"': puts_(W, "\\\""); break;
        case '\\': puts_(W, "\\\\"); break;
        case '\n': puts_(W, "\\n"); break;
        case '\r': puts_(W, "\\r"); break;
        case '\t': puts_(W, "\\t"); break;
        case 8: puts_(W, "\\b"); break;
        case 12: puts_(W, "\\f"); break;
        default: fmt(e, sizeof e, "\\u%04x", c); puts_(W, e);
        }
        a = i + 1;
    }
    put(W, s + a, l - a);
    put(W, "\"", 1);
}
static void wnum(struct jw *W, const Json *j) {
    char b[40];
    double v = j->nombre;
    if (j->est_entier) { fmt(b, sizeof b, "%lld", j->entier); puts_(W, b); return; }
    if (v != v || v - v != 0) { puts_(W, "null"); return; }          /* NaN, infini : pas de JSON pour eux */
    if (v == (double)(long long)v && v < 9007199254740992.0 && v > -9007199254740992.0) { fmt(b, sizeof b, "%lld", (long long)v); puts_(W, b); return; }
    fmt(b, sizeof b, "%.15g", v);
    if (lc_strtod(b, NULL) != v) fmt(b, sizeof b, "%.17g", v);       /* le plus court qui redonne la même valeur */
    puts_(W, b);
}
static void nl(struct jw *W, int ind, int depth) {
    if (!ind) return;
    put(W, "\n", 1);
    for (int i = 0; i < ind * depth && i < 1024; i++) put(W, " ", 1);
}
static void wval(struct jw *W, const Json *j, int ind, int depth) {
    if (!j || depth > JMAXDEPTH) { puts_(W, "null"); return; }
    switch (j->type) {
    case JSON_NUL: puts_(W, "null"); break;
    case JSON_VRAI: puts_(W, "true"); break;
    case JSON_FAUX: puts_(W, "false"); break;
    case JSON_NOMBRE: wnum(W, j); break;
    case JSON_TEXTE: wstr(W, j->texte ? j->texte : "", j->texte ? j->n : 0); break;
    default: {
        int obj = j->type == JSON_OBJET;
        put(W, obj ? "{" : "[", 1);
        for (int i = 0; i < j->n; i++) {
            if (i) put(W, ",", 1);
            nl(W, ind, depth + 1);
            if (obj) { wstr(W, j->cles[i], strlen(j->cles[i])); put(W, ind ? ": " : ":", ind ? 2 : 1); }
            wval(W, j->elements[i], ind, depth + 1);
        }
        if (j->n) nl(W, ind, depth);
        put(W, obj ? "}" : "]", 1);
    }
    }
}
/* texte alloué (à libérer avec kfree / farfa->liberer) ; indentation : espaces par niveau (0 : compact) */
char *json_ecrire(const Json *j, int ind) {
    struct jw W = { 0 };
    if (ind < 0) ind = 0;
    if (ind > 8) ind = 8;
    wval(&W, j, ind, 0);
    if (W.fail) { kfree(W.b); return NULL; }
    return W.b;
}
