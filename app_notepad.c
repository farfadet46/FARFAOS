/* app_notepad.c - Bloc-notes : texte brut ou texte mis en forme (traitement de texte)
 *
 * Attribut de chaque caractère (16 bits) :
 *   bits 0-2 couleur (0 = automatique), bit 3 italique, bit 4 souligné, bit 5 gras,
 *   bits 6-7 taille (0 normale, 1 grande, 2 petite, 3 chasse fixe), bit 8 barré,
 *   bits 9-11 surlignage (0 aucun), bits 12-13 alignement du paragraphe (0 gauche, 1 centre, 2 droite),
 *   bit 14 liste à puces.
 * Les réglages de paragraphe (alignement, puce) sont portés par tous les caractères du paragraphe,
 * retour à la ligne final compris.
 * Fichier : texte brut (UTF-8), ou « MTX3 » + longueur + texte + attributs 16 bits
 * (anciens formats MTX2 et MTX1 relus). Exportation en HTML. */
#include "ui.h"
#include "version.h"

#define NNP 4
#define NP_MAX 200000
#define MAXL 65536
#define TOOL_H 44
#define STAT_H 26
#define MARGIN 18
#define NUNDO 32
#define BULLET_W 24

#define A_COL 0x0007
#define A_I 0x0008
#define A_UL 0x0010
#define A_B 0x0020
#define A_SZ 0x00C0
#define SZ_BIG 0x0040
#define SZ_SMALL 0x0080
#define SZ_MONO 0x00C0
#define A_ST 0x0100
#define A_HL 0x0E00
#define HL_SHIFT 9
#define A_AL 0x3000
#define AL_SHIFT 12
#define A_BUL 0x4000
#define A_PARA (A_AL | A_BUL)
#define A_CHAR (A_COL | A_I | A_UL | A_B | A_SZ | A_ST | A_HL)

struct snap { u8 *t; u16 *a; int len, caret; };
struct np {
    int used;
    struct window *win;
    u8 *txt; u16 *atr;
    int len, caret, anchor, style, top, mod;
    struct snap und[NUNDO], red[NUNDO]; int nund, nred, ukind; u32 ulast;
    int entry, dir;
    char name[FS_NAME];
    u32 *ls; u8 *lh; u16 *lx; u8 *lf;      /* début, hauteur, décalage x, drapeaux (1 premier, 2 puce) de chaque ligne */
    int nlines, lw;
    int hover, mdrag, close_after;
    int legacy, bom;            /* fichier ouvert en 8 bits (Windows-1252) ; marque UTF-8 au début */
    char find[64];
    struct menubar mb;
};
static struct np nps[NNP];
static u8 *clip_t; static u16 *clip_a;
static int clip_len, clip_mine;

static const u32 pal_light[8] = { 0, 0x0067C0, 0xC42B1C, 0x107C10, 0xCA5010, 0x744DA9, 0x8A8A8A, 0xBF0077 };
static const u32 pal_dark[8] = { 0, 0x60CDFF, 0xFF6B5E, 0x6CCB5F, 0xFF9C5B, 0xC6A6F7, 0xA0A0A0, 0xFF7FC6 };
static const u32 hl_light[8] = { 0, 0xFFF176, 0xB9F6CA, 0xB3E5FC, 0xF8BBD0, 0xFFCC80, 0xE0E0E0, 0xE1BEE7 };
static const u32 hl_dark[8] = { 0, 0x8D7A10, 0x1E6B45, 0x15587A, 0x7A2848, 0x8A5410, 0x505050, 0x5E2E70 };
static const char *hl_names[8] = { "Aucun", "Jaune", "Vert", "Bleu", "Rose", "Orange", "Gris", "Violet" };
static color col_of(int a) { int c = a & A_COL; return c ? HEX(T.dark ? pal_dark[c] : pal_light[c]) : T.text; }
static const struct font *font_of(int a) {
    switch (a & A_SZ) {
    case SZ_BIG: return (a & A_B) ? &font_title : &font_big;
    case SZ_SMALL: return &font_sm;
    case SZ_MONO: return &font_mono;
    }
    return (a & A_B) ? &font_uib : &font_ui;
}
static int fake_bold(int a) { return (a & A_B) && ((a & A_SZ) == SZ_SMALL || (a & A_SZ) == SZ_MONO); }
static int cw_of(u8 c, u16 a) {
    const struct font *f = font_of(a);
    if (c == 0x85) return 3 * (f->g['.'].adv - 1);
    int w = f->g[c].adv ? f->g[c].adv : f->g['?'].adv;
    return w + fake_bold(a);
}
static int lh_of(u16 a) { return font_of(a)->height + ((a & A_SZ) == SZ_BIG ? 8 : 5); }

/* caractère penché (italique de synthèse) et gras de synthèse */
static void glyph(const struct font *f, int x, int y, color c, u8 ch, int ital, int bold) {
    if (ch == 0x85) { int w = 0; for (int i = 0; i < 3; i++) { glyph(f, x + w, y, c, '.', ital, bold); w += f->g['.'].adv - 1; } return; }
    if (!ital) { gfx_glyph(f, x, y, c, ch); if (bold) gfx_glyph(f, x + 1, y, c, ch); return; }
    const struct glyph *g = &f->g[ch];
    if (!g->adv && ch != ' ') g = &f->g['?'];
    if (!g->w || !g->h) return;
    struct rect cl = gfx_get_clip();
    int gx = x + g->x, gy = y + f->asc + g->y, base = y + f->asc;
    const u8 *px = f->px + g->off;
    for (int j = 0; j < g->h; j++) {
        int yy = gy + j;
        if (yy < cl.y || yy >= cl.y + cl.h) continue;
        int sh = (base - yy) * 56;                                    /* pente de 0,22 : en 256es de pixel */
        int ip = sh >> 8, fr = sh & 255;
        if (sh < 0) { ip = -((-sh + 255) >> 8); fr = (sh - ip * 256) & 255; }
        u32 *d = bb + yy * scr_w;
        for (int i = 0; i < g->w + 1; i++) {
            int a0 = i < g->w ? px[j * g->w + i] : 0, a1 = i > 0 ? px[j * g->w + i - 1] : 0;
            int a = (a0 * (256 - fr) + a1 * fr) >> 8;              /* mélange de deux pixels voisins */
            if (!a) continue;
            for (int b = 0; b <= bold; b++) {
                int xx = gx + i + ip + b;
                if (xx < cl.x || xx >= cl.x + cl.w) continue;
                d[xx] = a >= 255 ? (c & 0xFFFFFF) : blend(d[xx], c, a);
            }
        }
    }
}

/* ---------- géométrie ---------- */
static int tx0(struct window *w) { return CX(w) + MARGIN; }
static int ty0(struct window *w) { return CY(w) + TOOL_H + 8; }
static int tw(struct window *w) { return CW(w) - 2 * MARGIN - 10; }
static int th(struct window *w) { return CH(w) - TOOL_H - STAT_H - 14; }

/* ---------- paragraphes ---------- */
static int para_start(struct np *p, int pos) { while (pos > 0 && p->txt[pos - 1] != '\n') pos--; return pos; }
static int para_end(struct np *p, int pos) { while (pos < p->len && p->txt[pos] != '\n') pos++; return pos; }   /* index du \n (ou len) */
static int para_attr(struct np *p, int pos) {
    int s = para_start(p, pos);
    return s < p->len ? p->atr[s] & A_PARA : p->style & A_PARA;
}

