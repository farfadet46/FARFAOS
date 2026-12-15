/* app_taskmgr.c - Gestionnaire des tâches : applications ouvertes et performances */
#include "ui.h"

#define NAV_W 200
#define HIST 60
#define ROW 34
extern u32 _kernel_end;

/* ---------- mesures (appelées chaque seconde par le bureau) ---------- */
static u8 cpu_h[HIST], mem_h[HIST], dsk_h[HIST];   /* historiques en % */
static u32 dsk_kbs_h[HIST];
static int nsamp;
static u32 cpu_pct, cpu_mhz, dsk_kbs, dsk_peak = 64;
static u64 last_tsc, last_idle;
static u32 last_ms, last_rd, last_wr;

static u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static u32 mem_total_kb(void) { return ram_kb; }
static u32 mem_used_kb(void) { return ((u32)&_kernel_end - 0x8000) / 1024 + 640 / 10 + heap_used() / 1024; }
static void push(u8 *h, u32 v) { memmove(h, h + 1, HIST - 1); h[HIST - 1] = MIN(v, 100); }

static struct { struct window *win; int page, sel, hover, perf, n; int apps[NAPPS_ALL]; } M;

void tm_sample(void) {
    u64 t = rdtsc(), idle = idle_cycles;
    u32 ms = now_ms;
    if (last_tsc && ms > last_ms) {
        u32 tot = (u32)((t - last_tsc) >> 10), id = (u32)((idle - last_idle) >> 10);
        cpu_pct = tot ? 100 - MIN(100, id * 100 / tot) : 0;
        cpu_mhz = tot / (ms - last_ms) * 1024 / 1000;
        u32 sect = (disk_sectors_read - last_rd) + (disk_sectors_written - last_wr);
        dsk_kbs = sect / 2 * 1000 / (ms - last_ms);
        push(cpu_h, cpu_pct);
        push(mem_h, mem_used_kb() * 100 / mem_total_kb());
        memmove(dsk_kbs_h, dsk_kbs_h + 1, (HIST - 1) * 4); dsk_kbs_h[HIST - 1] = dsk_kbs;
        dsk_peak = 64;
        for (int i = 0; i < HIST; i++) dsk_peak = MAX(dsk_peak, dsk_kbs_h[i]);
        for (int i = 0; i < HIST; i++) dsk_h[i] = dsk_kbs_h[i] * 100 / dsk_peak;
        if (nsamp < HIST) nsamp++;
    }
    last_tsc = t; last_idle = idle; last_ms = ms;
    last_rd = disk_sectors_read; last_wr = disk_sectors_written;
    if (M.win && !M.win->min) win_invalidate(M.win);
}

/* ---------- dessin ---------- */
static void graph(int x, int y, int w, int h, const u8 *v, color c, int grid) {
    gfx_fill(x, y, w, h, T.dark ? HEX(0x1C1C1C) : HEX(0xFFFFFF));
    if (grid) {
        for (int i = 1; i < 10; i++) gfx_fill(x + w * i / 10, y, 1, h, T.dark ? RGBA(255, 255, 255, 12) : RGBA(0, 0, 0, 12));
        for (int i = 1; i < 5; i++) gfx_fill(x, y + h * i / 5, w, 1, T.dark ? RGBA(255, 255, 255, 12) : RGBA(0, 0, 0, 12));
    }
    int n = MAX(2, nsamp);
    float px = 0, py = 0;
    for (int i = HIST - n; i < HIST; i++) {
        float gx = x + (float)(w - 1) * (i - (HIST - n)) / (n - 1) * n / HIST + (float)(w - 1) * (HIST - n) / HIST;
        float gy = y + h - 1 - (float)(h - 2) * v[i] / 100;
        /* surface sous la courbe */
        int top = (int)gy;
        if (i > HIST - n) {
            for (int sx = (int)px; sx < (int)gx; sx++) {
                float t = (gx - px) > 0 ? (sx - px) / (gx - px) : 0;
                int yy = (int)(py + (gy - py) * t);
                gfx_fill(sx, yy, 1, y + h - yy, ALPHA(c, 40));
            }
            gfx_line(px, py, gx, gy, 1.6f, c);
        }
        (void)top;
        px = gx; py = gy;
    }
    gfx_round_border(x, y, w, h, 2, ALPHA(c, 160));
}

static void stat(int x, int y, const char *label, const char *value) {
    gfx_text(&font_sm, x, y, T.text2, label);
    gfx_text(&font_title, x, y + 16, T.text, value);
}

