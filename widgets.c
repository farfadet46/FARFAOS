/* widgets.c - composants d'interface façon Windows 11 */
#include "ui.h"

int ui_hit(int mx, int my, int x, int y, int w, int h) { return mx >= x && my >= y && mx < x + w && my < y + h; }

void ui_button(int x, int y, int w, int h, const char *label, int f) {
    color bg, fg = T.text, bd = T.ctl_border;
    if (f & UI_ACCENT) {
        bg = (f & UI_PRESS) ? T.accent_press : (f & UI_HOVER) ? T.accent_hover : T.accent;
        fg = T.on_accent; bd = RGBA(0, 0, 0, 0);
    } else bg = (f & UI_PRESS) ? T.ctl_press : (f & UI_HOVER) ? T.ctl_hover : T.ctl;
    if (f & UI_OFF) { bg = T.ctl; fg = T.text3; }
    gfx_round(x, y, w, h, 4, bg);
    if (bd >> 24) gfx_round_border(x, y, w, h, 4, bd);
    if (!(f & UI_ACCENT) && !T.dark) gfx_fill(x + 3, y + h - 1, w - 6, 1, RGBA(0, 0, 0, 22));
    int tw = text_w(&font_ui, label);
    gfx_text(&font_ui, x + (w - tw) / 2, y + (h - font_ui.height) / 2, fg, label);
}

/* bouton de barre de commandes : transparent, icône + libellé */
void ui_icon_button(int x, int y, int w, int h, int ic, const char *label, int f) {
    if (f & (UI_HOVER | UI_PRESS)) gfx_round(x, y, w, h, 4, (f & UI_PRESS) ? T.press : T.hover);
    int tx = x + 8;
    if (ic >= 0) { gfx_blit(icon(ic, 16), 16, 16, x + 8, y + (h - 16) / 2, (f & UI_OFF) ? 110 : 255); tx += 22; }
    if (label) gfx_text(&font_ui, tx, y + (h - font_ui.height) / 2, (f & UI_OFF) ? T.text3 : T.text, label);
}

void ui_field(int x, int y, int w, int h, const char *text, int focused, int caret, const char *hint) {
    gfx_round(x, y, w, h, 4, focused ? T.field : (T.dark ? HEX(0x2A2A2A) : HEX(0xFBFBFB)));
    gfx_round_border(x, y, w, h, 4, T.field_border);
    if (focused) gfx_round_ex(x + 1, y + h - 2, w - 2, 2, 1, T.accent, 12);
    else gfx_fill(x + 4, y + h - 1, w - 8, 1, T.dark ? RGBA(255, 255, 255, 60) : RGBA(0, 0, 0, 70));
    struct rect old = gfx_get_clip(), r = { x + 4, y, w - 8, h };
    rect_intersect(&r, old);
    gfx_clip_rect(r);
    int ty = y + (h - font_ui.height) / 2;
    int cw = text_w_l1(&font_ui, text, caret);
    int off = cw > w - 20 ? cw - (w - 20) : 0;
    if (!text[0] && hint && !focused) gfx_text(&font_ui, x + 10, ty, T.text3, hint);
    else gfx_text_l1(&font_ui, x + 10 - off, ty, T.text, text, -1);
    if (focused && caret >= 0) gfx_fill(x + 10 - off + cw, ty, 1, font_ui.height, T.text);
    gfx_clip_rect(old);
}

void ui_toggle(int x, int y, int on, int hover) {
    if (on) {
        gfx_round(x, y, 40, 20, 10, hover ? T.accent_hover : T.accent);
        gfx_circle(x + 30, y + 10, hover ? 7 : 6, T.on_accent);
    } else {
        gfx_round(x, y, 40, 20, 10, hover ? T.hover : RGBA(0, 0, 0, 0));
        gfx_round_border(x, y, 40, 20, 10, T.text2);
        gfx_circle(x + 10, y + 10, hover ? 6 : 5, T.text2);
    }
}

void ui_radio(int x, int y, int on, int hover) {
    if (on) {
        gfx_circle(x + 10, y + 10, 10, hover ? T.accent_hover : T.accent);
        gfx_circle(x + 10, y + 10, hover ? 5 : 4, T.on_accent);
    } else {
        gfx_circle(x + 10, y + 10, 10, T.text2);
        gfx_circle(x + 10, y + 10, 9, hover ? T.ctl_hover : T.field);
    }
}