/* ---------- mise en page ---------- */
static void end_line(struct np *p, int line, int h, int wid, int pa, int first, int width) {
    int ind = (pa & A_BUL) ? BULLET_W : 0, avail = width - ind, al = (pa & A_AL) >> AL_SHIFT;
    p->lh[line] = MIN(h, 255);
    p->lx[line] = ind + (al == 1 ? MAX(0, (avail - wid) / 2) : al == 2 ? MAX(0, avail - wid) : 0);
    p->lf[line] = (first ? 1 : 0) | ((pa & A_BUL) && first ? 2 : 0);
}
static void layout(struct np *p) {
    int width = tw(p->win);
    p->lw = width;
    int line = 0, x = 0, h = lh_of(p->len ? p->atr[0] : p->style), last_sp = -1, x_sp = 0, i = 0, first = 1;
    int pa = para_attr(p, 0), avail = width - ((pa & A_BUL) ? BULLET_W : 0);
    p->ls[0] = 0;
    while (i < p->len) {
        u8 c = p->txt[i]; u16 a = p->atr[i];
        if (c == '\n') {
            h = MAX(h, lh_of(a));
            end_line(p, line, h, x, pa, first, width);
            if (line >= MAXL - 2) break;
            p->ls[++line] = i + 1;
            i++;
            pa = i < p->len ? p->atr[i] & A_PARA : (a & A_PARA);
            avail = width - ((pa & A_BUL) ? BULLET_W : 0);
            x = 0; h = lh_of(i < p->len ? p->atr[i] : a); last_sp = -1; first = 1;
            continue;
        }
        int cw = cw_of(c, a);
        if (x + cw > avail && x > 0) {
            int brk = last_sp > (int)p->ls[line] ? last_sp : i;
            end_line(p, line, h, brk == i ? x : x_sp, pa, first, width);
            if (line >= MAXL - 2) break;
            p->ls[++line] = brk;
            x = 0; h = lh_of(a); last_sp = -1; i = brk; first = 0;
            continue;
        }
        if (c == ' ') { last_sp = i + 1; x_sp = x; }
        x += cw; h = MAX(h, lh_of(a));
        i++;
    }
    end_line(p, line, h, x, pa, first, width);
    p->nlines = line + 1;
    p->ls[p->nlines] = p->len;
}
static int line_of(struct np *p, int pos) {
    int lo = 0, hi = p->nlines - 1;
    while (lo < hi) { int mid = (lo + hi + 1) / 2; if ((int)p->ls[mid] <= pos) lo = mid; else hi = mid - 1; }
    return lo;
}
static int line_end(struct np *p, int l) {
    if (l == p->nlines - 1) return p->len;
    int e = (int)p->ls[l + 1];
    return (e > 0 && p->txt[e - 1] == '\n') ? e - 1 : e;
}
static int x_of(struct np *p, int pos, int l) {
    int x = p->lx[l];
    for (int i = p->ls[l]; i < pos && i < p->len && p->txt[i] != '\n'; i++) x += cw_of(p->txt[i], p->atr[i]);
    return x;
}
static int index_at(struct np *p, int l, int px) {
    int e = line_end(p, l), x = p->lx[l], i = p->ls[l];
    for (; i < e; i++) {
        int cw = cw_of(p->txt[i], p->atr[i]);
        if (x + cw / 2 > px) break;
        x += cw;
    }
    return i;
}
static void scroll_to_caret(struct np *p) {
    int cl = line_of(p, p->caret), h = th(p->win);
    if (cl < p->top) { p->top = cl; return; }
    int sum = 0;
    for (int l = p->top; l <= cl; l++) sum += p->lh[l];
    while (sum > h && p->top < cl) sum -= p->lh[p->top++];
}

/* ---------- annulation (32 niveaux) ---------- */
static void snap_free(struct snap *s) { kfree(s->t); kfree(s->a); s->t = NULL; s->a = NULL; }
static int snap_take(struct np *p, struct snap *s) {
    s->t = kalloc_try(p->len + 1); s->a = kalloc_try(p->len * 2 + 2);
    if (!s->t || !s->a) { snap_free(s); return 0; }
    memcpy(s->t, p->txt, p->len); memcpy(s->a, p->atr, p->len * 2);
    s->len = p->len; s->caret = p->caret;
    return 1;
}
static void snap_put(struct np *p, struct snap *s) {
    memcpy(p->txt, s->t, s->len); memcpy(p->atr, s->a, s->len * 2);
    p->len = s->len; p->caret = MIN(s->caret, p->len); p->anchor = -1; p->mod = 1;
}
static void stack_push(struct snap *st, int *n, struct snap s) {
    if (*n == NUNDO) { snap_free(&st[0]); memmove(st, st + 1, (NUNDO - 1) * sizeof *st); (*n)--; }
    st[(*n)++] = s;
}
static void undo_clear(struct np *p) {
    for (int i = 0; i < p->nund; i++) snap_free(&p->und[i]);
    for (int i = 0; i < p->nred; i++) snap_free(&p->red[i]);
    p->nund = p->nred = 0; p->ukind = 0;
}
/* état avant une modification ; kind : les frappes successives du même genre ne font qu'une étape */
static void snapshot(struct np *p, int kind) {
    if (kind && kind == p->ukind && now_ms - p->ulast < 1500 && p->nund) { p->ulast = now_ms; return; }
    struct snap s;
    if (!snap_take(p, &s)) return;
    stack_push(p->und, &p->nund, s);
    for (int i = 0; i < p->nred; i++) snap_free(&p->red[i]);
    p->nred = 0; p->ukind = kind; p->ulast = now_ms;
}
static void undo(struct np *p, int redo) {
    struct snap *from = redo ? p->red : p->und, *to = redo ? p->und : p->red;
    int *nf = redo ? &p->nred : &p->nund, *nt = redo ? &p->nund : &p->nred;
    if (!*nf) return;
    struct snap cur;
    if (!snap_take(p, &cur)) return;
    struct snap s = from[--(*nf)];
    snap_put(p, &s); snap_free(&s);
    stack_push(to, nt, cur);
    p->ukind = 0;
}

/* ---------- édition ---------- */
static int selrange(struct np *p, int *a, int *b) {
    if (p->anchor < 0 || p->anchor == p->caret) return 0;
    *a = MIN(p->anchor, p->caret); *b = MAX(p->anchor, p->caret);
    return 1;
}
static void remove_range(struct np *p, int a, int n) {
    memmove(p->txt + a, p->txt + a + n, p->len - a - n);
    memmove(p->atr + a, p->atr + a + n, (p->len - a - n) * 2);
    p->len -= n; p->mod = 1;
}
static int gap(struct np *p, int at, int n) {
    if (p->len + n > NP_MAX) return 0;
    memmove(p->txt + at + n, p->txt + at, p->len - at);
    memmove(p->atr + at + n, p->atr + at, (p->len - at) * 2);
    p->len += n; p->mod = 1;
    return 1;
}
static int del_sel(struct np *p) {
    int a, b;
    if (!selrange(p, &a, &b)) { p->anchor = -1; return 0; }
    remove_range(p, a, b - a);
    p->caret = a; p->anchor = -1;
    return 1;
}
static void type_char(struct np *p, u8 c) {
    del_sel(p);
    if (!gap(p, p->caret, 1)) return;
    p->txt[p->caret] = c; p->atr[p->caret] = p->style;
    p->caret++;
}
static void insert_str(struct np *p, const char *s) { while (*s) type_char(p, (u8)*s++); }
static void pick_style(struct np *p) {         /* style du caractère précédent, réglages du paragraphe */
    int s = p->style;
    if (p->caret > 0 && p->txt[p->caret - 1] != '\n') s = p->atr[p->caret - 1];
    else if (p->caret < p->len) s = p->atr[p->caret];
    p->style = (s & A_CHAR) | para_attr(p, p->caret);
}
static void set_attr(struct np *p, int mask, int val) {          /* caractères : sélection, ou prochaine frappe */
    p->style = (p->style & ~mask) | val;
    int a, b;
    if (selrange(p, &a, &b)) {
        snapshot(p, 0);
        for (int i = a; i < b; i++) p->atr[i] = (p->atr[i] & ~mask) | val;
        p->mod = 1;
    }
}
static void set_para(struct np *p, int mask, int val) {          /* paragraphes touchés par la sélection ou le curseur */
    int a, b;
    if (!selrange(p, &a, &b)) a = b = p->caret;
    int s = para_start(p, a), e = para_end(p, b > a ? b - 1 : b);
    snapshot(p, 0);
    for (int i = s; i <= e && i < p->len; i++) p->atr[i] = (p->atr[i] & ~mask) | val;
    p->style = (p->style & ~mask) | val;
    p->mod = 1;
}
static void copy_sel(struct np *p) {
    int a, b;
    if (!selrange(p, &a, &b)) return;
    if (!clip_t) { clip_t = kalloc(NP_MAX); clip_a = kalloc(NP_MAX * 2); }
    memcpy(clip_t, p->txt + a, b - a); memcpy(clip_a, p->atr + a, (b - a) * 2);
    clip_len = b - a;
    clip_set((const char *)p->txt + a, b - a);  /* aussi pour les autres applications */
    clip_mine = clip_seq;
}
static void paste(struct np *p) {
    if (clip_mine != clip_seq) {                /* texte copié ailleurs : sans mise en forme */
        int n; const char *c = clip_get(&n);
        if (!n) return;
        if (!clip_t) { clip_t = kalloc(NP_MAX); clip_a = kalloc(NP_MAX * 2); }
        for (int i = 0; i < n; i++) { clip_t[i] = c[i]; clip_a[i] = p->style; }
        clip_len = n; clip_mine = clip_seq;
    }
    if (!clip_len) return;
    del_sel(p);
    int n = MIN(clip_len, NP_MAX - p->len);
    if (n <= 0 || !gap(p, p->caret, n)) return;
    memcpy(p->txt + p->caret, clip_t, n); memcpy(p->atr + p->caret, clip_a, n * 2);
    p->caret += n;
}
static int word_count(struct np *p) {
    int n = 0, in = 0;
    for (int i = 0; i < p->len; i++) { int w = p->txt[i] > ' '; if (w && !in) n++; in = w; }
    return n;
}