static const char *state_of(int app) {
    struct window *f = win_focused();
    struct window *w = win_find_app(app);
    if (!w) return "";
    if (f && (f->app == app || (f->owner && f->owner->app == app))) return "Actif";
    return !w->min ? "En arri\xc3\xa8re-plan" : "R\xc3\xa9""duit";
}

static void build(void) {
    M.n = 0;
    for (int a = 0; a < NAPPS_ALL; a++) if (win_count_app(a) > 0) M.apps[M.n++] = a;
    if (M.sel >= M.n) M.sel = M.n - 1;
}

static void page_procs(struct window *w, int x, int y, int cw, int ch) {
    build();
    gfx_text(&font_title, x, y + 12, T.text, "Processus");
    int bx = x + cw - 140;
    ui_button(bx, y + 8, 124, 32, "Fin de t\xc3\xa2""che", (M.sel >= 0 ? (M.hover == 50 ? UI_HOVER : 0) : UI_OFF));
    int ty = y + 56;
    int c_state = x + cw - 330, c_win = x + cw - 180, c_mem = x + cw - 90;
    gfx_text(&font_sm, x + 40, ty, T.text2, "Nom");
    gfx_text(&font_sm, c_state, ty, T.text2, "\xc3\x89tat");
    gfx_text(&font_sm, c_win, ty, T.text2, "Fen\xc3\xaatres");
    gfx_text(&font_sm, c_mem, ty, T.text2, "M\xc3\xa9moire");
    gfx_fill(x, ty + 20, cw - 16, 1, T.sep);
    int ry = ty + 26;
    char s[48];
    sprintf(s, "Applications (%d)", M.n);
    gfx_text(&font_uib, x + 8, ry + 6, T.text, s);
    ry += 30;
    for (int i = 0; i < M.n; i++, ry += ROW) {
        int a = M.apps[i];
        if (M.sel == i) gfx_round(x, ry, cw - 16, ROW - 2, 4, T.sel);
        else if (M.hover == 100 + i) gfx_round(x, ry, cw - 16, ROW - 2, 4, T.hover);
        gfx_blit(icon(app_icon(a), 16), 16, 16, x + 12, ry + 8, 255);
        struct window *aw = win_find_app(a);
        char t[140];
        strlcpy(t, app_name(a), sizeof t);
        if (aw && strcmp(aw->title, app_name(a))) { strlcat(t, " \xe2\x80\x94 ", sizeof t); strlcat(t, aw->title, sizeof t); }
        gfx_text_ul(&font_ui, x + 40, ry + 8, T.text, t, c_state - x - 56);
        gfx_text(&font_ui, c_state, ry + 8, T.text2, state_of(a));
        sprintf(s, "%d", win_count_app(a));
        gfx_text(&font_ui, c_win, ry + 8, T.text2, s);
        u32 m = a == APP_NOTEPAD ? notepad_mem() : a == APP_PAINT ? paint_mem() : a == APP_TERM ? term_mem() :
                a == APP_SETTINGS ? settings_mem() : 0;          /* mémoire prise dans le tas */
        if (!m) strcpy(s, "\xe2\x80\x94");
        else if (m < 1024 * 1024) sprintf(s, "%u Ko", (m + 1023) / 1024);
        else sprintf(s, "%u,%u Mo", m / 1048576, m % 1048576 * 10 / 1048576);
        gfx_text(&font_ui, c_mem, ry + 8, T.text2, s);
    }
    if (!M.n) { gfx_text(&font_ui, x + 40, ry + 8, T.text3, "Aucune application ouverte."); ry += ROW; }
    ry += 12;
    gfx_text(&font_uib, x + 8, ry + 6, T.text, "Processus syst\xc3\xa8me");
    ry += 30;
    struct { const char *n; u32 kb; } sys[] = {
        { "Noyau FarfaOS (32 bits)", ((u32)&_kernel_end - 0x8000) / 1024 },
        { "Bureau et gestionnaire de fen\xc3\xaatres", (u32)screen_w * screen_h * 8 / 1024 },
        { "Syst\xc3\xa8me de fichiers FarfaFS", 16 + 14 + 32 + 512 },
        { "Pilotes clavier, souris, disque et \xc3\xa9""cran", 64 },
        { "Polices et ic\xc3\xb4nes", (142142 + 166912) / 1024 },
    };
    for (unsigned i = 0; i < sizeof sys / sizeof sys[0] && ry + ROW < CY(w) + CH(w); i++, ry += ROW) {
        gfx_blit(icon(IC_SETTINGS, 16), 16, 16, x + 12, ry + 8, 200);
        gfx_text(&font_ui, x + 40, ry + 8, T.text, sys[i].n);
        gfx_text(&font_ui, c_state, ry + 8, T.text2, "En cours");
        sprintf(s, "%u Ko", sys[i].kb);
        gfx_text(&font_ui, c_mem, ry + 8, T.text2, s);
    }
}

