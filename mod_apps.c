/* mod_apps.c - applications installables (.fapp) : registre, chargement, API, fenêtres
 *
 * Une application est un programme ELF 32 bits « position-independent », compilé à part avec
 * le SDK (sdk/), emballé dans un paquet .fapp avec son manifeste et son icône. FarfaOS la
 * charge à une adresse libre, applique ses relocations (R_386_RELATIVE) et appelle son point
 * d'entrée avec la table de fonctions de l'API (sdk/farfa.h). Les applications n'ont pas de
 * protection mémoire : elles tournent avec les droits du système.
 *
 * Sources des applications : celles intégrées au module (calculatrice, jeux... construites par
 * build.sh) et les paquets installés dans le dossier caché /Applications. La version la plus
 * récente l'emporte : installer une version plus récente d'une application intégrée la met à jour.
 *
 * Paquets de format 2 : programme Lua (texte UTF-8) au lieu du programme ELF, exécuté par mod_lua.c
 * avec la même API. L'Atelier Lua lance les programmes en cours d'écriture dans une place cachée
 * du registre (xapp_run_temp), sans les installer.
 *
 * Ressources (API 2) : un paquet peut emporter des fichiers (images, sons, niveaux...), rangés dans
 * un bloc à la fin du paquet ; l'application les lit par leur nom (« images/heros.png »).
 *   bloc : "FRS1", nombre n, puis n entrées { début du nom, début des données, taille } (décalages
 *   depuis le début du bloc), puis les noms (UTF-8, terminés par 0) et les données.
 * Le paquet reste en mémoire tant que l'application tourne : les ressources n'y sont pas recopiées.
 */
#include "ui.h"
#include "net.h"
#include "version.h"
#include "sdk/farfa.h"
#include "lua_host.h"
#include "jeu.h"

unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *x, int *y, int *comp, int req);
void stbi_image_free(void *p);
void pit_set(int fast);
int fs_resolve(int cwd, const char *path);
void fs_path(int dir, char *out, int max);
void taskbar_changed(void);
extern const struct xapp_pkg xapp_builtin[];
extern const int xapp_nbuiltin;

#define APPS_DIR "Applications"
#define DATA_DIR "Donn\xe9""es"
#define PKG_MAX (32 << 20)

/* ---------- texte : UTF-8 (applications) <-> Latin-1 (noms de fichiers, saisie) ---------- */
static void to_l1(const char *s, char *o, int max) {
    int k = 0;
    const u8 *p = (const u8 *)s;
    while (*p && k < max - 1) {
        u32 c = *p++;
        if (c >= 0xC0 && (*p & 0xC0) == 0x80) {
            if (c < 0xE0) c = (c & 0x1F) << 6 | (*p++ & 0x3F);
            else if (c < 0xF0 && (p[1] & 0xC0) == 0x80) { c = (c & 0x0F) << 12 | (p[0] & 0x3F) << 6 | (p[1] & 0x3F); p += 2; }
            else { while ((*p & 0xC0) == 0x80) p++; c = '_'; }
        }
        o[k++] = c == 0x20AC ? 0x80 : c > 0xFF ? '_' : c;
    }
    o[k] = 0;
}
static void to_utf8(const char *s, char *o, int max) {
    int k = 0;
    for (const u8 *p = (const u8 *)s; *p && k < max - 4; p++) {
        if (*p < 0x80) o[k++] = *p;
        else if (*p == 0x80) { o[k++] = 0xE2; o[k++] = 0x82; o[k++] = 0xAC; }
        else { o[k++] = 0xC0 | *p >> 6; o[k++] = 0x80 | (*p & 0x3F); }
    }
    o[k] = 0;
}

