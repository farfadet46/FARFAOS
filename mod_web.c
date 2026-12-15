/* app_web.c - Navigateur web : HTTP et HTTPS, HTML simple (titres, paragraphes, listes, liens, gras,
 * texte préformaté, tableaux en lignes), images (JPEG, PNG, GIF, BMP), formulaires (recherche, cases
 * à cocher, envoi GET ou POST), cookies, recherche dans la page, favoris, téléchargements.
 * Pas de JavaScript ni de feuilles de style (seuls « hidden » et « display:none » sont respectés). */
#include "ui.h"
#include "version.h"
#include "net.h"

#define TOOL_H 48
#define STAT_H 26
#define PAD 24
#define MAXRUNS 16384
#define MAXBOX 40000
#define MAXLINKS 2048
#define HIST 24
#define MAXIMG 80
#define MAXFLD 96
#define MAXFORM 24
#define IMG_MAXW 900                /* images réduites à cette largeur au plus */
#define IMG_MAXFILE (3 * 1024 * 1024)
#define PAGE_MAX (8 * 1024 * 1024)
#define DL_MAX (32 * 1024 * 1024)   /* fichiers téléchargés */
#define NFAV 16
#define MAXANCH 1024
#define FAVFILE "favoris.txt"

enum { S_B = 1, S_H1 = 2, S_H2 = 4, S_H3 = 8, S_PRE = 16, S_GREY = 32, S_MONO = 64 };
enum { R_TEXT, R_BR, R_PARA, R_HR, R_IMG, R_FLD };
enum { B_HR = 255, B_IMG = 254, B_FLD = 253, B_ALT = 252 };
enum { F_TEXT, F_PASS, F_HIDDEN, F_SUBMIT, F_CHECK, F_RADIO };
struct run { u8 kind, style, indent; s16 link; u32 off, len; };
struct box { s16 x; s32 y; u16 w, h; u8 font, style; s16 link; u32 off; u16 len; };
struct wimg { char *src; int aw, ah, w, h; u32 *px; u8 state; u32 alt, alen; };   /* state : 0 à charger, 1 prête, 2 échec */
struct wfld { u8 type, form, checked; char *name, *value, *label; struct ledit *ed; int w; };
struct wform { char *action; u8 post; };

static struct {
    struct window *win;
    struct ledit addr; int addr_focus;
    char url[512], title[96], status[160], pstatus[160];
    int tls;
    char *txt; u32 tlen, tcap;
    struct run *runs; int nruns;
    struct box *boxes; int nbox, layout_w, doc_h;
    char *links[MAXLINKS]; int nlinks;
    struct wimg img[MAXIMG]; int nimg, img_next, img_done;
    struct wfld fld[MAXFLD]; int nfld, ffocus, fhover;
    struct wform form[MAXFORM]; int nform;
    int scroll, hover_link, hbtn, press;
    char *hist[HIST]; int hpos, hn;
    int loading, img_busy; u32 img_mem;
    char find[64]; int fpos, flen, fcount, fidx;
    u8 *dl; u32 dl_len; char dl_name[64];
    struct anch { char name[48]; int run, y; } anch[MAXANCH]; int nanch;   /* ancres (#nom) */
} W;

static const struct font *fnt(int f) {
    switch (f) { case 1: return &font_uib; case 2: return &font_title; case 3: return &font_big; case 4: return &font_mono; default: return &font_ui; }
}
static int font_of(int st) {
    if (st & S_H1) return 2;
    if (st & S_H2) return 3;
    if (st & (S_PRE | S_MONO)) return 4;
    if (st & (S_B | S_H3)) return 1;
    return 0;
}
/* Latin-1 (code interne) -> UTF-8 */
static void l1_utf8(const char *s, int n, char *o, int max) {
    int k = 0;
    for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && k < max - 4; i++) {
        u8 c = s[i];
        if (c < 0x80) o[k++] = c;
        else if (c == 0x80) { o[k++] = 0xE2; o[k++] = 0x82; o[k++] = 0xAC; }
        else { o[k++] = 0xC0 | (c >> 6); o[k++] = 0x80 | (c & 0x3F); }
    }
    o[k] = 0;
}
/* point de code d'une séquence UTF-8 (octet isolé : pris tel quel, en Latin-1) */
static u32 utf8_cp(const char **s) {
    const u8 *p = (const u8 *)*s;
    u32 c = *p;
    if (c < 0x80) { *s += c ? 1 : 0; return c; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { *s += 2; return ((c & 0x1F) << 6) | (p[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) { *s += 3; return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *s += 4; return ((c & 7) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    }
    *s += 1; return c;
}
static char *sdup(const char *s) {
    int l = strlen(s); char *p = kalloc_try(l + 1);
    if (p) memcpy(p, s, l + 1);
    return p;
}

static int show_images = 1;

/* ---------- analyse du HTML ---------- */
static struct {
    int bold, h, pre, mono, skip, title, link, indent, pending, space;
    int list_type[8], list_n[8], nl;
    int utf8;
    int form, sel, btn, hide; char hide_tag[16];
} P;

static void push_run(int kind) {
    if (W.nruns >= MAXRUNS) return;
    struct run *r = &W.runs[W.nruns++];
    r->kind = kind; r->style = 0; r->indent = P.indent; r->link = -1; r->off = W.tlen; r->len = 0;
}
static int last_inline(void) {                                      /* la ligne en cours a-t-elle du contenu ? */
    if (!W.nruns) return 0;
    struct run *r = &W.runs[W.nruns - 1];
    return (r->kind == R_TEXT && r->len) || r->kind == R_IMG || r->kind == R_FLD;
}
static void block(int k) {                                          /* coupure : 1 ligne, 2 paragraphe */
    if (k > P.pending) P.pending = k;
    P.space = 0;
}
static int cur_style(void) {
    int s = 0;
    if (P.bold) s |= S_B;
    if (P.h == 1) s |= S_H1; else if (P.h == 2) s |= S_H2; else if (P.h >= 3) s |= S_H3;
    if (P.pre) s |= S_PRE;
    if (P.mono) s |= S_MONO;
    return s;
}
static void flush_pending(void) {
    if (P.pending) {
        if (last_inline()) push_run(P.pending == 2 ? R_PARA : R_BR);
        P.pending = 0; P.space = 0;
    }
}
static void emit(u8 c) {
    if (P.skip || P.hide) return;
    if (P.title) { int l = strlen(W.title); if (l < 94 && !(c == ' ' && (!l || W.title[l - 1] == ' '))) { W.title[l] = c; W.title[l + 1] = 0; } return; }
    if (P.btn >= 0) {                                               /* texte d'un <button> : son libellé */
        struct wfld *f = &W.fld[P.btn];
        int l = f->label ? strlen(f->label) : 0;
        if (f->label && l < 60 && !(c == ' ' && (!l || f->label[l - 1] == ' '))) { f->label[l] = c; f->label[l + 1] = 0; }
        return;
    }
    if (!P.pre && c == ' ') { if (last_inline()) P.space = 1; return; }
    flush_pending();
    if (W.tlen + 4 >= W.tcap) return;
    int st = cur_style();
    struct run *r = W.nruns ? &W.runs[W.nruns - 1] : NULL;
    if (!r || r->kind != R_TEXT || r->style != st || r->link != P.link || r->indent != P.indent) {
        int obj = r && (r->kind == R_IMG || r->kind == R_FLD);
        if (P.space && r && r->kind == R_TEXT) { W.txt[W.tlen++] = ' '; r->len++; }
        push_run(R_TEXT);
        if (W.nruns > MAXRUNS - 1) return;
        r = &W.runs[W.nruns - 1]; r->style = st; r->link = P.link;
        if (P.space && obj) { W.txt[W.tlen++] = ' '; r->len++; }
    } else if (P.space) { W.txt[W.tlen++] = ' '; r->len++; }
    P.space = 0;
    W.txt[W.tlen++] = c; r->len++;
}
static void emit_str(const char *s) { while (*s) emit((u8)*s++); }
static void emit_obj(int kind, int idx) {                           /* image ou champ dans le texte */
    if (P.skip || P.hide || P.title) return;
    flush_pending();
    if (W.nruns >= MAXRUNS - 2) return;
    if (P.space && W.nruns && W.runs[W.nruns - 1].kind == R_TEXT && W.tlen + 1 < W.tcap) { W.txt[W.tlen++] = ' '; W.runs[W.nruns - 1].len++; }
    P.space = 0;
    push_run(kind);
    struct run *r = &W.runs[W.nruns - 1];
    r->off = idx; r->link = P.link;
}

static u32 to_cp(u32 u) {                                          /* Unicode -> code interne (Windows-1252 partiel) */
    if (u == 0xA0 || u == 0x2009 || u == 0x202F || u == 0x2002 || u == 0x2003) return ' ';
    if (u < 0x80 || (u >= 0xA0 && u < 0x100) || u == 0x80 || u == 0x85) return u;   /* 0x80 € et 0x85 … : déjà convertis */
    if (u == 0x20AC) return 0x80;
    if (u == 0x2026) return 0x85;
    if (u == 0x2018 || u == 0x2019 || u == 0x201A || u == 0x2032) return '\'';
    if (u == 0x201C || u == 0x201D || u == 0x201E || u == 0x2033) return '"';
    if (u == 0x2013 || u == 0x2014 || u == 0x2212 || u == 0x2010 || u == 0x2011) return '-';
    if (u == 0x2022 || u == 0x25CF || u == 0x00B7) return 0xB7;
    if (u == 0x2192 || u == 0x203A || u == 0x25B8 || u == 0x25B6) return '>';
    if (u == 0x2039 || u == 0x25C2 || u == 0x25C0) return '<';
    if (u >= 0x100 && u < 0x180) return (u8)"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"[u - 0x100];   /* lettres d'Europe centrale : sans accent */
    if (u >= 0x1F000) return 0;                                     /* émojis : ignorés */
    if (u == 0x2190) return '<';
    if (u == 0x200B || u == 0xFEFF || u == 0x200E || u == 0x200F || u == 0x200D) return 0;
    return '?';
}
static void emit_u(u32 u) {
    if (u == 0x0153) { emit('o'); emit('e'); return; }
    if (u == 0x0152) { emit('O'); emit('E'); return; }
    if (u == 0x2122) { emit('T'); emit('M'); return; }
    u32 c = to_cp(u);
    if (!c) return;
    if (c == '\t' || c == '\r') c = ' ';
    if (c == '\n') { if (P.pre) block(1); else emit(' '); return; }
    if (c < 32) return;
    emit(c);
}

static const struct { const char *n; u16 c; } ents[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 },
    { "eacute", 0xE9 }, { "egrave", 0xE8 }, { "ecirc", 0xEA }, { "euml", 0xEB }, { "agrave", 0xE0 }, { "acirc", 0xE2 },
    { "ccedil", 0xE7 }, { "ugrave", 0xF9 }, { "ucirc", 0xFB }, { "uuml", 0xFC }, { "ocirc", 0xF4 }, { "icirc", 0xEE },
    { "iuml", 0xEF }, { "ouml", 0xF6 }, { "auml", 0xE4 }, { "Eacute", 0xC9 }, { "Egrave", 0xC8 }, { "Agrave", 0xC0 },
    { "Ccedil", 0xC7 }, { "copy", 0xA9 }, { "reg", 0xAE }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "deg", 0xB0 },
    { "hellip", 0x2026 }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "rsquo", 0x2019 }, { "lsquo", 0x2018 },
    { "rdquo", 0x201D }, { "ldquo", 0x201C }, { "euro", 0x20AC }, { "middot", 0xB7 }, { "times", 0xD7 },
    { "oelig", 0x153 }, { "szlig", 0xDF }, { "bull", 0x2022 }, { "rarr", 0x2192 }, { "larr", 0x2190 }, { "thinsp", 0x2009 }, { "sect", 0xA7 },
    { "frac12", 0xBD }, { "plusmn", 0xB1 }, { "micro", 0xB5 }, { "para", 0xB6 }, { "pound", 0xA3 }, { "yen", 0xA5 }, { "cent", 0xA2 },
    { "iexcl", 0xA1 }, { "iquest", 0xBF }, { "ntilde", 0xF1 }, { "aacute", 0xE1 }, { "iacute", 0xED }, { "oacute", 0xF3 }, { "uacute", 0xFA },
    { "divide", 0xF7 }, { "shy", 0 }, { "zwj", 0x200D }, { "ensp", 0x2002 }, { "emsp", 0x2003 },
};

static int tag_is(const char *t, const char *n) { return !strcmp(t, n); }
/* valeur d'un attribut ; renvoie 1 s'il est présent (même sans valeur) */
static int attr(const char *a, int alen, const char *name, char *out, int max) {
    out[0] = 0;
    int nl = strlen(name);
    for (int i = 0; i + nl <= alen; i++) {
        if ((i == 0 || a[i - 1] == ' ' || a[i - 1] == '\t' || a[i - 1] == '\n' || a[i - 1] == '\r') && !strncmp(a + i, name, nl)) {
            int j = i + nl;
            if (j < alen && ((a[j] >= 'a' && a[j] <= 'z') || a[j] == '-' || (a[j] >= '0' && a[j] <= '9'))) continue;   /* autre nom */
            while (j < alen && (a[j] == ' ' || a[j] == '\n')) j++;
            if (j >= alen || a[j] != '=') return 1;
            j++;
            while (j < alen && a[j] == ' ') j++;
            char q = (j < alen && (a[j] == '"' || a[j] == '\'')) ? a[j++] : 0;
            int n = 0;
            while (j < alen && n < max - 1 && (q ? a[j] != q : (a[j] != ' ' && a[j] != '>'))) out[n++] = a[j++];
            out[n] = 0;
            return 1;
        }
    }
    return 0;
}
static void decode_attr(char *s) {                                  /* entités dans les valeurs d'attributs */
    char *o = s;
    for (char *p = s; *p; ) {
        if (!strncmp(p, "&amp;", 5)) { *o++ = '&'; p += 5; }
        else if (!strncmp(p, "&quot;", 6)) { *o++ = '"'; p += 6; }
        else if (!strncmp(p, "&#39;", 5)) { *o++ = '\''; p += 5; }
        else if (!strncmp(p, "&lt;", 4)) { *o++ = '<'; p += 4; }
        else if (!strncmp(p, "&gt;", 4)) { *o++ = '>'; p += 4; }
        else *o++ = *p++;
    }
    *o = 0;
}
/* texte d'attribut (UTF-8 ou 8 bits selon la page) -> code interne */
static void attr_l1(char *s) {
    char t[256]; int n = 0;
    for (const char *p = s; *p && n < 254; ) {
        u32 u = P.utf8 ? utf8_cp(&p) : (u8)*p++;
        if (u == 0x153) { t[n++] = 'o'; t[n++] = 'e'; continue; }
        u32 c = to_cp(u);
        if (c >= 32) t[n++] = c;
    }
    t[n] = 0; strcpy(s, t);
}
static int num_attr(const char *a, int alen, const char *name) {
    char v[16]; attr(a, alen, name, v, sizeof v);
    int n = 0, i = 0;
    while (v[i] >= '0' && v[i] <= '9' && n < 100000) n = n * 10 + (v[i++] - '0');
    if (v[i] == '%') return 0;
    return n;
}
static int is_hidden(const char *a, int alen) {
    char v[160];
    if (attr(a, alen, "hidden", v, sizeof v)) return 1;
    if (attr(a, alen, "style", v, sizeof v)) {
        char c[160]; int n = 0;
        for (char *p = v; *p && n < 159; p++) if (*p != ' ') c[n++] = to_lower(*p);
        c[n] = 0;
        if (strstr(c, "display:none") || strstr(c, "visibility:hidden")) return 1;
    }
    return 0;
}
static int is_void(const char *t) {
    static const char *v[] = { "img", "input", "br", "hr", "meta", "link", "area", "base", "col", "embed", "source", "track", "wbr", "param" };
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) if (tag_is(t, v[i])) return 1;
    return 0;
}