static void up_time(char *s) {
    u32 sec = ticks * 10 / 182;
    sprintf(s, "%u:%02u:%02u", sec / 3600, sec / 60 % 60, sec % 60);
}

static void page_perf(struct window *w, int x, int y, int cw, int ch) {
    (void)w;
    gfx_text(&font_title, x, y + 12, T.text, "Performances");
    /* cartes à gauche */
    const char *names[3] = { "Processeur", "M\xc3\xa9moire", "Disque 0 (C:)" };
    color cols[3] = { HEX(0x1E88E5), HEX(0x8E44AD), HEX(0x2E9D4E) };
    const u8 *hs[3] = { cpu_h, mem_h, dsk_h };
    char sub[3][48];
    sprintf(sub[0], "%u %%  %u,%02u GHz", cpu_pct, cpu_mhz / 1000, cpu_mhz % 1000 / 10);
    sprintf(sub[1], "%u/%u Mo (%u %%)", mem_used_kb() / 1024, mem_total_kb() / 1024, mem_used_kb() * 100 / mem_total_kb());
    sprintf(sub[2], "FarfaFS  %u Ko/s", dsk_kbs);
    int ly = y + 56;
    for (int i = 0; i < 3; i++) {
        int cy = ly + i * 70;
        if (M.perf == i) gfx_round(x, cy, 230, 64, 6, T.sel);
        else if (M.hover == 200 + i) gfx_round(x, cy, 230, 64, 6, T.hover);
        graph(x + 8, cy + 10, 64, 44, hs[i], cols[i], 0);
        gfx_text(&font_uib, x + 84, cy + 14, T.text, names[i]);
        gfx_text(&font_sm, x + 84, cy + 34, T.text2, sub[i]);
    }
    /* détail */
    int dx = x + 250, dw = cw - 266;
    if (dw < 200) return;
    int p = M.perf;
    gfx_text(&font_title, dx, y + 56, T.text, names[p]);
    const char *right = p == 0 ? cpu_brand() : p == 1 ? "M\xc3\xa9moire vive" : "FarfaFS sur cl\xc3\xa9 USB / disque";
    gfx_text_ul(&font_ui, dx + dw - MIN(text_w(&font_ui, right), dw - 160), y + 62, T.text, right, dw - 160);
    gfx_text(&font_sm, dx, y + 90, T.text2, p == 0 ? "% d'utilisation" : p == 1 ? "Utilisation de la m\xc3\xa9moire" : "Vitesse de transfert");
    gfx_text(&font_sm, dx + dw - 60, y + 90, T.text2, p == 2 ? "" : "100 %");
    int gh = MIN(260, ch - 360);
    if (gh < 80) gh = 80;
    graph(dx, y + 108, dw, gh, hs[p], cols[p], 1);
    gfx_text(&font_sm, dx, y + 112 + gh, T.text2, "60 secondes");
    gfx_text(&font_sm, dx + dw - 10, y + 112 + gh, T.text2, "0");
    int sy = y + 140 + gh;
    char a[32], b[32], c[32], d[32];
    if (p == 0) {
        sprintf(a, "%u %%", cpu_pct); sprintf(b, "%u,%02u GHz", cpu_mhz / 1000, cpu_mhz % 1000 / 10);
        up_time(c);
        int nw = 0; for (int k = 0; k < NAPPS; k++) nw += win_count_app(k);
        sprintf(d, "%d", nw);
        stat(dx, sy, "Utilisation", a); stat(dx + 150, sy, "Vitesse", b);
        stat(dx, sy + 56, "Temps d'activit\xc3\xa9", c); stat(dx + 150, sy + 56, "Fen\xc3\xaatres", d);
        gfx_text(&font_sm, dx, sy + 120, T.text2, "Coeurs utilis\xc3\xa9s : 1");
        gfx_text(&font_sm, dx, sy + 140, T.text2, "Mode : prot\xc3\xa9g\xc3\xa9 32 bits");
        gfx_text(&font_sm, dx, sy + 160, T.text2, "Interruptions : PIC 8259");
    } else if (p == 1) {
        sprintf(a, "%u Mo", mem_used_kb() / 1024); sprintf(b, "%u Mo", (mem_total_kb() - mem_used_kb()) / 1024);
        sprintf(c, "%u Ko", heap_used() / 1024); sprintf(d, "%u Ko", ((u32)&_kernel_end - 0x8000) / 1024);
        stat(dx, sy, "Utilis\xc3\xa9""e", a); stat(dx + 150, sy, "Disponible", b);
        stat(dx, sy + 56, "Tas du noyau", c); stat(dx + 150, sy + 56, "Code du noyau", d);
        sprintf(a, "Install\xc3\xa9""e : %u Mo", mem_total_kb() / 1024);
        gfx_text(&font_sm, dx, sy + 120, T.text2, a);
        sprintf(a, "Image de l'\xc3\xa9""cran : %u Ko", (u32)screen_w * screen_h * 4 / 1024);
        gfx_text(&font_sm, dx, sy + 140, T.text2, a);
    } else {
        u32 tot = fs_total_kb(), fr = fs_free_kb();
        sprintf(a, "%u Ko/s", dsk_kbs); sprintf(b, "%u Ko", tot - fr);
        sprintf(c, "%u Ko", fr); sprintf(d, "%u Ko", (disk_sectors_read + disk_sectors_written) / 2);
        stat(dx, sy, "Transfert", a); stat(dx + 150, sy, "Utilis\xc3\xa9", b);
        stat(dx, sy + 56, "Libre", c); stat(dx + 150, sy + 56, "Total transf\xc3\xa9r\xc3\xa9", d);
        sprintf(a, "Capacit\xc3\xa9 : %u Ko", tot);
        gfx_text(&font_sm, dx, sy + 120, T.text2, a);
        sprintf(a, "Acc\xc3\xa8s : %s, unit\xc3\xa9 %x", disk_lba ? "LBA" : "CHS", BOOT_DRIVE);
        gfx_text(&font_sm, dx, sy + 140, T.text2, a);
    }
}

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.side, 12);
    const char *pages[2] = { "Processus", "Performances" };
    for (int i = 0; i < 2; i++) {
        int ny = y + 12 + i * 40;
        if (M.page == i) { gfx_round(x + 8, ny, NAV_W - 16, 36, 4, T.hover); gfx_round(x + 8, ny + 10, 3, 16, 2, T.accent); }
        else if (M.hover == 10 + i) gfx_round(x + 8, ny, NAV_W - 16, 36, 4, T.press);
        if (i == 0) { for (int k = 0; k < 3; k++) gfx_fill(x + 24, ny + 12 + k * 5, 14, 2, T.text); }
        else { gfx_line(x + 22, ny + 24, x + 28, ny + 16, 1.4f, T.text); gfx_line(x + 28, ny + 16, x + 33, ny + 21, 1.4f, T.text); gfx_line(x + 33, ny + 21, x + 40, ny + 11, 1.4f, T.text); }
        gfx_text(M.page == i ? &font_uib : &font_ui, x + 52, ny + 11, T.text, pages[i]);
    }
    int cx = x + NAV_W, cw = W - NAV_W;
    gfx_round_ex(cx, y, cw, H, w->max ? 0 : 8, T.dark ? HEX(0x232323) : HEX(0xF9F9F9), 8);
    struct rect old = gfx_get_clip(), c = { cx, y, cw, H };
    rect_intersect(&c, old);
    gfx_clip_rect(c);
    if (M.page == 0) page_procs(w, cx + 16, y, cw - 16, H);
    else page_perf(w, cx + 16, y, cw - 16, H);
    gfx_clip_rect(old);
}

