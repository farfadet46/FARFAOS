/* mod_pdf.c - Lecteur PDF : fenêtre, défilement continu des pages, zoom, rotation, recherche,
 * copie du texte d'une page. Le dessin des pages est fait par mod_pdfrender.c, une page à la fois
 * pendant les temps morts (les dernières pages dessinées sont gardées en mémoire). */
#include "pdf.h"

#define TOOL_H 48
#define GAP 14
#define NCACHE 6
#define MAXFILE (96 << 20)
enum { B_NONE, B_OPEN, B_PREV, B_NEXT, B_PAGE, B_ZOUT, B_ZIN, B_FITW, B_FITP, B_ROT, B_FIND, NB };
enum { M_OPEN = 1, M_CLOSE, M_COPY, M_FIND, M_FINDNEXT, M_ZIN, M_ZOUT, M_Z100, M_FITW, M_FITP, M_ROTR, M_ROTL,
       M_FIRST, M_PREV, M_NEXT, M_LAST, M_GOTO, M_ABOUT, M_PROPS };

struct pcache { int page, rot, w, h; float zoom; u32 *px; u32 used; };
struct pview {
    struct window *win;
    struct pdoc *doc;
    char name[FS_NAME];
    int entry, dir;
    float zoom; int fit, rot;
    int *ptop; int total, maxw;                     /* position de chaque page (pixels), hauteur et largeur totales */
    int scroll, scrollx, lastw, lasth;
    struct pcache cache[NCACHE]; u32 tick;
    int hover, drag, dx0, dy0, sx0, sy0;
    char find[64]; int find_page;
    struct menubar mb;
};

/* ---------- mise en page ---------- */
static float pw_pt(struct pview *v, int p) { float w, h; pdf_page_size(v->doc, p, v->rot, &w, &h); return w; }
static float ph_pt(struct pview *v, int p) { float w, h; pdf_page_size(v->doc, p, v->rot, &w, &h); return h; }
static int vw(struct pview *v) { return CW(v->win); }
static int vh(struct pview *v) { return CH(v->win) - TOOL_H; }
static int cur_page(struct pview *v) {
    if (!v->doc) return 0;
    int y = v->scroll + vh(v) / 3, lo = 0, hi = v->doc->npages - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (v->ptop[m] <= y) lo = m; else hi = m - 1; }
    return lo;
}
static void layout(struct pview *v) {
    if (!v->doc) return;
    int n = v->doc->npages;
    if (!v->ptop) v->ptop = kalloc_try((n + 1) * sizeof(int));
    if (!v->ptop) return;
    int cp = v->lastw ? cur_page(v) : 0;
    float rel = 0;
    if (v->lastw && v->ptop[cp + 1] > v->ptop[cp]) rel = (float)(v->scroll - v->ptop[cp]) / (v->ptop[cp + 1] - v->ptop[cp]);
    if (v->fit) {
        float mw = 1, mh = 1;
        for (int p = 0; p < n && p < 300; p++) { mw = MAX(mw, pw_pt(v, p)); mh = MAX(mh, ph_pt(v, p)); }
        v->zoom = (vw(v) - 2 * GAP - 14) / mw;
        if (v->fit == 2) v->zoom = MIN(v->zoom, (vh(v) - 2 * GAP) / mh);
    }
    v->zoom = MAX(0.1f, MIN(v->zoom, 5.0f));
    int y = GAP; v->maxw = 0;
    for (int p = 0; p < n; p++) {
        v->ptop[p] = y;
        y += (int)(ph_pt(v, p) * v->zoom + 0.5f) + GAP;
        v->maxw = MAX(v->maxw, (int)(pw_pt(v, p) * v->zoom + 0.5f));
    }
    v->ptop[n] = y;
    v->total = y;
    if (v->lastw) v->scroll = v->ptop[cp] + (int)(rel * (v->ptop[cp + 1] - v->ptop[cp]));
    v->lastw = vw(v); v->lasth = vh(v);
}
static void clamp_scroll(struct pview *v) {
    v->scroll = CLAMP(v->scroll, 0, MAX(0, v->total - vh(v)));
    v->scrollx = CLAMP(v->scrollx, 0, MAX(0, v->maxw + 2 * GAP - vw(v)));
}
static void go_page(struct pview *v, int p) {
    if (!v->doc) return;
    p = CLAMP(p, 0, v->doc->npages - 1);
    v->scroll = v->ptop[p] - GAP;
    clamp_scroll(v);
    win_invalidate(v->win);
}
static void cache_clear(struct pview *v) {
    for (int k = 0; k < NCACHE; k++) { kfree(v->cache[k].px); v->cache[k].px = NULL; }
}
static void set_zoom(struct pview *v, float z, int fit) {
    v->fit = fit;
    if (!fit) v->zoom = MAX(0.1f, MIN(z, 5.0f));
    layout(v); clamp_scroll(v);
    win_invalidate(v->win);
}
static struct pcache *cached(struct pview *v, int p) {
    for (int k = 0; k < NCACHE; k++) {
        struct pcache *c = &v->cache[k];
        if (c->px && c->page == p && c->rot == v->rot && c->zoom == v->zoom) { c->used = ++v->tick; return c; }
    }
    return NULL;
}
static void update_title(struct pview *v) {
    char t[160], u[200];
    if (v->doc) sprintf(t, "%s - Lecteur PDF", v->name); else strcpy(t, "Lecteur PDF");
    int k = 0;
    for (const char *s = t; *s && k < (int)sizeof u - 3; s++) {
        u8 c = *s;
        if (c < 0x80) u[k++] = c; else { u[k++] = 0xC0 | c >> 6; u[k++] = 0x80 | (c & 63); }
    }
    u[k] = 0;
    win_set_title(v->win, u);
}