static int new_field(int type, const char *a, int alen) {
    if (W.nfld >= MAXFLD) return -1;
    struct wfld *f = &W.fld[W.nfld];
    memset(f, 0, sizeof *f);
    f->type = type; f->form = P.form < 0 ? 255 : P.form;
    char v[256];
    attr(a, alen, "name", v, sizeof v); decode_attr(v); f->name = sdup(v);
    attr(a, alen, "value", v, sizeof v); decode_attr(v); attr_l1(v);
    if (type == F_TEXT || type == F_PASS) {
        f->ed = kalloc_try(sizeof *f->ed);
        if (!f->ed) return -1;
        f->ed->max = 127; ledit_set(f->ed, v); f->ed->secret = type == F_PASS;
        int sz = num_attr(a, alen, "size");
        f->w = sz ? CLAMP(sz * 9 + 24, 80, 420) : 260;
    } else f->value = sdup(v);
    if (type == F_CHECK || type == F_RADIO) { char c[8]; f->checked = attr(a, alen, "checked", c, sizeof c); f->w = 22; }
    if (type == F_SUBMIT) {
        f->label = kalloc_try(64);
        if (f->label) { if (v[0]) strlcpy(f->label, v, 61); else f->label[0] = 0; }
    }
    return W.nfld++;
}

