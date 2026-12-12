/* pins.c - éléments épinglés à la barre des tâches : applications, fichiers et dossiers.
 * Les fichiers sont retenus par leur chemin (ils peuvent être sur une clé absente).
 * Enregistrés dans un fichier caché à la racine. */
#include "ui.h"

#define PINS_DAT "barre-des-taches.dat"
static struct pin pins[PIN_MAX];
static int np;
static const u8 defaults[] = { APP_FILES, APP_WEB, APP_NOTEPAD, APP_PAINT, APP_TERM, APP_CALC, APP_SETTINGS };

int pin_count(void) { return np; }
struct pin *pin_get(int i) { return i >= 0 && i < np ? &pins[i] : NULL; }

void entry_path(int e, char *out, int max) {
    if (e == FS_ROOT) { strlcpy(out, "/", max); return; }
    fs_path(FE(e)->parent, out, max);
    if (strcmp(out, "/")) strlcat(out, "/", max);
    strlcat(out, fs_name(e), max);
}
static int resolve(const char *p) {
    char dir[PIN_PATH];
    strlcpy(dir, p, sizeof dir);
    char *s = NULL; for (char *q = dir; *q; q++) if (*q == '/') s = q;
    if (!s || !s[1]) return -1;
    *s = 0;
    int d = dir[0] ? fs_resolve(FS_ROOT, dir) : FS_ROOT;
    if (d < 0) return -1;
    int e = fs_find(d, s + 1);
    if (e < 0 || !FE(e)->name[0] || fs_in_trash(e)) return -1;
    return e;
}
int pin_resolve(int i) {                     /* élément du système de fichiers, -1 s'il est introuvable */
    struct pin *p = pin_get(i);
    if (!p || p->kind != PIN_FILE) return -1;
    u32 t = ms_now();
    if (!p->at || t - p->at > 1500) { p->e = resolve(p->path); p->at = t | 1; }
    return p->e;
}
void pins_touch(void) { for (int i = 0; i < np; i++) pins[i].at = 0; }   /* fichiers changés : revérifier */
const char *pin_label(int i) {
    struct pin *p = pin_get(i);
    if (!p) return "";
    if (p->kind == PIN_APP) return app_name(p->app) ? app_name(p->app) : "?";
    if (p->kind == PIN_XAPP) { int x = ext_ok ? xapp_find(p->path) : -1; return x >= 0 ? xapp_label(x) : p->path; }
    const char *s = p->path; for (const char *q = p->path; *q; q++) if (*q == '/' && q[1]) s = q + 1;
    return s;
}

void pins_save(void) {
    static u8 b[8 + PIN_MAX * (4 + PIN_PATH)];
    memcpy(b, "FTB1", 4); b[4] = np; b[5] = b[6] = b[7] = 0;
    u32 o = 8;
    for (int i = 0; i < np; i++) {
        int l = pins[i].kind == PIN_FILE ? strlen(pins[i].path) : 0;
        b[o] = pins[i].kind; b[o + 1] = pins[i].app; b[o + 2] = l; b[o + 3] = l >> 8;
        memcpy(b + o + 4, pins[i].path, l); o += 4 + l;
    }
    int e = fs_write(FS_ROOT, PINS_DAT, b, o);
    if (e >= 0 && !(fs_dir[e].flags & FS_F_HIDDEN)) fs_set_hidden(e, 1);
}
static void set_app(struct pin *p, int app) {             /* les applications devenues installables : par identifiant */
    const char *m = app_moved(app);
    p->kind = m ? PIN_XAPP : PIN_APP; p->app = m ? 0 : app; p->at = 0;
    if (m) strlcpy(p->path, m, PIN_PATH); else p->path[0] = 0;
}
void pins_reset(void) {
    np = 0;
    for (u32 i = 0; i < sizeof defaults; i++) set_app(&pins[np++], defaults[i]);
}
void pins_load(void) {
    pins_reset();
    int e = fs_find(FS_ROOT, PINS_DAT), n;
    if (e < 0) return;
    u8 *b = fs_load(e, 16384, &n);
    if (!b) return;
    if (n >= 8 && !memcmp(b, "FTB1", 4)) {
        int cnt = b[4], o = 8, k = 0;
        for (int i = 0; i < cnt && k < PIN_MAX && o + 4 <= n; i++) {
            int l = b[o + 2] | b[o + 3] << 8;
            if (l >= PIN_PATH || o + 4 + l > n) break;
            struct pin *p = &pins[k];
            p->kind = b[o]; p->app = b[o + 1]; memcpy(p->path, b + o + 4, l); p->path[l] = 0; p->at = 0;
            o += 4 + l;
            if (p->kind == PIN_APP && p->app < NAPPS) { set_app(p, p->app); k++; }
            else if ((p->kind == PIN_FILE && l > 1) || (p->kind == PIN_XAPP && l > 0)) k++;
        }
        np = k;
    }
    kfree(b);
}

int pin_find_app(int app) {
    const char *id = app >= APP_X0 ? (ext_ok ? xapp_ident(app - APP_X0) : NULL) : app_moved(app);
    for (int i = 0; i < np; i++) {
        if (id && pins[i].kind == PIN_XAPP && !strcmp(pins[i].path, id)) return i;
        if (!id && pins[i].kind == PIN_APP && pins[i].app == app) return i;
    }
    return -1;
}
int pin_find_entry(int e) {
    char p[PIN_PATH]; entry_path(e, p, sizeof p);
    for (int i = 0; i < np; i++) if (pins[i].kind == PIN_FILE && !strcmp(pins[i].path, p)) return i;
    return -1;
}
int pin_add_app(int app) {
    if (np >= PIN_MAX) return -1;
    int i = pin_find_app(app); if (i >= 0) return i;
    if (app >= APP_X0) {
        const char *id = ext_ok ? xapp_ident(app - APP_X0) : NULL;
        if (!id) return -1;
        pins[np].kind = PIN_XAPP; pins[np].app = 0; strlcpy(pins[np].path, id, PIN_PATH); pins[np].at = 0;
    } else set_app(&pins[np], app);
    np++; pins_save();
    return np - 1;
}
int pin_add_entry(int e) {
    if (np >= PIN_MAX) return -1;
    int i = pin_find_entry(e); if (i >= 0) return i;
    char p[PIN_PATH]; entry_path(e, p, sizeof p);
    if ((int)strlen(p) >= PIN_PATH - 1) return -1;
    pins[np].kind = PIN_FILE; pins[np].app = 0; strlcpy(pins[np].path, p, PIN_PATH); pins[np].at = 0;
    np++; pins_save();
    return np - 1;
}
void pin_remove(int i) {
    if (i < 0 || i >= np) return;
    for (int k = i; k < np - 1; k++) pins[k] = pins[k + 1];
    np--; pins_save();
}
void pin_move(int from, int to) {                /* sans enregistrer : appelé pendant qu'on tire l'icône */
    if (from < 0 || from >= np || to < 0 || to >= np || from == to) return;
    struct pin t = pins[from];
    if (from < to) for (int k = from; k < to; k++) pins[k] = pins[k + 1];
    else for (int k = from; k > to; k--) pins[k] = pins[k - 1];
    pins[to] = t;
}
