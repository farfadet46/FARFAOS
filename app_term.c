/* app_term.c - Terminal (interpréteur de commandes) */
#include "ui.h"
#include "version.h"
#include "net.h"
#include "usb.h"

#define NTERM 3
#define TCOLS 160
#define TROWS 600
#define PAD 10

struct term {
    int used;
    struct window *win;
    u8 (*buf)[TCOLS];           /* texte Latin-1 */
    u8 (*col)[TCOLS];           /* couleur de chaque caractère */
    int rows, cur_x, cur_col;   /* lignes utilisées, position d'écriture */
    int scroll;                 /* lignes remontées */
    int cwd;
    struct ledit in;
    char hist[16][128];
    int nhist, hpos;
    int cols;
    struct menubar mb;
};
static struct term terms[NTERM];

static const u32 tpal[8] = { 0xCCCCCC, 0x3B8EEA, 0x23D18B, 0xF14C4C, 0xE5E510, 0xBC3FBC, 0x29B8DB, 0x808080 };
enum { C_NORM, C_BLUE, C_GREEN, C_RED, C_YELLOW, C_MAG, C_CYAN, C_GREY };
#define TBG HEX(0x0C0C0C)

static int cw(void) { return font_mono.g['M'].adv; }
static int lh(void) { return font_mono.height + 3; }
static int ncols(struct window *w) { return CLAMP((CW(w) - 2 * PAD - 10) / cw(), 20, TCOLS - 1); }
static int nvis(struct window *w) { return (CH(w) - 2 * PAD) / lh(); }

static void newline(struct term *t) {
    if (t->rows >= TROWS) {
        memmove(t->buf[0], t->buf[1], (TROWS - 1) * TCOLS);
        memmove(t->col[0], t->col[1], (TROWS - 1) * TCOLS);
        t->rows = TROWS - 1;
    }
    memset(t->buf[t->rows], 0, TCOLS);
    t->rows++;
    t->cur_x = 0;
}
static void tputc(struct term *t, u8 c) {
    if (!t->rows) newline(t);
    if (c == '\n') { newline(t); return; }
    if (c == '\t') { do tputc(t, ' '); while (t->cur_x % 4); return; }
    if (t->cur_x >= t->cols) newline(t);
    t->buf[t->rows - 1][t->cur_x] = c;
    t->col[t->rows - 1][t->cur_x] = t->cur_col;
    t->cur_x++;
}
/* texte UTF-8 de l'interface converti en Latin-1 */
static void tputs(struct term *t, const char *s) {
    while (*s) {
        u32 c = utf8_next(&s);
        tputc(t, c < 256 ? c : (c == 0x2026 ? '.' : '?'));
    }
}
static void tputs_l1(struct term *t, const char *s) { while (*s) tputc(t, (u8)*s++); }
static void color_(struct term *t, int c) { t->cur_col = c; }
static void tprintf(struct term *t, const char *fmt, ...) {
    char b[512];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    vsprintf(b, fmt, ap);
    __builtin_va_end(ap);
    tputs(t, b);
}

static void prompt_str(struct term *t, char *out) {
    char p[160]; fs_path(t->cwd, p, sizeof p);
    sprintf(out, "farfaos:%s> ", p);
}

/* ---------- commandes ---------- */
static int split(char *s, char **argv, int max) {
    int n = 0;
    while (*s && n < max) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (*s == '"') {
            s++; argv[n++] = s;
            while (*s && *s != '"') s++;
        } else {
            argv[n++] = s;
            while (*s && *s != ' ') s++;
        }
        if (*s) *s++ = 0;
    }
    return n;
}
/* résout "chemin/nom" : renvoie le dossier parent, met le nom final dans *leaf */
static int split_path(struct term *t, char *path, char **leaf) {
    char *sl = NULL;
    for (char *p = path; *p; p++) if (*p == '/') sl = p;
    if (!sl) { *leaf = path; return t->cwd; }
    *leaf = sl + 1;
    if (sl == path) return FS_ROOT;
    *sl = 0;
    int d = fs_resolve(t->cwd, path);
    *sl = '/';
    return d;
}
static int find_path(struct term *t, char *path) {
    char *leaf;
    int d = split_path(t, path, &leaf);
    if (d < 0 && d != FS_ROOT) return -1;
    if (!*leaf) return d == FS_ROOT ? -2 : d;
    if (!strcmp(leaf, ".")) return d;
    if (!strcmp(leaf, "..")) return d == FS_ROOT ? -2 : FE(d)->parent;
    return fs_find(d, leaf);
}
static void err(struct term *t, const char *m) { color_(t, C_RED); tputs(t, m); tputc(t, '\n'); color_(t, C_NORM); }
static void ferr(struct term *t) { err(t, fs_errmsg(fs_err)); }

static void size_str(u32 s, char *o) {
    if (s < 1024) sprintf(o, "%u o", s);
    else if (s < 1024 * 1024) sprintf(o, "%u Ko", (s + 1023) / 1024);
    else sprintf(o, "%u.%u Mo", s / 1048576, (s % 1048576) * 10 / 1048576);
}

static void kb_str(u32 kb, char *o) {
    if (kb < 10240) sprintf(o, "%u Ko", kb);
    else if (kb < 10240u * 1024) sprintf(o, "%u.%u Mo", kb / 1024, kb % 1024 * 10 / 1024);
    else sprintf(o, "%u.%u Go", kb / 1048576, kb % 1048576 / 104858);
}