static void open_tag(const char *t, const char *a, int alen, int closing) {
    if (tag_is(t, "select")) {                                      /* liste : non affichée, mais envoyée */
        if (!closing && !P.skip) {
            P.sel = new_field(F_HIDDEN, a, alen);
            if (P.sel >= 0) { kfree(W.fld[P.sel].value); W.fld[P.sel].value = NULL; }
        }
        if (closing) P.sel = -1;
        P.skip += closing ? (P.skip ? -1 : 0) : 1; return;
    }
    if (tag_is(t, "option") && !closing && P.sel >= 0) {
        struct wfld *f = &W.fld[P.sel];
        char v[200], s[8];
        int has = attr(a, alen, "value", v, sizeof v); decode_attr(v); attr_l1(v);
        if (has && (!f->value || attr(a, alen, "selected", s, sizeof s))) { kfree(f->value); f->value = sdup(v); }
        return;
    }
    if (tag_is(t, "script") || tag_is(t, "style") || tag_is(t, "svg") || tag_is(t, "template") || tag_is(t, "textarea") || tag_is(t, "math")) {
        if (tag_is(t, "textarea") && !closing && !P.skip) { int k = new_field(F_TEXT, a, alen); if (k >= 0) emit_obj(R_FLD, k); }
        P.skip += closing ? (P.skip ? -1 : 0) : 1; return;
    }
    if (P.skip) return;
    if (tag_is(t, "title")) { P.title = !closing; return; }
    if (tag_is(t, "br")) { if (last_inline()) push_run(R_BR); P.pending = 0; P.space = 0; return; }
    if (tag_is(t, "p") || tag_is(t, "div") || tag_is(t, "section") || tag_is(t, "article") || tag_is(t, "header") || tag_is(t, "footer") ||
        tag_is(t, "nav") || tag_is(t, "main") || tag_is(t, "dl") || tag_is(t, "figure") || tag_is(t, "aside") ||
        tag_is(t, "figcaption") || tag_is(t, "center") || tag_is(t, "address") || tag_is(t, "details") || tag_is(t, "summary") || tag_is(t, "fieldset")) { block(tag_is(t, "p") ? 2 : 1); return; }
    if (tag_is(t, "form")) {
        block(1);
        if (!closing && W.nform < MAXFORM) {
            char v[480], m[16];
            attr(a, alen, "action", v, sizeof v); decode_attr(v);
            char full[512]; url_join(W.url, v[0] ? v : W.url, full, sizeof full);
            attr(a, alen, "method", m, sizeof m);
            W.form[W.nform].action = sdup(full);
            W.form[W.nform].post = to_lower(m[0]) == 'p';
            P.form = W.nform++;
        } else if (closing) P.form = -1;
        return;
    }
    if (t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && !t[2]) { block(2); P.h = closing ? 0 : t[1] - '0'; return; }
    if (tag_is(t, "b") || tag_is(t, "strong") || tag_is(t, "th")) { P.bold += closing ? (P.bold ? -1 : 0) : 1; if (tag_is(t, "th") && !closing) emit_str("  "); return; }
    if (tag_is(t, "code") || tag_is(t, "kbd") || tag_is(t, "samp") || tag_is(t, "tt")) { P.mono += closing ? (P.mono ? -1 : 0) : 1; return; }
    if (tag_is(t, "pre")) { block(2); P.pre = !closing; return; }
    if (tag_is(t, "hr")) { block(1); push_run(R_HR); P.pending = 1; return; }
    if (tag_is(t, "ul") || tag_is(t, "ol")) {
        block(1);
        if (!closing && P.nl < 8) { P.list_type[P.nl] = t[0] == 'o'; P.list_n[P.nl] = 0; P.nl++; if (P.indent < 6) P.indent++; }
        else if (closing && P.nl > 0) { P.nl--; if (P.indent) P.indent--; }
        return;
    }
    if (tag_is(t, "li") && !closing) {
        block(1);
        if (P.nl && P.list_type[P.nl - 1]) { char n[8]; sprintf(n, "%d.", ++P.list_n[P.nl - 1]); emit_str(n); }
        else emit(0xB7);
        P.space = 1;
        return;
    }
    if (tag_is(t, "blockquote") || tag_is(t, "dd")) { block(1); if (closing) { if (P.indent) P.indent--; } else if (P.indent < 6) P.indent++; return; }
    if (tag_is(t, "tr") || tag_is(t, "dt") || tag_is(t, "table") || tag_is(t, "caption")) { block(1); return; }
    if (tag_is(t, "td") && !closing) { if (last_inline() && !P.pending) { P.space = 0; emit(0xA0); emit(0xA0); emit(0xA0); } return; }
    if (tag_is(t, "a")) {
        if (closing) { P.link = -1; return; }
        char href[480]; attr(a, alen, "href", href, sizeof href);
        decode_attr(href);
        if (href[0] && strncmp(href, "javascript:", 11) && strncmp(href, "mailto:", 7) && strncmp(href, "tel:", 4) && W.nlinks < MAXLINKS) {
            char full[512]; url_join(W.url, href, full, sizeof full);
            W.links[W.nlinks] = sdup(full);
            if (W.links[W.nlinks]) P.link = W.nlinks++;
        }
        return;
    }
    if (tag_is(t, "img") && !closing) {
        char src[480], alt[120];
        attr(a, alen, "src", src, sizeof src);
        if (!src[0] || !strncmp(src, "data:", 5)) { char d[480]; if (attr(a, alen, "data-src", d, sizeof d) && d[0]) strcpy(src, d); }
        decode_attr(src);
        attr(a, alen, "alt", alt, sizeof alt); decode_attr(alt); attr_l1(alt);
        int aw = num_attr(a, alen, "width"), ah = num_attr(a, alen, "height");
        if ((aw && aw <= 2) || (ah && ah <= 2)) return;               /* pixels espions */
        if (W.nimg >= MAXIMG || !src[0]) {
            if (alt[0]) { int ob = P.bold; P.bold = 0; emit('['); emit_str(alt); emit(']'); P.bold = ob; if (W.nruns) W.runs[W.nruns - 1].style |= S_GREY; }
            return;
        }
        struct wimg *im = &W.img[W.nimg];
        memset(im, 0, sizeof *im);
        char full[512];
        if (!strncmp(src, "data:", 5)) strlcpy(full, src, sizeof full); else url_join(W.url, src, full, sizeof full);
        im->src = sdup(full);
        im->aw = aw; im->ah = ah;
        int l = strlen(full);
        if (l > 4 && (!strcmp(full + l - 4, ".svg") || strstr(full, ".svg?"))) im->state = 2;
        if (!ext_ok || !show_images) im->state = 2;
        emit_obj(R_IMG, W.nimg++);
        int al = strlen(alt);                                       /* texte de remplacement, hors des passages */
        if (al && W.tlen + al + 2 < W.tcap) { im->alt = W.tlen; im->alen = al; memcpy(W.txt + W.tlen, alt, al); W.tlen += al; }
        return;
    }
    if (tag_is(t, "input") && !closing) {
        char ty[16]; attr(a, alen, "type", ty, sizeof ty);
        for (char *p = ty; *p; p++) *p = to_lower(*p);
        int type = F_TEXT;
        if (tag_is(ty, "hidden")) type = F_HIDDEN;
        else if (tag_is(ty, "submit") || tag_is(ty, "image")) type = F_SUBMIT;
        else if (tag_is(ty, "checkbox")) type = F_CHECK;
        else if (tag_is(ty, "radio")) type = F_RADIO;
        else if (tag_is(ty, "password")) type = F_PASS;
        else if (tag_is(ty, "button") || tag_is(ty, "reset") || tag_is(ty, "file") || tag_is(ty, "color") || tag_is(ty, "range")) return;
        int k = new_field(type, a, alen);
        if (k < 0) return;
        struct wfld *f = &W.fld[k];
        if (type == F_SUBMIT && f->label && !f->label[0]) {
            char al[64]; attr(a, alen, "alt", al, sizeof al); attr_l1(al);
            strlcpy(f->label, al[0] ? al : "Envoyer", 61);
        }
        if (type != F_HIDDEN) emit_obj(R_FLD, k);
        return;
    }
    if (tag_is(t, "button")) {
        if (closing) {
            if (P.btn >= 0) { struct wfld *f = &W.fld[P.btn]; if (f->label && !f->label[0]) strcpy(f->label, "Envoyer"); }
            P.btn = -1; return;
        }
        char ty[16]; attr(a, alen, "type", ty, sizeof ty);
        if (ty[0] && to_lower(ty[0]) != 's') return;                 /* button, reset : sans effet sans JavaScript */
        int k = new_field(F_SUBMIT, a, alen);
        if (k < 0) return;
        if (W.fld[k].label) W.fld[k].label[0] = 0;
        emit_obj(R_FLD, k);
        P.btn = k;
        return;
    }
    if (tag_is(t, "meta") && !closing) {
        char cs[40]; attr(a, alen, "charset", cs, sizeof cs);
        if (!cs[0]) { attr(a, alen, "content", cs, sizeof cs); }
        for (char *p = cs; *p; p++) *p = to_lower(*p);
        if (strstr(cs, "iso-8859") || strstr(cs, "windows-125") || strstr(cs, "latin")) P.utf8 = 0;
        else if (strstr(cs, "utf-8")) P.utf8 = 1;
    }
}

static void parse(const u8 *h, u32 n, int is_html) {
    memset(&P, 0, sizeof P);
    P.link = -1; P.utf8 = 1; P.form = -1; P.sel = -1; P.btn = -1;
    if (!is_html) P.pre = 1;
    W.title[0] = 0;
    for (u32 i = 0; i < n; ) {
        u8 c = h[i];
        if (is_html && c == '<') {
            if (i + 3 < n && h[i + 1] == '!' && h[i + 2] == '-' && h[i + 3] == '-') {   /* commentaire */
                u32 j = i + 4;
                while (j + 2 < n && !(h[j] == '-' && h[j + 1] == '-' && h[j + 2] == '>')) j++;
                i = j + 3; continue;
            }
            u32 j = i + 1;
            int closing = 0;
            if (j < n && h[j] == '/') { closing = 1; j++; }
            char t[16]; int tl = 0;
            while (j < n && tl < 15 && ((h[j] >= 'a' && h[j] <= 'z') || (h[j] >= 'A' && h[j] <= 'Z') || (h[j] >= '0' && h[j] <= '9'))) t[tl++] = to_lower(h[j++]);
            t[tl] = 0;
            if (!tl && j < n && h[j] == '?') { while (j < n && h[j] != '>') j++; i = j + 1; continue; }   /* <?xml ... ?> */
            if (!tl && (j >= n || h[j] != '!')) { emit_u('<'); i++; continue; }
            u32 as = j;
            char q = 0;
            while (j < n && (q || h[j] != '>')) { if (!q && (h[j] == '"' || h[j] == '\'')) q = h[j]; else if (q && h[j] == q) q = 0; j++; }
            const char *a = (const char *)h + as; int alen = j - as;
            if (P.hide) {                                           /* élément caché : on suit l'imbrication */
                if (tl && tag_is(t, P.hide_tag) && !is_void(t)) { if (closing) P.hide--; else if (!(alen && a[alen - 1] == '/')) P.hide++; }
                i = j + 1; continue;
            }
            if (P.skip && !closing) {
                if (tag_is(t, "script") || tag_is(t, "style") || tag_is(t, "svg") || tag_is(t, "template") || tag_is(t, "math") ||
                    tag_is(t, "select") || tag_is(t, "option") || tag_is(t, "textarea")) {}
                else { i = j + 1; continue; }
            }
            if (!closing && tl && !P.skip && is_hidden(a, alen)) {
                if (!is_void(t) && !(alen && a[alen - 1] == '/')) { P.hide = 1; strcpy(P.hide_tag, t); }
                i = j + 1; continue;
            }
            if (!closing && tl && W.nanch < MAXANCH && !P.skip) {     /* id="..." ou <a name="..."> : ancre */
                char id[48];
                if ((attr(a, alen, "id", id, sizeof id) && id[0]) || (tag_is(t, "a") && attr(a, alen, "name", id, sizeof id) && id[0])) {
                    strcpy(W.anch[W.nanch].name, id); W.anch[W.nanch].run = W.nruns; W.anch[W.nanch].y = 0; W.nanch++;
                }
            }
            open_tag(t, a, alen, closing);
            if (!closing && alen && a[alen - 1] == '/' && (tag_is(t, "script") || tag_is(t, "svg") || tag_is(t, "math"))) P.skip -= P.skip ? 1 : 0;
            i = j + 1;
            continue;
        }
        if (is_html && c == '&') {
            u32 j = i + 1; char e[12]; int el = 0;
            while (j < n && el < 11 && h[j] != ';' && h[j] != ' ' && h[j] != '<' && h[j] != '&') e[el++] = h[j++];
            e[el] = 0;
            u32 u = 0; int known = 0;
            if (j < n && h[j] == ';') {
                if (e[0] == '#') {
                    const char *p = e + 1; int hex = (*p == 'x' || *p == 'X'); if (hex) p++;
                    for (; *p; p++) u = hex ? u * 16 + (*p >= 'a' ? *p - 'a' + 10 : *p >= 'A' ? *p - 'A' + 10 : *p - '0') : u * 10 + (*p - '0');
                    known = 1;
                } else for (unsigned k = 0; k < sizeof ents / sizeof ents[0]; k++) if (!strcmp(ents[k].n, e)) { u = ents[k].c; known = 1; break; }
            }
            if (known) { if (u) emit_u(u); i = j + 1; continue; }
            emit_u('&'); i++; continue;
        }
        u32 u;
        if (c >= 0x80 && P.utf8) { const char *p = (const char *)h + i, *s0 = p; u = utf8_cp(&p); i += p - s0; if (!(p - s0)) i++; }
        else { u = c == 0x80 ? 0x20AC : c; i++; }
        if (!P.pre && (u == '\n' || u == '\r' || u == '\t')) u = ' ';
        emit_u(u);
    }
}