static int hit(struct window *w, int mx, int my) {
    if (mx < NAV_W) { for (int i = 0; i < 2; i++) if (ui_hit(mx, my, 8, 12 + i * 40, NAV_W - 16, 36)) return 10 + i; return -1; }
    int x = mx - NAV_W - 16, cw = CW(w) - NAV_W - 16;
    if (M.page == 0) {
        if (ui_hit(x, my, cw - 140, 8, 124, 32)) return 50;
        int ry = 56 + 26 + 30;
        for (int i = 0; i < M.n; i++, ry += ROW) if (ui_hit(x, my, 0, ry, cw - 16, ROW - 2)) return 100 + i;
    } else
        for (int i = 0; i < 3; i++) if (ui_hit(x, my, 0, 56 + i * 70, 230, 64)) return 200 + i;
    return -1;
}

static void end_task(void) {
    if (M.sel < 0 || M.sel >= M.n) return;
    int a = M.apps[M.sel];
    for (int guard = 0; guard < 24; guard++) {
        struct window *aw = win_find_app(a);
        if (!aw) break;
        win_close(aw);
        if (aw->used) break;                       /* l'application demande d'enregistrer */
    }
    build();
}

static void tm_menu_cb(int id, void *ctx) {
    (void)ctx;
    if (!M.win || M.sel < 0 || M.sel >= M.n) return;
    if (id == 1) { struct window *aw = win_find_app(M.apps[M.sel]); if (aw) win_focus(aw); }
    else end_task();
}
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_DOWN) {
        if (h == 10 || h == 11) M.page = h - 10;
        else if (h == 50) end_task();
        else if (h >= 100 && h < 200) { M.sel = h - 100; if (arg == 2) { struct window *aw = win_find_app(M.apps[M.sel]); if (aw) win_focus(aw); } }
        else if (h >= 200) M.perf = h - 200;
        else if (M.page == 0) M.sel = -1;
        return 1;
    }
    if (ev == EV_RDOWN && h >= 200) { M.perf = h - 200; return 1; }   /* Performances : choix de la courbe */
    if (ev == EV_RDOWN && h >= 100 && h < 200) {
        M.sel = h - 100;
        static const struct menu_item it[] = { { "Basculer vers", 1, 0 }, { "Fin de t\xc3\xa2""che", 2, 0 } };
        menu_open(mouse_x, mouse_y, it, 2, tm_menu_cb, NULL);
        return 1;
    }
    if (h != M.hover) { M.hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (k->code == K_TAB) M.page ^= 1;
    else if (M.page == 0 && k->code == K_UP && M.sel > 0) M.sel--;
    else if (M.page == 0 && k->code == K_DOWN && M.sel < M.n - 1) M.sel++;
    else if (M.page == 0 && k->code == K_DEL) end_task();
    else if (M.page == 1 && k->code == K_UP && M.perf > 0) M.perf--;
    else if (M.page == 1 && k->code == K_DOWN && M.perf < 2) M.perf++;
    else return;
    win_invalidate(w);
}
static int close(struct window *w) { (void)w; M.win = NULL; return 1; }
static const struct winops ops = { draw, mouse, key, close, NULL };