static void update_title(struct np *p) {
    char t[96];
    sprintf(t, "%s%s - Bloc-notes", p->mod ? "\xe2\x80\xa2 " : "", p->name[0] ? p->name : "Sans titre");
    win_set_title(p->win, t);
}
static void changed(struct np *p) { layout(p); scroll_to_caret(p); update_title(p); win_invalidate(p->win); }

/* ---------- rechercher et remplacer ---------- */
static u8 lc(u8 c) { return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? c + 32 : c; }
static int match_at(struct np *p, int i, const char *s, int n) {
    if (i + n > p->len) return 0;
    for (int k = 0; k < n; k++) if (lc(p->txt[i + k]) != lc((u8)s[k])) return 0;
    return 1;
}
static int find_next(struct np *p, int from) {
    int n = strlen(p->find);
    if (!n) return 0;
    for (int k = 0; k < p->len; k++) {
        int i = (from + k) % p->len;
        if (match_at(p, i, p->find, n)) { p->anchor = i; p->caret = i + n; scroll_to_caret(p); win_invalidate(p->win); return 1; }
    }
    show_toast("Texte introuvable");
    return 0;
}
static void find_cb(int ok, const char *text, void *ctx) {
    struct np *p = ctx;
    if (!ok || !p->used || !text[0]) return;
    strlcpy(p->find, text, sizeof p->find);
    find_next(p, p->caret);
}
static char repl_what[64];
static void repl_cb(int ok, const char *text, void *ctx) {
    struct np *p = ctx;
    if (!ok || !p->used) return;
    int n = strlen(repl_what), rn = strlen(text), count = 0;
    if (!n) return;
    snapshot(p, 0);
    for (int i = 0; i + n <= p->len; ) {
        if (match_at(p, i, repl_what, n)) {
            if (p->len - n + rn > NP_MAX) break;
            u16 a = p->atr[i];
            remove_range(p, i, n);
            if (rn && !gap(p, i, rn)) break;
            for (int k = 0; k < rn; k++) { p->txt[i + k] = text[k]; p->atr[i + k] = a; }
            if (p->caret > i) p->caret = MAX(i, p->caret - n + rn);
            i += rn; count++;
        } else i++;
    }
    p->anchor = -1; p->caret = MIN(p->caret, p->len);
    strlcpy(p->find, repl_what, sizeof p->find);
    char m[64]; sprintf(m, count ? "%d remplacement%s" : "Texte introuvable", count, count > 1 ? "s" : "");
    show_toast(m);
    changed(p);
}
static void replwhat_cb(int ok, const char *text, void *ctx) {
    struct np *p = ctx;
    if (!ok || !p->used || !text[0]) return;
    strlcpy(repl_what, text, sizeof repl_what);
    inputbox(p->win, "Remplacer", "Remplacer toutes les occurrences par :", "", repl_cb, p);
}

/* ---------- fichiers ---------- */
static void load(struct np *p, int e) {
    int n;
    u8 *buf = fs_load(e, 8u * 1024 * 1024, &n);    /* tampon temporaire, rendu à la fin */
    if (!buf) {
        msgbox(p->win, "Bloc-notes", fs_err == E_BIG ? "Ce fichier est trop grand pour le Bloc-notes (8 Mo au plus)." : fs_errmsg(fs_err), MB_OK, NULL, NULL);
        return;
    }
    p->len = 0; p->legacy = 0; p->bom = 0;
    if (n >= 8 && !memcmp(buf, "MTX3", 4) && *(u32 *)(buf + 4) <= NP_MAX && 8 + 3 * *(u32 *)(buf + 4) <= (u32)n) {
        u32 l = *(u32 *)(buf + 4);
        memcpy(p->txt, buf + 8, l); memcpy(p->atr, buf + 8 + l, l * 2); p->len = l;
    } else if (n >= 8 && !memcmp(buf, "MTX2", 4) && *(u32 *)(buf + 4) <= NP_MAX && 8 + 2 * *(u32 *)(buf + 4) <= (u32)n) {
        u32 l = *(u32 *)(buf + 4);                  /* attributs 8 bits : mêmes bits */
        memcpy(p->txt, buf + 8, l);
        for (u32 i = 0; i < l; i++) p->atr[i] = buf[8 + l + i] & 0x77;
        p->len = l;
    } else if (n >= 6 && !memcmp(buf, "MTX1", 4) && 6 + 2 * *(u16 *)(buf + 4) <= n) {
        u32 l = *(u16 *)(buf + 4);
        memcpy(p->txt, buf + 6, l);
        for (u32 i = 0; i < l; i++) {               /* anciens attributs : couleur VGA, souligné, gras, grand */
            u8 a = buf[6 + l + i];
            p->atr[i] = (a & 0x70) | ((a & 0x0F) ? 1 : 0);
        }
        p->len = l;
    } else {
        /* texte brut : UTF-8 (Windows 10/11, Linux) ou 8 bits (anciens fichiers, FarfaOS) */
        int i0 = 0, utf = 1, high = 0;
        p->bom = n >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF;
        if (p->bom) i0 = 3;
        for (int i = i0; i < n && utf; i++) {
            u8 c = buf[i];
            if (c < 0x80) continue;
            high = 1;
            int m = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
            if (m < 0 || i + m >= n) { utf = 0; break; }
            for (int j = 1; j <= m; j++) if (i + j >= n || (buf[i + j] & 0xC0) != 0x80) utf = 0;
            i += m;
        }
        p->legacy = high && !utf && !p->bom;
        for (int i = i0; i < n && p->len < NP_MAX; i++) {
            u32 c = buf[i];
            if (c == '\r') continue;
            if (c >= 0x80 && !p->legacy) {          /* séquence UTF-8 -> caractère Windows-1252 */
                if ((c & 0xF8) == 0xF0) { c = '?'; i += 3; }    /* hors du plan de base (émoji...) */
                else {
                    const char *s = (const char *)buf + i, *s0 = s;
                    c = utf8_next(&s);
                    i += (int)(s - s0) - 1;
                    if (c > 255 || (c >= 0x81 && c < 0xA0 && c != 0x85)) c = '?';
                }
            }
            p->txt[p->len] = c == '\t' ? ' ' : (u8)c; p->atr[p->len++] = 0;
        }
    }
    kfree(buf);
    p->entry = e; p->dir = FE(e)->parent;
    strlcpy(p->name, FE(e)->name, FS_NAME);
    p->caret = 0; p->anchor = -1; p->top = 0; p->mod = 0; p->style = 0;
    undo_clear(p);
    pick_style(p);
    changed(p);
}
static int is_rich(struct np *p) { for (int i = 0; i < p->len; i++) if (p->atr[i]) return 1; return 0; }