/* ---------- ouverture ---------- */
static void load(struct pview *v, int e) {
    int n = 0;
    u8 *b = fs_load(e, MAXFILE, &n);
    if (!b) { msgbox(v->win, "Lecteur PDF", fs_err == E_BIG ? "Ce fichier est trop grand (96 Mo au plus)." : fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    char err[200];
    struct pdoc *d = pdf_open(b, n, err);
    if (!d) { msgbox(v->win, "Lecteur PDF", err, MB_OK, NULL, NULL); return; }
    cache_clear(v);
    if (v->doc) pdf_close(v->doc);
    kfree(v->ptop); v->ptop = NULL;
    v->doc = d; v->entry = e; v->dir = FE(e)->parent;
    strlcpy(v->name, FE(e)->name, sizeof v->name);
    v->rot = 0; v->fit = 1; v->scroll = v->scrollx = 0; v->lastw = 0; v->find_page = -1;
    layout(v);
    update_title(v);
    win_invalidate(v->win);
}
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    struct pview *v = ctx;
    if (!ok || !v->win) return;
    int e = fs_find(dir, name);
    if (e >= 0) load(v, e);
}
static void ask_open(struct pview *v) { filedlg(v->win, 0, v->doc ? v->dir : user_dir(UD_DOCS), "", open_cb, v); }

/* ---------- texte : copie et recherche ---------- */
static char *page_text(struct pview *v, int p, int *n) {
    struct prender r; memset(&r, 0, sizeof r);
    if (pdf_render(v->doc, p, 1, 0, &r, 1, 0) < 0) { kfree(r.text); return NULL; }
    *n = r.tlen;
    return r.text;
}
static void copy_text(struct pview *v) {
    if (!v->doc) return;
    int p = cur_page(v), n = 0;
    char *t = page_text(v, p, &n);
    char m[80];
    if (!t || !n) { kfree(t); show_toast("Cette page ne contient pas de texte (image scann\xc3\xa9""e ?)"); return; }
    clip_set(t, n);
    kfree(t);
    sprintf(m, "Texte de la page %d copi\xc3\xa9", p + 1);
    show_toast(m);
}
static u8 lc(u8 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
    switch (c) {                                    /* sans les accents */
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: return 'a';
    case 0xE8: case 0xE9: case 0xEA: case 0xEB: return 'e';
    case 0xEC: case 0xED: case 0xEE: case 0xEF: return 'i';
    case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: return 'o';
    case 0xF9: case 0xFA: case 0xFB: case 0xFC: return 'u';
    case 0xE7: return 'c';
    }
    return c;
}
static int contains(const char *t, int n, const char *w) {
    int l = strlen(w);
    for (int i = 0; i + l <= n; i++) {
        int j = 0;
        while (j < l && lc(t[i + j]) == lc(w[j])) j++;
        if (j == l) return 1;
    }
    return 0;
}
static void find_next(struct pview *v) {
    if (!v->doc || !v->find[0]) return;
    int n = v->doc->npages, start = v->find_page >= 0 ? v->find_page + 1 : cur_page(v);
    for (int k = 0; k < n; k++) {
        int p = (start + k) % n, len;
        char *t = page_text(v, p, &len);
        int ok = t && contains(t, len, v->find);
        kfree(t);
        if (ok) {
            char m[120], u[160];
            sprintf(m, "\xab %s \xbb : page %d", v->find, p + 1);
            int q = 0;
            for (const char *s = m; *s && q < (int)sizeof u - 3; s++) { u8 c = *s; if (c < 0x80) u[q++] = c; else { u[q++] = 0xC0 | c >> 6; u[q++] = 0x80 | (c & 63); } }
            u[q] = 0;
            show_toast(u);
            v->find_page = p;
            go_page(v, p);
            return;
        }
    }
    v->find_page = -1;
    show_toast("Texte introuvable dans le document");
}
static void find_cb(int ok, const char *text, void *ctx) {
    struct pview *v = ctx;
    if (!ok || !text[0] || !v->win) return;
    strlcpy(v->find, text, sizeof v->find);
    v->find_page = -1;
    find_next(v);
}
static void goto_cb(int ok, const char *text, void *ctx) {
    struct pview *v = ctx;
    if (!ok || !v->win) return;
    int n = 0;
    for (const char *p = text; *p >= '0' && *p <= '9'; p++) n = n * 10 + *p - '0';
    if (n > 0) go_page(v, n - 1);
}

/* ---------- dessin ---------- */
static const char *btn_lbl[NB] = { "", "Ouvrir", "<", ">", "", "-", "+", "Largeur", "Page enti\xc3\xa8re", "Tourner", "Rechercher" };
static int btn_x(struct pview *v, int b) {
    static const int x[NB] = { 0, 12, 112, 150, 192, 300, 404, 452, 538, 652, 0 };
    return b == B_FIND ? vw(v) - 122 : x[b];
}
static int btn_w(int b) { static const int w[NB] = { 0, 88, 34, 34, 100, 34, 34, 80, 108, 84, 110 }; return w[b]; }
static int btn_hit(struct pview *v, int mx, int my) {
    if (my < 7 || my >= 41) return B_NONE;
    for (int b = 1; b < NB; b++) if (mx >= btn_x(v, b) && mx < btn_x(v, b) + btn_w(b)) return b;
    return B_NONE;
}
static void draw(struct window *w) {
    struct pview *v = w->data;
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    if (v->doc && (v->lastw != vw(v) || v->lasth != vh(v))) { layout(v); clamp_scroll(v); }
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.win, 12);
    for (int b = 1; b < NB; b++) {
        if (b == B_PAGE) {
            char t[40];
            if (v->doc) sprintf(t, "%d / %d", cur_page(v) + 1, v->doc->npages); else strcpy(t, "-");
            ui_button(x + btn_x(v, b), y + 7, btn_w(b), 34, t, v->hover == b ? UI_HOVER : 0);
            continue;
        }
        if (b == B_FIND && W < 900) continue;
        int f = v->hover == b ? UI_HOVER : 0;
        if (!v->doc && b != B_OPEN) f = UI_OFF;
        if (b == B_FITW && v->fit == 1) f |= UI_ACCENT;
        if (b == B_FITP && v->fit == 2) f |= UI_ACCENT;
        ui_button(x + btn_x(v, b), y + 7, btn_w(b), 34, btn_lbl[b], f);
    }
    char z[16]; sprintf(z, "%d %%", v->doc ? (int)(v->zoom * 100 + 0.5f) : 100);
    gfx_text(&font_ui, x + 370 - text_w(&font_ui, z) / 2, y + 16, T.text2, z);
    int vy = y + TOOL_H, vhh = vh(v);
    gfx_fill(x, vy, W, vhh, T.dark ? 0xFF2B2D31 : 0xFFE4E7EC);
    gfx_fill(x, vy, W, 1, T.sep);
    if (!v->doc) {
        const char *m = "Ouvrez un document PDF (Ctrl+O), ou double-cliquez sur un fichier .pdf.";
        gfx_text(&font_ui, x + (W - text_w(&font_ui, m)) / 2, vy + vhh / 2 - 10, T.text2, m);
        return;
    }
    struct rect old = gfx_get_clip(), r = { x, vy + 1, W, vhh - 1 };
    if (rect_intersect(&r, old)) gfx_clip_rect(r); else return;
    int n = v->doc->npages, lo = 0, hi = n - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (v->ptop[m] <= v->scroll) lo = m; else hi = m - 1; }
    for (int p = lo; p < n && v->ptop[p] < v->scroll + vhh; p++) {
        int pw = (int)(pw_pt(v, p) * v->zoom + 0.5f), ph = v->ptop[p + 1] - v->ptop[p] - GAP;
        int px = x + MAX(GAP, (W - pw) / 2) - v->scrollx, py = vy + v->ptop[p] - v->scroll;
        gfx_fill(px - 1, py - 1, pw + 2, ph + 2, T.dark ? 0xFF15161A : 0xFFB8BEC8);
        struct pcache *c = cached(v, p);
        if (c) gfx_blit(c->px, c->w, c->h, px, py, 255);
        else {
            gfx_fill(px, py, pw, ph, 0xFFFFFFFF);
            const char *m = "Chargement...";
            gfx_text(&font_ui, px + (pw - text_w(&font_ui, m)) / 2, py + MIN(ph / 2, 60), 0xFF8A8F98, m);
        }
    }
    gfx_clip_rect(old);
    ui_scrollbar(x + W - 12, vy + 4, vhh - 8, v->total, vhh, v->scroll);
}