enum { GM_CLOSE = 1, GM_PROCS, GM_PERF, GM_SWITCH, GM_END };
static struct menu_item gm_file[] = { { "Fermer\tAlt+F4", GM_CLOSE, 0 } };
static struct menu_item gm_view[] = { { "Processus", GM_PROCS, 0 }, { "Performances", GM_PERF, 0 } };
static struct menu_item gm_task[] = { { "Basculer vers", GM_SWITCH, 0 }, { "Fin de t\xc3\xa2""che\tSuppr", GM_END, 0 } };
static const struct mbar_menu gm_bar[] = { { "Fichier", gm_file, 1 }, { "Affichage", gm_view, 2 }, { "T\xc3\xa2""che", gm_task, 2 } };
static struct menubar gm_mb;
static void gm_prepare(void *ctx) {
    (void)ctx;
    gm_view[0].flags = M.page == 0 ? MI_CHECK : 0; gm_view[1].flags = M.page == 1 ? MI_CHECK : 0;
    gm_task[0].flags = gm_task[1].flags = M.page == 0 && M.sel >= 0 && M.sel < M.n ? 0 : MI_OFF;
}
static void gm_cb(int id, void *ctx) {
    if (!M.win) return;
    switch (id) {
    case GM_CLOSE: win_close(M.win); return;
    case GM_PROCS: M.page = 0; break;
    case GM_PERF: M.page = 1; break;
    case GM_SWITCH: tm_menu_cb(1, ctx); return;
    case GM_END: tm_menu_cb(2, ctx); break;
    }
    if (M.win) win_invalidate(M.win);
}

void taskmgr_open(void) {
    if (M.win) { win_focus(M.win); return; }
    M.page = 0; M.sel = -1; M.hover = -1; M.perf = 0;
    M.win = win_create(APP_TASKMGR, "Gestionnaire des t\xc3\xa2""ches", IC_TASKMGR, 900, 620 + MBAR_H, &ops, NULL);
    if (M.win) {
        M.win->minw = 620; M.win->minh = 420 + MBAR_H;
        gm_mb = (struct menubar){ gm_bar, 3, gm_cb, gm_prepare, NULL, -1, -1 };
        M.win->mbar = &gm_mb;
    }
}