/* ---------- paquets ---------- */
struct fhdr {                                       /* en-tête de 512 octets (sdk/farfapack.py) */
    char magic[4]; u16 format, hsize; u32 api, vnum;
    char id[32], name[48], ver[16], author[48], cat[16], exts[48], desc[256];
    u32 icon_off, icon_len, code_off, code_len, crc;
    u32 res_off, res_len, reserve;                  /* ressources (API 2 et plus ; 0 : aucune) */
};
#define RES_MAX 4096                                /* ressources par paquet, au plus */
/* bloc de ressources valide ? (les paquets d'API 1 n'en ont pas : ces octets peuvent y valoir n'importe quoi) */
static const u8 *res_block(const u8 *p, u32 n, u32 *len) {
    const struct fhdr *h = (const struct fhdr *)p;
    if (h->api < 2 || !h->res_len) return NULL;
    if (h->res_off < 512 || h->res_off > n || h->res_len > n - h->res_off || h->res_len < 8) return NULL;
    const u8 *b = p + h->res_off;
    u32 cnt = *(const u32 *)(b + 4);
    if (memcmp(b, "FRS1", 4) || cnt > RES_MAX || 8 + cnt * 12 > h->res_len) return NULL;
    for (u32 k = 0; k < cnt; k++) {
        const u32 *e = (const u32 *)(b + 8 + k * 12);
        if (e[0] >= h->res_len || e[1] > h->res_len || e[2] > h->res_len - e[1]) return NULL;
        u32 q = e[0];
        while (q < h->res_len && b[q]) q++;
        if (q >= h->res_len || q == e[0]) return NULL;           /* nom terminé et non vide */
    }
    *len = h->res_len;
    return b;
}
static u32 crct[256];
static u32 crc32(const u8 *p, u32 n) {
    if (!crct[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1; crct[i] = c; }
    u32 c = 0xFFFFFFFF;
    for (u32 i = 0; i < n; i++) c = crct[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
/* en-tête seul : plausible ? (0 si oui) */
static int head_ok(const u8 *p, u32 n) {
    const struct fhdr *h = (const struct fhdr *)p;
    if (memcmp(h->magic, "FAPP", 4) || (h->format != 1 && h->format != 2) || h->hsize != 512) return -1;
    if (h->icon_off + h->icon_len > n || h->code_off + h->code_len > n || !h->id[0] || h->id[31] || h->name[47]) return -1;
    if (h->api > FARFA_API_VERSION) return -1;
    return 0;
}
/* NULL si le paquet est valide, sinon la raison */
static const char *pkg_check(const u8 *p, u32 n) {
    const struct fhdr *h = (const struct fhdr *)p;
    if (n < 512 || memcmp(h->magic, "FAPP", 4)) return "Ce fichier n'est pas une application FarfaOS.";
    if ((h->format != 1 && h->format != 2) || h->hsize != 512) return "Format d'application inconnu (FarfaOS trop ancien ?).";
    if (h->icon_off < 512 || h->icon_off + h->icon_len > n || h->code_off < 512 || h->code_off + h->code_len > n
        || h->code_len < (h->format == 1 ? 52u : 1u))
        return "Le fichier est incomplet ou abîmé.";
    if (crc32(p + 512, n - 512) != h->crc) return "Le fichier est abîmé (somme de contrôle incorrecte).";
    if (h->id[31] || h->name[47] || h->ver[15] || h->author[47] || h->cat[15] || h->exts[47] || h->desc[255] || !h->id[0])
        return "En-tête d'application incorrect.";
    if (h->api > FARFA_API_VERSION) return "Cette application demande une version plus r\xc3\xa9""cente de FarfaOS.";
    u32 rl;
    if (h->api >= 2 && h->res_len && !res_block(p, n, &rl)) return "Les ressources de l'application sont ab\xc3\xaem\xc3\xa9""es.";
    return NULL;
}

/* ---------- registre ---------- */
struct xapp {
    int used, removed;
    struct fhdr h;                                  /* manifeste de la version active */
    const u8 *bpkg; u32 bn, bver;                   /* paquet intégré (ou NULL) et sa version */
    int disk;                                       /* paquet installé dans /Applications : 1 */
    u32 *ic[3];                                     /* icônes 16, 24, 32 */
    u8 *code; u32 code_size;                        /* programme chargé */
    int (*entry)(const FarfaAPI *, int);
    int nwin, pending, fast;
    void *lua;                                      /* programme Lua en cours (code == LUA_RUN) */
    int hidden, own_pkg;                            /* place des essais de l'Atelier Lua */
    char dataid[32];                                /* dossier de données, si autre que h.id */
    struct lua_sink sink; int has_sink;
    const u8 *rpkg; u32 rn; int rown;               /* paquet gardé pendant l'exécution (ressources) */
};
#define LUA_RUN ((u8 *)1)
static struct xapp xa[XAPP_MAX];
static int nxa, cur = -1;                           /* application qui s'exécute en ce moment */

int xapp_n(void) { return nxa; }
static int live(int i) { return i >= 0 && i < nxa && xa[i].used && !xa[i].removed; }
const char *xapp_label(int i) { return live(i) ? xa[i].h.name : NULL; }
const char *xapp_ident(int i) { return live(i) && !xa[i].hidden ? xa[i].h.id : NULL; }
int xapp_listed(int i) { return live(i) && !xa[i].hidden; }       /* menu Démarrer, gestionnaire */
int xapp_category(int i) {
    static const char *c[5] = { "bureautique", "multimedia", "internet", "jeux", "systeme" };
    if (!live(i)) return 5;
    for (int k = 0; k < 5; k++) if (!strcmp(xa[i].h.cat, c[k])) return k + 1;
    return 1;
}
int xapp_find(const char *id) { for (int i = 0; i < nxa; i++) if (live(i) && !xa[i].hidden && !strcmp(xa[i].h.id, id)) return i; return -1; }
static int find_any(const char *id) { for (int i = 0; i < nxa; i++) if (xa[i].used && !strcmp(xa[i].h.id, id)) return i; return -1; }

static int apps_dir(int create) {
    int d = fs_find(FS_ROOT, APPS_DIR);
    if (d < 0 && create) { d = fs_mkdir(FS_ROOT, APPS_DIR); if (d >= 0) fs_set_hidden(d, 1); }
    return d;
}
static void icons_free(struct xapp *a) { for (int k = 0; k < 3; k++) { kfree(a->ic[k]); a->ic[k] = NULL; } }
/* ajoute ou met à jour l'application décrite par ce paquet ; disk : vient de /Applications */
static int reg_add(const u8 *p, u32 n, int disk) {
    const struct fhdr *h = (const struct fhdr *)p;
    int i = find_any(h->id);
    if (i < 0) {
        if (nxa >= XAPP_MAX) return -1;
        i = nxa++;
        memset(&xa[i], 0, sizeof xa[i]);
        xa[i].used = 1;
    }
    struct xapp *a = &xa[i];
    if (!disk) { a->bpkg = p; a->bn = n; a->bver = h->vnum; (void)n; }
    if (disk) a->disk = 1;
    /* version active : la plus récente (à égalité, celle installée) */
    if (a->removed || !a->h.magic[0] || h->vnum > a->h.vnum || (disk && h->vnum == a->h.vnum)) {
        memcpy(&a->h, h, sizeof a->h);
        icons_free(a);
    }
    a->removed = 0;
    return i;
}
void xapps_init(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int k = 0; k < xapp_nbuiltin; k++)
        if (!pkg_check(xapp_builtin[k].p, xapp_builtin[k].n)) reg_add(xapp_builtin[k].p, xapp_builtin[k].n, 0);
    int d = apps_dir(0);
    if (d < 0) return;
    u16 it[64];
    int n = fs_list(d, it, 64);
    for (int k = 0; k < n; k++) {
        if (FE(it[k])->flags & FS_F_DIR || !name_has_ext(FE(it[k])->name, "fapp")) continue;
        /* au démarrage, seul l'en-tête est lu (le paquet a été vérifié à l'installation, et l'est de
         * nouveau à chaque lancement) : un jeu de plusieurs Mo ne ralentit pas le démarrage */
        static u8 hb[512];
        u32 size = FE(it[k])->size;
        if (size < 512 || size > PKG_MAX || fs_read_head(it[k], hb, 512) != 512) continue;
        if (!head_ok(hb, size)) reg_add(hb, size, 1);
    }
}

/* paquet de la version active : intégré (pas à libérer) ou lu sur le disque (*own = 1) */
static u8 *pkg_bytes(int i, u32 *n, int *own) {
    struct xapp *a = &xa[i];
    *own = 0;
    if (a->disk) {
        int d = apps_dir(0);
        char nm[48]; sprintf(nm, "%s.fapp", a->h.id);
        int e = d >= 0 ? fs_find(d, nm) : -1, len;
        u8 *b = e >= 0 ? fs_load(e, PKG_MAX, &len) : NULL;
        if (b && !pkg_check(b, len) && ((struct fhdr *)b)->vnum == a->h.vnum) { *n = len; *own = 1; return b; }
        kfree(b);
    }
    if (a->bpkg) { *n = a->bn; return (u8 *)a->bpkg; }
    return NULL;
}

/* début du paquet (en-tête et icône) : sans lire les ressources d'un gros paquet */
static u8 *pkg_head(int i, u32 *n, int *own) {
    struct xapp *a = &xa[i];
    *own = 0;
    if (a->disk) {
        int d = apps_dir(0);
        char nm[48]; sprintf(nm, "%s.fapp", a->h.id);
        int e = d >= 0 ? fs_find(d, nm) : -1;
        u32 want = a->h.icon_off + a->h.icon_len;
        if (want < 512) want = 512;
        u8 *b = e >= 0 && want <= FE(e)->size && want <= PKG_MAX ? kalloc_try(want) : NULL;
        if (b && fs_read_head(e, b, want) == (int)want && !head_ok(b, FE(e)->size) && ((struct fhdr *)b)->vnum == a->h.vnum) { *n = want; *own = 1; return b; }
        kfree(b);
    }
    if (a->bpkg) { *n = a->bn; return (u8 *)a->bpkg; }
    return NULL;
}

/* ---------- icônes ---------- */
static void scale(const u32 *src, int sw, int sh, u32 *dst, int d) {   /* moyenne de zones (réduction) */
    for (int y = 0; y < d; y++) for (int x = 0; x < d; x++) {
        int x0 = x * sw / d, x1 = MAX(x0 + 1, (x + 1) * sw / d), y0 = y * sh / d, y1 = MAX(y0 + 1, (y + 1) * sh / d);
        u32 a = 0, r = 0, g = 0, b = 0, n = 0;
        for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
            u32 c = src[j * sw + i], ca = c >> 24;
            a += ca; r += (c >> 16 & 255) * ca; g += (c >> 8 & 255) * ca; b += (c & 255) * ca; n++;
        }
        dst[y * d + x] = a ? (a / n) << 24 | (r / a) << 16 | (g / a) << 8 | (b / a) : 0;
    }
}
const u32 *xapp_icon(int i, int size) {
    if (i < 0 || i >= nxa || !xa[i].used) return icon(IC_DOC, size);
    struct xapp *a = &xa[i];
    int k = size <= 16 ? 0 : size <= 24 ? 1 : 2, d = k == 0 ? 16 : k == 1 ? 24 : 32;
    if (!a->ic[2]) {
        u32 n; int own;
        u8 *p = pkg_head(i, &n, &own);
        const struct fhdr *h = p ? (const struct fhdr *)p : NULL;
        int w, ht, c;
        u8 *px = h && h->icon_len ? stbi_load_from_memory(p + h->icon_off, h->icon_len, &w, &ht, &c, 4) : NULL;
        if (px) {
            u32 *src = kalloc_try(w * ht * 4);
            if (src) {
                for (int j = 0; j < w * ht; j++) src[j] = (u32)px[j * 4 + 3] << 24 | px[j * 4] << 16 | px[j * 4 + 1] << 8 | px[j * 4 + 2];
                for (int q = 0; q < 3; q++) {
                    int s = q == 0 ? 16 : q == 1 ? 24 : 32;
                    a->ic[q] = kalloc_try(s * s * 4);
                    if (a->ic[q]) scale(src, w, ht, a->ic[q], s);
                }
                kfree(src);
            }
            stbi_image_free(px);
        }
        if (own) kfree(p);
        if (!a->ic[0] || !a->ic[1] || !a->ic[2]) { icons_free(a); return icon(IC_APPS, size); }
    }
    (void)d;
    return a->ic[k];
}

/* ---------- chargement du programme (ELF « position-independent ») ---------- */
struct ehdr { u8 id[16]; u16 type, machine; u32 version, entry, phoff, shoff, flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct phdr { u32 type, offset, vaddr, paddr, filesz, memsz, flags, align; };
static const char *elf_load(const u8 *f, u32 n, struct xapp *a) {
    const struct ehdr *e = (const struct ehdr *)f;
    if (n < sizeof *e || memcmp(e->id, "\x7f" "ELF", 4) || e->id[4] != 1 || e->type != 3 || e->machine != 3 ||
        e->phoff + (u32)e->phnum * sizeof(struct phdr) > n || e->phentsize != sizeof(struct phdr))
        return "Programme de l'application incorrect.";
    const struct phdr *ph = (const struct phdr *)(f + e->phoff);
    u32 top = 0;
    for (int k = 0; k < e->phnum; k++) {
        if (ph[k].type == 3) return "Programme incorrect (chargeur dynamique demand\xc3\xa9).";
        if (ph[k].type != 1) continue;
        if (ph[k].offset + ph[k].filesz > n || ph[k].filesz > ph[k].memsz || ph[k].vaddr + ph[k].memsz > (16u << 20))
            return "Programme de l'application incorrect.";
        top = MAX(top, ph[k].vaddr + ph[k].memsz);
    }
    if (!top || e->entry >= top) return "Programme de l'application incorrect.";
    u8 *m = kalloc_try(top + 16);
    if (!m) return "M\xc3\xa9moire insuffisante pour lancer l'application.";
    memset(m, 0, top + 16);
    u32 rel = 0, relsz = 0;
    for (int k = 0; k < e->phnum; k++) {
        if (ph[k].type == 1) memcpy(m + ph[k].vaddr, f + ph[k].offset, ph[k].filesz);
    }
    for (int k = 0; k < e->phnum; k++) {
        if (ph[k].type != 2) continue;
        for (u32 o = 0; o + 8 <= ph[k].memsz && ph[k].vaddr + o + 8 <= top; o += 8) {
            s32 tag = *(s32 *)(m + ph[k].vaddr + o); u32 val = *(u32 *)(m + ph[k].vaddr + o + 4);
            if (!tag) break;
            if (tag == 17) rel = val;
            if (tag == 18) relsz = val;
            if (tag == 7 || tag == 23) { kfree(m); return "Programme incorrect (relocations non prises en charge)."; }
        }
    }
    if (rel + relsz > top) { kfree(m); return "Programme de l'application incorrect."; }
    for (u32 o = 0; o + 8 <= relsz; o += 8) {
        u32 off = *(u32 *)(m + rel + o), info = *(u32 *)(m + rel + o + 4);
        if ((info & 255) == 0) continue;
        if ((info & 255) != 8 || off + 4 > top) { kfree(m); return "Programme incorrect (relocation non prise en charge)."; }
        *(u32 *)(m + off) += (u32)m;
    }
    a->code = m; a->code_size = top;
    a->entry = (int (*)(const FarfaAPI *, int))(m + e->entry);
    return NULL;
}
static int host_pending(void *h);
static void drop_pkg(struct xapp *a) {
    jeu_fin_appli((int)(a - xa));                   /* sons et musique de l'application (la musique peut lire le paquet) */ if (a->rown) kfree((void *)a->rpkg); a->rpkg = NULL; a->rn = 0; a->rown = 0; }
static void unload(struct xapp *a) {
    if (!a->code || a->nwin) return;
    if (a->fast) { a->fast = 0; pit_set(0); }
    if (a->code == LUA_RUN) {                       /* programme Lua : état fermé, sauf boîte de dialogue en attente */
        void *h = a->lua;
        a->lua = NULL; a->code = NULL;
        drop_pkg(a);
        if (h && !host_pending(h)) lua_app_stop(h);
        return;
    }
    drop_pkg(a);
    if (a->pending) { a->code = NULL; a->entry = NULL; return; }   /* une boîte de dialogue peut encore rappeler : on garde */
    kfree(a->code); a->code = NULL; a->entry = NULL;
}
static const FarfaAPI api;
void xapp_run(int i, int file) {
    if (!live(i)) return;
    struct xapp *a = &xa[i];
    if (!a->code) {
        u32 n; int own;
        u8 *p = pkg_bytes(i, &n, &own);
        if (!p) { msgbox(NULL, a->h.name, "Le paquet de l'application est introuvable.", MB_OK, NULL, NULL); return; }
        const char *err = pkg_check(p, n);
        const struct fhdr *h = (const struct fhdr *)p;
        if (!err && h->format == 2) {               /* programme Lua */
            char chunk[52];
            sprintf(chunk, "=%s", a->hidden ? "programme" : a->h.name);
            a->code = LUA_RUN; a->lua = NULL;
            drop_pkg(a); a->rpkg = p; a->rn = n; a->rown = own;    /* gardé : ressources */
            int save = cur;
            cur = i;
            lua_app_start(&api, a->h.name, (const char *)p + h->code_off, h->code_len, file, a->has_sink ? &a->sink : NULL, chunk, &a->lua);
            cur = save;
            if (!a->lua && a->code == LUA_RUN) { a->code = NULL; drop_pkg(a); msgbox(NULL, a->h.name, "M\xc3\xa9moire insuffisante.", MB_OK, NULL, NULL); return; }
            if (!a->nwin) unload(a);
            return;
        }
        if (!err) err = elf_load(p + h->code_off, h->code_len, a);
        if (err) { if (own) kfree(p); msgbox(NULL, a->h.name, err, MB_OK, NULL, NULL); return; }
        drop_pkg(a);
        if (res_block(p, n, &a->rn)) { a->rpkg = p; a->rn = n; a->rown = own; }   /* gardé : ressources */
        else if (own) kfree(p);
    }
    if (a->code == LUA_RUN) {                       /* déjà lancé : le programme décide (nouveau_lancement) */
        int save = cur;
        cur = i;
        lua_app_again(a->lua, file);
        cur = save;
        return;
    }
    int save = cur;
    cur = i;
    int ok = a->entry(&api, file);
    cur = save;
    if (!ok) msgbox(NULL, a->h.name, "Cette application demande une version plus r\xc3\xa9""cente de FarfaOS.", MB_OK, NULL, NULL);
    if (!a->nwin) unload(a);
}
static int ncase_eq(const char *a, const char *b, int n) { for (int k = 0; k < n; k++) if (to_lower((u8)a[k]) != to_lower((u8)b[k])) return 0; return 1; }
/* application qui sait ouvrir ce fichier (extensions du manifeste), -1 sinon */
int xapp_for_file(int e) {
    const char *n = FE(e)->name, *dot = NULL;
    for (const char *p = n; *p; p++) if (*p == '.') dot = p;
    if (!dot || !dot[1]) return -1;
    for (int i = 0; i < nxa; i++) {
        if (!live(i) || xa[i].hidden || !xa[i].h.exts[0]) continue;
        const char *s = xa[i].h.exts;
        while (*s) {
            const char *t = s; while (*t && *t != ',') t++;
            if (t - s == (int)strlen(dot + 1) && ncase_eq(s, dot + 1, t - s)) return i;
            s = *t ? t + 1 : t;
        }
    }
    return -1;
}

/* ---------- fenêtres des applications ---------- */
struct xwin { int used; struct window *w; Rappels r; void *data; int app; struct menubar mb; };
static struct xwin xws[32];
static struct window *cb_win;                       /* fenêtre dont un rappel s'exécute (coordonnées ajustées) */
static int ox, oy;                                  /* origine du dessin */
static struct rect clip0;
static struct xwin *xw_of(struct window *w) {
    if (!w) return NULL;
    for (int k = 0; k < 32; k++) if (xws[k].used && xws[k].w == w) return &xws[k];
    return NULL;
}
static void enter(struct xwin *x, struct window *w, int *save_app, struct window **save_w, int *sx, int *sy, struct rect *sc) {
    *save_app = cur; *save_w = cb_win; *sx = ox; *sy = oy; *sc = clip0;
    cur = x->app; cb_win = w; ox = CX(w); oy = CY(w); clip0 = gfx_get_clip();
}
static void a_target_end(void);
static void leave(int save_app, struct window *save_w, int sx, int sy, struct rect sc) {
    a_target_end();                                 /* dessin dans une image oublié ouvert : refermé */
    cur = save_app; cb_win = save_w; ox = sx; oy = sy; clip0 = sc;
}
#define CALL(w, stmt) do { struct xwin *x_ = w->data; int a_; struct window *w_; int sx_, sy_; struct rect c_; \
    enter(x_, w, &a_, &w_, &sx_, &sy_, &c_); stmt; leave(a_, w_, sx_, sy_, c_); } while (0)
static void xw_draw(struct window *w) {
    struct xwin *x = w->data;
    gfx_round_ex(CX(w), CY(w), CW(w), CH(w), w->max ? 0 : 8, T.win, 12);
    if (x->r.dessiner) CALL(w, x->r.dessiner(w));
}
static int xw_mouse(struct window *w, int ev, int mx, int my, int arg) {
    struct xwin *x = w->data; int r = 0;
    if (x->r.souris) CALL(w, r = x->r.souris(w, ev, mx, my, arg));
    return r;
}
static void xw_key(struct window *w, struct key_event *k) {
    struct xwin *x = w->data;
    if (x->r.clavier) CALL(w, x->r.clavier(w, (const Touche *)k));
}
static int xw_close(struct window *w) {
    struct xwin *x = w->data; int r = 1;
    if (x->r.fermer) CALL(w, r = x->r.fermer(w));
    if (!r) return 0;
    x->used = 0;
    struct xapp *a = &xa[x->app];
    if (a->nwin > 0) a->nwin--;
    if (!a->nwin) unload(a);
    return 1;
}
static void xw_tick(struct window *w) { struct xwin *x = w->data; if (x->r.seconde) CALL(w, x->r.seconde(w)); }
static void xw_poll(struct window *w) { struct xwin *x = w->data; if (x->r.animer) CALL(w, x->r.animer(w)); }
static const struct winops xw_ops = { xw_draw, xw_mouse, xw_key, xw_close, xw_tick, xw_poll, NULL };
static void xw_menu_cb(int id, void *ctx) {
    struct xwin *x = ctx;
    if (!x->used || !x->r.menu) return;
    int sa = cur; cur = x->app; x->r.menu(x->w, id); cur = sa;
}
static void xw_menu_prep(void *ctx) {
    struct xwin *x = ctx;
    if (!x->used || !x->r.preparer_menu) return;
    int sa = cur; cur = x->app; x->r.preparer_menu(x->w); cur = sa;
}

/* ---------- l'API ---------- */
static Fenetre *a_win_open(const char *title, int w, int h, const Rappels *r, void *data) {
    if (cur < 0) return NULL;
    struct xwin *x = NULL;
    for (int k = 0; k < 32; k++) if (!xws[k].used) { x = &xws[k]; break; }
    if (!x) { show_toast("Trop de fen\xc3\xaatres ouvertes"); return NULL; }
    memset(x, 0, sizeof *x);
    x->used = 1; x->app = cur; x->data = data;
    if (r) x->r = *r;
    struct window *win = win_create(APP_X0 + cur, title, IC_EXT + cur, MIN(w, scr_w - 20), MIN(h + TITLE_H, scr_h - TASKBAR_H - 10), &xw_ops, x);
    if (!win) { x->used = 0; return NULL; }
    x->w = win;
    xa[cur].nwin++;
    return win;
}
static int ok_win(Fenetre *f) { return f && f->used && xw_of(f); }
static void a_win_close(Fenetre *f) { if (ok_win(f)) win_close(f); }
static void a_win_redraw(Fenetre *f) { if (ok_win(f)) win_invalidate(f); }
static void a_win_title(Fenetre *f, const char *t) { if (ok_win(f)) { strlcpy(f->title, t, sizeof f->title); win_invalidate_frame(f); } }
static void *a_win_data(Fenetre *f) { struct xwin *x = ok_win(f) ? f->data : NULL; return x ? x->data : NULL; }
static int a_win_w(Fenetre *f) { return ok_win(f) ? CW(f) : 0; }
static int a_win_h(Fenetre *f) { return ok_win(f) ? CH(f) - (f != cb_win && f->mbar ? MBAR_H : 0) : 0; }
static void a_win_size(Fenetre *f, int w, int h) { if (ok_win(f)) win_set_client_size(f, w, h); }
static void a_win_limits(Fenetre *f, int wmin, int hmin, int res) {
    if (!ok_win(f)) return;
    f->minw = MAX(wmin, 200); f->minh = hmin + TITLE_H + (f->mbar ? MBAR_H : 0); f->resizable = res;
}
static void a_win_menus(Fenetre *f, const Menu *m, int n) {
    if (!ok_win(f)) return;
    struct xwin *x = f->data;
    int had = f->mbar != NULL;
    if (!m || n <= 0) { if (had) { f->mbar = NULL; f->h -= MBAR_H; win_invalidate_frame(f); } return; }
    x->mb = (struct menubar){ (const struct mbar_menu *)m, n, xw_menu_cb, xw_menu_prep, x, -1, -1 };
    f->mbar = &x->mb;
    if (!had) { f->h += MBAR_H; f->minh += MBAR_H; }
    win_invalidate_frame(f);
}
static void a_win_front(Fenetre *f) { if (ok_win(f)) win_focus(f); }
static int a_win_active(Fenetre *f) { return ok_win(f) && win_focused() == f; }

static void a_rect(int x, int y, int w, int h, couleur c) { gfx_fill(ox + x, oy + y, w, h, c); }
static void a_round(int x, int y, int w, int h, int r, couleur c) { gfx_round(ox + x, oy + y, w, h, r, c); }
static void a_roundb(int x, int y, int w, int h, int r, couleur c) { gfx_round_border(ox + x, oy + y, w, h, r, c); }
static void a_circle(int x, int y, int r, couleur c) { gfx_circle(ox + x, oy + y, r, c); }
static void a_ring(int x, int y, int r, int t, couleur c) { gfx_ring(ox + x, oy + y, r, t, c); }
static void a_line(float x0, float y0, float x1, float y1, float t, couleur c) { gfx_line(ox + x0, oy + y0, ox + x1, oy + y1, t, c); }
static struct font *const fonts[7] = { &font_ui, &font_uib, &font_sm, &font_title, &font_big, &font_huge, &font_mono };
static const struct font *fnt(int p) { return fonts[p >= 0 && p < 7 ? p : 0]; }
/* POLICE_ENORME n'a que les chiffres (horloges, scores) : pour un autre texte, la grande police */
static const struct font *fnt_s(int p, const char *s) {
    if (p == POLICE_ENORME && s)
        for (const u8 *c = (const u8 *)s; *c; c++)
            if (!((*c >= '0' && *c <= '9') || *c == ' ' || *c == ',' || *c == '.' || *c == '-' || *c == '+' || *c == ':' || *c == '%' || *c == '/'))
                return fonts[POLICE_GRANDE];
    return fnt(p);
}
static int a_text(int p, int x, int y, couleur c, const char *s) { return gfx_text(fnt_s(p, s), ox + x, oy + y, c, s) - ox; }
static int a_textw(int p, const char *s) { return text_w(fnt_s(p, s), s); }
static int a_textul(int p, int x, int y, couleur c, const char *s, int mw) { return gfx_text_ul(fnt_s(p, s), ox + x, oy + y, c, s, mw) - ox; }
static int a_fonth(int p) { return fnt(p)->height; }
static void a_image(const couleur *px, int w, int h, int x, int y, int al) { if (px && w > 0 && h > 0) gfx_blit(px, w, h, ox + x, oy + y, CLAMP(al, 0, 255)); }
static void a_clip(int x, int y, int w, int h) { struct rect r = { ox + x, oy + y, w, h }; if (!rect_intersect(&r, clip0)) r.w = r.h = 0; gfx_clip_rect(r); }
static void a_unclip(void) { gfx_clip_rect(clip0); }
static Theme theme_buf;
static const Theme *a_theme(void) {
    theme_buf = (Theme){ T.dark, T.text, T.text2, T.text3, T.win, T.side, T.border, T.accent, T.accent_hover, T.on_accent,
                         T.sel, T.hover, T.sep, T.card, T.card_border, T.field, T.field_border,
                         T.ctl, T.ctl_hover, T.ctl_press, T.ctl_border, T.accent_press };
    return &theme_buf;
}
static void a_bg(couleur c) { if (cb_win) gfx_round_ex(ox, oy, CW(cb_win), CH(cb_win), cb_win->max ? 0 : 8, c, 12); }
static void a_button(int x, int y, int w, int h, const char *t, int f) { ui_button(ox + x, oy + y, w, h, t, f); }
static void a_check(int x, int y, int on, int hv) { ui_check(ox + x, oy + y, on, hv); }
static void a_toggle(int x, int y, int on, int hv) { ui_toggle(ox + x, oy + y, on, hv); }
static void a_radio(int x, int y, int on, int hv) { ui_radio(ox + x, oy + y, on, hv); }
static void a_card(int x, int y, int w, int h) { ui_card(ox + x, oy + y, w, h); }
static void a_scroll(int x, int y, int h, int t, int v, int p) { ui_scrollbar(ox + x, oy + y, h, t, v, p); }
struct champ { struct ledit e; char out[400]; };
static Champ *a_ed_new(int max) {
    Champ *c = kalloc_try(sizeof *c);
    if (!c) return NULL;
    memset(c, 0, sizeof *c);
    c->e.max = CLAMP(max, 1, (int)sizeof c->e.buf - 1);
    return c;
}
static void a_ed_free(Champ *c) { kfree(c); }
static void a_ed_draw(Champ *c, int x, int y, int w, int h, int f) { if (c) ui_ledit(ox + x, oy + y, w, h, &c->e, f); }
static int a_ed_key(Champ *c, const Touche *t) { if (!c || !t) return 0; struct key_event k = *(const struct key_event *)t; return ledit_key(&c->e, &k); }
static const char *a_ed_text(Champ *c) { if (!c) return ""; to_utf8(c->e.buf, c->out, sizeof c->out); return c->out; }
static void a_ed_set(Champ *c, const char *s) { if (!c) return; char l[128]; to_l1(s, l, MIN((int)sizeof l, c->e.max + 1)); ledit_set(&c->e, l); }

/* boîtes de dialogue : le rappel s'exécute avec l'application courante rétablie */
struct dctx { int used, app; void *cb, *ctx, *lua; };
static struct dctx dcs[16];
static struct dctx *dc_new(void *cb, void *ctx) {
    for (int k = 0; k < 16; k++) if (!dcs[k].used) {
        dcs[k] = (struct dctx){ 1, cur, cb, ctx, cur >= 0 ? xa[cur].lua : NULL };
        if (cur >= 0) xa[cur].pending++;
        return &dcs[k];
    }
    return NULL;
}
static int host_pending(void *h) { for (int k = 0; k < 16; k++) if (dcs[k].used && dcs[k].lua == h) return 1; return 0; }
/* le rappel peut-il s'exécuter ? (application toujours lancée, même programme Lua) */
static int dc_alive(struct dctx *d) { return xa[d->app].code != NULL && d->lua == xa[d->app].lua; }
static void dc_end(struct dctx *d) {
    d->used = 0;
    struct xapp *a = &xa[d->app];
    if (a->pending > 0) a->pending--;
    if (d->lua && d->lua != a->lua && !host_pending(d->lua)) lua_app_stop(d->lua);   /* programme Lua déjà terminé */
}
static void d_msg(int r, void *ctx) {
    struct dctx *d = ctx; void (*cb)(int, void *) = d->cb; void *c = d->ctx; int sa = cur;
    int ok = dc_alive(d);
    dc_end(d);
    if (cb && ok) { cur = d->app; cb(r, c); cur = sa; }
}
static void d_input(int ok, const char *text, void *ctx) {
    struct dctx *d = ctx; void (*cb)(int, const char *, void *) = d->cb; void *c = d->ctx; int sa = cur;
    int alive = dc_alive(d);
    dc_end(d);
    static char u[400]; to_utf8(text ? text : "", u, sizeof u);
    if (cb && alive) { cur = d->app; cb(ok, u, c); cur = sa; }
}
static void d_file(int ok, int dir, const char *name, void *ctx) {
    struct dctx *d = ctx; void (*cb)(int, int, const char *, void *) = d->cb; void *c = d->ctx; int sa = cur;
    int alive = dc_alive(d);
    dc_end(d);
    static char u[200]; to_utf8(name ? name : "", u, sizeof u);
    if (cb && alive) { cur = d->app; cb(ok, dir, u, c); cur = sa; }
}
static void d_menu(int id, void *ctx) { d_msg(id, ctx); }
static struct window *owner(Fenetre *f) { return ok_win(f) ? f : NULL; }
static void a_msg(Fenetre *f, const char *t, const char *s, int b, void (*cb)(int, void *), void *ctx) {
    struct dctx *d = dc_new(cb, ctx);
    msgbox(owner(f), t, s, b == MESSAGE_OUI_NON ? MB_YESNO : b, d ? d_msg : NULL, d);   /* (MESSAGE_OUI_NON vaut 2 dans farfa.h) */
}
static void a_input(Fenetre *f, const char *t, const char *p, const char *init, void (*cb)(int, const char *, void *), void *ctx) {
    struct dctx *d = dc_new(cb, ctx);
    char l[128]; to_l1(init ? init : "", l, sizeof l);
    inputbox_long(owner(f), t, p, l, d ? d_input : NULL, d);
}
static void a_file(Fenetre *f, int save, int dir, const char *name, void (*cb)(int, int, const char *, void *), void *ctx) {
    struct dctx *d = dc_new(cb, ctx);
    char l[FS_NAME]; to_l1(name ? name : "", l, sizeof l);
    filedlg(owner(f), save, dir, l, d ? d_file : NULL, d);
}
static void a_menu(Fenetre *f, int x, int y, const ElementMenu *it, int n, void (*cb)(int, void *), void *ctx) {
    if (!ok_win(f) || !it || n <= 0) return;
    struct dctx *d = dc_new(cb, ctx);
    int bx = CX(f), by = CY(f) + (f != cb_win && f->mbar ? MBAR_H : 0);
    menu_open(bx + x, by + y, (const struct menu_item *)it, n, d ? d_menu : NULL, d);
}
static void a_toast(const char *t) { show_toast(t); }

static int a_userdir(int k) { return user_dir(k); }
static int a_datadir(void) {
    if (cur < 0) return FS_ROOT;
    int d = apps_dir(1), dd = d >= 0 ? fs_find(d, DATA_DIR) : -1;
    if (d >= 0 && dd < 0) dd = fs_mkdir(d, DATA_DIR);
    if (dd < 0) return FS_ROOT;
    const char *id = xa[cur].dataid[0] ? xa[cur].dataid : xa[cur].h.id;
    int e = fs_find(dd, id);
    if (e < 0) e = fs_mkdir(dd, id);
    return e < 0 ? FS_ROOT : e;
}
static int a_find(int d, const char *n) { char l[FS_NAME]; to_l1(n, l, sizeof l); return fs_find(d, l); }
static int a_list(int d, int *out, int max) {
    u16 tmp[256]; int n = fs_list(d, tmp, MIN(max, 256));
    for (int k = 0; k < n; k++) out[k] = tmp[k];
    return n;
}
static const char *a_name(int e) {
    static char buf[4][128]; static int r;
    char *b = buf[r++ & 3];
    if (e < 0 || (e != FS_ROOT && !FE(e)->name[0])) return "";
    to_utf8(e == FS_ROOT ? "Ce PC" : fs_name(e), b, 128);
    return b;
}
static int a_isdir(int e) { return e == FS_ROOT || fs_is_dir(e); }
static unsigned a_size(int e) { return e < 0 || e == FS_ROOT ? 0 : fs_size_of(e); }
static int a_parent(int e) { return e < 0 || e == FS_ROOT ? FS_ROOT : FE(e)->parent; }
static void *a_read(int d, const char *n, int *len) {
    int e = a_find(d, n), l = 0;
    if (e < 0) { fs_err = E_NF; return NULL; }
    void *b = fs_load(e, 64u << 20, &l);
    if (b && len) *len = l;
    return b;
}
static int a_write(int d, const char *n, const void *p, int len) {
    char l[FS_NAME]; to_l1(n, l, sizeof l);
    int e = fs_write(d, l, p, len);
    if (e >= 0) files_refresh_all();
    return e;
}
static int a_mkdir(int d, const char *n) { char l[FS_NAME]; to_l1(n, l, sizeof l); int e = fs_mkdir(d, l); if (e >= 0) files_refresh_all(); return e; }
static int a_delete(int e) { int r = fs_trash(e) < 0 ? -1 : 0; files_refresh_all(); return r; }
static const char *a_err(void) { return fs_errmsg(fs_err); }
static void a_open(int e) { if (e >= 0 && e != FS_ROOT) shell_open(e); }

/* réglages : fichier « reglages.txt » (cle=valeur) dans le dossier de l'application */
static int a_get(const char *key, int def) {
    int n; char *b = a_read(a_datadir(), "reglages.txt", &n);
    if (!b) return def;
    int kl = strlen(key), v = def;
    for (int p = 0; p < n;) {
        int e = p; while (e < n && b[e] != '\n') e++;
        if (e - p > kl && !memcmp(b + p, key, kl) && b[p + kl] == '=') {
            int neg = 0, x = 0, q = p + kl + 1;
            if (q < e && b[q] == '-') { neg = 1; q++; }
            while (q < e && b[q] >= '0' && b[q] <= '9') x = x * 10 + b[q++] - '0';
            v = neg ? -x : x;
        }
        p = e + 1;
    }
    kfree(b);
    return v;
}
static void a_set(const char *key, int val) {
    int d = a_datadir(), n = 0;
    char *b = a_read(d, "reglages.txt", &n);
    int kl = strlen(key), on = 0;
    char *o = kalloc_try(n + kl + 24);
    if (!o) { kfree(b); return; }
    for (int p = 0; b && p < n;) {
        int e = p; while (e < n && b[e] != '\n') e++;
        if (!(e - p > kl && !memcmp(b + p, key, kl) && b[p + kl] == '=') && e > p) { memcpy(o + on, b + p, e - p); on += e - p; o[on++] = '\n'; }
        p = e + 1;
    }
    on += sprintf(o + on, "%s=%d\n", key, val);
    fs_write(d, "reglages.txt", (u8 *)o, on);
    kfree(o); kfree(b);
}
static void *a_alloc(unsigned n) { return kalloc_try(n ? n : 1); }
static void a_free(void *p) { kfree(p); }
static int a_vsprintf(char *b, const char *f, __builtin_va_list ap) { return vsprintf(b, f, ap); }
static unsigned a_ms(void) { return clock_ms(); }
static void a_date(Date *d) { rtc_read((struct datetime *)d); }
static unsigned a_rand(void) { return rand32(); }
static void a_fast(int on) {
    if (cur < 0 || !!on == xa[cur].fast) return;
    xa[cur].fast = !!on; pit_set(!!on);
}
static void a_copy(const char *s, int n) {
    if (!s) return;
    int l = n < 0 ? (int)strlen(s) : n;
    char *u = kalloc_try(l + 1), *o = kalloc_try(l + 1);
    if (!u || !o) { kfree(u); kfree(o); return; }
    memcpy(u, s, l); u[l] = 0; to_l1(u, o, l + 1);
    clip_set(o, -1);
    kfree(u); kfree(o);
}
static const char *a_paste(int *n) {
    static char *buf;
    int l; const char *s = clip_get(&l);
    kfree(buf); buf = kalloc_try(l * 3 + 8);
    if (!buf) { if (n) *n = 0; return ""; }
    char *t = kalloc_try(l + 1);
    if (!t) { buf[0] = 0; if (n) *n = 0; return buf; }
    memcpy(t, s, l); t[l] = 0;
    to_utf8(t, buf, l * 3 + 8); kfree(t);
    if (n) *n = strlen(buf);
    return buf;
}
static Image *a_imgload(int d, const char *nm) {
    int n; u8 *b = a_read(d, nm, &n);
    if (!b) return NULL;
    int w, h, c;
    u8 *px = stbi_load_from_memory(b, n, &w, &h, &c, 4);
    kfree(b);
    if (!px) return NULL;
    Image *im = kalloc_try(sizeof *im);
    u32 *p = im ? kalloc_try(w * h * 4) : NULL;
    if (!p) { kfree(im); stbi_image_free(px); return NULL; }
    for (int k = 0; k < w * h; k++) p[k] = (u32)px[k * 4 + 3] << 24 | px[k * 4] << 16 | px[k * 4 + 1] << 8 | px[k * 4 + 2];
    stbi_image_free(px);
    im->largeur = w; im->hauteur = h; im->pixels = p;
    return im;
}
static void a_imgfree(Image *im) { if (im) { kfree(im->pixels); kfree(im); } }

/* ---------- ressources (API 2) ---------- */
static const u8 *cur_res(u32 *len) {
    if (cur < 0 || !xa[cur].rpkg) return NULL;
    return res_block(xa[cur].rpkg, xa[cur].rn, len);
}
static int res_eq(const char *a, const char *b) {   /* sans tenir compte des majuscules (ASCII) ; « \ » = « / » */
    for (;; a++, b++) {
        int x = to_lower((u8)*a), y = to_lower((u8)*b);
        if (x == '\\') x = '/';
        if (y == '\\') y = '/';
        if (x != y) return 0;
        if (!x) return 1;
    }
}
static const void *a_res(const char *nom, int *taille) {
    u32 bl; const u8 *b = cur_res(&bl);
    if (taille) *taille = 0;
    if (!b || !nom) return NULL;
    while (*nom == '/') nom++;
    u32 cnt = *(const u32 *)(b + 4);
    for (u32 k = 0; k < cnt; k++) {
        const u32 *e = (const u32 *)(b + 8 + k * 12);
        if (res_eq((const char *)b + e[0], nom)) { if (taille) *taille = e[2]; return b + e[1]; }
    }
    return NULL;
}
static Image *img_decode(const u8 *b, int n) {
    int w, h, c;
    u8 *px = b && n > 0 ? stbi_load_from_memory(b, n, &w, &h, &c, 4) : NULL;
    if (!px) return NULL;
    Image *im = kalloc_try(sizeof *im);
    u32 *p = im ? kalloc_try(w * h * 4) : NULL;
    if (!p) { kfree(im); stbi_image_free(px); return NULL; }
    for (int k = 0; k < w * h; k++) p[k] = (u32)px[k * 4 + 3] << 24 | px[k * 4] << 16 | px[k * 4 + 1] << 8 | px[k * 4 + 2];
    stbi_image_free(px);
    im->largeur = w; im->hauteur = h; im->pixels = p;
    return im;
}
static Image *a_resimg(const char *nom) { int n; const u8 *b = a_res(nom, &n); return img_decode(b, n); }
/* ---------- kit jeux (API 3) ---------- */
static int a_held(int code) {
    struct window *w = win_focused();
    struct xwin *x = xw_of(w);
    if (!x && w && w->owner) x = xw_of(w->owner);
    if (!x || x->app != cur) return 0;
    return kbd_held(code);
}
static int a_sload(const void *d, int n) { return jeu_son_charger(cur, d, n); }
static void a_sfree(int s) { jeu_son_liberer(cur, s); }
static int a_splay(int s, int v, int l) { return jeu_son_jouer(cur, s, v, l); }
static void a_sstop(int v) { jeu_son_arreter(cur, v); }
static void a_svol(int v, int vol) { jeu_son_regler(cur, v, vol); }
static int a_splaying(int v) { return jeu_son_joue(cur, v); }
static int a_mplay(const void *d, int n, int loop, int vol) { return jeu_musique(cur, d, n, loop, vol, 0); }
static void a_mstop(void) { jeu_musique_arreter(cur); }
static void a_mvol(int v) { jeu_musique_volume(cur, v); }
static void a_sprite(const Image *im, int sx, int sy, int sl, int sh, float cx, float cy, float w, float h, float ang, int fl, int op) {
    if (!im || !im->pixels) return;
    jeu_sprite(im->pixels, im->largeur, im->hauteur, sx, sy, sl, sh, ox + cx, oy + cy, w, h, ang, fl, op);
}
static struct { int on, ox, oy; struct rect clip0; } TG;
static int a_target(Image *im) {
    if (TG.on || !im || !im->pixels || !jeu_cible(im->pixels, im->largeur, im->hauteur)) return 0;
    TG.on = 1; TG.ox = ox; TG.oy = oy; TG.clip0 = clip0;
    ox = oy = 0; clip0 = gfx_get_clip();
    return 1;
}
static void a_target_end(void) {
    if (!TG.on) return;
    jeu_cible_fin();
    ox = TG.ox; oy = TG.oy; clip0 = TG.clip0; TG.on = 0;
}
static int a_bigtext(int x, int y, couleur c, const char *s, int size, int st) { return jeu_texte(ox + x, oy + y, c, s, size, st) - ox; }
static int a_bigtextw(const char *s, int size, int st) { return jeu_texte_largeur(s, size, st); }
static int a_bigtexth(int size, int st) { return jeu_texte_hauteur(size, st); }
/* ---------- JSON (API 4, mod_json.c) ---------- */
Json *json_lire(const char *s, int n, char *err, int errmax);
void json_liberer(Json *j);
Json *json_champ(const Json *o, const char *cle);
char *json_ecrire(const Json *j, int ind);
Json *json_nouveau(int type);
Json *json_nombre_nouveau(double v);
Json *json_entier_nouveau(long long v);
Json *json_texte_nouveau(const char *s);
int json_ajouter(Json *c, const char *cle, Json *v);
static int a_rescount(void) { u32 bl; const u8 *b = cur_res(&bl); return b ? (int)*(const u32 *)(b + 4) : 0; }
static const char *a_resname(int i) {
    u32 bl; const u8 *b = cur_res(&bl);
    if (!b || i < 0 || (u32)i >= *(const u32 *)(b + 4)) return NULL;
    return (const char *)b + ((const u32 *)(b + 8 + i * 12))[0];
}
static void a_beep(int hz, int ms) { audio_tone(hz, ms); }
static const char *a_osver(void) { return OS_REF; }
static int a_scrw(void) { return scr_w; }
static int a_scrh(void) { return scr_h; }

static const FarfaAPI api = {
    sizeof(FarfaAPI), FARFA_API_VERSION,
    a_win_open, a_win_close, a_win_redraw, a_win_title, a_win_data, a_win_w, a_win_h, a_win_size, a_win_limits, a_win_menus,
    a_win_front, a_win_active,
    a_rect, a_round, a_roundb, a_circle, a_ring, a_line, a_text, a_textw, a_textul, a_fonth, a_image, a_clip, a_unclip, a_theme, a_bg,
    a_button, a_check, a_toggle, a_radio, a_card, a_scroll, a_ed_new, a_ed_free, a_ed_draw, a_ed_key, a_ed_text, a_ed_set,
    a_msg, a_input, a_file, a_menu, a_toast,
    a_userdir, a_datadir, a_find, a_list, a_name, a_isdir, a_size, a_parent, a_read, a_write, a_mkdir, a_delete, a_err, a_open,
    a_get, a_set,
    a_alloc, a_free, a_vsprintf,
    a_ms, a_date, a_rand, a_fast,
    a_copy, a_paste,
    a_imgload, a_imgfree,
    a_beep,
    a_osver, a_scrw, a_scrh,
    a_res, a_resimg, a_rescount, a_resname,
    a_held, a_sload, a_sfree, a_splay, a_sstop, a_svol, a_splaying, a_mplay, a_mstop, a_mvol,
    a_sprite, a_target, a_target_end, a_bigtext, a_bigtextw, a_bigtexth,
    json_lire, json_liberer, json_champ, json_ecrire, json_nouveau, json_nombre_nouveau, json_entier_nouveau,
    json_texte_nouveau, json_ajouter,
};

/* ---------- installation ---------- */
static int running(int i) { return i >= 0 && xa[i].nwin > 0; }
static void close_app_windows(int i) {
    struct window *l[32]; int n = 0;
    for (int k = 0; k < 32; k++) if (xws[k].used && xws[k].app == i) l[n++] = xws[k].w;
    for (int k = 0; k < n; k++) if (l[k]->used) win_close(l[k]);
}
/* ---------- paquets fabriqués par l'Atelier Lua ---------- */
static int field_ok(const char *v, int size) { return (int)strlen(v) < size; }
/* version de l'API dont a besoin un programme Lua : 4 s'il emploie json, 3 le kit jeux, 2 s'il a des
 * ressources, sinon 1 (il marche alors aussi sur les FarfaOS plus anciens) ; comme sdk/farfapack.py */
static int has_text(const u8 *c, u32 n, const char *w) {
    u32 l = strlen(w);
    for (u32 i = 0; i + l <= n; i++) if (!memcmp(c + i, w, l)) return 1;
    return 0;
}
static u32 lua_api_needed(const u8 *code, u32 n, u32 reslen) {
    static const char *const v3[] = { "clavier.", "son.charger", "son.depuis_donnees", "son.musique", "son.arreter", "son.volume",
        "son.en_cours", "dessin.sprite", "grand_texte", ":dessiner(", NULL };
    if (has_text(code, n, "json.")) return 4;
    for (int k = 0; v3[k]; k++) if (has_text(code, n, v3[k])) return 3;
    return reslen ? 2 : 1;
}
/* paquet de format 2 (programme Lua) ; textes en UTF-8 ; NULL et err rempli si un champ ne va pas */
u8 *xapp_make_lua_pkg(const struct lua_manifest *m, const u8 *icon, u32 iconlen, const u8 *code, u32 codelen,
                      const u8 *res, u32 reslen, u32 *outn, char *err) {
    const char *id = m->id;
    if (!id[0]) { strcpy(err, "Il manque l'identifiant de l'application (ligne \xc2\xab -- @id: \xc2\xbb)."); return NULL; }
    for (const char *c = id; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) {
            strcpy(err, "L'identifiant ne doit contenir que des minuscules sans accents, des chiffres et des tirets."); return NULL;
        }
    if (!field_ok(id, 32)) { strcpy(err, "L'identifiant est trop long (31 caract\xc3\xa8res au plus)."); return NULL; }
    if (!m->name[0]) { strcpy(err, "Il manque le nom de l'application (ligne \xc2\xab -- @nom: \xc2\xbb)."); return NULL; }
    if (!field_ok(m->name, 48) || !field_ok(m->author, 48) || !field_ok(m->exts, 48) || !field_ok(m->desc, 256) || !field_ok(m->version, 16)) {
        strcpy(err, "Un des champs est trop long (nom et auteur : 47 octets, description : 255)."); return NULL;
    }
    static const char *cats[5] = { "bureautique", "multimedia", "internet", "jeux", "systeme" };
    const char *cat = m->cat[0] ? m->cat : "bureautique";
    int ok = 0;
    for (int k = 0; k < 5; k++) if (!strcmp(cat, cats[k])) ok = 1;
    if (!ok) { strcpy(err, "Cat\xc3\xa9gorie inconnue : bureautique, multimedia, internet, jeux ou systeme."); return NULL; }
    u32 v[3] = { 0, 0, 0 }; int k = 0; const char *p = m->version[0] ? m->version : "1.0";
    while (k < 3) {
        if (*p < '0' || *p > '9') break;
        while (*p >= '0' && *p <= '9') v[k] = v[k] * 10 + *p++ - '0';
        k++;
        if (*p != '.') break;
        p++;
    }
    if (*p || !k || v[0] > 999 || v[1] > 99 || v[2] > 99) { strcpy(err, "La version doit s'\xc3\xa9""crire comme 1.0 ou 1.2.3."); return NULL; }
    u32 n = 512 + iconlen + codelen + reslen;
    if (n > PKG_MAX) { sprintf(err, "L'application d\xc3\xa9passe %d Mo (ressources trop grosses).", PKG_MAX >> 20); return NULL; }
    u8 *b = kalloc_try(n);
    if (!b) { strcpy(err, "M\xc3\xa9moire insuffisante."); return NULL; }
    memset(b, 0, 512);
    struct fhdr *h = (struct fhdr *)b;
    /* API 1 sans ressources : l'application marche aussi sur les FarfaOS plus anciens */
    memcpy(h->magic, "FAPP", 4); h->format = 2; h->hsize = 512; h->api = lua_api_needed(code, codelen, reslen);
    h->vnum = v[0] * 10000 + v[1] * 100 + v[2];
    strcpy(h->id, id); strcpy(h->name, m->name); strcpy(h->ver, m->version[0] ? m->version : "1.0");
    strcpy(h->author, m->author); strcpy(h->cat, cat); strcpy(h->exts, m->exts); strcpy(h->desc, m->desc);
    h->icon_off = 512; h->icon_len = iconlen; h->code_off = 512 + iconlen; h->code_len = codelen;
    memcpy(b + 512, icon, iconlen); memcpy(b + 512 + iconlen, code, codelen);
    if (reslen) { h->res_off = 512 + iconlen + codelen; h->res_len = reslen; memcpy(b + h->res_off, res, reslen); }
    h->crc = crc32(b + 512, n - 512);
    *outn = n;
    return b;
}

/* ---------- ressources : bloc fait d'un dossier (Atelier Lua) ---------- */
struct rlist { u16 e[RES_MAX]; char *name[RES_MAX]; int n; u32 names, data; };
static int res_walk(struct rlist *L, int dir, const char *prefix, int depth, char *err) {
    if (depth > 8) return 0;
    u16 *it = kalloc_try(FS_LISTMAX * 2);
    if (!it) { strcpy(err, "M\xc3\xa9moire insuffisante."); return -1; }
    int n = fs_list(dir, it, FS_LISTMAX), r = 0;
    for (int k = 0; k < n && !r; k++) {
        int e = it[k];
        if (e == dir) continue;
        char u[200], path[400];
        to_utf8(fs_name(e), u, sizeof u);
        sprintf(path, "%s%s", prefix, u);
        if (FE(e)->flags & FS_F_DIR) { strlcat(path, "/", sizeof path); r = res_walk(L, e, path, depth + 1, err); continue; }
        if (L->n >= RES_MAX) { sprintf(err, "Trop de ressources (%d fichiers au plus).", RES_MAX); r = -1; break; }
        int l = strlen(path);
        L->name[L->n] = kalloc_try(l + 1);
        if (!L->name[L->n]) { strcpy(err, "M\xc3\xa9moire insuffisante."); r = -1; break; }
        memcpy(L->name[L->n], path, l + 1);
        L->e[L->n++] = e;
        L->names += l + 1;
        L->data += (FE(e)->size + 3) & ~3u;
        if (L->data > PKG_MAX) { sprintf(err, "Les ressources d\xc3\xa9passent %d Mo.", PKG_MAX >> 20); r = -1; }
    }
    kfree(it);
    return r;
}
u8 *xapp_res_from_dir(int dir, u32 *len, int *count, char *err) {
    *len = 0; *count = 0; err[0] = 0;
    struct rlist *L = kalloc_try(sizeof *L);
    if (!L) { strcpy(err, "M\xc3\xa9moire insuffisante."); return NULL; }
    memset(L, 0, sizeof *L);
    u8 *b = NULL;
    if (res_walk(L, dir, "", 0, err) || !L->n) goto out;
    u32 head = 8 + L->n * 12, doff = (head + L->names + 3) & ~3u, total = doff + L->data;
    b = kalloc_try(total);
    if (!b) { strcpy(err, "M\xc3\xa9moire insuffisante pour les ressources."); goto out; }
    memset(b, 0, doff);
    memcpy(b, "FRS1", 4); *(u32 *)(b + 4) = L->n;
    u32 np = head, dp = doff;
    for (int k = 0; k < L->n; k++) {
        u32 *e = (u32 *)(b + 8 + k * 12);
        int l = strlen(L->name[k]) + 1;
        memcpy(b + np, L->name[k], l);
        int got = FE(L->e[k])->size ? fs_read(L->e[k], b + dp, FE(L->e[k])->size) : 0;
        if (got < 0) { sprintf(err, "Ressource \xc2\xab %s \xc2\xbb illisible : %s", L->name[k], fs_errmsg(fs_err)); kfree(b); b = NULL; goto out; }
        e[0] = np; e[1] = dp; e[2] = got;
        np += l; dp += (got + 3) & ~3u;
        memset(b + dp - (((got + 3) & ~3u) - got), 0, ((got + 3) & ~3u) - got);
    }
    *len = total; *count = L->n;
out:
    for (int k = 0; k < L->n; k++) kfree(L->name[k]);
    kfree(L);
    return b;
}

/* ---------- essais de l'Atelier Lua ---------- */
static int temp_slot = -1;
/* lance le paquet (pris en charge, libéré par FarfaOS) sans l'installer ; 0 ou -1 (err rempli) */
int xapp_run_temp(u8 *p, u32 n, const struct lua_sink *sink, char *err) {
    const char *e = pkg_check(p, n);
    if (e) { strcpy(err, e); kfree(p); return -1; }
    if (temp_slot >= 0 && xa[temp_slot].code) {
        xapp_temp_stop();
        if (xa[temp_slot].code) { strcpy(err, "Le programme pr\xc3\xa9""c\xc3\xa9""dent est encore ouvert."); kfree(p); return -1; }
    }
    if (temp_slot < 0) {
        if (nxa >= XAPP_MAX) { strcpy(err, "Trop d'applications install\xc3\xa9""es."); kfree(p); return -1; }
        temp_slot = nxa++;
    }
    struct xapp *a = &xa[temp_slot];
    if (a->own_pkg) kfree((void *)a->bpkg);
    icons_free(a);
    memset(a, 0, sizeof *a);
    a->used = a->hidden = a->own_pkg = 1;
    memcpy(&a->h, p, sizeof a->h);
    strlcpy(a->dataid, a->h.id, sizeof a->dataid);  /* mêmes réglages qu'une fois installée */
    strcpy(a->h.id, "__essai__");
    a->bpkg = p; a->bn = n; a->bver = a->h.vnum;
    if (sink) { a->sink = *sink; a->has_sink = 1; }
    xapp_run(temp_slot, -1);
    return 0;
}
/* arrête l'essai en cours (fenêtres fermées sans demander) */
void xapp_temp_stop(void) {
    if (temp_slot < 0 || !xa[temp_slot].code) return;
    lua_app_kill(xa[temp_slot].lua);
    close_app_windows(temp_slot);
    if (xa[temp_slot].code && !xa[temp_slot].nwin) unload(&xa[temp_slot]);
}
int xapp_temp_running(void) { return temp_slot >= 0 && xa[temp_slot].code != NULL; }

/* installe le paquet (déjà vérifié) ; renvoie l'index ou -1 (err rempli) */
static int install_pkg(const u8 *p, u32 n, char *err) {
    const struct fhdr *h = (const struct fhdr *)p;
    int old = find_any(h->id);
    if (old >= 0 && running(old)) {
        close_app_windows(old);
        if (running(old)) { sprintf(err, "Fermez d'abord \xc2\xab %s \xc2\xbb.", xa[old].h.name); return -1; }
    }
    int d = apps_dir(1);
    if (d < 0) { strcpy(err, fs_errmsg(fs_err)); return -1; }
    char nm[48]; sprintf(nm, "%s.fapp", h->id);
    if (fs_write(d, nm, p, n) < 0) { strcpy(err, fs_errmsg(fs_err)); return -1; }
    if (old >= 0) {                                 /* remplace la version active (même plus ancienne) */
        struct xapp *a = &xa[old];
        if (a->code && !a->nwin) unload(a);
        memcpy(&a->h, h, sizeof a->h); a->disk = 1; a->removed = 0; icons_free(a);
        taskbar_changed();
        return old;
    }
    int i = reg_add(p, n, 1);
    if (i < 0) strcpy(err, "Trop d'applications install\xc3\xa9""es.");
    taskbar_changed();
    return i;
}
/* désinstalle (ou retire la mise à jour d'une application intégrée) */
static int uninstall(int i, char *err) {
    struct xapp *a = &xa[i];
    if (!a->disk) { strcpy(err, "Les applications int\xc3\xa9gr\xc3\xa9""es \xc3\xa0 FarfaOS ne se d\xc3\xa9sinstallent pas."); return -1; }
    close_app_windows(i);
    if (running(i)) { sprintf(err, "Fermez d'abord \xc2\xab %s \xc2\xbb.", a->h.name); return -1; }
    int d = apps_dir(0);
    char nm[48]; sprintf(nm, "%s.fapp", a->h.id);
    int e = d >= 0 ? fs_find(d, nm) : -1;
    if (e >= 0 && fs_delete(e) < 0) { strcpy(err, fs_errmsg(fs_err)); return -1; }
    if (a->code) unload(a);
    a->disk = 0; icons_free(a);
    if (a->bpkg) memcpy(&a->h, a->bpkg, sizeof a->h);         /* retour à la version intégrée */
    else a->removed = 1;
    taskbar_changed();
    return 0;
}

/* ---------- fenêtre « Installer une application » ---------- */
static struct { struct window *win; u8 *p; u32 n; int hover, done, idx; char msg[160]; } IW;
static void wrap(const struct font *f, int x, int y, int w, color c, const char *s, int maxl) {
    char line[160]; int ln = 0, lines = 0;
    const char *p = s;
    while (*p && lines < maxl) {
        const char *q = p; int last = -1, k = 0;
        while (*q && *q != '\n' && k < 150) {
            line[k++] = *q; line[k] = 0;
            if (*q == ' ') last = k;
            if (text_w(f, line) > w && last > 0) { k = last; break; }
            q++;
        }
        line[k] = 0;
        gfx_text(f, x, y + ln * (f->height + 4), c, line);
        ln++; lines++;
        p += k; while (*p == ' ' || *p == '\n') p++;
    }
}
static void iw_draw(struct window *w) {
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w);
    gfx_round_ex(x, y, cw, ch, 8, T.win, 12);
    const struct fhdr *h = (const struct fhdr *)IW.p;
    int old = find_any(h->id);
    /* icône du paquet (décodée à la volée) */
    int iw_, ih, c;
    u8 *px = h->icon_len ? stbi_load_from_memory(IW.p + h->icon_off, h->icon_len, &iw_, &ih, &c, 4) : NULL;
    if (px) {
        static u32 ic[48 * 48];
        u32 *src = kalloc_try(iw_ * ih * 4);
        if (src) {
            for (int j = 0; j < iw_ * ih; j++) src[j] = (u32)px[j * 4 + 3] << 24 | px[j * 4] << 16 | px[j * 4 + 1] << 8 | px[j * 4 + 2];
            int d = iw_ >= 48 && ih >= 48 ? 48 : 32;    /* pas d'agrandissement : il rendrait l'icône floue */
            scale(src, iw_, ih, ic, d); kfree(src);
            gfx_blit(ic, d, d, x + 24 + (48 - d) / 2, y + 22 + (48 - d) / 2, 255);
        }
        stbi_image_free(px);
    } else gfx_blit(icon(IC_APPS, 32), 32, 32, x + 32, y + 30, 255);
    gfx_text(&font_title, x + 88, y + 20, T.text, h->name);
    char s[200];
    sprintf(s, "Version %s%s%s%s", h->ver, h->author[0] ? "  \xc2\xb7  " : "", h->author, h->format == 2 ? "  \xc2\xb7  programme Lua" : "");
    u32 rl; const u8 *rb = res_block(IW.p, IW.n, &rl);
    if (rb) { u32 c = *(const u32 *)(rb + 4); sprintf(s + strlen(s), "  \xc2\xb7  %u ressource%s (%u Ko)", c, c > 1 ? "s" : "", (rl + 1023) / 1024); }
    gfx_text(&font_ui, x + 88, y + 52, T.text2, s);
    wrap(&font_ui, x + 24, y + 92, cw - 48, T.text, h->desc[0] ? h->desc : "(pas de description)", 4);
    int by = y + ch - 56;
    if (IW.done) {
        gfx_text(&font_uib, x + 24, y + 210, T.text, IW.msg);
        ui_button(x + cw - 252, by + 8, 110, 32, "Ouvrir", UI_ACCENT | (IW.hover == 1 ? UI_HOVER : 0));
        ui_button(x + cw - 134, by + 8, 110, 32, "Fermer", IW.hover == 2 ? UI_HOVER : 0);
        return;
    }
    const char *what = "Installer";
    if (old >= 0 && !xa[old].removed) {
        if (h->vnum > xa[old].h.vnum) sprintf(s, "Mise \xc3\xa0 jour de la version %s vers la version %s.", xa[old].h.ver, h->ver), what = "Mettre \xc3\xa0 jour";
        else if (h->vnum == xa[old].h.vnum) sprintf(s, "Cette version (%s) est d\xc3\xa9j\xc3\xa0 install\xc3\xa9""e.", h->ver), what = "R\xc3\xa9installer";
        else sprintf(s, "Attention : la version install\xc3\xa9""e (%s) est plus r\xc3\xa9""cente.", xa[old].h.ver), what = "Remplacer";
        gfx_text(&font_uib, x + 24, y + 196, T.text, s);
    }
    ui_card(x + 16, y + 226, cw - 32, 50);
    gfx_text(&font_sm, x + 30, y + 234, T.text2, "Une application a acc\xc3\xa8s \xc3\xa0 tout le syst\xc3\xa8me et \xc3\xa0 vos fichiers :");
    gfx_text(&font_sm, x + 30, y + 253, T.text2, "n'installez que des applications dont vous connaissez l'auteur.");
    ui_button(x + cw - 252, by + 8, 110, 32, what, UI_ACCENT | (IW.hover == 1 ? UI_HOVER : 0));
    ui_button(x + cw - 134, by + 8, 110, 32, "Annuler", IW.hover == 2 ? UI_HOVER : 0);
}
static int iw_mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int cw = CW(w), by = CH(w) - 56, h = 0;
    if (ui_hit(mx, my, cw - 252, by + 8, 110, 32)) h = 1;
    if (ui_hit(mx, my, cw - 134, by + 8, 110, 32)) h = 2;
    if (ev == EV_DOWN && h) {
        if (h == 2) { win_close(w); return 0; }
        if (IW.done) { int i = IW.idx; win_close(w); xapp_run(i, -1); return 0; }
        char err[160];
        int i = install_pkg(IW.p, IW.n, err);
        if (i < 0) { msgbox(w, "Installation", err, MB_OK, NULL, NULL); return 1; }
        IW.done = 1; IW.idx = i;
        sprintf(IW.msg, "\xc2\xab %s \xc2\xbb est install\xc3\xa9""e : elle est dans le menu D\xc3\xa9marrer.", xa[i].h.name);
        return 1;
    }
    if (h != IW.hover) { IW.hover = h; return 1; }
    return 0;
}
static void iw_key(struct window *w, struct key_event *k) { if (k->code == K_ESC) win_close(w); }
static int iw_close(struct window *w) { (void)w; kfree(IW.p); IW.p = NULL; IW.win = NULL; return 1; }
static const struct winops iw_ops = { iw_draw, iw_mouse, iw_key, iw_close, NULL, NULL, NULL };
static void install_window(u8 *p, u32 n) {
    if (IW.win && IW.win->used) win_close(IW.win);
    IW.p = p; IW.n = n; IW.hover = 0; IW.done = 0;
    IW.win = win_create(APP_APPS, "Installer une application", IC_APPS, 580, 390, &iw_ops, NULL);
    if (!IW.win) { kfree(p); IW.p = NULL; return; }
    IW.win->resizable = 0;
}
/* double-clic sur un .fapp */
void xapp_install_prompt(int e) {
    int n;
    u8 *p = fs_load(e, PKG_MAX, &n);
    if (!p) { msgbox(NULL, "Installer une application", fs_errmsg(fs_err), MB_OK, NULL, NULL); return; }
    const char *err = pkg_check(p, n);
    if (err) { kfree(p); msgbox(NULL, "Installer une application", err, MB_OK, NULL, NULL); return; }
    /* un paquet rangé dans /Applications est déjà installé : on le lance */
    int d = apps_dir(0);
    if (d >= 0 && FE(e)->parent == d) { int i = xapp_find(((struct fhdr *)p)->id); kfree(p); if (i >= 0) xapp_run(i, -1); return; }
    install_window(p, n);
}