/* ---------- mise en page ---------- */
static void add_box(int x, int y, int w, int h, int font, int st, int link, u32 off, int len) {
    if (W.nbox >= MAXBOX) return;
    struct box *b = &W.boxes[W.nbox++];
    b->x = x; b->y = y; b->w = w; b->h = h; b->font = font; b->style = st; b->link = link; b->off = off; b->len = len;
}
static void obj_size(struct run *r, int maxw, int *ow, int *oh, int *style) {
    if (r->kind == R_FLD) {
        struct wfld *f = &W.fld[r->off];
        *style = B_FLD; *oh = 30;
        if (f->type == F_SUBMIT) *ow = text_w(&font_ui, f->label ? f->label : "") + 28;
        else if (f->type == F_CHECK || f->type == F_RADIO) { *ow = 22; *oh = 22; }
        else *ow = MIN(f->w, maxw);
        return;
    }
    struct wimg *im = &W.img[r->off];
    *style = B_IMG;
    if (im->state == 1) { *ow = im->w; *oh = im->h; }
    else if (im->state == 2) {                                      /* image illisible : son texte */
        if (im->alen) { *style = B_ALT; *ow = text_w_l1(&font_ui, W.txt + im->alt, im->alen) + 12; *oh = font_ui.height + 6; }
        else { *ow = 0; *oh = 0; }
    } else if (im->aw && im->ah) {                                  /* en attente : place réservée */
        int w = MIN(im->aw, IMG_MAXW), h = im->ah * w / im->aw;
        *ow = w; *oh = h;
    } else { *ow = 0; *oh = 0; }
    if (*ow > maxw && *style == B_IMG && *ow) { *oh = *oh * maxw / *ow; *ow = maxw; }
}
static void layout(int width) {
    W.nbox = 0; W.layout_w = width;
    int y = 16, x = PAD, lh = 22, line_used = 0, ai = 0;
    int maxw = width - PAD;
    for (int i = 0; i < W.nruns; i++) {
        struct run *r = &W.runs[i];
        while (ai < W.nanch && W.anch[ai].run <= i) W.anch[ai++].y = line_used && r->kind == R_TEXT ? y : y + (line_used ? lh : 0);
        int ind = PAD + r->indent * 28;
        if (r->kind == R_IMG || r->kind == R_FLD) {
            int ow, oh, st;
            obj_size(r, maxw - ind, &ow, &oh, &st);
            if (!ow) continue;
            if (!line_used) { x = ind; lh = oh + 6; }
            else if (x + ow > maxw) { y += lh; x = ind; lh = oh + 6; line_used = 0; }
            if (oh + 6 > lh) lh = oh + 6;
            add_box(x, y, ow, oh, 0, st, r->link, r->off, 0);
            x += ow + 6; line_used = 1;
            continue;
        }
        if (r->kind != R_TEXT) {
            if (line_used) { y += lh; line_used = 0; }
            if (r->kind == R_PARA) y += 10;
            if (r->kind == R_HR) { add_box(PAD, y + 6, maxw - PAD, 1, 0, B_HR, -1, 0, 0); y += 14; }
            x = ind; lh = 22;
            continue;
        }
        int f = font_of(r->style);
        const struct font *F = fnt(f);
        int h = F->height + 6;
        if (!line_used) { x = ind; lh = h; }
        else if (h > lh) lh = h;
        u32 p = r->off, end = r->off + r->len;
        while (p < end) {
            u32 q = p;
            if (r->style & S_PRE) while (q < end) q++;               /* préformaté : pas de coupure */
            else { while (q < end && W.txt[q] == ' ') q++; while (q < end && W.txt[q] != ' ') q++; }
            int ww = text_w_l1(F, W.txt + p, q - p);
            if (line_used && x + ww > maxw && !(r->style & S_PRE)) {
                y += lh; x = ind; lh = h; line_used = 0;
                while (p < q && W.txt[p] == ' ') p++;                  /* pas d'espace en début de ligne */
                ww = text_w_l1(F, W.txt + p, q - p);
            }
            if (ww > maxw - ind && !(r->style & S_PRE)) {             /* mot plus long que la ligne : coupe */
                u32 k = p; int acc = 0;
                while (k < q && acc + text_w_l1(F, W.txt + k, 1) <= maxw - x) { acc += text_w_l1(F, W.txt + k, 1); k++; }
                if (k == p) k++;
                add_box(x, y, acc, F->height, f, r->style, r->link, p, k - p);
                y += lh; x = ind; line_used = 0; p = k; continue;
            }
            if (q > p) { add_box(x, y, ww, F->height, f, r->style, r->link, p, q - p); x += ww; line_used = 1; }
            p = q;
        }
    }
    if (line_used) y += lh;
    while (ai < W.nanch) W.anch[ai++].y = y;
    W.doc_h = y + 24;
}
static int anchor_y(const char *frag) {                             /* position d'une ancre, -1 si absente */
    char f[48]; int n = 0;
    for (const char *p = frag; *p && n < 47; p++) {                 /* %20 etc. */
        if (*p == '%' && p[1] && p[2]) { char h[3] = { p[1], p[2], 0 }; u32 v = 0; for (int k = 0; k < 2; k++) v = v * 16 + (h[k] >= 'a' ? h[k] - 'a' + 10 : h[k] >= 'A' ? h[k] - 'A' + 10 : h[k] - '0'); f[n++] = v; p += 2; }
        else f[n++] = *p;
    }
    f[n] = 0;
    for (int i = 0; i < W.nanch; i++) if (!strcmp(W.anch[i].name, f)) return W.anch[i].y;
    return -1;
}