/* une page visible pas encore dessinée : on la dessine (une seule par tour) */
static void poll(struct window *w) {
    struct pview *v = w->data;
    if (!v->doc || !v->ptop || v->lastw != vw(v)) return;
    int n = v->doc->npages, best = -1, bestd = 1 << 30, mid = v->scroll + vh(v) / 2;
    for (int p = 0; p < n; p++) {
        if (v->ptop[p + 1] < v->scroll || v->ptop[p] > v->scroll + vh(v)) continue;
        if (cached(v, p)) continue;
        int d = v->ptop[p] - mid; if (d < 0) d = -d;
        if (d < bestd) { bestd = d; best = p; }
    }
    if (best < 0) return;
    struct prender r; memset(&r, 0, sizeof r);
    if (pdf_render(v->doc, best, v->zoom, v->rot, &r, 0, 1) < 0 || !r.px) {
        r.w = (int)(pw_pt(v, best) * v->zoom + 0.5f); r.h = v->ptop[best + 1] - v->ptop[best] - GAP;
        r.px = kalloc_try(MAX(1, r.w * r.h) * 4);     /* page impossible à dessiner : blanche */
        if (!r.px) return;
        for (int k = 0; k < r.w * r.h; k++) r.px[k] = 0xFFFFFFFF;
    }
    int slot = 0;
    for (int k = 0; k < NCACHE; k++) {
        if (!v->cache[k].px) { slot = k; break; }
        if (v->cache[k].used < v->cache[slot].used) slot = k;
    }
    kfree(v->cache[slot].px);
    v->cache[slot] = (struct pcache){ best, v->rot, r.w, r.h, v->zoom, r.px, ++v->tick };
    win_invalidate(w);
}