static int save_to(struct np *p, int dir, const char *name) {
    u8 *buf = kalloc_try(3 * NP_MAX + 16);
    if (!buf) { msgbox(p->win, "Enregistrer", "M\xc3\xa9moire insuffisante pour enregistrer.", MB_OK, NULL, NULL); return 0; }
    u32 n;
    if (!is_rich(p)) {
        /* UTF-8 comme le Bloc-notes de Windows 10/11, sauf pour un fichier ouvert en 8 bits ;
         * fins de ligne Windows (CR LF) sur les clés USB */
        int crlf = fs_on_volume(dir);
        n = 0;
        if (p->bom && !p->legacy) { buf[n++] = 0xEF; buf[n++] = 0xBB; buf[n++] = 0xBF; }
        for (int i = 0; i < p->len; i++) {
            u8 c = p->txt[i];
            if (c == '\n' && crlf) buf[n++] = '\r';
            if (c < 0x80 || p->legacy) buf[n++] = c;
            else if (c == 0x80) { buf[n++] = 0xE2; buf[n++] = 0x82; buf[n++] = 0xAC; }   /* € */
            else if (c == 0x85) { buf[n++] = 0xE2; buf[n++] = 0x80; buf[n++] = 0xA6; }   /* … */
            else { buf[n++] = 0xC0 | (c >> 6); buf[n++] = 0x80 | (c & 0x3F); }
        }
    } else {
        memcpy(buf, "MTX3", 4); *(u32 *)(buf + 4) = p->len;
        memcpy(buf + 8, p->txt, p->len); memcpy(buf + 8 + p->len, p->atr, p->len * 2);
        n = 8 + 3 * p->len;
    }
    int e = fs_write(dir, name, buf, n);
    kfree(buf);
    if (e < 0) { msgbox(p->win, "Enregistrer", fs_errmsg(fs_err), MB_OK, NULL, NULL); return 0; }
    p->entry = e; p->dir = dir; strlcpy(p->name, name, FS_NAME); p->mod = 0;
    update_title(p);
    files_refresh_all();
    show_toast("Document enregistr\xc3\xa9");
    if (p->close_after) { p->close_after = 0; win_close(p->win); }
    return 1;
}
static void saveas_cb(int ok, int dir, const char *name, void *ctx) {
    struct np *p = ctx;
    if (!p->used) return;
    if (!ok) { p->close_after = 0; return; }
    save_to(p, dir, name);
}
static void save_as(struct np *p) {
    int dir = p->name[0] ? p->dir : fs_find(FS_ROOT, "Documents");
    if (dir < 0) dir = FS_ROOT;
    filedlg(p->win, 1, dir, p->name[0] ? p->name : is_rich(p) ? "Sans titre.fdoc" : "Sans titre.txt", saveas_cb, p);
}
static void save(struct np *p) {
    if (p->name[0] && (p->dir == FS_ROOT || fs_is_dir(p->dir))) save_to(p, p->dir, p->name);
    else save_as(p);
}
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    struct np *p = ctx;
    if (!ok || !p->used) return;
    int e = fs_find(dir, name);
    if (e < 0) return;
    if (p->mod || p->len) notepad_open(e); else load(p, e);
}