/* ---------- images ---------- */
unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *x, int *y, int *comp, int req);
void stbi_image_free(void *p);
static int b64v(u8 c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
static void img_decode(struct wimg *im, const u8 *data, int len) {
    int w, h, c;
    u8 *px = stbi_load_from_memory(data, len, &w, &h, &c, 4);
    if (!px) { im->state = 2; return; }
    if (w <= 2 || h <= 2 || (u32)w * h > 16u * 1000 * 1000) { stbi_image_free(px); im->state = 2; return; }
    int dw = w, dh = h;
    if (im->aw && im->ah) { dw = im->aw; dh = im->ah; }               /* taille demandée par la page */
    else if (im->aw) { dw = im->aw; dh = h * dw / w; }
    else if (im->ah) { dh = im->ah; dw = w * dh / h; }
    if (dw > IMG_MAXW) { dh = dh * IMG_MAXW / dw; dw = IMG_MAXW; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dh > 4000) { dw = MAX(1, dw * 4000 / dh); dh = 4000; }
    u32 *o = W.img_mem + dw * dh * 4 <= 32u * 1024 * 1024 ? kalloc_try(dw * dh * 4) : NULL;   /* 32 Mo d'images au plus */
    if (!o) { stbi_image_free(px); im->state = 2; return; }
    W.img_mem += dw * dh * 4;
    for (int y = 0; y < dh; y++) {                                  /* moyenne des pixels couverts (ou plus proche voisin) */
        int y0 = y * h / dh, y1 = MAX(y0 + 1, (y + 1) * h / dh);
        for (int x = 0; x < dw; x++) {
            int x0 = x * w / dw, x1 = MAX(x0 + 1, (x + 1) * w / dw);
            u32 r = 0, g = 0, b = 0, a = 0, n = 0;
            int sy = MAX(1, (y1 - y0) / 4), sx = MAX(1, (x1 - x0) / 4);   /* au plus 4 x 4 échantillons */
            for (int yy = y0; yy < y1; yy += sy)
                for (int xx = x0; xx < x1; xx += sx) {
                    const u8 *p = px + (yy * w + xx) * 4;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; n++;
                }
            o[y * dw + x] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
    stbi_image_free(px);
    im->px = o; im->w = dw; im->h = dh; im->state = 1;
}
static void img_progress(u32 got, u32 total) { (void)got; (void)total; }
static int img_load_one(void) {                                     /* 1 si une image a été traitée */
    while (W.img_next < W.nimg && W.img[W.img_next].state) W.img_next++;
    if (W.img_next >= W.nimg) return 0;
    struct wimg *im = &W.img[W.img_next++];
    if (!strncmp(im->src, "data:", 5)) {                            /* image intégrée (base64) */
        const char *p = im->src; while (*p && *p != ',') p++;
        if (!*p || !strstr(im->src, ";base64")) { im->state = 2; return 1; }
        p++;
        int l = strlen(p); u8 *d = kalloc_try(l * 3 / 4 + 4); int n = 0; u32 acc = 0; int bits = 0;
        if (!d) { im->state = 2; return 1; }
        for (; *p; p++) { int v = b64v(*p); if (v < 0) continue; acc = acc << 6 | v; bits += 6; if (bits >= 8) { bits -= 8; d[n++] = acc >> bits; } }
        img_decode(im, d, n);
        kfree(d);
        return 1;
    }
    W.img_busy = 1;
    sprintf(W.status, "Chargement des images (%d sur %d)...", W.img_next, W.nimg);
    win_invalidate(W.win); wm_flush();
    static struct http_result r;
    int res = http_get(im->src, &r, IMG_MAXFILE, img_progress);
    W.img_busy = 0;
    if (res < 0 || r.status >= 400 || !r.len) im->state = 2;
    else img_decode(im, r.body, r.len);
    kfree(r.body); r.body = NULL;
    return 1;
}

/* ---------- favoris (fichier caché à la racine : « adresse|titre » par ligne) ---------- */
static char fav_url[NFAV][256], fav_title[NFAV][96];
static int nfav, fav_loaded;
static void fav_load(void) {
    fav_loaded = 1; nfav = 0;
    int e = fs_find(FS_ROOT, FAVFILE);
    if (e < 0) return;
    char *buf = kalloc_try(NFAV * 360 + 16);
    if (!buf) return;
    int n = fs_read(e, (u8 *)buf, NFAV * 360 + 8);
    if (n < 0) n = 0;
    buf[n] = 0;
    for (char *p = buf; *p && nfav < NFAV; ) {
        char *q = p; while (*q && *q != '\n') q++;
        char *bar = p; while (bar < q && *bar != '|') bar++;
        int ul = MIN(bar - p, 255);
        memcpy(fav_url[nfav], p, ul); fav_url[nfav][ul] = 0;
        int tl = bar < q ? MIN(q - bar - 1, 95) : 0;
        if (tl) memcpy(fav_title[nfav], bar + 1, tl);
        fav_title[nfav][tl] = 0;
        if (ul) nfav++;
        p = *q ? q + 1 : q;
    }
    kfree(buf);
}
static void fav_save(void) {
    char *buf = kalloc_try(NFAV * 360 + 16);
    if (!buf) return;
    char *o = buf;
    for (int i = 0; i < nfav; i++) o += sprintf(o, "%s|%s\n", fav_url[i], fav_title[i]);
    int e = fs_write(FS_ROOT, FAVFILE, (u8 *)buf, o - buf);
    kfree(buf);
    if (e < 0) { msgbox(W.win, "Favoris", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    if (!(fs_dir[e].flags & FS_F_HIDDEN)) fs_set_hidden(e, 1);
}
static int fav_find(const char *u) { for (int i = 0; i < nfav; i++) if (!strcmp(fav_url[i], u)) return i; return -1; }

/* ---------- chargement ---------- */
static void free_page(void) {
    for (int i = 0; i < W.nlinks; i++) kfree(W.links[i]);
    for (int i = 0; i < W.nimg; i++) { kfree(W.img[i].src); kfree(W.img[i].px); }
    for (int i = 0; i < W.nfld; i++) { kfree(W.fld[i].name); kfree(W.fld[i].value); kfree(W.fld[i].label); kfree(W.fld[i].ed); }
    for (int i = 0; i < W.nform; i++) kfree(W.form[i].action);
    W.nlinks = 0; W.nruns = 0; W.tlen = 0; W.nbox = 0; W.layout_w = 0;
    W.nimg = 0; W.img_next = 0; W.img_mem = 0; W.nfld = 0; W.nform = 0; W.ffocus = -1; W.fhover = -1;
    W.flen = 0; W.fcount = 0; W.nanch = 0;
}
static void set_title(void) {
    char t[140];
    if (W.title[0]) {
        char tmp[100]; strlcpy(tmp, W.title, sizeof tmp);
        int l = strlen(tmp);
        while (l && tmp[l - 1] == ' ') tmp[--l] = 0;
        l1_utf8(tmp, -1, t, 110);
        strlcat(t, " - Navigateur", sizeof t);
    } else strcpy(t, "Navigateur");
    win_set_title(W.win, t);
}
static void progress(u32 got, u32 total) {
    static u32 last;
    if (ms_now() - last < 250) return;
    last = ms_now();
    if (total) sprintf(W.status, "Chargement... %u Ko sur %u", got / 1024, total / 1024);
    else sprintf(W.status, "Chargement... %u Ko", got / 1024);
    win_invalidate(W.win); wm_flush();
}
static void emit_utf8(const char *s) { while (*s) emit_u(utf8_cp(&s)); }
static void show_message(const char *title, const char *msg) {
    free_page();
    strcpy(W.title, "");
    memset(&P, 0, sizeof P); P.link = -1; P.form = -1; P.sel = -1; P.btn = -1;
    P.h = 1; emit_utf8(title); P.h = 0; block(2);
    emit_utf8(msg);
}
static void home_page(void) {
    static const char *html =
        "<title>Accueil</title><h1>Navigateur FarfaOS</h1>"
        "<form action=\"https://lite.duckduckgo.com/lite/\" method=\"get\"><input type=\"text\" name=\"q\" size=\"40\"> <input type=\"submit\" value=\"Rechercher\"></form>"
        "<p>Tapez une adresse en haut (par exemple <b>fr.wikipedia.org</b>) puis Entr\xc3\xa9""e, ou cherchez sur le web ci-dessus.</p>"
        "<p>Le navigateur affiche le texte, les liens, les images (JPEG, PNG, GIF) et les formulaires simples. Il ne g\xc3\xa8re ni JavaScript "
        "ni les feuilles de style : les sites simples (Wikip\xc3\xa9""dia, sites personnels, documentation) s'affichent le mieux.</p>"
        "<h2>Quelques adresses</h2><ul>"
        "<li><a href=\"https://fr.m.wikipedia.org/\">Wikip\xc3\xa9""dia en fran\xc3\xa7""ais</a></li>"
        "<li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo (recherche, version l\xc3\xa9g\xc3\xa8re)</a></li>"
        "<li><a href=\"https://text.npr.org/\">NPR (actualit\xc3\xa9s en anglais, texte seul)</a></li>"
        "<li><a href=\"https://lite.cnn.com/\">CNN Lite (actualit\xc3\xa9s en anglais)</a></li>"
        "<li><a href=\"http://example.com/\">example.com</a></li></ul>"
        "<h2>S\xc3\xa9""curit\xc3\xa9</h2><p>Les pages HTTPS sont chiffr\xc3\xa9""es (TLS 1.3), mais FarfaOS ne v\xc3\xa9rifie pas le certificat "
        "des sites : n'y tapez jamais de mot de passe ni de num\xc3\xa9ro de carte.</p>"
        "<p>Raccourcis : Alt+Gauche (page pr\xc3\xa9""c\xc3\xa9""dente), F5 (recharger), Ctrl+L (adresse), Ctrl+F (chercher dans la page, F3 : suivant), "
        "Ctrl+D (ajouter aux favoris), Tab (champ suivant d'un formulaire).</p>";
    free_page();
    strcpy(W.url, "farfaos:accueil");
    parse((const u8 *)html, strlen(html), 1);
    W.tls = 0;
    strcpy(W.status, net_ready() ? "Connect\xc3\xa9" : "Pas de connexion r\xc3\xa9seau : branchez un c\xc3\xa2""ble ou un t\xc3\xa9l\xc3\xa9phone (partage USB)");
}

/* encodage d'un texte (code interne) pour une adresse : UTF-8 en %XX, espace en + */
static int url_enc(const char *s, char *o, int n, int max) {
    for (const u8 *p = (const u8 *)s; *p && n < max - 10; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '~') o[n++] = *p;
        else if (*p == ' ') o[n++] = '+';
        else {
            u32 c = *p == 0x80 ? 0x20AC : *p; u8 b[3]; int bl = 0;
            if (c < 0x80) b[bl++] = c; else if (c < 0x800) { b[bl++] = 0xC0 | (c >> 6); b[bl++] = 0x80 | (c & 0x3F); }
            else { b[bl++] = 0xE0 | (c >> 12); b[bl++] = 0x80 | ((c >> 6) & 0x3F); b[bl++] = 0x80 | (c & 0x3F); }
            for (int k = 0; k < bl; k++) { sprintf(o + n, "%%%02X", b[k]); n += 3; }
        }
    }
    o[n] = 0;
    return n;
}

static void dl_save_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (ok && W.dl) {
        int e = fs_write(dir, name, W.dl, W.dl_len);
        if (e < 0) msgbox(W.win, "T\xc3\xa9l\xc3\xa9""chargement", fs_errmsg(fs_err), MB_OK, NULL, NULL);
        else show_toast("T\xc3\xa9l\xc3\xa9""chargement termin\xc3\xa9");
    }
    kfree(W.dl); W.dl = NULL; W.dl_len = 0;
}

static void go2(const char *u, const char *post, int add_hist) {
    char url[512];
    while (*u == ' ') u++;
    if (!strcmp(u, "farfaos:accueil") || !u[0]) { strcpy(url, "farfaos:accueil"); }
    else if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8)) {
        int dot = 0, sp = 0;
        for (const char *p = u; *p; p++) { if (*p == '.') dot = 1; if (*p == ' ') sp = 1; }
        if (dot && !sp) { strcpy(url, "https://"); strlcat(url, u, sizeof url); }
        else { strcpy(url, "https://lite.duckduckgo.com/lite/?q="); url_enc(u, url, strlen(url), 500); }   /* recherche */
    } else strlcpy(url, u, sizeof url);
    if (add_hist) {
        for (int i = W.hpos + 1; i < W.hn; i++) { kfree(W.hist[i]); W.hist[i] = NULL; }
        W.hn = W.hpos + 1;
        if (W.hn == HIST) { kfree(W.hist[0]); memmove(W.hist, W.hist + 1, (HIST - 1) * sizeof(char *)); W.hn--; W.hpos--; }
        W.hist[W.hn] = sdup(url);
        if (W.hist[W.hn]) W.hpos = W.hn++;
    }
    W.scroll = 0; W.hover_link = -1; W.addr_focus = 0;
    if (!strcmp(url, "farfaos:accueil")) { home_page(); strlcpy(W.pstatus, W.status, sizeof W.pstatus); ledit_set(&W.addr, ""); set_title(); win_invalidate(W.win); return; }
    strlcpy(W.url, url, sizeof W.url);
    ledit_set(&W.addr, url);
    W.loading = 1;
    sprintf(W.status, "Connexion \xc3\xa0 %.80s...", url);
    win_invalidate(W.win); wm_flush();
    static struct http_result r;
    int res = http_request(url, post, &r, DL_MAX, progress);
    W.loading = 0;
    W.tls = !strncmp(r.url, "https://", 8);
    if (res < 0) {
        show_message("Impossible d'afficher la page", r.err);
        strcpy(W.status, r.err);
    } else {
        strlcpy(W.url, r.url, sizeof W.url);
        ledit_set(&W.addr, r.url);
        if (W.hpos >= 0 && W.hpos < W.hn && W.hist[W.hpos] && strcmp(W.hist[W.hpos], r.url)) {   /* redirigé */
            char *nh = sdup(r.url);
            if (nh) { kfree(W.hist[W.hpos]); W.hist[W.hpos] = nh; }
        }
        char t[64]; strlcpy(t, r.type, sizeof t);
        for (char *p = t; *p; p++) *p = to_lower(*p);
        int html = !t[0] || strstr(t, "html") || strstr(t, "xml");
        int text = html || strstr(t, "text/") || strstr(t, "json");
        int image = !strncmp(t, "image/", 6) && !strstr(t, "svg") && ext_ok;
        free_page();
        if (image) {                                                /* image seule : affichée dans la page */
            struct wimg *im = &W.img[0];
            memset(im, 0, sizeof *im);
            im->src = sdup(r.url);
            img_decode(im, r.body, r.len);
            W.nimg = 1; W.img_next = 1;
            memset(&P, 0, sizeof P); P.link = -1; P.form = -1; P.sel = -1; P.btn = -1;
            emit_obj(R_IMG, 0);
            const char *nm = r.url; for (const char *p = r.url; *p; p++) if (*p == '/' && p[1]) nm = p + 1;
            strlcpy(W.title, nm, sizeof W.title);
        } else if (!text || r.len > PAGE_MAX) {                     /* fichier : proposé à l'enregistrement */
            const char *nm = r.url; for (const char *p = r.url; *p; p++) if (*p == '/' && p[1]) nm = p + 1;
            int k = 0; for (const char *p = nm; *p && *p != '?' && *p != '#' && k < 60; p++) if (*p != '/' && *p != ':' && *p != '\\') W.dl_name[k++] = *p;
            W.dl_name[k] = 0;
            if (!k) strcpy(W.dl_name, "telechargement");
            kfree(W.dl); W.dl = r.body; W.dl_len = r.len; r.body = NULL;
            int d = user_dir(UD_DL);                               /* enregistré directement dans Téléchargements */
            char un[80]; strlcpy(un, W.dl_name, sizeof un);
            const char *dot = NULL; for (const char *p = W.dl_name; *p; p++) if (*p == '.') dot = p;
            for (int i = 2; fs_find(d, un) >= 0 && i < 100; i++) {
                int bl = dot ? dot - W.dl_name : (int)strlen(W.dl_name);
                sprintf(un, "%.*s (%d)%s", MIN(bl, 60), W.dl_name, i, dot ? dot : "");
            }
            u32 kb = (W.dl_len + 1023) / 1024;
            dl_save_cb(1, d, un, NULL);
            char m[240]; sprintf(m, "Ce fichier (%s, %u Ko) ne peut pas \xc3\xaatre affich\xc3\xa9 : il a \xc3\xa9t\xc3\xa9 enregistr\xc3\xa9 dans T\xc3\xa9l\xc3\xa9""chargements sous le nom \xc2\xab %.60s \xc2\xbb.", r.type[0] ? r.type : "type inconnu", kb, un);
            show_message("T\xc3\xa9l\xc3\xa9""chargement", m);
        } else {
            parse(r.body, r.len, html);
            if (strstr(t, "iso-8859") || strstr(t, "windows-125")) { free_page(); memset(&P, 0, sizeof P); parse(r.body, r.len, html); }
        }
        if (r.status >= 400) sprintf(W.status, "Erreur %d du serveur", r.status);
        else if (r.len < 1024) sprintf(W.status, "%s%u octets", W.tls ? "Chiffr\xc3\xa9 (certificat non v\xc3\xa9rifi\xc3\xa9) \xe2\x80\x94 " : "Non chiffr\xc3\xa9 \xe2\x80\x94 ", r.len);
        else sprintf(W.status, "%s%u Ko", W.tls ? "Chiffr\xc3\xa9 (certificat non v\xc3\xa9rifi\xc3\xa9) \xe2\x80\x94 " : "Non chiffr\xc3\xa9 \xe2\x80\x94 ", r.len / 1024);
    }
    kfree(r.body); r.body = NULL;
    strlcpy(W.pstatus, W.status, sizeof W.pstatus);
    const char *hash = url; while (*hash && *hash != '#') hash++;
    if (*hash && hash[1] && W.nanch) {                              /* adresse avec #ancre */
        int lw = CW(W.win) - 16; layout(lw);
        int ay = anchor_y(hash + 1);
        if (ay > 0) W.scroll = MAX(0, MIN(ay - 8, W.doc_h - (CH(W.win) - TOOL_H - STAT_H - MBAR_H)));
    }
    set_title();
    win_invalidate(W.win);
}
static void go(const char *u, int add_hist) { go2(u, NULL, add_hist); }
static void back(int d) {
    int np = W.hpos + d;
    if (np < 0 || np >= W.hn || !W.hist[np]) return;
    W.hpos = np;
    char u[512]; strlcpy(u, W.hist[np], sizeof u);
    go(u, 0);
}

/* ---------- formulaires ---------- */
static void submit(int form, int button) {
    if (form < 0 || form >= W.nform) return;
    static char q[4096]; int n = 0;
    q[0] = 0;
    for (int i = 0; i < W.nfld && n < (int)sizeof q - 300; i++) {
        struct wfld *f = &W.fld[i];
        if (f->form != form || !f->name || !f->name[0]) continue;
        const char *v;
        if (f->type == F_SUBMIT) { if (i != button) continue; v = f->value ? f->value : ""; }
        else if (f->type == F_CHECK || f->type == F_RADIO) { if (!f->checked) continue; v = f->value && f->value[0] ? f->value : "on"; }
        else if (f->ed) v = f->ed->buf;
        else v = f->value ? f->value : "";
        if (n) q[n++] = '&';
        n = url_enc(f->name, q, n, sizeof q);
        q[n++] = '=';
        n = url_enc(v, q, n, sizeof q);
    }
    q[n] = 0;
    char url[512]; strlcpy(url, W.form[form].action, sizeof url);
    if (W.form[form].post) { go2(url, q, 1); return; }
    int l = 0; while (url[l] && url[l] != '?' && url[l] != '#') l++;
    url[l] = 0;
    strlcat(url, "?", sizeof url); strlcat(url, q, sizeof url);
    go(url, 1);
}
static void field_focus(int k) {
    W.ffocus = k;
    if (k >= 0) { W.addr_focus = 0; struct ledit *e = W.fld[k].ed; e->sel = e->len; e->caret = e->len; }
}
static int next_text_field(int from) {
    for (int i = from + 1; i < W.nfld; i++) if (W.fld[i].ed) return i;
    for (int i = 0; i <= from && i < W.nfld; i++) if (W.fld[i].ed) return i;
    return -1;
}
static int form_submit_button(int form) {                           /* premier bouton d'envoi du formulaire */
    for (int i = 0; i < W.nfld; i++) if (W.fld[i].form == form && W.fld[i].type == F_SUBMIT) return i;
    return -1;
}

/* ---------- recherche dans la page ---------- */
static u8 lc(u8 c) { return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? c + 32 : c; }
static int find_at(u32 p) {
    for (int k = 0; k < W.flen; k++) if (p + k >= W.tlen || lc(W.txt[p + k]) != lc(W.find[k])) return 0;
    return 1;
}
static void find_next(int from_start) {
    W.flen = strlen(W.find);
    if (!W.flen) return;
    W.fcount = 0;
    for (u32 p = 0; p + W.flen <= W.tlen; p++) if (find_at(p)) W.fcount++;
    u32 start = from_start ? 0 : W.fpos + 1;
    int found = -1;
    for (u32 p = start; p + W.flen <= W.tlen; p++) if (find_at(p)) { found = p; break; }
    if (found < 0) for (u32 p = 0; p < start && p + W.flen <= W.tlen; p++) if (find_at(p)) { found = p; break; }
    if (found < 0) { W.flen = 0; sprintf(W.status, "Aucun r\xc3\xa9sultat"); win_invalidate(W.win); return; }
    W.fpos = found;
    W.fidx = 0; for (u32 p = 0; p <= (u32)found; p++) if (find_at(p)) W.fidx++;
    if (W.layout_w) for (int i = 0; i < W.nbox; i++) {
        struct box *b = &W.boxes[i];
        if (b->style >= B_ALT || !b->len) continue;
        if ((u32)found >= b->off && (u32)found < b->off + b->len) {
            int vh = CH(W.win) - TOOL_H - STAT_H - MBAR_H;
            if (b->y < W.scroll || b->y + 30 > W.scroll + vh) W.scroll = MAX(0, MIN(b->y - vh / 3, W.doc_h - vh));
            break;
        }
    }
    sprintf(W.status, "R\xc3\xa9sultat %d sur %d", W.fidx, W.fcount);
    win_invalidate(W.win);
}
static void find_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !W.win) return;
    strlcpy(W.find, text, sizeof W.find);
    find_next(1);
}