/* ---------- commandes ---------- */
static void do_cmd(struct pview *v, int id) {
    int has = v->doc != NULL;
    switch (id) {
    case M_OPEN: ask_open(v); break;
    case M_CLOSE: win_close(v->win); break;
    case M_COPY: copy_text(v); break;
    case M_FIND: if (has) inputbox(v->win, "Rechercher", "Texte \xc3\xa0 chercher dans le document :", v->find, find_cb, v); break;
    case M_FINDNEXT: if (has) { if (v->find[0]) find_next(v); else do_cmd(v, M_FIND); } break;
    case M_ZIN: if (has) set_zoom(v, v->zoom * 1.25f, 0); break;
    case M_ZOUT: if (has) set_zoom(v, v->zoom / 1.25f, 0); break;
    case M_Z100: if (has) set_zoom(v, 96.0f / 72, 0); break;
    case M_FITW: if (has) set_zoom(v, v->zoom, 1); break;
    case M_FITP: if (has) set_zoom(v, v->zoom, 2); break;
    case M_ROTR: case M_ROTL:
        if (!has) break;
        v->rot = (v->rot + (id == M_ROTR ? 90 : 270)) % 360;
        layout(v); clamp_scroll(v); win_invalidate(v->win);
        break;
    case M_FIRST: go_page(v, 0); break;
    case M_PREV: if (has) go_page(v, cur_page(v) - 1); break;
    case M_NEXT: if (has) go_page(v, cur_page(v) + 1); break;
    case M_LAST: if (has) go_page(v, v->doc->npages - 1); break;
    case M_GOTO: if (has) inputbox(v->win, "Aller \xc3\xa0 la page", "Num\xc3\xa9ro de la page :", "", goto_cb, v); break;
    case M_PROPS:
        if (has) {
            char b[400]; float w, h; pdf_page_size(v->doc, cur_page(v), 0, &w, &h);
            sprintf(b, "%s%s%sPages : %d\nFormat : %d x %d mm\nTaille du fichier : %d Ko%s", v->doc->title[0] ? "Titre : " : "", v->doc->title,
                    v->doc->title[0] ? "\n" : "", v->doc->npages, (int)(w * 25.4f / 72 + 0.5f), (int)(h * 25.4f / 72 + 0.5f), v->doc->len / 1024,
                    v->doc->crypt ? "\nDocument chiffr\xc3\xa9 (ouvert sans mot de passe)" : "");
            msgbox(v->win, "Propri\xc3\xa9t\xc3\xa9s du document", b, MB_OK, NULL, NULL);
        }
        break;
    case M_ABOUT:
        msgbox(v->win, "Lecteur PDF", "Lecteur PDF de FarfaOS.\n\nPolices TrueType, OpenType, CFF, Type 1 et Type 3, images JPEG et "
               "compress\xc3\xa9""es, d\xc3\xa9grad\xc3\xa9s, documents chiffr\xc3\xa9s sans mot de passe. Les polices absentes du fichier "
               "sont remplac\xc3\xa9""es par Liberation (licence SIL OFL). Contours des glyphes : stb_truetype (domaine public).\n\n"
               "Non pris en charge : formulaires \xc3\xa0 remplir, annotations, images JBIG2 et JPEG 2000, chiffrement AES-256.", MB_OK, NULL, NULL);
        break;
    }
}
static struct menu_item m_file[] = { { "Ouvrir...\tCtrl+O", M_OPEN, 0 }, { "Propri\xc3\xa9t\xc3\xa9s du document", M_PROPS, 0 }, { "", 0, MI_SEP }, { "Fermer\tCtrl+W", M_CLOSE, 0 } };
static struct menu_item m_edit[] = { { "Copier le texte de la page\tCtrl+C", M_COPY, 0 }, { "", 0, MI_SEP },
    { "Rechercher...\tCtrl+F", M_FIND, 0 }, { "Suivant\tF3", M_FINDNEXT, 0 } };