/* exportation en page web (UTF-8), lisible par tout navigateur et traitement de texte */
static u32 html_put(u8 *o, u32 n, const char *s) { while (*s) o[n++] = *s++; return n; }
static u32 html_char(u8 *o, u32 n, u8 c) {
    if (c == '<') return html_put(o, n, "&lt;");
    if (c == '>') return html_put(o, n, "&gt;");
    if (c == '&') return html_put(o, n, "&amp;");
    if (c < 0x80) { o[n++] = c; return n; }
    if (c == 0x80) return html_put(o, n, "&euro;");
    if (c == 0x85) return html_put(o, n, "&hellip;");
    o[n++] = 0xC0 | (c >> 6); o[n++] = 0x80 | (c & 0x3F);
    return n;
}
static void export_cb(int ok, int dir, const char *name, void *ctx) {
    struct np *p = ctx;
    if (!ok || !p->used) return;
    u8 *o = kalloc_try(p->len * 24 + 4096);
    if (!o) { msgbox(p->win, "Exporter", fs_errmsg(E_NOMEM), MB_OK, NULL, NULL); return; }
    u32 n = 0;
    char t[200];
    n = html_put(o, n, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>");
    for (const char *s = p->name[0] ? p->name : "Document"; *s; s++) o[n++] = *s;
    n = html_put(o, n, "</title>\n<style>body{font-family:Segoe UI,Inter,Arial,sans-serif;font-size:14px;max-width:46em;margin:2em auto;line-height:1.45}p{margin:0 0 .3em}</style></head><body>\n");
    int i = 0, in_list = 0;
    while (i <= p->len) {
        int s = i, e = para_end(p, i), pa = s < p->len ? p->atr[s] & A_PARA : 0;
        int bul = (pa & A_BUL) != 0, al = (pa & A_AL) >> AL_SHIFT;
        if (bul && !in_list) { n = html_put(o, n, "<ul>\n"); in_list = 1; }
        if (!bul && in_list) { n = html_put(o, n, "</ul>\n"); in_list = 0; }
        sprintf(t, "<%s%s>", bul ? "li" : "p", al == 1 ? " style=\"text-align:center\"" : al == 2 ? " style=\"text-align:right\"" : "");
        n = html_put(o, n, t);
        if (s == e) n = html_put(o, n, "&nbsp;");
        int k = s;
        while (k < e) {
            u16 a = p->atr[k] & A_CHAR; int k2 = k;
            while (k2 < e && (p->atr[k2] & A_CHAR) == a) k2++;
            char st[200]; st[0] = 0;
            if (a & A_B) strlcat(st, "font-weight:bold;", sizeof st);
            if (a & A_I) strlcat(st, "font-style:italic;", sizeof st);
            if ((a & A_UL) || (a & A_ST)) { strlcat(st, "text-decoration:", sizeof st); if (a & A_UL) strlcat(st, "underline ", sizeof st); if (a & A_ST) strlcat(st, "line-through", sizeof st); strlcat(st, ";", sizeof st); }
            if (a & A_COL) { char c[32]; sprintf(c, "color:#%06x;", pal_light[a & A_COL]); strlcat(st, c, sizeof st); }
            if (a & A_HL) { char c[40]; sprintf(c, "background:#%06x;", hl_light[(a & A_HL) >> HL_SHIFT]); strlcat(st, c, sizeof st); }
            if ((a & A_SZ) == SZ_BIG) strlcat(st, "font-size:20px;", sizeof st);
            if ((a & A_SZ) == SZ_SMALL) strlcat(st, "font-size:12px;", sizeof st);
            if ((a & A_SZ) == SZ_MONO) strlcat(st, "font-family:monospace;", sizeof st);
            if (st[0]) { sprintf(t, "<span style=\"%s\">", st); n = html_put(o, n, t); }
            for (; k < k2; k++) n = html_char(o, n, p->txt[k]);
            if (st[0]) n = html_put(o, n, "</span>");
        }
        n = html_put(o, n, bul ? "</li>\n" : "</p>\n");
        if (e >= p->len) break;
        i = e + 1;
    }
    if (in_list) n = html_put(o, n, "</ul>\n");
    n = html_put(o, n, "</body></html>\n");
    int r = fs_write(dir, name, o, n);
    kfree(o);
    if (r < 0) msgbox(p->win, "Exporter", fs_errmsg(fs_err), MB_OK, NULL, NULL);
    else { files_refresh_all(); show_toast("Page web enregistr\xc3\xa9""e"); }
}
static void export_html(struct np *p) {
    char nm[FS_NAME + 8];
    strlcpy(nm, p->name[0] ? p->name : "Sans titre", FS_NAME);
    int l = strlen(nm); for (int i = l - 1; i > 0; i--) if (nm[i] == '.') { nm[i] = 0; break; }
    strlcat(nm, ".html", sizeof nm);
    int dir = p->name[0] ? p->dir : fs_find(FS_ROOT, "Documents");
    filedlg(p->win, 1, dir < 0 ? FS_ROOT : dir, nm, export_cb, p);
}

/* ---------- menus ---------- */
enum { M_NEW = 1, M_NEWWIN, M_OPEN, M_SAVE, M_SAVEAS, M_EXPORT, M_CLOSE, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_DEL, M_ALL, M_DATE,
       M_FIND, M_FINDNEXT, M_REPLACE, M_BOLD, M_ITAL, M_UL, M_STRIKE, M_SZ_N, M_SZ_B, M_SZ_S, M_SZ_M,
       M_AL_L, M_AL_C, M_AL_R, M_BUL, M_PLAIN, M_HL0 = 60, M_COL0 = 70, M_ABOUT = 99 };
static struct menu_item m_file[] = {
    { "Nouveau\tCtrl+N", M_NEW, 0 }, { "Nouvelle fen\xc3\xaatre", M_NEWWIN, 0 },
    { "Ouvrir...\tCtrl+O", M_OPEN, 0 }, { "Enregistrer\tCtrl+S", M_SAVE, 0 },
    { "Enregistrer sous...", M_SAVEAS, 0 }, { "Exporter en page web (HTML)...", M_EXPORT, 0 },
    { "", 0, MI_SEP }, { "Fermer\tAlt+F4", M_CLOSE, 0 } };
static struct menu_item m_edit[] = {
    { "Annuler\tCtrl+Z", M_UNDO, 0 }, { "R\xc3\xa9tablir\tCtrl+Y", M_REDO, 0 }, { "", 0, MI_SEP },
    { "Couper\tCtrl+X", M_CUT, 0 }, { "Copier\tCtrl+C", M_COPY, 0 },
    { "Coller\tCtrl+V", M_PASTE, 0 }, { "Supprimer\tSuppr", M_DEL, 0 }, { "", 0, MI_SEP },
    { "Rechercher...\tCtrl+F", M_FIND, 0 }, { "Suivant\tF3", M_FINDNEXT, 0 }, { "Remplacer...\tCtrl+H", M_REPLACE, 0 }, { "", 0, MI_SEP },
    { "Tout s\xc3\xa9lectionner\tCtrl+A", M_ALL, 0 }, { "Heure/Date\tF5", M_DATE, 0 } };
static struct menu_item m_fmt[] = {
    { "Gras\tCtrl+G", M_BOLD, 0 }, { "Italique\tCtrl+I", M_ITAL, 0 }, { "Soulign\xc3\xa9\tCtrl+U", M_UL, 0 }, { "Barr\xc3\xa9", M_STRIKE, 0 },
    { "", 0, MI_SEP }, { "Taille normale", M_SZ_N, 0 }, { "Grande taille\tCtrl+T", M_SZ_B, 0 }, { "Petite taille", M_SZ_S, 0 }, { "Chasse fixe (code)", M_SZ_M, 0 },
    { "", 0, MI_SEP }, { "Aligner \xc3\xa0 gauche\tCtrl+L", M_AL_L, 0 }, { "Centrer\tCtrl+E", M_AL_C, 0 }, { "Aligner \xc3\xa0 droite\tCtrl+R", M_AL_R, 0 },
    { "Liste \xc3\xa0 puces", M_BUL, 0 }, { "", 0, MI_SEP }, { "Effacer la mise en forme", M_PLAIN, 0 } };
static struct menu_item m_help[] = { { "\xc3\x80 propos du Bloc-notes", M_ABOUT, 0 } };
static const struct mbar_menu np_bar[] = { { "Fichier", m_file, 8 }, { "\xc3\x89""dition", m_edit, 14 }, { "Format", m_fmt, 16 }, { "Aide", m_help, 1 } };
static struct menu_item m_hl[8], m_size[4];

static void np_new(struct np *p) {
    p->len = 0; p->caret = 0; p->anchor = -1; p->top = 0; p->mod = 0; p->style = 0;
    p->entry = -1; p->name[0] = 0; p->legacy = 0; p->bom = 0;
    undo_clear(p);
    changed(p);
}
static void discard_cb(int r, void *ctx) {
    struct np *p = ctx;
    if (r == R_YES) { p->close_after = 0; save(p); }
    else if (r == R_NO) np_new(p);
}
static void toggle(struct np *p, int bit) { set_attr(p, bit, (p->style & bit) ^ bit); }
static void do_menu(struct np *p, int id) {
    int a, b;
    if (id >= M_HL0 && id < M_HL0 + 8) { set_attr(p, A_HL, (id - M_HL0) << HL_SHIFT); changed(p); return; }
    if (id >= M_COL0 && id < M_COL0 + 8) { set_attr(p, A_COL, id - M_COL0); changed(p); return; }
    switch (id) {
    case M_NEW:
        if (p->mod) msgbox(p->win, "Bloc-notes", "Enregistrer les modifications avant de cr\xc3\xa9""er un nouveau document ?", MB_YESNOCANCEL, discard_cb, p);
        else np_new(p);
        return;
    case M_NEWWIN: notepad_open(-1); return;
    case M_OPEN: {
        int d = p->name[0] ? p->dir : fs_find(FS_ROOT, "Documents");
        filedlg(p->win, 0, d < 0 ? FS_ROOT : d, "", open_cb, p); return;
    }
    case M_SAVE: save(p); return;
    case M_SAVEAS: save_as(p); return;
    case M_EXPORT: export_html(p); return;
    case M_CLOSE: win_close(p->win); return;
    case M_UNDO: undo(p, 0); pick_style(p); break;
    case M_REDO: undo(p, 1); pick_style(p); break;
    case M_CUT: if (selrange(p, &a, &b)) { snapshot(p, 0); copy_sel(p); del_sel(p); } break;
    case M_COPY: copy_sel(p); return;
    case M_PASTE: snapshot(p, 0); paste(p); break;
    case M_DEL: if (selrange(p, &a, &b)) { snapshot(p, 0); del_sel(p); } break;
    case M_ALL: p->anchor = 0; p->caret = p->len; break;
    case M_DATE: {
        struct datetime t; rtc_read(&t);
        char s[32]; sprintf(s, "%02d:%02d %02d/%02d/%d", t.hour, t.min, t.day, t.month, t.year);
        snapshot(p, 0); insert_str(p, s); break;
    }
    case M_FIND: inputbox(p->win, "Rechercher", "Texte \xc3\xa0 rechercher :", p->find, find_cb, p); return;
    case M_FINDNEXT: if (p->find[0]) find_next(p, p->caret); else do_menu(p, M_FIND); return;
    case M_REPLACE: inputbox(p->win, "Remplacer", "Texte \xc3\xa0 remplacer :", p->find, replwhat_cb, p); return;
    case M_BOLD: toggle(p, A_B); break;
    case M_ITAL: toggle(p, A_I); break;
    case M_UL: toggle(p, A_UL); break;
    case M_STRIKE: toggle(p, A_ST); break;
    case M_SZ_N: set_attr(p, A_SZ, 0); break;
    case M_SZ_B: set_attr(p, A_SZ, (p->style & A_SZ) == SZ_BIG ? 0 : SZ_BIG); break;
    case M_SZ_S: set_attr(p, A_SZ, SZ_SMALL); break;
    case M_SZ_M: set_attr(p, A_SZ, SZ_MONO); break;
    case M_AL_L: set_para(p, A_AL, 0); break;
    case M_AL_C: set_para(p, A_AL, 1 << AL_SHIFT); break;
    case M_AL_R: set_para(p, A_AL, 2 << AL_SHIFT); break;
    case M_BUL: set_para(p, A_BUL, (para_attr(p, p->caret) & A_BUL) ^ A_BUL); break;
    case M_PLAIN: set_attr(p, A_CHAR, 0); break;
    case M_ABOUT: msgbox(p->win, "Bloc-notes", "Bloc-notes de " OS_REF "\nTexte brut (UTF-8) ou mis en forme : gras, italique, soulign\xc3\xa9, barr\xc3\xa9, tailles, couleurs, surlignage, alignement, listes \xc3\xa0 puces.", MB_OK, NULL, NULL); return;
    }
    changed(p);
}
static void menu_cb(int id, void *ctx) { struct np *p = ctx; if (p->used) do_menu(p, id); }
static void np_prepare(void *ctx) {             /* menus : éléments grisés ou cochés selon l'état */
    struct np *p = ctx; int a, b, sel = selrange(p, &a, &b);
    m_edit[0].flags = p->nund ? 0 : MI_OFF;
    m_edit[1].flags = p->nred ? 0 : MI_OFF;
    m_edit[3].flags = m_edit[4].flags = m_edit[6].flags = sel ? 0 : MI_OFF;
    { int cn; clip_get(&cn); m_edit[5].flags = clip_len || cn ? 0 : MI_OFF; }
    m_edit[8].flags = m_edit[9].flags = m_edit[10].flags = p->len ? 0 : MI_OFF;
    int s = p->style, pa = para_attr(p, p->caret);
    m_fmt[0].flags = (s & A_B) ? MI_CHECK : 0;
    m_fmt[1].flags = (s & A_I) ? MI_CHECK : 0;
    m_fmt[2].flags = (s & A_UL) ? MI_CHECK : 0;
    m_fmt[3].flags = (s & A_ST) ? MI_CHECK : 0;
    for (int i = 0; i < 4; i++) m_fmt[5 + i].flags = (s & A_SZ) == (i == 0 ? 0 : i == 1 ? SZ_BIG : i == 2 ? SZ_SMALL : SZ_MONO) ? MI_CHECK : 0;
    for (int i = 0; i < 3; i++) m_fmt[10 + i].flags = ((pa & A_AL) >> AL_SHIFT) == i ? MI_CHECK : 0;
    m_fmt[13].flags = (pa & A_BUL) ? MI_CHECK : 0;
}

/* ---------- barre de mise en forme ---------- */
#define TB_X0 12
enum { TB_SIZE, TB_B, TB_I, TB_U, TB_S, TB_HL, TB_AL, TB_AC, TB_AR, TB_BUL, TB_N };
static int tb_x(int i) {                          /* position des boutons (taille : 92 px, autres : 34) */
    static const int gapb[TB_N] = { 0, 10, 0, 0, 0, 10, 10, 0, 0, 10 };
    int x = TB_X0;
    for (int k = 0; k < i; k++) x += (k == TB_SIZE ? 92 : 34) + 2 + gapb[k + 1];
    return x;
}
static int tb_w(int i) { return i == TB_SIZE ? 92 : 34; }
static int swatch_x(int i) { return tb_x(TB_N - 1) + 34 + 18 + i * 26; }
static const char *size_name(int s) { return (s & A_SZ) == SZ_BIG ? "Grande" : (s & A_SZ) == SZ_SMALL ? "Petite" : (s & A_SZ) == SZ_MONO ? "Code" : "Normale"; }
static void align_icon(int x, int y, int al, color c) {          /* quatre traits alignés */
    static const int wd[4] = { 16, 10, 16, 12 };
    for (int k = 0; k < 4; k++) {
        int w = wd[k], xx = al == 0 ? x : al == 1 ? x + (16 - w) / 2 : x + 16 - w;
        gfx_fill(xx, y + k * 4, w, 2, c);
    }
}
static void draw_toolbar(struct np *p, struct window *w) {
    int x = CX(w), y = CY(w), cw = CW(w);
    gfx_fill(x, y, cw, TOOL_H, T.win);
    int ty = y + 5, s = p->style, pa = para_attr(p, p->caret);
    struct rect old = gfx_get_clip(), r = { x, y, cw - 4, TOOL_H };
    rect_intersect(&r, old); gfx_clip_rect(r);
    for (int i = 0; i < TB_N; i++) {
        int bx = x + tb_x(i), bw = tb_w(i);
        int on = (i == TB_B && (s & A_B)) || (i == TB_I && (s & A_I)) || (i == TB_U && (s & A_UL)) || (i == TB_S && (s & A_ST)) ||
                 (i >= TB_AL && i <= TB_AR && ((pa & A_AL) >> AL_SHIFT) == i - TB_AL) || (i == TB_BUL && (pa & A_BUL));
        if (on) gfx_round(bx, ty + 2, bw, 30, 4, T.sel);
        else if (p->hover == 200 + i) gfx_round(bx, ty + 2, bw, 30, 4, T.hover);
        int cy = ty + 17;
        switch (i) {
        case TB_SIZE:
            gfx_round_border(bx, ty + 2, bw, 30, 4, T.ctl_border);
            gfx_text(&font_ui, bx + 10, ty + 9, T.text, size_name(s));
            ui_glyph_chevron(bx + bw - 14, cy, 1, T.text2);
            break;
        case TB_B: gfx_text(&font_uib, bx + 12, ty + 9, T.text, "G"); break;
        case TB_I: glyph(&font_ui, bx + 14, ty + 9, T.text, 'I', 1, 0); break;
        case TB_U: gfx_text(&font_ui, bx + 12, ty + 9, T.text, "S"); gfx_fill(bx + 11, ty + 25, 11, 1, T.text); break;
        case TB_S: gfx_text(&font_ui, bx + 9, ty + 9, T.text, "ab"); gfx_fill(bx + 8, cy, 18, 1, T.text); break;
        case TB_HL: {
            int h = (s & A_HL) >> HL_SHIFT;
            gfx_round(bx + 8, ty + 23, 18, 5, 2, h ? HEX(hl_light[h]) : T.text3);
            gfx_line(bx + 11, ty + 20, bx + 21, ty + 9, 3.0f, T.text);
            break;
        }
        case TB_AL: case TB_AC: case TB_AR: align_icon(bx + 9, ty + 11, i - TB_AL, T.text); break;
        case TB_BUL:
            for (int k = 0; k < 3; k++) { gfx_circle(bx + 10, ty + 11 + k * 6, 2, T.text); gfx_fill(bx + 15, ty + 10 + k * 6, 11, 2, T.text); }
            break;
        }
    }
    gfx_fill(x + swatch_x(0) - 10, ty + 8, 1, 20, T.sep);
    for (int i = 0; i < 8; i++) {
        int sx = x + swatch_x(i) + 11, sy = ty + 17;
        color c = i ? col_of(i) : T.text;
        if ((s & A_COL) == i) gfx_ring(sx, sy, 11, 2, T.accent);
        else if (p->hover == 300 + i) gfx_ring(sx, sy, 11, 1, T.text3);
        gfx_circle(sx, sy, 7, c);
        if (!i) gfx_circle(sx, sy, 3, T.dark ? HEX(0x202020) : HEX(0xFFFFFF));
    }
    gfx_clip_rect(old);
}

/* ---------- dessin ---------- */
static void draw(struct window *w) {
    struct np *p = w->data;
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w);
    if (p->lw != tw(w)) layout(p);
    draw_toolbar(p, w);
    /* zone de texte */
    int ay = y + TOOL_H;
    color bg = T.dark ? HEX(0x1C1C1C) : HEX(0xFFFFFF);
    gfx_fill(x, ay, cw, ch - TOOL_H - STAT_H, bg);
    gfx_fill(x, ay, cw, 1, T.sep);
    int sa = 0, sb = 0, hs = selrange(p, &sa, &sb);
    int yy = ty0(w), ybot = ty0(w) + th(w);
    int cx = -1, cy = 0, chh = 0;
    struct rect old = gfx_get_clip(), tr = { x, ay + 1, cw - 10, ch - TOOL_H - STAT_H - 1 };
    rect_intersect(&tr, old); gfx_clip_rect(tr);
    for (int l = p->top; l < p->nlines && yy < ybot; l++) {
        int lhh = p->lh[l], xx = tx0(w) + p->lx[l];
        int s = p->ls[l], e = l == p->nlines - 1 ? p->len : (int)p->ls[l + 1];
        if (p->lf[l] & 2) {                         /* puce */
            int ba = s < p->len ? p->atr[s] : p->style;
            const struct font *f = font_of(ba);
            int by = yy + lhh - f->height - 2 + f->asc - f->asc / 3;
            gfx_circle(tx0(w) + p->lx[l] - BULLET_W + 9, by, 3, col_of(ba));
        }
        for (int i = s; i <= e; i++) {
            if (i == p->caret && cx < 0 && (i < e || l == p->nlines - 1 || (i > 0 && p->txt[i - 1] == '\n'))) { cx = xx; cy = yy; chh = lhh; }
            if (i >= e || i >= p->len) break;
            u8 c = p->txt[i]; u16 a = p->atr[i];
            if (c == '\n') { if (hs && i >= sa && i < sb) gfx_fill(xx, yy, 6, lhh, T.sel); break; }
            const struct font *f = font_of(a);
            int cwid = cw_of(c, a);
            int gy = yy + lhh - f->height - 2;
            if (a & A_HL) gfx_fill(xx, gy - 1, cwid, f->height + 2, HEX(T.dark ? hl_dark[(a & A_HL) >> HL_SHIFT] : hl_light[(a & A_HL) >> HL_SHIFT]));
            if (hs && i >= sa && i < sb) gfx_fill(xx, yy, cwid, lhh, T.sel);
            color col = col_of(a);
            if (c != ' ') glyph(f, xx, gy, col, c, (a & A_I) != 0, fake_bold(a));
            if (a & A_UL) gfx_fill(xx, gy + f->asc + 2, cwid, (a & A_SZ) == SZ_BIG ? 2 : 1, col);
            if (a & A_ST) gfx_fill(xx, gy + f->asc - f->asc / 3, cwid, (a & A_SZ) == SZ_BIG ? 2 : 1, col);
            xx += cwid;
        }
        if (cx < 0 && p->caret == e && l == p->nlines - 1) { cx = xx; cy = yy; chh = lhh; }
        yy += lhh;
    }
    if (cx >= 0 && w == win_focused()) gfx_fill(cx, cy + 2, (p->style & A_B) ? 2 : 1, chh - 4, T.text);
    gfx_clip_rect(old);
    int vis = 0, hh = 0;
    for (int l = p->top; l < p->nlines && hh < th(w); l++) { hh += p->lh[l]; vis++; }
    ui_scrollbar(x + cw - 8, ay + 4, ch - TOOL_H - STAT_H - 8, p->nlines, vis, p->top);
    /* barre d'état */
    int sy = y + ch - STAT_H;
    gfx_round_ex(x, sy, cw, STAT_H, w->max ? 0 : 8, T.win, 12);
    gfx_fill(x, sy, cw, 1, T.sep);
    int cl = line_of(p, p->caret);
    char st[120];
    sprintf(st, "Ligne %d, col. %d", cl + 1, p->caret - (int)p->ls[cl] + 1);
    gfx_text(&font_sm, x + 14, sy + 6, T.text2, st);
    int rich = is_rich(p), wc = word_count(p);
    if (hs) sprintf(st, "%d caract\xc3\xa8re%s s\xc3\xa9lectionn\xc3\xa9%s    |    %s    |    %s", sb - sa, sb - sa > 1 ? "s" : "", sb - sa > 1 ? "s" : "", rich ? "Texte mis en forme" : "Texte brut", rich ? "FarfaOS" : p->legacy ? "ANSI" : "UTF-8");
    else sprintf(st, "%d mot%s, %d caract\xc3\xa8re%s    |    %s    |    %s", wc, wc > 1 ? "s" : "", p->len, p->len > 1 ? "s" : "", rich ? "Texte mis en forme" : "Texte brut", rich ? "FarfaOS" : p->legacy ? "ANSI" : "UTF-8");
    gfx_text(&font_sm, x + cw - 16 - text_w(&font_sm, st), sy + 6, T.text2, st);
}