/* ---------- dessin ---------- */
static int view_h(struct window *w) { return CH(w) - TOOL_H - STAT_H; }
static void blit_img(struct wimg *im, int x, int y, int w, int h) { /* mise à l'échelle au plus proche */
    if (w == im->w && h == im->h) { gfx_blit(im->px, im->w, im->h, x, y, 255); return; }
    struct rect c = gfx_get_clip(), r = { x, y, w, h };
    if (!rect_intersect(&r, c)) return;
    for (int j = r.y; j < r.y + r.h; j++) {
        const u32 *s = im->px + ((j - y) * im->h / h) * im->w;
        u32 *d = bb + j * scr_w;
        for (int i = r.x; i < r.x + r.w; i++) {
            u32 p = s[(i - x) * im->w / w], a = p >> 24;
            if (a) d[i] = a >= 255 ? (p & 0xFFFFFF) : blend(d[i], p, a);
        }
    }
}
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W_ = CW(w), H = CH(w);
    if (W.layout_w != W_ - 16) layout(W_ - 16);
    color page = T.dark ? HEX(0x202020) : HEX(0xFFFFFF);
    gfx_round_ex(x, y, W_, H, w->max ? 0 : 8, page, 12);
    /* barre d'outils */
    gfx_fill(x, y, W_, TOOL_H, T.win);
    for (int i = 0; i < 4; i++) {
        int bx = x + 8 + i * 40, en = i == 0 ? W.hpos > 0 : i == 1 ? W.hpos + 1 < W.hn : 1;
        if (W.hbtn == i && en) gfx_round(bx, y + 8, 34, 32, 4, T.hover);
        if (i < 2) ui_glyph_chevron(bx + 17, y + 24, i == 0 ? 2 : 0, en ? T.text : T.text3);
        else if (i == 2) { gfx_ring(bx + 17, y + 24, 7, 1, T.text); gfx_fill(bx + 20, y + 15, 6, 5, W.hbtn == 2 ? T.hover : T.win); gfx_line(bx + 22, y + 15, bx + 24, y + 19, 1.2f, T.text); gfx_line(bx + 24, y + 19, bx + 20, y + 20, 1.2f, T.text); }
        else {                                                      /* étoile : favori */
            int fav = fav_find(W.url) >= 0;
            static const float sx[10] = { 0, 2.4f, 7.6f, 3.8f, 4.7f, 0, -4.7f, -3.8f, -7.6f, -2.4f }, sy[10] = { -8, -2.6f, -2.5f, 1.4f, 6.5f, 3.6f, 6.5f, 1.4f, -2.5f, -2.6f };
            for (int k = 0; k < 10; k++) gfx_line(bx + 17 + sx[k], y + 25 + sy[k], bx + 17 + sx[(k + 1) % 10], y + 25 + sy[(k + 1) % 10], 1.3f, fav ? T.accent : T.text);
            if (fav) for (int r = 1; r < 4; r++) gfx_circle(bx + 17, y + 25, r, T.accent);
        }
    }
    int fx = x + 172, fw = W_ - 172 - 12;
    ui_ledit(fx, y + 8, fw, 32, &W.addr, W.addr_focus);
    if (!W.addr_focus && !W.addr.len) gfx_text(&font_ui, fx + 10, y + 16, T.text3, "Rechercher ou saisir une adresse");
    gfx_fill(x, y + TOOL_H - 1, W_, 1, T.sep);
    /* page */
    int vy = y + TOOL_H, vh = view_h(w);
    struct rect old = gfx_get_clip(), c = { x, vy, W_, vh };
    rect_intersect(&c, old);
    gfx_clip_rect(c);
    color tc = T.dark ? HEX(0xE6E6E6) : HEX(0x1B1B1B), lc_ = T.accent;
    for (int i = 0; i < W.nbox; i++) {
        struct box *b = &W.boxes[i];
        int by = vy + b->y - W.scroll;
        if (by > vy + vh) break;
        if (by + b->h + 40 < vy) continue;
        int bx = x + b->x;
        if (b->style == B_HR) { gfx_fill(bx, by, b->w, 1, T.sep); continue; }
        if (b->style == B_IMG) {
            struct wimg *im = &W.img[b->off];
            if (im->state == 1) blit_img(im, bx, by, b->w, b->h);
            else gfx_fill(bx, by, b->w, b->h, T.dark ? HEX(0x2C2C2C) : HEX(0xF0F2F5));
            if (b->link >= 0 && b->link == W.hover_link) gfx_round_border(bx - 2, by - 2, b->w + 4, b->h + 4, 3, T.accent);
            continue;
        }
        if (b->style == B_ALT) {
            struct wimg *im = &W.img[b->off];
            gfx_round_border(bx, by, b->w, b->h, 3, T.sep);
            gfx_text_l1(&font_ui, bx + 6, by + 3, b->link >= 0 ? lc_ : T.text3, W.txt + im->alt, im->alen);
            continue;
        }
        if (b->style == B_FLD) {
            struct wfld *f = &W.fld[b->off];
            int hov = W.fhover == (int)b->off;
            if (f->ed) ui_ledit(bx, by, b->w, b->h, f->ed, W.ffocus == (int)b->off);
            else if (f->type == F_SUBMIT) ui_button(bx, by, b->w, b->h, f->label ? f->label : "", hov ? UI_HOVER : 0);
            else if (f->type == F_CHECK) ui_check(bx + 1, by + 1, f->checked, hov);
            else if (f->type == F_RADIO) {
                gfx_circle(bx + 11, by + 11, 9, f->checked ? T.accent : T.ctl_border);
                gfx_circle(bx + 11, by + 11, 8, f->checked ? T.accent : (hov ? T.ctl_hover : T.field));
                if (f->checked) gfx_circle(bx + 11, by + 11, 4, T.on_accent);
            }
            continue;
        }
        const struct font *F = fnt(b->font);
        if (W.flen && W.fpos < b->off + b->len && W.fpos + W.flen > b->off) {   /* résultat de la recherche */
            u32 s0 = MAX(W.fpos, b->off), s1 = MIN(W.fpos + W.flen, b->off + b->len);
            int hx = text_w_l1(F, W.txt + b->off, s0 - b->off), hw = text_w_l1(F, W.txt + s0, s1 - s0);
            gfx_fill(bx + hx, by - 1, hw, F->height + 2, HEX(0xFFD54F));
        }
        color col = b->link >= 0 ? lc_ : (b->style & S_GREY) ? T.text3 : tc;
        if (W.flen && W.fpos < b->off + b->len && W.fpos + W.flen > b->off && b->link < 0) col = HEX(0x1B1B1B);
        gfx_text_l1(F, bx, by, col, W.txt + b->off, b->len);
        if (b->link >= 0 && (b->link == W.hover_link)) gfx_fill(bx, by + F->height - 2, b->w, 1, col);
    }
    /* barre de défilement */
    if (W.doc_h > vh) ui_scrollbar(x + W_ - 12, vy + 2, vh - 4, W.doc_h, vh, W.scroll);
    gfx_clip_rect(old);
    /* barre d'état */
    int sy = y + H - STAT_H;
    gfx_fill(x, sy, W_, 1, T.sep);
    gfx_fill(x, sy + 1, W_, STAT_H - 1, T.win);
    const char *st = W.status;
    char lk[200];
    if (W.hover_link >= 0 && W.hover_link < W.nlinks) { strlcpy(lk, W.links[W.hover_link], sizeof lk); st = lk; }
    gfx_text_ul(&font_sm, x + 10, sy + 6, T.text2, st, W_ - 20);
}

