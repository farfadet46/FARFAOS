/* clipboard.c - historique du presse-papiers (textes copiés dans les applications)
 * Réglages (Paramètres > Presse-papiers) : activé ou non, nombre d'éléments, conservation après
 * le redémarrage (fichier caché, non chiffré). Les mots de passe ne sont jamais copiés. */
#include "ui.h"

#define CH_MAX 50
#define CH_FILE "presse-papiers.dat"
static struct chent { char *t; int n; struct datetime when; } h[CH_MAX];
static int nh, dirty;
static u32 dirty_at;

int cliphist_limit(void) { return cfg.clip_max == 1 ? 10 : cfg.clip_max == 2 ? 50 : 25; }
int cliphist_enabled(void) { return !cfg.clip_off; }
int cliphist_count(void) { return nh; }
const char *cliphist_get(int i, int *n, struct datetime *when) {
    if (i < 0 || i >= nh) return NULL;
    if (n) *n = h[i].n;
    if (when) *when = h[i].when;
    return h[i].t;
}
static void mark(void) { if (cfg.clip_keep) { dirty = 1; dirty_at = ms_now(); } }
void cliphist_del(int i) {
    if (i < 0 || i >= nh) return;
    kfree(h[i].t);
    memmove(h + i, h + i + 1, (nh - i - 1) * sizeof h[0]);
    nh--; mark();
}
void cliphist_clear(void) {
    for (int i = 0; i < nh; i++) kfree(h[i].t);
    nh = 0; mark();
    int e = fs_find(FS_ROOT, CH_FILE);
    if (e >= 0) fs_delete(e);
    dirty = 0;
}
void cliphist_trim(void) { while (nh > cliphist_limit()) cliphist_del(nh - 1); }
void cliphist_add(const char *s, int n) {
    if (!cliphist_enabled() || n <= 0) return;
    int blank = 1; for (int i = 0; i < n && blank; i++) if ((u8)s[i] > ' ') blank = 0;
    if (blank) return;
    for (int i = 0; i < nh; i++)                    /* déjà présent : remonte en tête */
        if (h[i].n == n && !memcmp(h[i].t, s, n)) {
            struct chent t = h[i];
            memmove(h + 1, h, i * sizeof h[0]); h[0] = t; rtc_read(&h[0].when);
            mark(); return;
        }
    char *c = kalloc_try(n + 1);
    if (!c) return;
    memcpy(c, s, n); c[n] = 0;
    if (nh == CH_MAX) { kfree(h[nh - 1].t); nh--; }
    memmove(h + 1, h, nh * sizeof h[0]);
    h[0].t = c; h[0].n = n; rtc_read(&h[0].when); nh++;
    cliphist_trim();
    mark();
}
/* fichier : « FCH1 », nombre, puis pour chaque élément : date (7 octets), longueur (4), texte */
void cliphist_save(void) {
    dirty = 0;
    if (!cfg.clip_keep) return;
    u32 sz = 8; for (int i = 0; i < nh; i++) sz += 11 + h[i].n;
    u8 *b = kalloc_try(sz); if (!b) return;
    memcpy(b, "FCH1", 4); *(u32 *)(b + 4) = nh;
    u32 o = 8;
    for (int i = 0; i < nh; i++) {
        struct datetime *d = &h[i].when;
        b[o] = d->year - 2000; b[o + 1] = d->month; b[o + 2] = d->day; b[o + 3] = d->hour; b[o + 4] = d->min; b[o + 5] = d->sec; b[o + 6] = 0;
        *(u32 *)(b + o + 7) = h[i].n; memcpy(b + o + 11, h[i].t, h[i].n);
        o += 11 + h[i].n;
    }
    int e = fs_write(FS_ROOT, CH_FILE, b, o);
    kfree(b);
    if (e >= 0 && !(fs_dir[e].flags & FS_F_HIDDEN)) fs_set_hidden(e, 1);
}
void cliphist_load(void) {
    if (!cfg.clip_keep || cfg.clip_off) return;
    int e = fs_find(FS_ROOT, CH_FILE), n;
    if (e < 0) return;
    u8 *b = fs_load(e, 4 * 1024 * 1024, &n);
    if (!b) return;
    if (n >= 8 && !memcmp(b, "FCH1", 4)) {
        u32 cnt = *(u32 *)(b + 4), o = 8;
        for (u32 i = 0; i < cnt && nh < CH_MAX && o + 11 <= (u32)n; i++) {
            u32 l = *(u32 *)(b + o + 7);
            if (o + 11 + l > (u32)n || l > 16384) break;
            char *c = kalloc_try(l + 1); if (!c) break;
            memcpy(c, b + o + 11, l); c[l] = 0;
            struct chent *x = &h[nh++];
            x->t = c; x->n = l;
            x->when.year = 2000 + b[o]; x->when.month = b[o + 1]; x->when.day = b[o + 2]; x->when.hour = b[o + 3]; x->when.min = b[o + 4]; x->when.sec = b[o + 5];
            o += 11 + l;
        }
    }
    kfree(b);
    cliphist_trim();
    dirty = 0;
}
void cliphist_tick(void) { if (dirty && ms_now() - dirty_at > 5000) cliphist_save(); }   /* écriture groupée */