/* ---------- souris ---------- */
static int hit_text(struct window *w, int mx, int my) {
    struct np *p = w->data;
    int y = my - (ty0(w) - CY(w)), acc = 0, l = p->top;
    for (; l < p->nlines - 1; l++) { if (acc + p->lh[l] > y) break; acc += p->lh[l]; }
    if (y < 0) l = MAX(0, p->top - 1);
    return index_at(p, l, MAX(0, mx - (tx0(w) - CX(w))));
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    struct np *p = w->data;
    int h = -1;
    if (my < TOOL_H) {
        for (int i = 0; i < TB_N; i++) if (ui_hit(mx, my, tb_x(i), 7, tb_w(i), 30)) h = 200 + i;
        for (int i = 0; i < 8; i++) if (ui_hit(mx, my, swatch_x(i), 7, 24, 30)) h = 300 + i;
    }
    switch (ev) {
    case EV_WHEEL:
        p->top = CLAMP(p->top - arg, 0, MAX(0, p->nlines - 1));
        return 1;
    case EV_DOWN:
        if (h >= 200 && h < 300) {
            int i = h - 200;
            switch (i) {
            case TB_SIZE: {
                static const char *n[4] = { "Normale", "Grande", "Petite", "Code (chasse fixe)" };
                static const int ids[4] = { M_SZ_N, M_SZ_B, M_SZ_S, M_SZ_M };
                for (int k = 0; k < 4; k++) m_size[k] = (struct menu_item){ n[k], ids[k], 0 };
                menu_open(CX(w) + tb_x(TB_SIZE), CY(w) + TOOL_H - 4, m_size, 4, menu_cb, p);
                return 1;
            }
            case TB_HL:
                for (int k = 0; k < 8; k++) m_hl[k] = (struct menu_item){ hl_names[k], M_HL0 + k, ((p->style & A_HL) >> HL_SHIFT) == k ? MI_CHECK : 0 };
                menu_open(CX(w) + tb_x(TB_HL), CY(w) + TOOL_H - 4, m_hl, 8, menu_cb, p);
                return 1;
            case TB_B: do_menu(p, M_BOLD); return 1;
            case TB_I: do_menu(p, M_ITAL); return 1;
            case TB_U: do_menu(p, M_UL); return 1;
            case TB_S: do_menu(p, M_STRIKE); return 1;
            case TB_AL: do_menu(p, M_AL_L); return 1;
            case TB_AC: do_menu(p, M_AL_C); return 1;
            case TB_AR: do_menu(p, M_AL_R); return 1;
            case TB_BUL: do_menu(p, M_BUL); return 1;
            }
        }
        if (h >= 300) { do_menu(p, M_COL0 + h - 300); return 1; }
        if (my >= TOOL_H && my < CH(w) - STAT_H) {
            int pos = hit_text(w, mx, my);
            if (arg == 2) {                         /* double-clic : sélectionne le mot */
                int a = pos, b = pos;
                while (a > 0 && p->txt[a - 1] > ' ') a--;
                while (b < p->len && p->txt[b] > ' ') b++;
                p->anchor = a; p->caret = b;
            } else if (arg >= 3) {                  /* triple clic : le paragraphe */
                p->anchor = para_start(p, pos); p->caret = para_end(p, pos);
            } else {
                p->anchor = pos; p->caret = pos;
                p->mdrag = 1;
            }
            pick_style(p);
            return 1;
        }
        return 0;
    case EV_UP: p->mdrag = 0; return 0;
    case EV_MOVE:
        if (p->mdrag && (arg & 1)) {
            if (my < TOOL_H + 8 && p->top > 0) p->top--;
            if (my > CH(w) - STAT_H - 6 && p->top < p->nlines - 1) p->top++;
            p->caret = hit_text(w, mx, my);
            return 1;
        }
        break;
    case EV_RDOWN: {
        static const struct menu_item ctx[] = {
            { "Couper", M_CUT, 0 }, { "Copier", M_COPY, 0 }, { "Coller", M_PASTE, 0 }, { "", 0, MI_SEP },
            { "Tout s\xc3\xa9lectionner", M_ALL, 0 }, { "", 0, MI_SEP }, { "Gras", M_BOLD, 0 }, { "Italique", M_ITAL, 0 },
            { "Soulign\xc3\xa9", M_UL, 0 }, { "Effacer la mise en forme", M_PLAIN, 0 } };
        menu_open(mouse_x, mouse_y, ctx, 10, menu_cb, p);
        return 0;
    }
    case EV_LEAVE: h = -1; break;
    }
    if (h != p->hover) { p->hover = h; return 1; }
    return 0;
}