/* ---------- souris et clavier ---------- */
static struct box *box_at(struct window *w, int mx, int my) {
    int vy = TOOL_H;
    if (my < vy || my >= vy + view_h(w)) return NULL;
    for (int i = 0; i < W.nbox; i++) {
        struct box *b = &W.boxes[i];
        if (b->style == B_HR) continue;
        int by = vy + b->y - W.scroll;
        if (by > my) break;
        if (mx >= b->x && mx < b->x + b->w && my >= by && my < by + b->h) return b;
    }
    return NULL;
}
static int link_at(struct window *w, int mx, int my) { struct box *b = box_at(w, mx, my); return b && b->style != B_FLD ? b->link : -1; }
static int field_at(struct window *w, int mx, int my) { struct box *b = box_at(w, mx, my); return b && b->style == B_FLD ? (int)b->off : -1; }
static void scroll_by(struct window *w, int d) {
    int mx = MAX(0, W.doc_h - view_h(w));
    W.scroll = CLAMP(W.scroll + d, 0, mx);
}
static void fav_toggle(void) {
    if (!strncmp(W.url, "farfaos:", 8)) return;
    if (!fav_loaded) fav_load();
    int i = fav_find(W.url);
    if (i >= 0) {
        memmove(fav_url[i], fav_url[i + 1], (nfav - i - 1) * sizeof fav_url[0]);
        memmove(fav_title[i], fav_title[i + 1], (nfav - i - 1) * sizeof fav_title[0]);
        nfav--; fav_save(); show_toast("Page retir\xc3\xa9""e des favoris");
    } else {
        if (nfav == NFAV) { msgbox(W.win, "Favoris", "Il y a d\xc3\xa9j\xc3\xa0 16 favoris : retirez-en un d'abord.", MB_OK, NULL, NULL); return; }
        strlcpy(fav_url[nfav], W.url, sizeof fav_url[0]);
        char t[96]; strlcpy(t, W.title[0] ? W.title : W.url, sizeof t);
        for (char *p = t; *p; p++) if (*p == '|' || *p == '\n') *p = ' ';
        strlcpy(fav_title[nfav], t, sizeof fav_title[0]);
        nfav++; fav_save(); show_toast("Page ajout\xc3\xa9""e aux favoris");
    }
    win_invalidate(W.win);
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    if (W.loading) return 0;
    int hb = -1;
    if (my >= 8 && my < 40) for (int i = 0; i < 4; i++) if (mx >= 8 + i * 40 && mx < 42 + i * 40) hb = i;
    if (ev == EV_WHEEL) { scroll_by(w, arg * 60); return 1; }
    if (ev == EV_DOWN) {
        W.press = hb;
        if (my >= 8 && my < 40 && mx >= 172) { if (!W.addr_focus) { W.addr_focus = 1; W.ffocus = -1; W.addr.sel = W.addr.len; W.addr.caret = W.addr.len; } return 1; }
        W.addr_focus = 0;
        int f = field_at(w, mx, my);
        if (f >= 0) {
            struct wfld *F = &W.fld[f];
            if (F->ed) { if (W.ffocus != f) field_focus(f); }
            else if (F->type == F_CHECK) F->checked = !F->checked;
            else if (F->type == F_RADIO) {
                for (int i = 0; i < W.nfld; i++) if (W.fld[i].type == F_RADIO && W.fld[i].form == F->form && W.fld[i].name && F->name && !strcmp(W.fld[i].name, F->name)) W.fld[i].checked = 0;
                F->checked = 1;
            }
            return 1;
        }
        W.ffocus = -1;
        return 1;
    }
    if (ev == EV_UP) {
        if (W.press >= 0 && W.press == hb) {
            if (hb == 0) back(-1); else if (hb == 1) back(1);
            else if (hb == 2) { if (W.hpos >= 0 && W.hpos < W.hn) { char u[512]; strlcpy(u, W.url, sizeof u); go(u, 0); } }
            else fav_toggle();
            W.press = -1; return 1;
        }
        W.press = -1;
        int f = field_at(w, mx, my);
        if (f >= 0 && W.fld[f].type == F_SUBMIT) { submit(W.fld[f].form, f); return 1; }
        int l = link_at(w, mx, my);
        if (l >= 0 && l < W.nlinks) {
            char u[512]; strlcpy(u, W.links[l], sizeof u);
            /* même page avec ancre : pas de rechargement */
            int sl = 0; while (W.url[sl] && W.url[sl] != '#') sl++;
            if (!strncmp(u, W.url, sl) && u[sl] == '#') {
                if (W.layout_w != CW(w) - 16) layout(CW(w) - 16);
                int ay = anchor_y(u + sl + 1);
                W.scroll = ay < 0 ? 0 : CLAMP(ay - 8, 0, MAX(0, W.doc_h - view_h(w)));
                return 1;
            }
            go(u, 1);
        }
        return 1;
    }
    int l = ev == EV_LEAVE ? -1 : link_at(w, mx, my), fh = ev == EV_LEAVE ? -1 : field_at(w, mx, my);
    if (l != W.hover_link || hb != W.hbtn || fh != W.fhover) { W.hover_link = l; W.hbtn = hb; W.fhover = fh; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (W.loading) return;
    if (CTRL_ONLY(k) && k->ch == 'l') { W.addr_focus = 1; W.ffocus = -1; W.addr.sel = W.addr.len; W.addr.caret = W.addr.len; win_invalidate(w); return; }
    if (CTRL_ONLY(k) && k->ch == 'f') { inputbox(w, "Rechercher dans la page", "Texte \xc3\xa0 rechercher :", W.find, find_cb, NULL); return; }
    if (CTRL_ONLY(k) && k->ch == 'd') { fav_toggle(); return; }
    if (k->code == K_F3) { if (W.find[0]) find_next(0); else inputbox(w, "Rechercher dans la page", "Texte \xc3\xa0 rechercher :", "", find_cb, NULL); return; }
    if (k->code == K_F5) { char u[512]; strlcpy(u, W.url, sizeof u); go(u, 0); return; }
    if ((k->mods & MOD_ALT) && k->code == K_LEFT) { back(-1); return; }
    if ((k->mods & MOD_ALT) && k->code == K_RIGHT) { back(1); return; }
    if (W.addr_focus) {
        if (k->code == K_ENTER) { W.addr_focus = 0; char u[130]; strlcpy(u, W.addr.buf, sizeof u); go(u, 1); return; }
        if (k->code == K_ESC) { W.addr_focus = 0; ledit_set(&W.addr, strcmp(W.url, "farfaos:accueil") ? W.url : ""); win_invalidate(w); return; }
        if (ledit_key(&W.addr, k)) win_invalidate(w);
        return;
    }
    if (W.ffocus >= 0 && W.ffocus < W.nfld && W.fld[W.ffocus].ed) {    /* champ de formulaire */
        struct wfld *f = &W.fld[W.ffocus];
        if (k->code == K_ENTER) { int fm = f->form; submit(fm, form_submit_button(fm)); return; }
        if (k->code == K_ESC) { W.ffocus = -1; win_invalidate(w); return; }
        if (k->code == K_TAB) { field_focus(next_text_field(W.ffocus)); win_invalidate(w); return; }
        if (ledit_key(f->ed, k)) win_invalidate(w);
        return;
    }
    if (k->code == K_ESC && W.flen) { W.flen = 0; win_invalidate(w); return; }
    if (k->code == K_TAB) { int n = next_text_field(-1); if (n >= 0) { field_focus(n); win_invalidate(w); } return; }
    int vh = view_h(w);
    switch (k->code) {
    case K_UP: scroll_by(w, -40); break;
    case K_DOWN: scroll_by(w, 40); break;
    case K_PGUP: scroll_by(w, -(vh - 40)); break;
    case K_PGDN: scroll_by(w, vh - 40); break;
    case K_HOME: W.scroll = 0; break;
    case K_END: scroll_by(w, W.doc_h); break;
    case K_BACK: back(-1); return;
    default: if (k->ch == ' ') { scroll_by(w, vh - 40); break; } return;
    }
    win_invalidate(w);
}
static void poll(struct window *w) {                                /* images : une à la fois, entre deux actions */
    if (W.loading || W.img_busy || !W.nimg || w->min || !show_images) return;
    if (W.img_next >= W.nimg) return;
    if (!img_load_one()) return;
    W.layout_w = 0;
    if (W.img_next >= W.nimg) {                                     /* fini : état de la page */
        strlcpy(W.status, W.pstatus, sizeof W.status);
        int ok = 0; for (int i = 0; i < W.nimg; i++) if (W.img[i].state == 1) ok++;
        if (ok) { char s[40]; sprintf(s, " \xe2\x80\x94 %d image%s", ok, ok > 1 ? "s" : ""); strlcat(W.status, s, sizeof W.status); }
    }
    win_invalidate(w);
}
static int close(struct window *w) {
    (void)w;
    if (W.loading || W.img_busy) return 0;
    free_page();
    for (int i = 0; i < W.hn; i++) { kfree(W.hist[i]); W.hist[i] = NULL; }
    kfree(W.txt); kfree(W.runs); kfree(W.boxes); kfree(W.dl);
    W.txt = NULL; W.runs = NULL; W.boxes = NULL; W.dl = NULL;
    W.win = NULL;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, NULL, poll };

/* ---------- menus ---------- */
enum { WM_ADDR = 1, WM_CLOSE, WM_COPYURL, WM_COPYPAGE, WM_RELOAD, WM_TOP, WM_BACK, WM_FWD, WM_HOME, WM_ABOUT,
       WM_FIND, WM_FINDNEXT, WM_FAV, WM_NOIMG, WM_COOKIES, WM_SAVEPAGE, WM_FAVBASE = 100 };
static struct menu_item wb_file[] = { { "Ouvrir une adresse...\tCtrl+L", WM_ADDR, 0 }, { "Enregistrer le texte de la page...", WM_SAVEPAGE, 0 },
    { "", 0, MI_SEP }, { "Fermer\tAlt+F4", WM_CLOSE, 0 } };
static struct menu_item wb_edit[] = { { "Copier l'adresse", WM_COPYURL, 0 }, { "Copier le texte de la page", WM_COPYPAGE, 0 }, { "", 0, MI_SEP },
    { "Rechercher dans la page...\tCtrl+F", WM_FIND, 0 }, { "Suivant\tF3", WM_FINDNEXT, 0 } };
static struct menu_item wb_view[] = { { "Actualiser\tF5", WM_RELOAD, 0 }, { "Haut de la page\tD\xc3\xa9""but", WM_TOP, 0 }, { "", 0, MI_SEP },
    { "Afficher les images", WM_NOIMG, 0 } };
static struct menu_item wb_go[] = { { "Pr\xc3\xa9""c\xc3\xa9""dente\tAlt+Gauche", WM_BACK, 0 }, { "Suivante\tAlt+Droite", WM_FWD, 0 }, { "", 0, MI_SEP },
    { "Page d'accueil", WM_HOME, 0 }, { "", 0, MI_SEP }, { "Effacer les cookies", WM_COOKIES, 0 } };
static struct menu_item wb_fav[3 + NFAV];
static char fav_labels[NFAV][100];
static struct menu_item wb_help[] = { { "\xc3\x80 propos du Navigateur", WM_ABOUT, 0 } };
static struct mbar_menu wb_bar[] = { { "Fichier", wb_file, 4 }, { "\xc3\x89""dition", wb_edit, 5 }, { "Affichage", wb_view, 4 },
    { "Navigation", wb_go, 6 }, { "Favoris", wb_fav, 1 }, { "Aide", wb_help, 1 } };
static struct menubar wb_mb;
static void wb_prepare(void *ctx) {
    (void)ctx;
    if (!fav_loaded) fav_load();
    int infav = fav_find(W.url) >= 0;
    wb_fav[0] = (struct menu_item){ infav ? "Retirer des favoris\tCtrl+D" : "Ajouter aux favoris\tCtrl+D", WM_FAV, strncmp(W.url, "farfaos:", 8) ? 0 : MI_OFF };
    int n = 1;
    if (nfav) wb_fav[n++] = (struct menu_item){ "", 0, MI_SEP };
    for (int i = 0; i < nfav; i++) {
        char t[60]; strlcpy(t, fav_title[i][0] ? fav_title[i] : fav_url[i], 50);
        if ((int)strlen(fav_title[i][0] ? fav_title[i] : fav_url[i]) > 49) strlcat(t, "...", sizeof t);
        l1_utf8(t, -1, fav_labels[i], sizeof fav_labels[i]);
        wb_fav[n++] = (struct menu_item){ fav_labels[i], WM_FAVBASE + i, 0 };
    }
    wb_bar[4].n = n;
    for (int i = 0; i < 6; i++) if (i != 4) for (int k = 0; k < wb_bar[i].n; k++) if (!(wb_bar[i].items[k].flags & MI_SEP)) wb_bar[i].items[k].flags = W.loading ? MI_OFF : 0;
    if (W.loading) return;
    wb_go[0].flags = W.hpos > 0 ? 0 : MI_OFF;
    wb_go[1].flags = W.hpos < W.hn - 1 ? 0 : MI_OFF;
    wb_edit[1].flags = wb_file[1].flags = wb_edit[3].flags = W.tlen ? 0 : MI_OFF;
    wb_edit[4].flags = W.find[0] && W.tlen ? 0 : MI_OFF;
    wb_view[3].flags = !ext_ok ? MI_OFF : show_images ? MI_CHECK : 0;
}
static void savepage_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !W.win) return;
    /* texte de la page, en UTF-8, une ligne par bloc */
    u32 cap = W.tlen * 2 + W.nruns + 16;
    char *o = kalloc_try(cap); if (!o) { msgbox(W.win, "Navigateur", fs_errmsg(E_NOMEM), MB_OK, NULL, NULL); return; }
    u32 n = 0;
    for (int i = 0; i < W.nruns && n + 8 < cap; i++) {
        struct run *r = &W.runs[i];
        if (r->kind == R_BR || r->kind == R_PARA) { o[n++] = '\n'; if (r->kind == R_PARA) o[n++] = '\n'; continue; }
        if (r->kind != R_TEXT) continue;
        for (u32 k = 0; k < r->len && n + 4 < cap; k++) {
            u8 c = W.txt[r->off + k];
            if (c < 0x80) o[n++] = c;
            else if (c == 0x80) { o[n++] = 0xE2; o[n++] = 0x82; o[n++] = 0xAC; }
            else { o[n++] = 0xC0 | (c >> 6); o[n++] = 0x80 | (c & 0x3F); }
        }
    }
    int e = fs_write(dir, name, (u8 *)o, n);
    kfree(o);
    if (e < 0) msgbox(W.win, "Navigateur", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    else show_toast("Texte de la page enregistr\xc3\xa9");
}
static void wb_cb(int id, void *ctx) {
    (void)ctx;
    if (!W.win || W.loading) return;
    struct key_event k = { 0 };
    if (id >= WM_FAVBASE && id < WM_FAVBASE + nfav) { char u[256]; strlcpy(u, fav_url[id - WM_FAVBASE], sizeof u); go(u, 1); return; }
    switch (id) {
    case WM_ADDR: k.ch = 'l'; k.mods = MOD_CTRL; key(W.win, &k); return;
    case WM_SAVEPAGE: {
        int d = user_dir(UD_DL);
        char nm[64]; int j = 0;
        for (const char *p = W.title[0] ? W.title : "page"; *p && j < 40; p++) { u8 c = *p; if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c >= 0xC0) nm[j++] = c; }
        while (j && nm[j - 1] == ' ') j--;
        nm[j] = 0; if (!j) strcpy(nm, "page");
        char u8n[96]; strlcpy(u8n, nm, 80); strlcat(u8n, ".txt", sizeof u8n);
        filedlg(W.win, 1, d < 0 ? FS_ROOT : d, u8n, savepage_cb, NULL);
        return;
    }
    case WM_CLOSE: win_close(W.win); return;
    case WM_COPYURL: clip_set(W.url, -1); show_toast("Adresse copi\xc3\xa9""e"); return;
    case WM_COPYPAGE: clip_set(W.txt, W.tlen); show_toast("Texte de la page copi\xc3\xa9"); return;
    case WM_FIND: k.ch = 'f'; k.mods = MOD_CTRL; key(W.win, &k); return;
    case WM_FINDNEXT: find_next(0); return;
    case WM_FAV: fav_toggle(); return;
    case WM_RELOAD: k.code = K_F5; key(W.win, &k); return;
    case WM_TOP: W.scroll = 0; win_invalidate(W.win); return;
    case WM_NOIMG:
        show_images = !show_images;
        if (!show_images) { for (int i = W.img_next; i < W.nimg; i++) if (!W.img[i].state) W.img[i].state = 2; W.layout_w = 0; win_invalidate(W.win); }
        else { char u[512]; strlcpy(u, W.url, sizeof u); go(u, 0); }
        return;
    case WM_COOKIES: cookies_clear(); show_toast("Cookies effac\xc3\xa9s"); return;
    case WM_BACK: back(-1); return;
    case WM_FWD: back(1); return;
    case WM_HOME: go("farfaos:accueil", 1); return;
    case WM_ABOUT: msgbox(W.win, "Navigateur", "Navigateur de " OS_REF " : HTTP et HTTPS, texte, liens, images (JPEG, PNG, GIF) et formulaires simples. "
                          "Pas de JavaScript ni de feuilles de style.\nAttention : les certificats HTTPS ne sont pas v\xc3\xa9rifi\xc3\xa9s.", MB_OK, NULL, NULL); return;
    }
}