void ui_check(int x, int y, int on, int hover) {
    if (on) {
        gfx_round(x, y, 20, 20, 4, hover ? T.accent_hover : T.accent);
        gfx_line(x + 5, y + 10.5f, x + 8.5f, y + 14, 1.6f, T.on_accent);
        gfx_line(x + 8.5f, y + 14, x + 15, y + 6.5f, 1.6f, T.on_accent);
    } else {
        gfx_round(x, y, 20, 20, 4, hover ? T.ctl_hover : T.field);
        gfx_round_border(x, y, 20, 20, 4, T.text2);
    }
}

/* barre de défilement fine (style superposé) */
void ui_scrollbar(int x, int y, int h, int total, int visible, int pos) {
    if (total <= visible || h < 20) return;
    int th = MAX(24, h * visible / total);
    int ty = y + (h - th) * pos / MAX(1, total - visible);
    gfx_round(x, ty, 4, th, 2, T.dark ? RGBA(255, 255, 255, 110) : RGBA(0, 0, 0, 100));
}

void ui_card(int x, int y, int w, int h) {
    gfx_round(x, y, w, h, 6, T.card);
    gfx_round_border(x, y, w, h, 6, T.card_border);
}

/* chevron : dir 0 droite, 1 bas, 2 gauche, 3 haut */
void ui_glyph_chevron(int x, int y, int dir, color c) {
    float s = 4;
    switch (dir) {
    case 0: gfx_line(x - s / 2, y - s, x + s / 2, y, 1.3f, c); gfx_line(x + s / 2, y, x - s / 2, y + s, 1.3f, c); break;
    case 1: gfx_line(x - s, y - s / 2, x, y + s / 2, 1.3f, c); gfx_line(x, y + s / 2, x + s, y - s / 2, 1.3f, c); break;
    case 2: gfx_line(x + s / 2, y - s, x - s / 2, y, 1.3f, c); gfx_line(x - s / 2, y, x + s / 2, y + s, 1.3f, c); break;
    default: gfx_line(x - s, y + s / 2, x, y - s / 2, 1.3f, c); gfx_line(x, y - s / 2, x + s, y + s / 2, 1.3f, c);
    }
}

void ui_glyph_x(int cx, int cy, int s, color c) {
    gfx_line(cx - s, cy - s, cx + s, cy + s, 1.1f, c);
    gfx_line(cx + s, cy - s, cx - s, cy + s, 1.1f, c);
}

/* ---------- champ d'une ligne ---------- */
void ledit_set(struct ledit *e, const char *s) {
    if (!e->max || e->max > 127) e->max = 127;
    strlcpy(e->buf, s, e->max + 1);
    e->len = strlen(e->buf);
    e->caret = e->len;
    e->sel = 0;
}
void ledit_select_stem(struct ledit *e) {
    int d = e->len;
    for (int i = e->len - 1; i > 0; i--) if (e->buf[i] == '.') { d = i; break; }
    e->sel = d; e->caret = d;
}
void ui_ledit(int x, int y, int w, int h, struct ledit *e, int focused) {
    if (e->secret) {                                /* mot de passe : un point par caractère */
        ui_field(x, y, w, h, "", focused, -1, NULL);
        struct rect old = gfx_get_clip(), r = { x + 4, y, w - 8, h };
        if (!rect_intersect(&r, old)) return;
        gfx_clip_rect(r);
        int step = 12, maxn = (w - 24) / step;
        int off = e->caret > maxn ? e->caret - maxn : 0;   /* longs mots de passe : on suit le curseur */
        for (int i = off; i < e->len; i++) gfx_circle(x + 14 + (i - off) * step, y + h / 2, 3, T.text);
        if (focused) gfx_fill(x + 9 + (e->caret - off) * step, y + (h - font_ui.height) / 2, 1, font_ui.height, T.text);
        gfx_clip_rect(old);
        return;
    }
    ui_field(x, y, w, h, e->buf, focused, e->caret, NULL);
    if (focused && e->sel > 0) {
        int sw = text_w_l1(&font_ui, e->buf, e->sel);
        int ty = y + (h - font_ui.height) / 2;
        if (sw < w - 20) {
            gfx_fill(x + 10, ty - 1, sw, font_ui.height + 2, T.accent);
            gfx_text_l1(&font_ui, x + 10, ty, T.on_accent, e->buf, e->sel);
        }
    }
}

/* catégorie d'un caractère pour le déplacement mot par mot : espace, lettre/chiffre, ponctuation */
int word_class(u8 c) {
    if (c <= ' ') return 0;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0xC0) return 1;
    return 2;
}
int word_left(const char *s, int p) {          /* début du mot précédent */
    while (p > 0 && !word_class(s[p - 1])) p--;
    if (p > 0) { int c = word_class(s[p - 1]); while (p > 0 && word_class(s[p - 1]) == c) p--; }
    return p;
}
int word_right(const char *s, int len, int p) {   /* début du mot suivant */
    if (p < len) { int c = word_class(s[p]); if (c) while (p < len && word_class(s[p]) == c) p++; }
    while (p < len && !word_class(s[p])) p++;
    return p;
}