/* ---------- clavier ---------- */
static void move_vert(struct np *p, int dir) {
    int l = line_of(p, p->caret);
    int x = x_of(p, p->caret, l);
    int nl = l + dir;
    if (nl < 0) { p->caret = 0; return; }
    if (nl >= p->nlines) { p->caret = p->len; return; }
    p->caret = index_at(p, nl, x);
}
static void key(struct window *w, struct key_event *k) {
    struct np *p = w->data;
    int shift = k->mods & MOD_SHIFT;
    if (CTRL_ONLY(k)) {
        switch (k->ch) {
        case 'a': do_menu(p, M_ALL); return;
        case 'c': do_menu(p, M_COPY); return;
        case 'x': do_menu(p, M_CUT); return;
        case 'v': do_menu(p, M_PASTE); return;
        case 'z': do_menu(p, M_UNDO); return;
        case 'y': do_menu(p, M_REDO); return;
        case 's': do_menu(p, M_SAVE); return;
        case 'o': do_menu(p, M_OPEN); return;
        case 'n': do_menu(p, M_NEW); return;
        case 'g': case 'b': do_menu(p, M_BOLD); return;
        case 'i': do_menu(p, M_ITAL); return;
        case 'u': do_menu(p, M_UL); return;
        case 't': do_menu(p, M_SZ_B); return;
        case 'l': do_menu(p, M_AL_L); return;
        case 'e': do_menu(p, M_AL_C); return;
        case 'r': do_menu(p, M_AL_R); return;
        case 'f': do_menu(p, M_FIND); return;
        case 'h': do_menu(p, M_REPLACE); return;
        case 'w': win_close(w); return;
        }
        if (k->code == K_LEFT || k->code == K_RIGHT) {      /* mot par mot */
            if (shift && p->anchor < 0) p->anchor = p->caret;
            if (!shift) p->anchor = -1;
            if (k->code == K_LEFT) p->caret = word_left((const char *)p->txt, p->caret);
            else p->caret = word_right((const char *)p->txt, p->len, p->caret);
            scroll_to_caret(p); win_invalidate(w); return;
        }
        if (k->code == K_HOME || k->code == K_END) {
            if (shift && p->anchor < 0) p->anchor = p->caret;
            if (!shift) p->anchor = -1;
            p->caret = k->code == K_HOME ? 0 : p->len;
            scroll_to_caret(p); win_invalidate(w); return;
        }
        return;
    }
    int nav = 1;
    int old = p->caret;
    switch (k->code) {
    case K_LEFT: if (p->caret > 0) p->caret--; break;
    case K_RIGHT: if (p->caret < p->len) p->caret++; break;
    case K_UP: move_vert(p, -1); break;
    case K_DOWN: move_vert(p, 1); break;
    case K_HOME: p->caret = p->ls[line_of(p, p->caret)]; break;
    case K_END: p->caret = line_end(p, line_of(p, p->caret)); break;
    case K_PGUP: for (int i = 0; i < th(w) / 22; i++) move_vert(p, -1); break;
    case K_PGDN: for (int i = 0; i < th(w) / 22; i++) move_vert(p, 1); break;
    case K_F3: do_menu(p, M_FINDNEXT); return;
    case K_F5: do_menu(p, M_DATE); return;
    default: nav = 0;
    }
    if (nav) {
        if (shift) { if (p->anchor < 0) p->anchor = old; }
        else p->anchor = -1;
        if (p->anchor < 0) pick_style(p);
        scroll_to_caret(p);
        win_invalidate(w);
        return;
    }
    if (k->code == K_ESC) { p->anchor = -1; win_invalidate(w); return; }
    if (k->code == K_BACK) {
        snapshot(p, 2);
        int ps = para_start(p, p->caret);
        if (!del_sel(p) && p->caret > 0) {
            if (ps == p->caret && (para_attr(p, p->caret) & A_BUL)) set_para(p, A_BUL, 0);   /* début d'un élément de liste : ôte la puce */
            else { p->caret--; remove_range(p, p->caret, 1); }
        }
    } else if (k->code == K_DEL) {
        snapshot(p, 3);
        if (!del_sel(p) && p->caret < p->len) remove_range(p, p->caret, 1);
    } else if (k->code == K_ENTER) {
        int pa = para_attr(p, p->caret);
        if ((pa & A_BUL) && para_start(p, p->caret) == para_end(p, p->caret)) { set_para(p, A_BUL, 0); changed(p); return; }   /* élément vide : fin de liste */
        snapshot(p, 0);
        p->style = (p->style & A_CHAR) | pa;
        type_char(p, '\n');
    }
    else if (k->code == K_TAB) { snapshot(p, 1); insert_str(p, "    "); }
    else if (k->ch >= 32) { snapshot(p, 1); p->style = (p->style & A_CHAR) | para_attr(p, p->caret); type_char(p, k->ch); }
    else return;
    changed(p);
}