/* ---------- application « Applications » : installées et catalogue en ligne ---------- */
static char *s_chr(const char *s, int c) { for (; *s; s++) if (*s == c) return (char *)s; return NULL; }
static char *s_rchr(const char *s, int c) { char *r = NULL; for (; *s; s++) if (*s == c) r = (char *)s; return r; }
#define CAT_URL_DEF "https://raw.githubusercontent.com/farfadet46/FARFAOS/main/applications/catalogue.txt"
#define CAT_MAX 40
struct centry { char id[32], name[48], ver[16], cat[16], file[96], desc[200]; u32 vnum; };
static struct {
    struct window *win;
    int page, hover, top, rows_n;
    char url[200], status[160];
    struct centry *ce; int nce, fetched;
} AM;
#define AM_NAV 200
#define AM_ROW 76
static int am_list(int *out) {                       /* applications affichées, par ordre alphabétique */
    int n = 0;
    if (AM.page == 0) {
        for (int i = 0; i < nxa; i++) if (xapp_listed(i)) out[n++] = i;
        for (int a = 1; a < n; a++) for (int b = a; b > 0 && stricmp(xa[out[b - 1]].h.name, xa[out[b]].h.name) > 0; b--) { int t = out[b]; out[b] = out[b - 1]; out[b - 1] = t; }
    } else for (int k = 0; k < AM.nce; k++) out[n++] = k;
    return n;
}
static u32 vnum_of(const char *v) {
    int a = 0, b = 0, c = 0; const char *p = v;
    while (*p >= '0' && *p <= '9') a = a * 10 + *p++ - '0';
    if (*p == '.') { p++; while (*p >= '0' && *p <= '9') b = b * 10 + *p++ - '0'; }
    if (*p == '.') { p++; while (*p >= '0' && *p <= '9') c = c * 10 + *p++ - '0'; }
    return a * 10000 + b * 100 + c;
}
/* état d'une entrée du catalogue : 0 à installer, 1 mise à jour, 2 à jour */
static int ce_state(struct centry *c) {
    int i = xapp_find(c->id);
    if (i < 0) return 0;
    return c->vnum > xa[i].h.vnum ? 1 : 2;
}
static void am_url_load(void) {
    strcpy(AM.url, CAT_URL_DEF);
    int d = apps_dir(0), e = d >= 0 ? fs_find(d, "adresse-catalogue.txt") : -1, n;
    char *b = e >= 0 ? (char *)fs_load(e, 300, &n) : NULL;
    if (b) { int k = 0; while (k < n && k < 199 && b[k] != '\n' && b[k] != '\r') { AM.url[k] = b[k]; k++; } AM.url[k] = 0; kfree(b); }
}
static void am_parse(const char *b, int n) {
    AM.nce = 0;
    struct centry *c = NULL;
    for (int p = 0; p < n;) {
        int e = p; while (e < n && b[e] != '\n') e++;
        char line[256]; int l = MIN(e - p, 255);
        memcpy(line, b + p, l); line[l] = 0;
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
        p = e + 1;
        if (!l || line[0] == '#') continue;
        if (line[0] == '[') {
            if (AM.nce >= CAT_MAX) break;
            c = &AM.ce[AM.nce++]; memset(c, 0, sizeof *c);
            char *q = s_chr(line, ']'); if (q) *q = 0;
            strlcpy(c->id, line + 1, sizeof c->id);
            continue;
        }
        char *eq = s_chr(line, '=');
        if (!c || !eq) continue;
        *eq = 0; char *k = line, *v = eq + 1;
        int kl = strlen(k); while (kl && k[kl - 1] == ' ') k[--kl] = 0;
        while (*v == ' ') v++;
        if (!strcmp(k, "nom")) strlcpy(c->name, v, sizeof c->name);
        else if (!strcmp(k, "version")) { strlcpy(c->ver, v, sizeof c->ver); c->vnum = vnum_of(v); }
        else if (!strcmp(k, "categorie")) strlcpy(c->cat, v, sizeof c->cat);
        else if (!strcmp(k, "fichier")) strlcpy(c->file, v, sizeof c->file);
        else if (!strcmp(k, "description")) strlcpy(c->desc, v, sizeof c->desc);
    }
    int k = 0;                                       /* garde les entrées complètes */
    for (int i = 0; i < AM.nce; i++) if (AM.ce[i].id[0] && AM.ce[i].file[0] && AM.ce[i].vnum) { if (k != i) AM.ce[k] = AM.ce[i]; if (!AM.ce[k].name[0]) strcpy(AM.ce[k].name, AM.ce[k].id); k++; }
    AM.nce = k;
}
static void am_fetch(void) {
    if (!AM.ce) AM.ce = kalloc_try(CAT_MAX * sizeof *AM.ce);
    if (!AM.ce) return;
    strcpy(AM.status, "Chargement du catalogue...");
    win_invalidate(AM.win); wm_flush();
    struct http_result r;
    memset(&r, 0, sizeof r);
    if (!net_ready()) { strcpy(AM.status, "Pas de connexion \xc3\xa0 Internet."); AM.fetched = 0; return; }
    if (http_get(AM.url, &r, 256 * 1024, NULL) < 0 || r.status != 200 || !r.body) {
        sprintf(AM.status, "Catalogue inaccessible (%s).", r.err[0] ? r.err : r.status ? "erreur du serveur" : "r\xc3\xa9seau");
        kfree(r.body); AM.fetched = 0; return;
    }
    am_parse((char *)r.body, r.len);
    kfree(r.body);
    AM.fetched = 1;
    int up = 0; for (int k = 0; k < AM.nce; k++) if (ce_state(&AM.ce[k]) == 1) up++;
    if (up) sprintf(AM.status, "%d mise%s \xc3\xa0 jour disponible%s.", up, up > 1 ? "s" : "", up > 1 ? "s" : "");
    else sprintf(AM.status, "%d application%s dans le catalogue ; tout est \xc3\xa0 jour.", AM.nce, AM.nce > 1 ? "s" : "");
}
static int am_get(struct centry *c, char *err) {     /* télécharge et installe ; 0 si réussi */
    char url[320];
    if (!strncmp(c->file, "http://", 7) || !strncmp(c->file, "https://", 8)) strlcpy(url, c->file, sizeof url);
    else {
        strlcpy(url, AM.url, sizeof url);
        char *s = s_rchr(url, '/'); if (s) s[1] = 0;
        strlcat(url, c->file, sizeof url);
    }
    sprintf(AM.status, "T\xc3\xa9l\xc3\xa9""chargement de \xc2\xab %s \xc2\xbb...", c->name);
    win_invalidate(AM.win); wm_flush();
    struct http_result r;
    memset(&r, 0, sizeof r);
    if (http_get(url, &r, PKG_MAX, NULL) < 0 || r.status != 200 || !r.body) {
        sprintf(err, "T\xc3\xa9l\xc3\xa9""chargement impossible (%s).", r.err[0] ? r.err : "erreur du serveur"); kfree(r.body); return -1;
    }
    const char *e = pkg_check(r.body, r.len);
    if (!e && strcmp(((struct fhdr *)r.body)->id, c->id)) e = "Le paquet t\xc3\xa9l\xc3\xa9""charg\xc3\xa9 ne correspond pas au catalogue.";
    if (e) { strcpy(err, e); kfree(r.body); return -1; }
    int i = install_pkg(r.body, r.len, err);
    kfree(r.body);
    return i < 0 ? -1 : 0;
}
static void am_update_all(void) {
    char err[160]; int n = 0;
    for (int k = 0; k < AM.nce; k++)
        if (ce_state(&AM.ce[k]) == 1) { if (am_get(&AM.ce[k], err) < 0) { msgbox(AM.win, "Mises \xc3\xa0 jour", err, MB_OK, NULL, NULL); break; } n++; }
    sprintf(AM.status, "%d application%s mise%s \xc3\xa0 jour.", n, n > 1 ? "s" : "", n > 1 ? "s" : "");
}
static void am_url_cb(int ok, const char *t, void *ctx) {
    (void)ctx;
    if (!ok || !AM.win) return;
    strlcpy(AM.url, t[0] ? t : CAT_URL_DEF, sizeof AM.url);
    int d = apps_dir(1);
    if (d >= 0) fs_write(d, "adresse-catalogue.txt", (const u8 *)AM.url, strlen(AM.url));
    AM.fetched = 0; AM.nce = 0;
    am_fetch(); win_invalidate(AM.win);
}
static void am_file_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok) return;
    int e = fs_find(dir, name);
    if (e >= 0) xapp_install_prompt(e);
}
static void am_uninst_cb(int r, void *ctx) {
    if (r != R_YES) return;
    char err[160];
    if (uninstall((int)ctx, err) < 0) msgbox(AM.win, "Applications", err, MB_OK, NULL, NULL);
    if (AM.win) win_invalidate(AM.win);
}
static int am_rows(struct window *w) { return MAX(1, (CH(w) - 112) / AM_ROW); }
static void am_draw(struct window *w) {
    int x = CX(w), y = CY(w), cw = CW(w), ch = CH(w);
    gfx_round_ex(x, y, cw, ch, 8, T.win, 12);
    gfx_fill(x, y, AM_NAV, ch, T.side);
    static const char *pages[2] = { "Install\xc3\xa9""es", "Catalogue en ligne" };
    for (int p = 0; p < 2; p++) {
        int ny = y + 14 + p * 40;
        if (AM.page == p) { gfx_round(x + 8, ny, AM_NAV - 16, 34, 4, T.hover); gfx_round(x + 8, ny + 10, 3, 14, 1, T.accent); }
        else if (AM.hover == 900 + p) gfx_round(x + 8, ny, AM_NAV - 16, 34, 4, T.hover);
        gfx_text(&font_ui, x + 24, ny + 9, T.text, pages[p]);
    }
    gfx_text(&font_sm, x + 16, y + ch - 60, T.text3, "Cr\xc3\xa9""er vos applications :");
    gfx_text(&font_sm, x + 16, y + ch - 42, T.text3, "Atelier Lua, ou le SDK C");
    gfx_text(&font_sm, x + 16, y + ch - 24, T.text3, "(dossier sdk, tutoriel PDF).");
    int lx = x + AM_NAV + 20, lw = cw - AM_NAV - 40;
    gfx_text(&font_title, lx, y + 16, T.text, AM.page ? "Catalogue en ligne" : "Applications install\xc3\xa9""es");
    if (AM.page == 0) ui_button(lx + lw - 210, y + 14, 210, 32, "Installer un fichier .fapp...", AM.hover == 910 ? UI_HOVER : 0);
    else {
        ui_button(lx + lw - 120, y + 14, 120, 32, "Actualiser", AM.hover == 911 ? UI_HOVER : 0);
        int up = 0; for (int k = 0; k < AM.nce; k++) if (ce_state(&AM.ce[k]) == 1) up++;
        if (up) ui_button(lx + lw - 300, y + 14, 172, 32, "Tout mettre \xc3\xa0 jour", UI_ACCENT | (AM.hover == 912 ? UI_HOVER : 0));
        gfx_text_ul(&font_sm, lx, y + 56, AM.hover == 913 ? T.accent : T.text3, AM.url, lw);
        gfx_text(&font_sm, lx, y + 76, T.text2, AM.status);
    }
    int list[XAPP_MAX + CAT_MAX], n = am_list(list), rows = am_rows(w);
    AM.top = CLAMP(AM.top, 0, MAX(0, n - rows));
    int ry0 = y + 100;
    if (!n) gfx_text(&font_ui, lx, ry0 + 10, T.text3, AM.page ? (AM.fetched ? "Le catalogue est vide." : "Cliquez sur Actualiser pour charger le catalogue.") : "Aucune application.");
    for (int r = 0; r < rows && AM.top + r < n; r++) {
        int k = list[AM.top + r], ry = ry0 + r * AM_ROW;
        ui_card(lx, ry, lw, AM_ROW - 8);
        char a[200], b[80];
        const char *name, *desc; int st = 0;
        if (AM.page == 0) {
            struct xapp *p = &xa[k];
            gfx_blit(xapp_icon(k, 32), 32, 32, lx + 16, ry + 18, 255);
            name = p->h.name; desc = p->h.desc;
            sprintf(a, "Version %s  \xc2\xb7  %s", p->h.ver, !p->disk ? "int\xc3\xa9gr\xc3\xa9""e \xc3\xa0 FarfaOS" : p->bpkg ? "mise \xc3\xa0 jour install\xc3\xa9""e" : "install\xc3\xa9""e");
            ui_button(lx + lw - 112, ry + 18, 96, 32, "Ouvrir", AM.hover == 1000 + r ? UI_HOVER : 0);
            if (p->disk) ui_button(lx + lw - 304, ry + 18, 184, 32, p->bpkg ? "Retirer la mise \xc3\xa0 jour" : "D\xc3\xa9sinstaller", AM.hover == 2000 + r ? UI_HOVER : 0);
        } else {
            struct centry *c = &AM.ce[k];
            int i = xapp_find(c->id);
            gfx_blit(i >= 0 ? xapp_icon(i, 32) : icon(IC_APPS, 32), 32, 32, lx + 16, ry + 18, 255);
            name = c->name; desc = c->desc; st = ce_state(c);
            if (st == 1) sprintf(a, "Version %s  \xc2\xb7  install\xc3\xa9""e : %s", c->ver, xa[i].h.ver);
            else sprintf(a, "Version %s%s", c->ver, st == 2 ? "  \xc2\xb7  install\xc3\xa9""e" : "");
            ui_button(lx + lw - 152, ry + 18, 136, 32, st == 0 ? "Installer" : st == 1 ? "Mettre \xc3\xa0 jour" : "\xc3\x80 jour",
                      st == 2 ? UI_OFF : (st == 1 ? UI_ACCENT : 0) | (AM.hover == 1000 + r ? UI_HOVER : 0));
        }
        int tw = lw - 380;
        gfx_text_ul(&font_uib, lx + 64, ry + 10, T.text, name, tw);
        gfx_text_ul(&font_sm, lx + 64, ry + 31, T.text2, a, tw);
        strlcpy(b, desc, sizeof b);
        gfx_text_ul(&font_sm, lx + 64, ry + 48, T.text3, b, tw);
    }
    if (n > rows) ui_scrollbar(x + cw - 10, ry0, rows * AM_ROW - 8, n, rows, AM.top);
}
static int am_mouse(struct window *w, int ev, int mx, int my, int arg) {
    int cw = CW(w), lx = AM_NAV + 20, lw = cw - AM_NAV - 40, h = -1;
    for (int p = 0; p < 2; p++) if (ui_hit(mx, my, 8, 14 + p * 40, AM_NAV - 16, 34)) h = 900 + p;
    if (AM.page == 0 && ui_hit(mx, my, lx + lw - 210, 14, 210, 32)) h = 910;
    if (AM.page == 1) {
        if (ui_hit(mx, my, lx + lw - 120, 14, 120, 32)) h = 911;
        if (ui_hit(mx, my, lx + lw - 300, 14, 172, 32)) { for (int k = 0; k < AM.nce; k++) if (ce_state(&AM.ce[k]) == 1) h = 912; }
        if (ui_hit(mx, my, lx, 54, lw, 18)) h = 913;
    }
    int list[XAPP_MAX + CAT_MAX], n = am_list(list), rows = am_rows(w);
    for (int r = 0; r < rows && AM.top + r < n; r++) {
        int ry = 100 + r * AM_ROW;
        if (AM.page == 0) {
            if (ui_hit(mx, my, lx + lw - 112, ry + 18, 96, 32)) h = 1000 + r;
            if (xa[list[AM.top + r]].disk && ui_hit(mx, my, lx + lw - 304, ry + 18, 184, 32)) h = 2000 + r;
        } else if (ui_hit(mx, my, lx + lw - 152, ry + 18, 136, 32) && ce_state(&AM.ce[list[AM.top + r]]) != 2) h = 1000 + r;
    }
    if (ev == EV_WHEEL) { AM.top = CLAMP(AM.top - arg, 0, MAX(0, n - rows)); return 1; }
    if (ev == EV_DOWN && h >= 0) {
        if (h == 900 || h == 901) { AM.page = h - 900; AM.top = 0; if (AM.page == 1 && !AM.fetched) am_fetch(); return 1; }
        if (h == 910) { filedlg(w, 0, user_dir(UD_DL), "", am_file_cb, NULL); return 1; }
        if (h == 911) { am_fetch(); return 1; }
        if (h == 912) { am_update_all(); return 1; }
        if (h == 913) {
            char l[200]; to_l1(AM.url, l, sizeof l);
            inputbox_long(w, "Adresse du catalogue", "Adresse (vide : celle d'origine) :", l, am_url_cb, NULL);
            return 1;
        }
        int k = list[AM.top + (h % 1000)];
        if (AM.page == 0 && h < 2000) { xapp_run(k, -1); return 1; }
        if (AM.page == 0) {
            static char q[200];
            sprintf(q, xa[k].bpkg ? "Retirer la mise \xc3\xa0 jour de \xc2\xab %s \xc2\xbb (retour \xc3\xa0 la version d'origine) ?" : "D\xc3\xa9sinstaller \xc2\xab %s \xc2\xbb ?", xa[k].h.name);
            msgbox(w, "Applications", q, MB_YESNO, am_uninst_cb, (void *)k);
            return 1;
        }
        char err[160];
        if (am_get(&AM.ce[k], err) < 0) msgbox(w, "Applications", err, MB_OK, NULL, NULL);
        else sprintf(AM.status, "\xc2\xab %s \xc2\xbb est install\xc3\xa9""e (version %s).", AM.ce[k].name, AM.ce[k].ver);
        return 1;
    }
    if (ev == EV_LEAVE) h = -1;
    if (h != AM.hover) { AM.hover = h; return 1; }
    (void)arg;
    return 0;
}
static int am_close(struct window *w) { (void)w; AM.win = NULL; return 1; }
static const struct winops am_ops = { am_draw, am_mouse, NULL, am_close, NULL, NULL, NULL };
void apps_open(void) {
    if (AM.win && AM.win->used) { win_focus(AM.win); return; }
    AM.page = 0; AM.hover = -1; AM.top = 0; AM.status[0] = 0;
    am_url_load();
    AM.win = win_create(APP_APPS, "Applications", IC_APPS, 860, 560, &am_ops, NULL);
    if (AM.win) { AM.win->minw = 640; AM.win->minh = 360; }
}