static struct menu_item m_view[] = { { "Zoom avant\t+", M_ZIN, 0 }, { "Zoom arri\xc3\xa8re\t-", M_ZOUT, 0 }, { "Taille r\xc3\xa9""elle\tCtrl+1", M_Z100, 0 },
    { "Largeur de la page\tCtrl+0", M_FITW, 0 }, { "Page enti\xc3\xa8re", M_FITP, 0 }, { "", 0, MI_SEP },
    { "Tourner \xc3\xa0 droite\tCtrl+R", M_ROTR, 0 }, { "Tourner \xc3\xa0 gauche", M_ROTL, 0 } };
static struct menu_item m_go[] = { { "Premi\xc3\xa8re page\tD\xc3\xa9""but", M_FIRST, 0 }, { "Page pr\xc3\xa9""c\xc3\xa9""dente\tPg pr\xc3\xa9""c.", M_PREV, 0 },
    { "Page suivante\tPg suiv.", M_NEXT, 0 }, { "Derni\xc3\xa8re page\tFin", M_LAST, 0 }, { "", 0, MI_SEP }, { "Aller \xc3\xa0 la page...\tCtrl+G", M_GOTO, 0 } };
static struct menu_item m_help[] = { { "\xc3\x80 propos du Lecteur PDF", M_ABOUT, 0 } };
static struct mbar_menu bar[] = { { "Fichier", m_file, 4 }, { "\xc3\x89""dition", m_edit, 4 }, { "Affichage", m_view, 8 },
    { "Aller", m_go, 6 }, { "Aide", m_help, 1 } };