/* ---------- fermeture ---------- */
static void close_cb(int r, void *ctx) {
    struct np *p = ctx;
    if (!p->used) return;
    if (r == R_YES) { p->close_after = 1; save(p); }
    else if (r == R_NO) { p->mod = 0; win_close(p->win); }
}
static void np_free(struct np *p) {             /* rend les tampons de cette fenêtre */
    undo_clear(p);
    kfree(p->txt); kfree(p->atr); kfree(p->ls); kfree(p->lh); kfree(p->lx); kfree(p->lf);
    p->txt = NULL; p->atr = NULL; p->ls = NULL; p->lh = NULL; p->lx = NULL; p->lf = NULL;
}
static int close(struct window *w) {
    struct np *p = w->data;
    if (p->mod) {
        static char q[128];
        sprintf(q, "Voulez-vous enregistrer les modifications apport\xc3\xa9""es \xc3\xa0 \xc2\xab %s \xc2\xbb ?", p->name[0] ? p->name : "Sans titre");
        msgbox(w, "Bloc-notes", q, MB_YESNOCANCEL, close_cb, p);
        return 0;
    }
    p->used = 0;
    np_free(p);
    return 1;
}
static void tick(struct window *w) { (void)w; }
static const struct winops ops = { draw, mouse, key, close, tick };

static int notepad_count(void) { int n = 0; for (int i = 0; i < NNP; i++) n += nps[i].used; return n; }
u32 notepad_mem(void) {
    u32 n = 0;
    for (int i = 0; i < NNP; i++) if (nps[i].used && nps[i].txt) {
        n += 3 * (NP_MAX + 16) + MAXL * 8 + 32;
        for (int k = 0; k < nps[i].nund; k++) n += nps[i].und[k].len * 3;
        for (int k = 0; k < nps[i].nred; k++) n += nps[i].red[k].len * 3;
    }
    return n;
}
int notepad_unsaved(void) {
    for (int i = 0; i < NNP; i++) if (nps[i].used && nps[i].mod) return 1;
    return 0;
}

static struct np *alloc_np(void) {
    for (int i = 0; i < NNP; i++) if (!nps[i].used) {
        struct np *p = &nps[i];
        memset(p, 0, sizeof *p);
        p->txt = kalloc_try(NP_MAX + 16); p->atr = kalloc_try(NP_MAX * 2 + 32);
        p->ls = kalloc_try(MAXL * 4 + 8); p->lh = kalloc_try(MAXL + 8); p->lx = kalloc_try(MAXL * 2 + 8); p->lf = kalloc_try(MAXL + 8);
        if (!p->txt || !p->atr || !p->ls || !p->lh || !p->lx || !p->lf) {
            np_free(p);
            show_toast("M\xc3\xa9moire insuffisante pour ouvrir le Bloc-notes");
            return NULL;
        }
        p->used = 1; p->anchor = -1; p->entry = -1; p->hover = -1;
        return p;
    }
    return NULL;
}

void notepad_open(int entry) {
    if (entry >= 0)                                 /* déjà ouvert ? */
        for (int i = 0; i < NNP; i++)
            if (nps[i].used && nps[i].entry == entry && nps[i].name[0] && !stricmp(nps[i].name, FE(entry)->name)) { win_focus(nps[i].win); return; }
    struct np *p = alloc_np();
    if (!p) { if (notepad_count() == NNP) show_toast("Trop de fen\xc3\xaatres Bloc-notes ouvertes"); return; }
    p->win = win_create(APP_NOTEPAD, "Sans titre - Bloc-notes", IC_NOTEPAD, 820, 560 + MBAR_H, &ops, p);
    if (!p->win) { p->used = 0; np_free(p); return; }
    p->win->minw = 480; p->win->minh = 260 + MBAR_H;
    p->mb = (struct menubar){ np_bar, 4, menu_cb, np_prepare, p, -1, -1 };
    p->win->mbar = &p->mb;
    layout(p);
    update_title(p);
    if (entry >= 0) load(p, entry);
}

void notepad_open_name(int dir, const char *name) {
    int e = fs_find(dir, name);
    if (e >= 0) { notepad_open(e); return; }
    notepad_open(-1);
    for (int i = 0; i < NNP; i++)
        if (nps[i].used && nps[i].win == win_focused()) { strlcpy(nps[i].name, name, FS_NAME); nps[i].dir = dir; update_title(&nps[i]); }
}