static void cmd_help(struct term *t) {
    static const char *h[][2] = {
        { "help", "affiche cette aide" }, { "ls, dir [dossier]", "liste le contenu d'un dossier" },
        { "cd <dossier>", "change de dossier (.. pour remonter, / pour la racine)" }, { "pwd", "affiche le dossier courant" },
        { "mkdir <nom>", "cr\xc3\xa9""e un dossier" }, { "rm [-f] <nom>", "met \xc3\xa0 la corbeille (-f : d\xc3\xa9""finitif)" },
        { "cat <fichier>", "affiche un fichier texte" }, { "write <fichier> <texte>", "\xc3\xa9""crit du texte dans un fichier" },
        { "cp <source> <dest>", "copie un fichier ou un dossier" }, { "zip <\xc3\xa9l\xc3\xa9ment>", "compresse en archive ZIP" }, { "unzip <archive>", "extrait une archive ZIP" }, { "mv <source> <dest>", "d\xc3\xa9""place ou renomme" },
        { "df", "espace disque (et cl\xc3\xa9s USB)" }, { "eject <cl\xc3\xa9>", "retire une cl\xc3\xa9 USB en s\xc3\xa9""curit\xc3\xa9" },
        { "mount", "recherche les cl\xc3\xa9s USB" }, { "disks", "disques" }, { "usb [log]", "p\xc3\xa9riph\xc3\xa9riques USB (et journal)" }, { "ip [log]", "carte r\xc3\xa9seau et adresse" }, { "ping <nom>", "teste une machine" }, { "nslookup <nom>", "adresse d'un nom" }, { "wget <adresse> [fichier]", "t\xc3\xa9l\xc3\xa9""charge un fichier" }, { "ntp", "met l'horloge \xc3\xa0 l'heure (Internet)" }, { "format <n> [nom]", "formate une cl\xc3\xa9 USB (FAT32)" }, { "mem", "m\xc3\xa9moire" }, { "son", "carte son (et journal)" }, { "video", "\xc3\xa9""cran et vitesse d'affichage" }, { "date", "date et heure" },
        { "echo <texte>", "affiche du texte" }, { "clear, cls", "efface l'\xc3\xa9""cran" },
        { "edit <fichier>", "ouvre dans le Bloc-notes" }, { "explorer [dossier]", "ouvre l'Explorateur" },
        { "calc, paint, cal, clock", "lance une application" }, { "taskmgr, settings", "lance une application" }, { "ver, about", "version du syst\xc3\xa8me" },
        { "reboot, halt", "red\xc3\xa9marre ou \xc3\xa9teint" }, { "exit", "ferme le Terminal" } };
    for (unsigned i = 0; i < sizeof h / sizeof h[0]; i++) {
        color_(t, C_CYAN); tputs(t, h[i][0]);
        color_(t, C_NORM);
        int l = strlen(h[i][0]);
        for (int k = l; k < 26; k++) tputc(t, ' ');
        tputs(t, h[i][1]); tputc(t, '\n');
    }
}

static void cmd_ls(struct term *t, int argc, char **argv) {
    int d = t->cwd;
    if (argc > 1) {
        d = fs_resolve(t->cwd, argv[1]);
        if (d == -1) { err(t, "Dossier introuvable."); return; }
    }
    static u16 list[FS_LISTMAX];
    int n = fs_list(d, list, FS_LISTMAX), nd = 0, nf = 0;
    u32 tot = 0;
    for (int i = 0; i < n; i++) {
        struct fs_entry *e = FE(list[i]);
        char dt[24], sz[24];
        fs_fmt_date(list[i], dt);
        color_(t, C_GREY); tputs(t, dt); tputs(t, "  ");
        if (e->flags & 1) { color_(t, C_YELLOW); tputs(t, "<DIR>      "); nd++; }
        else { size_str(e->size, sz); color_(t, C_NORM); tprintf(t, "%10s ", sz); nf++; tot += e->size; }
        color_(t, (e->flags & 1) ? C_BLUE : C_NORM);
        tputs_l1(t, fs_name(list[i])); tputc(t, '\n');
    }
    color_(t, C_NORM);
    char sz[24]; size_str(tot, sz);
    tprintf(t, "%d dossier(s), %d fichier(s), %s\n", nd, nf, sz);
}

static void cmd_cat(struct term *t, char *name) {
    int e = find_path(t, name);
    if (e < 0) { err(t, "Fichier introuvable."); return; }
    if (fs_is_dir(e)) { err(t, "C'est un dossier."); return; }
    int n;
    u8 *b = fs_load(e, 64u * 1024 * 1024, &n);
    if (!b) { ferr(t); return; }
    int start = 0, end = n;
    if (n >= 8 && !memcmp(b, "MTX2", 4)) { start = 8; end = 8 + *(u32 *)(b + 4); if (end > n) end = n; }
    else if (n >= 6 && !memcmp(b, "MTX1", 4)) { start = 6; end = 6 + *(u16 *)(b + 4); if (end > n) end = n; }
    if (end - start > 20000) end = start + 20000;
    if (start == 0) {                               /* texte brut : UTF-8 si possible, sinon 8 bits */
        b[end] = 0;
        const char *s = (const char *)b;
        if (end >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) s += 3;
        u32 c;
        while ((c = utf8_next(&s))) if (c != '\r') tputc(t, c >= 32 || c == '\n' || c == '\t' ? (c < 256 ? c : '?') : '.');
    } else for (int i = start; i < end; i++) if (b[i] != '\r') tputc(t, b[i] >= 32 || b[i] == '\n' || b[i] == '\t' ? b[i] : '.');
    kfree(b);
    if (t->cur_x) tputc(t, '\n');
}

static void term_close_self(struct term *t) { win_close(t->win); }