/* presse-papiers texte commun à toutes les applications (Latin-1) */
static char clip_buf[16384];
static int clip_n;
int clip_seq;                                   /* incrémenté à chaque copie */
void clip_set(const char *s, int n) {
    if (n < 0) n = strlen(s);
    n = MIN(n, (int)sizeof clip_buf - 1);
    memcpy(clip_buf, s, n); clip_buf[n] = 0; clip_n = n; clip_seq++;
    cliphist_add(clip_buf, n);
}
const char *clip_get(int *n) { if (n) *n = clip_n; return clip_buf; }

void ledit_paste(struct ledit *e) {
    if (!e->max || e->max > 127) e->max = 127;
    if (e->sel) { memmove(e->buf, e->buf + e->sel, e->len - e->sel + 1); e->len -= e->sel; e->caret = 0; e->sel = 0; }
    int n; const char *c = clip_get(&n);
    for (int i = 0; i < n && e->len < e->max; i++) {
        u8 ch = c[i];
        if (ch == '\n' || ch == '\t') ch = ' ';
        if (ch < 32 || ch == 127) continue;
        memmove(e->buf + e->caret + 1, e->buf + e->caret, e->len - e->caret + 1);
        e->buf[e->caret++] = ch; e->len++;
    }
}

int ledit_key(struct ledit *e, struct key_event *k) {
    if (!e->max || e->max > 127) e->max = 127;
    if ((k->mods & MOD_CTRL) && !(k->mods & MOD_ALT)) {      /* mot par mot */
        int a = -1, b = -1;
        if (k->ch == 'a' || k->ch == 'A' || k->ch == 1) { e->sel = e->len; e->caret = e->len; return 1; }   /* tout sélectionner */
        if ((k->ch == 'c' || k->ch == 'x') && !e->secret) {             /* copier / couper la sélection */
            if (!e->sel) return 0;
            clip_set(e->buf, e->sel);
            if (k->ch == 'c') return 0;
            memmove(e->buf, e->buf + e->sel, e->len - e->sel + 1);
            e->len -= e->sel; e->caret = 0; e->sel = 0;
            return 1;
        }
        if (k->ch == 'v') { ledit_paste(e); return 1; }
        if (k->code == K_LEFT) { e->sel = 0; e->caret = word_left(e->buf, e->caret); return 1; }
        if (k->code == K_RIGHT) { e->sel = 0; e->caret = word_right(e->buf, e->len, e->caret); return 1; }
        if (k->code == K_BACK) { a = word_left(e->buf, e->caret); b = e->caret; }
        if (k->code == K_DEL) { a = e->caret; b = word_right(e->buf, e->len, e->caret); }
        if (a >= 0) {
            if (e->sel) { a = 0; b = MAX(b, e->sel); e->sel = 0; }
            memmove(e->buf + a, e->buf + b, e->len - b + 1);
            e->len -= b - a; e->caret = a;
            return 1;
        }
    }
    if (e->sel) {
        int s = e->sel;
        e->sel = 0;
        if (k->code == K_BACK || k->code == K_DEL || (k->ch >= 32 && k->ch != 127 && !CTRL_ONLY(k))) {
            memmove(e->buf, e->buf + s, e->len - s + 1);
            e->len -= s; e->caret = 0;
            if (k->code == K_BACK || k->code == K_DEL) return 1;
        } else if (k->code == K_LEFT || k->code == K_HOME) { e->caret = 0; return 1; }
    }
    switch (k->code) {
    case K_LEFT: if (e->caret > 0) e->caret--; return 1;
    case K_RIGHT: if (e->caret < e->len) e->caret++; return 1;
    case K_HOME: e->caret = 0; return 1;
    case K_END: e->caret = e->len; return 1;
    case K_DEL:
        if (e->caret < e->len) { memmove(e->buf + e->caret, e->buf + e->caret + 1, e->len - e->caret); e->len--; }
        return 1;
    case K_BACK:
        if (e->caret > 0) { memmove(e->buf + e->caret - 1, e->buf + e->caret, e->len - e->caret + 1); e->caret--; e->len--; }
        return 1;
    }
    if (k->ch >= 32 && k->ch != 127 && !CTRL_ONLY(k) && e->len < e->max) {
        memmove(e->buf + e->caret + 1, e->buf + e->caret, e->len - e->caret + 1);
        e->buf[e->caret++] = k->ch;
        e->len++;
        return 1;
    }
    return 0;
}