void web_open(const char *url) {
    if (W.win) { win_focus(W.win); if (url) go(url, 1); return; }
    W.tcap = 2 * 1024 * 1024;
    W.txt = kalloc_try(W.tcap); W.runs = kalloc_try(MAXRUNS * sizeof(struct run)); W.boxes = kalloc_try(MAXBOX * sizeof(struct box));
    if (!W.txt || !W.runs || !W.boxes) { kfree(W.txt); kfree(W.runs); kfree(W.boxes); W.txt = NULL; W.runs = NULL; W.boxes = NULL; return; }
    W.hn = 0; W.hpos = -1; W.hover_link = -1; W.hbtn = -1; W.press = -1; W.addr.max = 127; W.ffocus = -1; W.fhover = -1;
    W.win = win_create(APP_WEB, "Navigateur", IC_WEB, 960, 680 + MBAR_H, &ops, NULL);
    if (!W.win) return;
    W.win->minw = 520; W.win->minh = 320 + MBAR_H;
    wb_mb = (struct menubar){ wb_bar, 6, wb_cb, wb_prepare, NULL, -1, -1 };
    W.win->mbar = &wb_mb;
    go(url ? url : "farfaos:accueil", 1);
    if (!url) W.addr_focus = 1;
}
u32 web_mem(void) {
    if (!W.win) return 0;
    u32 m = W.tcap + MAXRUNS * sizeof(struct run) + MAXBOX * sizeof(struct box);
    for (int i = 0; i < W.nimg; i++) if (W.img[i].px) m += W.img[i].w * W.img[i].h * 4;
    return m;
}