static struct term *term_cur;
static void wget_progress(u32 got, u32 total) {
    static u32 last;
    if (ms_now() - last < 300) return;
    last = ms_now();
    struct term *t = term_cur;
    if (!t) return;
    t->cur_x = 0;
    if (total) tprintf(t, "  %u Ko / %u Ko", got / 1024, total / 1024); else tprintf(t, "  %u Ko", got / 1024);
    win_invalidate(t->win); wm_flush();
}
static void run(struct term *t, char *line) {
    char *argv[16];
    int argc = split(line, argv, 16);
    if (!argc) return;
    char *c = argv[0];
    for (char *p = c; *p; p++) *p = to_lower(*p);
    if (!strcmp(c, "help") || !strcmp(c, "?")) cmd_help(t);
    else if (!strcmp(c, "ls") || !strcmp(c, "dir")) cmd_ls(t, argc, argv);
    else if (!strcmp(c, "cd")) {
        if (argc < 2) { char p[160]; fs_path(t->cwd, p, sizeof p); tputs_l1(t, p); tputc(t, '\n'); return; }
        int d = fs_resolve(t->cwd, argv[1]);
        if (d == -1) err(t, "Dossier introuvable."); else t->cwd = d;
    } else if (!strcmp(c, "pwd")) { char p[160]; fs_path(t->cwd, p, sizeof p); tputs_l1(t, p); tputc(t, '\n'); }
    else if (!strcmp(c, "mkdir") || !strcmp(c, "md")) {
        if (argc < 2) { err(t, "Usage : mkdir <nom>"); return; }
        char *leaf; int d = split_path(t, argv[1], &leaf);
        if (d == -1) { err(t, "Dossier introuvable."); return; }
        if (fs_mkdir(d, leaf) < 0) ferr(t); else files_refresh_all();
    } else if (!strcmp(c, "rm") || !strcmp(c, "del") || !strcmp(c, "rmdir")) {
        int force = argc > 2 && !strcmp(argv[1], "-f");
        if (argc < 2 || (force && argc < 3)) { err(t, "Usage : rm [-f] <nom>   (-f : suppression d\xc3\xa9""finitive)"); return; }
        int e = find_path(t, argv[force ? 2 : 1]);
        if (e < 0) { err(t, "Introuvable."); return; }
        if (e == t->cwd) { err(t, "Impossible de supprimer le dossier courant."); return; }
        if (FE(e)->flags & FS_F_VOLUME) { err(t, "Pour retirer une cl\xc3\xa9, utilisez : eject <nom>"); return; }
        int usb = fs_on_volume(e);
        if ((force || usb ? fs_purge(e) : fs_trash(e)) < 0) ferr(t);
        else {
            if (usb) tputs(t, "Supprim\xc3\xa9 (cl\xc3\xa9 USB : pas de corbeille).\n");
            else if (!force) tputs(t, "D\xc3\xa9plac\xc3\xa9 dans la corbeille.\n");
            files_refresh_all();
        }
    } else if (!strcmp(c, "cat") || !strcmp(c, "type")) {
        if (argc < 2) { err(t, "Usage : cat <fichier>"); return; }
        cmd_cat(t, argv[1]);
    } else if (!strcmp(c, "write")) {
        if (argc < 3) { err(t, "Usage : write <fichier> <texte>"); return; }
        char txt[512]; txt[0] = 0;
        for (int i = 2; i < argc; i++) { if (i > 2) strlcat(txt, " ", sizeof txt); if (strlen(txt) + strlen(argv[i]) < 500) strlcat(txt, argv[i], sizeof txt); }
        strlcat(txt, "\n", sizeof txt);
        char *leaf; int d = split_path(t, argv[1], &leaf);
        if (d == -1) { err(t, "Dossier introuvable."); return; }
        if (fs_write(d, leaf, (u8 *)txt, strlen(txt)) < 0) ferr(t); else files_refresh_all();
    } else if (!strcmp(c, "zip") || !strcmp(c, "unzip")) {
        if (argc < 2) { err(t, c[0] == 'z' ? "Usage : zip <fichier ou dossier>" : "Usage : unzip <archive.zip>"); return; }
        int e = find_path(t, argv[1]);
        if (e < 0) { err(t, "Introuvable."); return; }
        if (!ext_ok) { err(t, "Module compl\xc3\xa9mentaire absent : ZIP indisponible."); return; }
        static char er[160];
        if (c[0] == 'u') {
            if (fs_is_dir(e)) { err(t, "Ce n'est pas une archive."); return; }
            int d = zip_extract(e, FE(e)->parent, er);
            if (d >= 0) tprintf(t, "Extrait dans le dossier %s\n", FE(d)->name);
        } else {
            int z = zip_create(e, FE(e)->parent, er);
            if (z >= 0) tprintf(t, "Archive cr\xc3\xa9\xc3\xa9""e : %s (%u Ko)\n", FE(z)->name, (fs_size_of(z) + 1023) / 1024);
        }
        if (er[0]) err(t, er);
        files_refresh_all(); desktop_changed();
    } else if (!strcmp(c, "cp") || !strcmp(c, "copy") || !strcmp(c, "mv") || !strcmp(c, "move") || !strcmp(c, "ren")) {
        int mv = c[0] != 'c';
        if (argc < 3) { err(t, mv ? "Usage : mv <source> <destination>" : "Usage : cp <source> <destination>"); return; }
        int s = find_path(t, argv[1]);
        if (s < 0) { err(t, "Source introuvable."); return; }
        int dd = fs_resolve(t->cwd, argv[2]);
        int r;
        if (dd != -1 && (dd == FS_ROOT || fs_is_dir(dd))) {       /* destination = dossier */
            r = mv ? fs_move(s, dd) : fs_copy(s, dd, FE(s)->name);
        } else {
            char *leaf; int d = split_path(t, argv[2], &leaf);
            if (d == -1) { err(t, "Destination introuvable."); return; }
            if (mv) {
                r = 0;
                if (d != FE(s)->parent) r = fs_move(s, d);
                if (r >= 0) r = fs_rename(s, leaf);
            } else r = fs_copy(s, d, leaf);
        }
        if (r < 0) ferr(t); else files_refresh_all();
    } else if (!strcmp(c, "df")) {
        u32 tot = fs_total_kb(), fr = fs_free_kb();
        char k1[24], k2[24], k3[24];
        kb_str(tot, k1); kb_str(tot - fr, k2); kb_str(fr, k3);
        tprintf(t, "Disque syst\xc3\xa8me (FarfaFS)\n  Total   : %s\n  Utilis\xc3\xa9 : %s\n  Libre   : %s\n", k1, k2, k3);
        int bar = tot ? (int)((tot - fr) * 40 / tot) : 0;
        tputs(t, "  ["); color_(t, C_BLUE);
        for (int i = 0; i < 40; i++) tputc(t, i < bar ? '#' : '.');
        color_(t, C_NORM); tputs(t, "]\n");
        u16 r[8]; int nv = vfs_roots(r, 8);
        for (int i = 0; i < nv; i++) {
            u32 tt = vfs_total_kb(r[i]), ff = vfs_free_kb(r[i]);
            tprintf(t, "\n");
            tputs_l1(t, FE(r[i])->name);
            kb_str(tt, k1); kb_str(ff, k2);
            tprintf(t, " (FAT%d%s)\n  Total : %s   Libre : %s\n", vfs_type(r[i]), vfs_writable(r[i]) ? "" : ", lecture seule", k1, k2);
        }
    } else if (!strcmp(c, "eject")) {
        if (argc < 2) { err(t, "Usage : eject <nom de la cl\xc3\xa9>"); return; }
        int e = fs_find(FS_ROOT, argv[1]);
        if (e < 0 || !(FE(e)->flags & FS_F_VOLUME)) { err(t, "Cl\xc3\xa9 introuvable (voir ls /)."); return; }
        if (vfs_range(t->cwd) && vfs_root_of(t->cwd) == e) t->cwd = FS_ROOT;
        vfs_eject(e); files_refresh_all();
        tputs(t, "Vous pouvez retirer la cl\xc3\xa9 en toute s\xc3\xa9""curit\xc3\xa9.\n");
    } else if (!strcmp(c, "mount")) {
        int n = vfs_mount_all();
        tprintf(t, "%d volume(s) mont\xc3\xa9(s).\n", n);
        files_refresh_all();
    } else if (!strcmp(c, "video")) {
        extern int video_wc; extern u32 perf_last_us, perf_max_us, perf_present_last, perf_count;
        tprintf(t, "\xc3\x89""cran : %d x %d, %d bits\n", scr_w, scr_h, scr_bpp);
        tprintf(t, "M\xc3\xa9moire vid\xc3\xa9o : %s\n", video_wc == 2 ? "\xc3\xa9""criture combin\xc3\xa9""e (PAT)" :
                video_wc == 1 ? "\xc3\xa9""criture combin\xc3\xa9""e (MTRR)" : "non acc\xc3\xa9l\xc3\xa9r\xc3\xa9""e (lente)");
        tprintf(t, "Dernier affichage : %u \xc2\xb5s (dont envoi \xc3\xa0 l'\xc3\xa9""cran %u \xc2\xb5s)\n", perf_last_us, perf_present_last);
        extern u32 perf_sum_us, perf_sum_present;
        if (perf_count) tprintf(t, "En moyenne : %u \xc2\xb5s (calcul %u, envoi %u) ; le plus long : %u \xc2\xb5s, sur %u affichages\n",
                                perf_sum_us / perf_count, (perf_sum_us - perf_sum_present) / perf_count, perf_sum_present / perf_count, perf_max_us, perf_count);
        perf_max_us = 0; perf_count = 0; perf_sum_us = perf_sum_present = 0;
    } else if (!strcmp(c, "son") || !strcmp(c, "audio")) {
        tprintf(t, "%s\n", audio_present() ? "Carte son : HD Audio, pr\xc3\xaate." : "Aucune carte son prise en charge.");
        tputs(t, audio_log());
    } else if (!strcmp(c, "mem")) {
        tprintf(t, "M\xc3\xa9moire totale : %u Ko\nTas utilis\xc3\xa9    : %u Ko\nTas disponible : %u Ko (d\xc3\xa9tection %s)\n", ram_kb, heap_used() / 1024, (heap_total() - heap_used()) / 1024, mem_source == 2 ? "UEFI" : mem_source ? "E820" : "E801");
    } else if (!strcmp(c, "date") || !strcmp(c, "time")) {
        struct datetime d; rtc_read(&d);
        static const char *jours[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
        int m = d.month, y = d.year; if (m < 3) { m += 12; y--; }
        int wd = (d.day + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7;
        tprintf(t, "%s %02d/%02d/%d %02d:%02d:%02d\n", jours[wd], d.day, d.month, d.year, d.hour, d.min, d.sec);
    } else if (!strcmp(c, "echo")) {
        for (int i = 1; i < argc; i++) { if (i > 1) tputc(t, ' '); tputs_l1(t, argv[i]); }
        tputc(t, '\n');
    } else if (!strcmp(c, "clear") || !strcmp(c, "cls")) { t->rows = 0; t->cur_x = 0; t->scroll = 0; }
    else if (!strcmp(c, "ver") || !strcmp(c, "about") || !strcmp(c, "version")) {
        color_(t, C_CYAN); tputs(t, OS_REF); color_(t, C_NORM);
        tprintf(t, " (compil\xc3\xa9 le " OS_DATE ", identifiant %08x)\nNoyau 32 bits en mode prot\xc3\xa9g\xc3\xa9\n\xc3\x89""cran %dx%d en %d bits, souris PS/2, FarfaFS\n", (u32)BUILD_ID, scr_w, scr_h, scr_bpp);
    } else if (!strcmp(c, "edit") || !strcmp(c, "notepad") || !strcmp(c, "open")) {
        if (argc < 2) { notepad_open(-1); return; }
        int e = find_path(t, argv[1]);
        if (e >= 0 && fs_is_dir(e)) { files_open(e); return; }
        if (e >= 0) { shell_open(e); return; }
        char *leaf; int d = split_path(t, argv[1], &leaf);
        if (d == -1) { err(t, "Dossier introuvable."); return; }
        notepad_open_name(d, leaf);
    } else if (!strcmp(c, "explorer") || !strcmp(c, "files")) {
        int d = argc > 1 ? fs_resolve(t->cwd, argv[1]) : t->cwd;
        if (d == -1) err(t, "Dossier introuvable."); else files_open(d);
    } else if (!strcmp(c, "calc")) app_launch(APP_CALC);
    else if (!strcmp(c, "settings") || !strcmp(c, "config")) settings_open(0);
    else if (!strcmp(c, "clock")) app_launch(APP_CLOCK);
    else if (!strcmp(c, "paint")) paint_open(-1);
    else if (!strcmp(c, "taskmgr")) taskmgr_open();
    else if (!strcmp(c, "calendar") || !strcmp(c, "cal")) calendar_open();
    else if (!strcmp(c, "ip") || !strcmp(c, "ipconfig") || !strcmp(c, "ifconfig")) {
        int any = 0;
        for (int i = 0; i < 4; i++) {
            struct netif *n = net_if(i);
            if (!n) continue;
            any = 1;
            tprintf(t, "%s (%s)  %02x:%02x:%02x:%02x:%02x:%02x  %s\n", n->name, n->kind, n->mac[0], n->mac[1], n->mac[2],
                    n->mac[3], n->mac[4], n->mac[5], n->gone ? "retir\xc3\xa9" : n->link(n) ? "c\xc3\xa2""ble branch\xc3\xa9" : "pas de lien");
            tprintf(t, "  re\xc3\xa7us %u paquets, envoy\xc3\xa9s %u\n", n->rx_pkts, n->tx_pkts);
        }
        if (!any) tputs(t, "Aucune carte r\xc3\xa9seau prise en charge.\n");
        else if (net_ready()) {
            char a[20], m[20], g[20], d[20];
            ip_str(netcfg.ip, a); ip_str(netcfg.mask, m); ip_str(netcfg.gw, g); ip_str(netcfg.dns, d);
            tprintf(t, "Adresse %s  masque %s\nPasserelle %s  DNS %s  (%s)\n", a, m, g, d, netcfg.nif->name);
        } else tputs(t, netcfg.state == 1 ? "Recherche d'une adresse (DHCP)...\n" : "Pas connect\xc3\xa9.\n");
        if (argc > 1 && !strcmp(argv[1], "log")) tputs(t, net_logbuf);
    }
    else if (!strcmp(c, "ping")) {
        if (argc < 2) { err(t, "Usage : ping <nom ou adresse> [nombre]"); return; }
        if (!net_ready()) { err(t, "Pas de connexion r\xc3\xa9seau."); return; }
        u32 ip; char a[20];
        if (dns_resolve(argv[1], &ip) < 0) { err(t, "Nom introuvable."); return; }
        ip_str(ip, a);
        int cnt = 0, ok = 0;
        if (argc > 2) for (const char *q = argv[2]; *q >= '0' && *q <= '9'; q++) cnt = cnt * 10 + *q - '0';
        else cnt = 4;
        if (cnt < 1 || cnt > 100) cnt = 4;
        tprintf(t, "Ping %s [%s] :\n", argv[1], a);
        for (int i = 0; i < cnt; i++) {
            int ms = icmp_ping(ip, i + 1, 2000);
            if (ms < 0) tputs(t, "  D\xc3\xa9lai d\xc3\xa9pass\xc3\xa9.\n");
            else { tprintf(t, "  R\xc3\xa9ponse de %s : temps=%d ms\n", a, ms); ok++; }
            win_invalidate(t->win); wm_flush();
            if (i + 1 < cnt) { u32 t0 = ms_now(); while (ms_now() - t0 < 1000) net_poll(); }
        }
        tprintf(t, "%d envoy\xc3\xa9s, %d re\xc3\xa7us.\n", cnt, ok);
    }
    else if (!strcmp(c, "wget") || !strcmp(c, "curl")) {
        if (argc < 2) { err(t, "Usage : wget <adresse> [fichier]"); return; }
        char url[512];
        if (strncmp(argv[1], "http://", 7) && strncmp(argv[1], "https://", 8)) { strcpy(url, "http://"); strlcat(url, argv[1], sizeof url); }
        else strlcpy(url, argv[1], sizeof url);
        static struct http_result r;
        term_cur = t;
        tprintf(t, "T\xc3\xa9l\xc3\xa9""chargement de %s...\n", url);
        win_invalidate(t->win); wm_flush();
        int hr = http_get(url, &r, FS_MAXFILE, wget_progress);
        if (t->cur_x) tputc(t, '\n');
        if (hr < 0) { kfree(r.body); r.body = NULL; err(t, r.err); return; }
        char name[FS_NAME];
        if (argc > 2) strlcpy(name, argv[2], sizeof name);
        else {                                  /* nom tiré de l'adresse */
            const char *p = r.url + strlen(r.url);
            while (p > r.url && p[-1] != '/') p--;
            int n = 0;
            while (p[n] && p[n] != '?' && p[n] != '#' && n < FS_NAME - 1) { name[n] = p[n]; n++; }
            name[n] = 0;
            if (!n || strstr(r.url + 8, "/") == NULL) strcpy(name, "index.html");
        }
        tprintf(t, "HTTP %d, %u octets (%s)\n", r.status, r.len, r.type[0] ? r.type : "type inconnu");
        char *leaf; int d = split_path(t, name, &leaf);
        if (d == -1 || fs_write(d, leaf, r.body ? r.body : (u8 *)"", r.len) < 0) ferr(t);
        else { tprintf(t, "Enregistr\xc3\xa9 : %s\n", leaf); files_refresh_all(); }
        kfree(r.body); r.body = NULL;
    }
    else if (!strcmp(c, "format")) {
        if (argc < 2) { err(t, "Usage : format <num\xc3\xa9ro du disque> [nom]   (voir la commande disks)"); return; }
        int d = argv[1][0] - '0';
        if (argv[1][1] || !disk_formattable(d)) { err(t, "Ce disque ne peut pas \xc3\xaatre format\xc3\xa9 (seulement les cl\xc3\xa9s USB)."); return; }
        if (argc < 4 || strcmp(argv[3], "oui")) {
            char desc[120]; disk_describe(d, desc);
            for (char *p = desc; *p; p++) if (*p == '\n') *p = ' ';
            tprintf(t, "%s\nTout son contenu sera effac\xc3\xa9. Pour confirmer : format %d %s oui\n", desc, d, argc > 2 ? argv[2] : "CLE_USB");
            return;
        }
        char lab[16]; strlcpy(lab, argv[2], sizeof lab);
        for (char *p = lab; *p; p++) if (*p == '_') *p = ' ';
        char e[120];
        tputs(t, "Formatage..."); win_invalidate(t->win); wm_flush();
        if (disk_format(d, lab, NULL, e, sizeof e) < 0) { tputc(t, '\n'); err(t, e); return; }
        tputs(t, " termin\xc3\xa9.\n");
    }
    else if (!strcmp(c, "ntp")) {
        u32 ut;
        if (ntp_time(&ut) < 0) { err(t, "Aucun serveur de temps ne r\xc3\xa9pond."); return; }
        set_clock_utc(ut);
        struct datetime d; rtc_read(&d);
        tprintf(t, "Horloge mise \xc3\xa0 l'heure : %02d/%02d/%04d %02d:%02d:%02d\n", d.day, d.month, d.year, d.hour, d.min, d.sec);
    }
    else if (!strcmp(c, "nslookup") || !strcmp(c, "host")) {
        if (argc < 2) { err(t, "Usage : nslookup <nom>"); return; }
        u32 ip; char a[20];
        if (dns_resolve(argv[1], &ip) < 0) { err(t, "Nom introuvable."); return; }
        ip_str(ip, a); tprintf(t, "%s : %s\n", argv[1], a);
    }
    else if (!strcmp(c, "usb")) {
        static const char *kinds[] = { "autre", "concentrateur", "stockage", "clavier/souris", "autre", "r\xc3\xa9seau" };
        int n = 0;
        for (int i = 0; i < USB_MAXDEV; i++) {
            struct usb_dev *u = &usb_devs[i];
            if (!u->used) continue;
            n++;
            tprintf(t, "%s port %d%s  %04x:%04x  %s  %s  %s\n", u->hc->name, u->port, u->parent ? " (concentrateur)" : "",
                    u->vid, u->pid, kinds[u->kind < 6 ? u->kind : 0], usb_speed_name(u->speed), u->name);
        }
        if (!n) tputs(t, usb_active ? "Aucun p\xc3\xa9riph\xc3\xa9rique USB.\n" : "Aucun contr\xc3\xb4leur USB pris en charge.\n");
        if (argc > 1 && !strcmp(argv[1], "log")) tputs(t, usb_logbuf);
    }
    else if (!strcmp(c, "disks")) {
        for (int i = 0; i < nbdisks; i++) {
            struct bdisk *d = &bdisks[i];
            if (d->gone) continue;
            if (d->kind == 2 || d->kind == 3) tprintf(t, "%d: %s  %u Mo  %s%s%s\n", i, d->kind == 2 ? "SATA" : "NVMe", d->sectors / 2048,
                    (d->writable || d->writable_hint) ? "lecture/\xc3\xa9""criture" : "lecture seule", d->installed ? "  FarfaOS install\xc3\xa9" : "", i == 0 ? "  (d\xc3\xa9marrage)" : "");
            else if (d->kind == 1) tprintf(t, "%d: USB  %u Mo  %s%s\n", i, d->sectors / 2048, (d->writable || d->writable_hint) ? "lecture/\xc3\xa9""criture" : "lecture seule", i == 0 ? "  (d\xc3\xa9marrage)" : "");
            else tprintf(t, "%d: BIOS %x  %u Mo  %s  interface=%s  amovible=%d  %s%s\n", i, d->drive, d->sectors / 2048,
                    d->lba ? "LBA" : "CHS", d->iface[0] ? d->iface : "?", d->removable,
                    d->writable ? "lecture/\xc3\xa9""criture" : "lecture seule", i == 0 ? "  (d\xc3\xa9marrage)" : "");
        }
    }
    else if (!strcmp(c, "reboot")) sys_reboot();
    else if (!strcmp(c, "halt") || !strcmp(c, "shutdown") || !strcmp(c, "poweroff")) sys_poweroff();
    else if (!strcmp(c, "exit")) term_close_self(t);
    else { err(t, "Commande inconnue. Tapez help pour la liste des commandes."); }
}

/* ---------- dessin ---------- */
static void draw(struct window *w) {
    struct term *t = w->data;
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    if (ncols(w) != t->cols) t->cols = ncols(w);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, TBG, 12);
    char pr[200]; prompt_str(t, pr);
    int vis = nvis(w);
    int inrow = (t->rows && t->cur_x == 0) ? t->rows - 1 : t->rows;   /* ligne de saisie */
    int total = inrow + 1;
    int first = MAX(0, total - vis - t->scroll);
    int yy = y + PAD, CWD = cw();
    for (int r = first; r < total && r < first + vis; r++, yy += lh()) {
        if (r < inrow) {
            for (int i = 0; i < TCOLS && t->buf[r][i]; i++)
                if (t->buf[r][i] != ' ') gfx_glyph(&font_mono, x + PAD + i * CWD, yy, HEX(tpal[t->col[r][i] & 7]), t->buf[r][i]);
        } else {
            int xx = x + PAD;
            xx = gfx_text(&font_mono, xx, yy, HEX(0x23D18B), pr);
            int x0 = xx;
            for (int i = 0; i < t->in.len; i++) gfx_glyph(&font_mono, xx + i * CWD, yy, HEX(0xF2F2F2), (u8)t->in.buf[i]);
            if (w == win_focused() && ((now_ms / 530) & 1) == 0) gfx_fill(x0 + t->in.caret * CWD, yy + font_mono.height - 2, CWD, 2, HEX(0xF2F2F2));
        }
    }
    if (total > vis) ui_scrollbar(x + W - 8, y + 4, H - 8, total, vis, first);
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    struct term *t = w->data;
    (void)mx; (void)my;
    if (ev == EV_WHEEL) {
        int maxs = MAX(0, t->rows - nvis(w));
        t->scroll = CLAMP(t->scroll + arg, 0, maxs);
        return 1;
    }
    return 0;
}

static void key(struct window *w, struct key_event *k) {
    struct term *t = w->data;
    if (CTRL_ONLY(k)) {
        if (k->ch == 'l') { t->rows = 0; t->cur_x = 0; }
        else if (k->ch == 'c') { char pr[200]; prompt_str(t, pr); tputs(t, pr); tputs_l1(t, t->in.buf); tputs(t, "^C\n"); ledit_set(&t->in, ""); }
        else ledit_key(&t->in, k);                 /* Ctrl+flèches, Ctrl+Retour arrière... */
        win_invalidate(w);
        return;
    }
    if (k->code == K_PGUP) { t->scroll = MIN(t->scroll + nvis(w) / 2, MAX(0, t->rows + 1 - nvis(w))); win_invalidate(w); return; }
    if (k->code == K_PGDN) { t->scroll = MAX(0, t->scroll - nvis(w) / 2); win_invalidate(w); return; }
    if (k->code == K_UP || k->code == K_DOWN) {
        if (!t->nhist) return;
        t->hpos = CLAMP(t->hpos + (k->code == K_UP ? -1 : 1), 0, t->nhist);
        ledit_set(&t->in, t->hpos < t->nhist ? t->hist[t->hpos] : "");
        win_invalidate(w);
        return;
    }
    t->scroll = 0;
    if (k->code == K_ENTER) {
        char pr[200]; prompt_str(t, pr);
        color_(t, C_GREEN); tputs(t, pr); color_(t, C_NORM);
        tputs_l1(t, t->in.buf); tputc(t, '\n');
        char line[128]; strlcpy(line, t->in.buf, sizeof line);
        if (line[0]) {
            if (t->nhist == 16) { memmove(t->hist[0], t->hist[1], 15 * 128); t->nhist--; }
            strlcpy(t->hist[t->nhist++], line, 128);
        }
        t->hpos = t->nhist;
        ledit_set(&t->in, "");
        run(t, line);
        if (t->used) win_invalidate(w);
        return;
    }
    if (k->code == K_ESC) { ledit_set(&t->in, ""); win_invalidate(w); return; }
    if (k->code == K_TAB) {                      /* complétion du dernier mot */
        char *sp = t->in.buf + t->in.len;
        while (sp > t->in.buf && sp[-1] != ' ' && sp[-1] != '/') sp--;
        int pl = t->in.buf + t->in.len - sp;
        if (!pl) return;
        int d = t->cwd;
        char *ws = sp; while (ws > t->in.buf && ws[-1] != ' ') ws--;
        if (ws != sp) { char tmp[128]; int l = sp - ws - 1; memcpy(tmp, ws, l); tmp[l] = 0; d = l ? fs_resolve(t->cwd, tmp) : FS_ROOT; if (d == -1) return; }
        static u16 list[FS_LISTMAX];
        int n = fs_list(d, list, FS_LISTMAX), hit = -1, cnt = 0;
        for (int i = 0; i < n; i++) {
            const char *nm = FE(list[i])->name;
            int ok = 1;
            for (int j = 0; j < pl; j++) if (to_lower(nm[j]) != to_lower(sp[j])) { ok = 0; break; }
            if (ok) { hit = list[i]; cnt++; }
        }
        if (cnt == 1) {
            char nb[128]; int base = sp - t->in.buf;
            memcpy(nb, t->in.buf, base); nb[base] = 0;
            strlcpy(nb + base, FE(hit)->name, 128 - base);
            if (FE(hit)->flags & 1 && strlen(nb) < 126) strlcat(nb, "/", sizeof nb);
            ledit_set(&t->in, nb);
            win_invalidate(w);
        }
        return;
    }
    if (ledit_key(&t->in, k)) win_invalidate(w);
    else if (k->code == K_LEFT || k->code == K_RIGHT || k->code == K_HOME || k->code == K_END) win_invalidate(w);
}

static void tick(struct window *w) { (void)w; }

/* ---------- menus ---------- */
enum { T_NEW = 1, T_CLOSE, T_COPYALL, T_PASTE, T_SELALL, T_CLEARL, T_CLS, T_TOP, T_BOTTOM, T_HELP, T_ABOUT };
static struct menu_item tm_file[] = { { "Nouveau Terminal", T_NEW, 0 }, { "", 0, MI_SEP }, { "Fermer\tAlt+F4", T_CLOSE, 0 } };
static struct menu_item tm_edit[] = { { "Copier tout le texte", T_COPYALL, 0 }, { "Coller\tCtrl+V", T_PASTE, 0 }, { "", 0, MI_SEP },
    { "S\xc3\xa9lectionner la ligne\tCtrl+A", T_SELALL, 0 }, { "Effacer la ligne\t\xc3\x89""chap", T_CLEARL, 0 } };
static struct menu_item tm_view[] = { { "Effacer l'\xc3\xa9""cran\tCtrl+L", T_CLS, 0 }, { "", 0, MI_SEP },
    { "Remonter d'une page\tPg.pr\xc3\xa9""c", T_TOP, 0 }, { "Revenir en bas\tPg.suiv", T_BOTTOM, 0 } };
static struct menu_item tm_help[] = { { "Liste des commandes", T_HELP, 0 }, { "\xc3\x80 propos du Terminal", T_ABOUT, 0 } };
static const struct mbar_menu tm_bar[] = { { "Fichier", tm_file, 3 }, { "\xc3\x89""dition", tm_edit, 5 }, { "Affichage", tm_view, 4 }, { "Aide", tm_help, 2 } };
static void tm_prepare(void *ctx) {
    struct term *t = ctx; int n;
    clip_get(&n);
    tm_edit[1].flags = n ? 0 : MI_OFF;
    tm_edit[0].flags = t->rows ? 0 : MI_OFF;
    tm_view[3].flags = t->scroll ? 0 : MI_OFF;
}
static void tm_cb(int id, void *ctx) {
    struct term *t = ctx;
    if (!t->used) return;
    switch (id) {
    case T_NEW: term_open_at(t->cwd); return;
    case T_CLOSE: win_close(t->win); return;
    case T_COPYALL: {
        static char buf[16384]; int n = 0;
        for (int r = 0; r < t->rows && n < (int)sizeof buf - TCOLS - 2; r++) {
            int l = 0; while (l < TCOLS && t->buf[r][l]) l++;
            while (l > 0 && t->buf[r][l - 1] == ' ') l--;
            memcpy(buf + n, t->buf[r], l); n += l; buf[n++] = '\n';
        }
        clip_set(buf, n); show_toast("Texte du Terminal copi\xc3\xa9");
        return;
    }
    case T_PASTE: ledit_paste(&t->in); break;
    case T_SELALL: t->in.sel = t->in.len; t->in.caret = t->in.len; break;
    case T_CLEARL: ledit_set(&t->in, ""); break;
    case T_CLS: t->rows = 0; t->cur_x = 0; t->scroll = 0; break;
    case T_TOP: { struct key_event k = { 0 }; k.code = K_PGUP; key(t->win, &k); return; }
    case T_BOTTOM: t->scroll = 0; break;
    case T_HELP: t->scroll = 0; ledit_set(&t->in, "help"); { struct key_event k = { 0 }; k.code = K_ENTER; key(t->win, &k); } return;
    case T_ABOUT: msgbox(t->win, "Terminal", "Terminal de " OS_REF "\nTapez help pour la liste des commandes.\nTab compl\xc3\xa8te les noms, Haut et Bas rappellent les commandes.", MB_OK, NULL, NULL); return;
    }
    win_invalidate(t->win);
}
static int close(struct window *w) {
    struct term *t = w->data;
    t->used = 0;
    kfree(t->buf); kfree(t->col); t->buf = NULL; t->col = NULL;      /* rend la mémoire */
    return 1;
}
u32 term_mem(void) { u32 n = 0; for (int i = 0; i < NTERM; i++) if (terms[i].used) n += 2 * TROWS * TCOLS; return n; }
static const struct winops ops = { draw, mouse, key, close, tick };

/* clignotement du curseur : appelé par le gestionnaire de fenêtres ~ toutes les 0,5 s */
void term_blink(void) {
    for (int i = 0; i < NTERM; i++) if (terms[i].used && terms[i].win == win_focused()) win_invalidate(terms[i].win);
}

void term_open_at(int dir) {
    struct term *t = NULL;
    for (int i = 0; i < NTERM; i++) if (!terms[i].used) { t = &terms[i]; break; }
    if (!t) { show_toast("Trop de Terminaux ouverts"); return; }
    if (!t->buf) { t->buf = kalloc_try(TROWS * TCOLS); t->col = kalloc_try(TROWS * TCOLS); }
    if (!t->buf || !t->col) { kfree(t->buf); kfree(t->col); t->buf = NULL; t->col = NULL; show_toast("M\xc3\xa9moire insuffisante"); return; }
    void *b = t->buf, *c = t->col;
    memset(t, 0, sizeof *t);
    t->buf = b; t->col = c;
    t->used = 1; t->cwd = dir; t->in.max = 120;
    t->win = win_create(APP_TERM, "Terminal", IC_TERMINAL, 760, 460 + MBAR_H, &ops, t);
    if (!t->win) { t->used = 0; return; }
    t->win->minw = 360; t->win->minh = 200 + MBAR_H;
    t->mb = (struct menubar){ tm_bar, 4, tm_cb, tm_prepare, t, -1, -1 };
    t->win->mbar = &t->mb;
    t->cols = ncols(t->win);
    color_(t, C_CYAN); tputs(t, "FarfaOS Terminal \xe2\x80\x94 " OS_REF "\n");
    color_(t, C_GREY); tputs(t, "Tapez help pour la liste des commandes.\n\n");
    color_(t, C_NORM);
}
void term_open(void) { term_open_at(FS_ROOT); }