static void menu_cb(int id, void *ctx) { struct window *w = ctx; if (w && w->data) do_cmd(w->data, id); }

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    struct pview *v = w->data;
    if (ev == EV_MOVE) {
        int h = btn_hit(v, mx, my), r = h != v->hover;
        v->hover = h;
        if (v->drag && (arg & 1)) { v->scroll = v->sy0 - (my - v->dy0); v->scrollx = v->sx0 - (mx - v->dx0); clamp_scroll(v); return 1; }
        if (!(arg & 1)) v->drag = 0;
        return r;
    }
    if (ev == EV_LEAVE) { v->hover = 0; return 1; }
    if (ev == EV_UP) { v->drag = 0; return 0; }
    if (ev == EV_WHEEL) {
        if (!v->doc) return 0;
        if (kbd_mods() & MOD_CTRL) { do_cmd(v, arg > 0 ? M_ZIN : M_ZOUT); return 1; }
        v->scroll -= arg * 70; clamp_scroll(v);
        return 1;
    }
    if (ev == EV_RDOWN && v->doc && my >= TOOL_H) {
        static struct menu_item cm[] = { { "Copier le texte de la page", M_COPY, 0 }, { "", 0, MI_SEP }, { "Zoom avant", M_ZIN, 0 },
            { "Zoom arri\xc3\xa8re", M_ZOUT, 0 }, { "Largeur de la page", M_FITW, 0 }, { "", 0, MI_SEP }, { "Tourner \xc3\xa0 droite", M_ROTR, 0 } };
        menu_open(CX(w) + mx, CY(w) + my, cm, 7, menu_cb, w);
        return 0;
    }
    if (ev != EV_DOWN) return 0;
    switch (btn_hit(v, mx, my)) {
    case B_OPEN: do_cmd(v, M_OPEN); return 1;
    case B_PREV: do_cmd(v, M_PREV); return 1;
    case B_NEXT: do_cmd(v, M_NEXT); return 1;
    case B_PAGE: do_cmd(v, M_GOTO); return 1;
    case B_ZOUT: do_cmd(v, M_ZOUT); return 1;
    case B_ZIN: do_cmd(v, M_ZIN); return 1;
    case B_FITW: do_cmd(v, M_FITW); return 1;
    case B_FITP: do_cmd(v, M_FITP); return 1;
    case B_ROT: do_cmd(v, M_ROTR); return 1;
    case B_FIND: if (CW(w) >= 900) do_cmd(v, M_FIND); return 1;
    }
    if (my >= TOOL_H && v->doc) {
        if (mx >= CW(w) - 14) {                     /* barre de défilement */
            v->scroll = (int)((long long)(my - TOOL_H) * v->total / MAX(1, vh(v))) - vh(v) / 2;
            clamp_scroll(v);
            return 1;
        }
        v->drag = 1; v->dx0 = mx; v->dy0 = my; v->sx0 = v->scrollx; v->sy0 = v->scroll;
    }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    struct pview *v = w->data;
    if (CTRL_ONLY(k)) {
        switch (k->ch) {
        case 'o': do_cmd(v, M_OPEN); return;
        case 'w': do_cmd(v, M_CLOSE); return;
        case 'c': do_cmd(v, M_COPY); return;
        case 'f': do_cmd(v, M_FIND); return;
        case 'g': do_cmd(v, M_GOTO); return;
        case 'r': do_cmd(v, M_ROTR); return;
        case '0': case 0xE0: do_cmd(v, M_FITW); return;
        case '1': case '&': do_cmd(v, M_Z100); return;
        }
        return;
    }
    if (!v->doc) { if (k->code == K_ESC) win_close(w); return; }
    switch (k->code) {
    case K_DOWN: v->scroll += 50; break;
    case K_UP: v->scroll -= 50; break;
    case K_LEFT: if (v->maxw > vw(v)) v->scrollx -= 50; else { do_cmd(v, M_PREV); return; } break;
    case K_RIGHT: if (v->maxw > vw(v)) v->scrollx += 50; else { do_cmd(v, M_NEXT); return; } break;
    case K_PGDN: v->scroll += vh(v) - 40; break;
    case K_PGUP: v->scroll -= vh(v) - 40; break;
    case K_HOME: v->scroll = 0; break;
    case K_END: v->scroll = v->total; break;
    case K_F3: do_cmd(v, M_FINDNEXT); return;
    default:
        if (k->ch == '+' || k->ch == '=') { do_cmd(v, M_ZIN); return; }
        if (k->ch == '-' || k->ch == '6') { do_cmd(v, M_ZOUT); return; }
        if (k->ch == ' ') { v->scroll += (k->mods & MOD_SHIFT) ? -(vh(v) - 40) : vh(v) - 40; break; }
        return;
    }
    clamp_scroll(v);
    win_invalidate(w);
}
static int close(struct window *w) {
    struct pview *v = w->data;
    cache_clear(v);
    if (v->doc) pdf_close(v->doc);
    kfree(v->ptop);
    v->win = NULL;
    kfree(v);
    w->data = NULL;
    return 1;
}
static void tick(struct window *w) { (void)w; }
static const struct winops ops = { draw, mouse, key, close, tick, poll, NULL };

void pdfview_open(int e) {
    struct pview *v = kalloc_try(sizeof *v);
    if (!v) { msgbox(NULL, "Lecteur PDF", "M\xc3\xa9moire insuffisante.", MB_OK, NULL, NULL); return; }
    v->entry = -1; v->fit = 1; v->zoom = 1; v->find_page = -1;
    v->win = win_create(APP_PDF, "Lecteur PDF", IC_PDF, MIN(900, scr_w - 60), MIN(760, scr_h - TASKBAR_H - 20 - MBAR_H), &ops, v);
    if (!v->win) { kfree(v); return; }
    v->win->resizable = 1; v->win->minw = 480; v->win->minh = 320;
    v->mb = (struct menubar){ bar, 5, menu_cb, NULL, v->win, -1, -1 };
    v->win->mbar = &v->mb; v->win->h += MBAR_H; v->win->minh += MBAR_H;
    if (e >= 0) load(v, e);
}
