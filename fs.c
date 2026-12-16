/* fs.c - FarfaFS 4 : système de fichiers avec dossiers
 *
 * Disque (secteurs de 512 octets) :
 *   1016          superbloc "FFS4" (écrit une fois, au formatage) : nombre de blocs
 *   1017          état : "FST4", nombre de secteurs de la table déjà initialisés
 *   1024..1523    répertoire : 4000 entrées de 64 octets
 *   1536..30207   table d'allocation : un mot de 32 bits par bloc (0 libre, FFFFFFFFh fin)
 *   30208..34303  module complémentaire (ext.c), hors de FarfaFS
 *   34816..100351 partition système EFI (FAT16, 32 Mo : chargeur UEFI, noyau, module)
 *   100352...     blocs de données de 4 Ko (14 Go au plus)
 * La taille est fixée au premier démarrage : tout le disque (ou la clé), 14 Go au plus.
 * Seuls les secteurs modifiés du répertoire et de la table sont réécrits. */
#include "ui.h"

#define FS_SB    1016
#define FS_ST    1017
#define FS_DIRL  1024
#define FS_DIRS  (FS_NENT * 64 / 512)
#define FS_FATL  1536
#define FS_FATS  28672                  /* place réservée : 3,5 M blocs */
#define FS_DATA  100352
#define BS       8                      /* secteurs par bloc */
#define BLK      (BS * 512)
#define MAXBLK   (FS_FATS * 128)
#define EOC      0xFFFFFFFFu
#define RUNMAX   256                    /* blocs par lecture ou écriture (1 Mo) */

struct fs_entry *fs_dir;
int fs_show_hidden;                     /* Explorateur > Affichage > Éléments masqués */
static struct fs_entry *shadow;         /* contenu du répertoire sur le disque */
static u32 *fat, nblk, nfree, hint;
static u32 fat_hw;                      /* secteurs de la table initialisés sur le disque */
static u8 *fdirty;                      /* secteurs de la table à réécrire */
int fs_ok, fs_err;
static u8 *blk;                         /* tampon d'un bloc */

const char *fs_errmsg(int e) {
    static const char *m[] = { "OK", "Le r\xc3\xa9pertoire est plein (4000 \xc3\xa9l\xc3\xa9ments).",
        "Le fichier est trop grand (256 Mo au plus).", "Erreur de lecture ou d'\xc3\xa9""criture sur le disque.",
        "\xc3\x89l\xc3\xa9ment introuvable.", "Un \xc3\xa9l\xc3\xa9ment porte d\xc3\xa9j\xc3\xa0 ce nom.",
        "Le dossier n'est pas vide.", "Nom invalide (1 \xc3\xa0 39 caract\xc3\xa8res, sans / ni \\).",
        "Le disque est plein.", "C'est un dossier.", "Ce n'est pas un dossier.",
        "Impossible de d\xc3\xa9placer un dossier dans lui-m\xc3\xaame.",
        "Ce disque est en lecture seule (disque interne ou cl\xc3\xa9 prot\xc3\xa9g\xc3\xa9""e).",
        "M\xc3\xa9moire insuffisante." };
    return (e >= 0 && e <= E_NOMEM) ? m[e] : "Erreur";
}

static u32 fat_secs(void) { return (nblk * 4 + 511) / 512; }
static void setf(u32 b, u32 v) {
    if (fat[b] == v) return;
    if (!fat[b]) nfree--;
    if (!v) nfree++;
    fat[b] = v;
    u32 s = b / 128;
    fdirty[s >> 3] |= 1 << (s & 7);
}
static int fat_is_dirty(u32 s) { return fdirty[s >> 3] >> (s & 7) & 1; }

static int write_state(void) {
    memset(blk, 0, 512);
    memcpy(blk, "FST4", 4);
    *(u32 *)(blk + 4) = fat_hw;
    return disk_write(FS_ST, 1, blk);
}

/* écrit les secteurs modifiés : table d'allocation, puis répertoire */
static int flush(void) {
    u32 ns = fat_secs(), hw = fat_hw;
    for (u32 s = 0; s < ns; ) {
        if (!fat_is_dirty(s)) { s++; continue; }
        u32 a = s < hw ? s : hw, e = s + 1;          /* au-delà de la partie initialisée : on comble le trou */
        while (e < ns && e - a < 64 && fat_is_dirty(e)) e++;
        if (!disk_write(FS_FATL + a, e - a, (u8 *)fat + a * 512)) { fs_err = E_DISK; return 0; }
        for (u32 k = a; k < e; k++) fdirty[k >> 3] &= ~(1 << (k & 7));
        if (e > hw) hw = e;
        s = e;
    }
    if (hw != fat_hw) { fat_hw = hw; if (!write_state()) { fs_err = E_DISK; return 0; } }
    u8 *d = (u8 *)fs_dir, *o = (u8 *)shadow;
    for (u32 s = 0; s < FS_DIRS; ) {
        if (!memcmp(d + s * 512, o + s * 512, 512)) { s++; continue; }
        u32 e = s + 1;
        while (e < FS_DIRS && e - s < 64 && memcmp(d + e * 512, o + e * 512, 512)) e++;
        if (!disk_write(FS_DIRL + s, e - s, d + s * 512)) { fs_err = E_DISK; return 0; }
        memcpy(o + s * 512, d + s * 512, (e - s) * 512);
        s = e;
    }
    return 1;
}
static void count_free(void) {
    nfree = 0;
    for (u32 b = 1; b < nblk; b++) if (!fat[b]) nfree++;
}
static int reload(void) {
    u32 ns = fat_secs();
    memset(fat, 0, ns * 512);
    memset(fdirty, 0, (FS_FATS + 7) / 8);
    if (!disk_read(FS_DIRL, FS_DIRS, fs_dir)) return 0;
    memcpy(shadow, fs_dir, FS_DIRS * 512);
    for (u32 s = 0; s < fat_hw && s < ns; s += 64)
        if (!disk_read(FS_FATL + s, MIN(64, MIN(fat_hw, ns) - s), (u8 *)fat + s * 512)) return 0;
    fat[0] = EOC;
    for (u32 b = nblk; b < ns * 128; b++) fat[b] = 0;
    count_free();
    return 1;
}

/* ---------- dates de création et de suppression ----------
 * Les 7 octets libres d'une entrée (pad et pad3) forment un nombre de 56 bits :
 *   bits 0-25  : date de création, en minutes depuis le 1/1/2000, + 1 (0 : inconnue) ;
 *   bits 26-51 : date de suppression (corbeille), même codage ;
 *   bits 52-55 : 0xA, marque de ce format.
 * Les disques plus anciens n'ont pas la marque : date de création inconnue, et la date de
 * suppression est rangée en clair dans pad3 (année-2000, mois, jour, heure, minute, seconde). */
#define META_MAGIC 0xAull
static u64 meta_get(const struct fs_entry *e) {
    u64 v = e->pad;
    for (int i = 0; i < 6; i++) v |= (u64)e->pad3[i] << (8 * (i + 1));
    return v;
}
static void meta_put(struct fs_entry *e, u64 v) {
    e->pad = (u8)v;
    for (int i = 0; i < 6; i++) e->pad3[i] = (u8)(v >> (8 * (i + 1)));
}
static int meta_new(const struct fs_entry *e) { return (meta_get(e) >> 52) == META_MAGIC; }
static const u16 mdays[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
static u32 to_minutes(int y, int mo, int d, int h, int mi) {      /* y : année complète */
    if (y < 2000 || y > 2120 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    u32 days = (y - 2000) * 365 + (y - 1997) / 4 + mdays[mo - 1] + d - 1;
    if (mo > 2 && !(y % 4)) days++;
    return (days * 1440 + h * 60 + mi) + 1;
}
static void from_minutes(u32 m, u8 *out) {                         /* -> année-2000, mois, jour, heure, minute, 0 */
    m--;
    u32 days = m / 1440, mn = m % 1440, y = 0;
    for (;;) { u32 ly = (y % 4) ? 365 : 366; if (days < ly) break; days -= ly; y++; }
    int mo = 0;
    while (mo < 11 && days >= (u32)(mdays[mo + 1] + (mo + 1 >= 2 && !(y % 4)))) mo++;
    days -= mdays[mo] + (mo >= 2 && !(y % 4));
    out[0] = y; out[1] = mo + 1; out[2] = days + 1; out[3] = mn / 60; out[4] = mn % 60; out[5] = 0;
}
static u32 now_minutes(void) { struct datetime t; rtc_read(&t); return to_minutes(t.year, t.month, t.day, t.hour, t.min); }
static void set_created(struct fs_entry *e, u32 m) {
    u64 v = meta_new(e) ? meta_get(e) : 0;
    v = (v & ~0x3FFFFFFull) | (m & 0x3FFFFFF) | (META_MAGIC << 52);
    meta_put(e, v);
}
u32 vfs_clus_bytes(int id);
u32 fs_alloc_unit(int idx) { return vfs_range(idx) ? vfs_clus_bytes(idx) : BLK; }
void fs_ent_set_created(struct fs_entry *e, int y, int mo, int d, int h, int mi) { set_created(e, to_minutes(y, mo, d, h, mi)); }
int fs_created(int idx, u8 *out) {                     /* 1 si la date de création est connue */
    const struct fs_entry *e = FE(idx);
    if (!e || !meta_new(e)) return 0;
    u32 m = (u32)(meta_get(e) & 0x3FFFFFF);
    if (!m) return 0;
    from_minutes(m, out);
    return 1;
}

static void stamp(struct fs_entry *e) {
    struct datetime t; rtc_read(&t);
    e->date[0] = t.year - 2000; e->date[1] = t.month; e->date[2] = t.day;
    e->date[3] = t.hour; e->date[4] = t.min; e->date[5] = t.sec;
}

int fs_valid_name(const char *n) {
    int l = strlen(n);
    if (l < 1 || l >= FS_NAME) return 0;
    if (!strcmp(n, ".") || !strcmp(n, "..")) return 0;
    for (int i = 0; i < l; i++) if (n[i] == '/' || n[i] == '\\' || (u8)n[i] < 32) return 0;
    while (l && n[l - 1] == ' ') return 0;
    return 1;
}

int fs_is_dir(int i) { return ((i >= 0 && i < FS_NENT) || vfs_range(i)) && FE(i)->name[0] && (FE(i)->flags & 1); }
int fs_on_volume(int i) { return vfs_range(i) && FE(i)->name[0]; }
u32 fs_vol_free_kb(int d) { return vfs_range(d) ? vfs_free_kb(d) : fs_free_kb(); }
u32 fs_vol_total_kb(int d) { return vfs_range(d) ? vfs_total_kb(d) : fs_total_kb(); }
int fs_find_root_minifs(const char *name) {
    for (int i = 0; i < FS_NENT; i++)
        if (fs_dir[i].name[0] && fs_dir[i].parent == FS_ROOT && !stricmp(fs_dir[i].name, name)) return i;
    return -1;
}

int fs_find(int parent, const char *name) {
    if (vfs_range(parent)) return vfs_find(parent, name);
    if (parent == FS_ROOT) {                         /* racine : aussi les clés USB */
        u16 r[8]; int n = vfs_roots(r, 8);
        for (int i = 0; i < n; i++) if (!stricmp(fs_name(r[i]), name)) return r[i];
    }
    for (int i = 0; i < FS_NENT; i++)
        if (fs_dir[i].name[0] && fs_dir[i].parent == parent && !(fs_dir[i].flags & FS_F_TRASH) &&
            !stricmp(fs_dir[i].name, name)) return i;
    return -1;
}

static int new_entry(void) {
    for (int i = 0; i < FS_NENT; i++) if (!fs_dir[i].name[0]) return i;
    return -1;
}
static u32 free_blocks(void) { return nfree; }
u32 fs_free_kb(void) { return fs_ok ? nfree * (BLK / 1024) : 0; }
u32 fs_total_kb(void) { return fs_ok ? (nblk - 1) * (BLK / 1024) : 0; }
static int valid_blk(u32 b) { return b && b < nblk; }
static u32 chain_len(u32 b) {
    u32 n = 0;
    while (valid_blk(b) && n < nblk) { n++; b = fat[b]; }
    return n;
}
static void free_chain(u32 b) {
    u32 guard = nblk;
    while (valid_blk(b) && guard--) { u32 n = fat[b]; setf(b, 0); b = n; }
}
/* réserve n blocs (consécutifs autant que possible) et renvoie le premier, ou EOC si n = 0 */
static u32 alloc_chain(u32 n) {
    u32 first = EOC, prev = 0, got = 0, b = hint;
    for (u32 seen = 0; got < n && seen < nblk; seen++, b++) {
        if (b >= nblk) b = 1;
        if (!b) b = 1;
        if (fat[b]) continue;
        setf(b, EOC);
        if (!prev) first = b; else setf(prev, b);
        prev = b; got++;
    }
    hint = prev ? prev + 1 : hint;
    return first;
}

static int has_children(int d) {
    for (int i = 0; i < FS_NENT; i++) if (fs_dir[i].name[0] && fs_dir[i].parent == d) return 1;
    return 0;
}

static int alloc_tables(void) {
    u32 ns = fat_secs();
    fat = kalloc_try(ns * 512);
    if (!fat) return 0;
    if (!fs_dir) {
        fs_dir = kalloc(FS_DIRS * 512); shadow = kalloc(FS_DIRS * 512);
        fdirty = kalloc((FS_FATS + 7) / 8);
    }
    return 1;
}

/* Clé (ou disque) de 2 Go et plus démarrée depuis l'image : au premier démarrage, FarfaFS prend le
 * quart du disque (14 Go au plus) et le reste devient une partition FAT32 « DONNEES » (128 Go au plus),
 * lisible aussi sous Windows, macOS et Linux. Si l'image a été réécrite sur la clé, une partition
 * DONNEES déjà formatée au même endroit est gardée telle quelle : ses fichiers ne sont pas perdus. */
int fat32_format_part(int d, u32 start, u32 size, const char *label);
static void data_partition(void) {
    u32 total = bdisks[0].sectors;
    if (total < 4194304u || total == 0xFFFFFFFFu) return;                 /* moins de 2 Go */
    if (total > 0xF0000000u) total = 0xF0000000u;
    if (!disk_read(0, 1, blk) || blk[510] != 0x55 || blk[511] != 0xAA) return;
    for (int i = 0; i < 4; i++) {
        u8 *p = blk + 446 + i * 16;
        if ((i >= 2 && p[4]) || p[4] == 0xDA || p[4] == 0x0C || p[4] == 0x0B) return;   /* déjà découpé */
    }
    u32 nb = (total / 4 - FS_DATA) / BS;
    if (nb > MAXBLK) nb = MAXBLK;
    u32 st = (FS_DATA + nb * BS + 2047) & ~2047u, sz = total - st - 64;
    if (sz > 268435456u) sz = 268435456u;
    if (st + 64 + 2097152u > total) return;                               /* moins de 1 Go pour DONNEES */
    static u8 b[512];
    int keep = disk_read(st, 1, b) && b[510] == 0x55 && b[511] == 0xAA && !memcmp(b + 82, "FAT32", 5)
               && *(u32 *)(b + 32) == sz && *(u16 *)(b + 11) == 512;
    if (!keep && fat32_format_part(0, st, sz, "DONNEES    ") < 0) return;
    if (!disk_read(0, 1, blk)) return;
    u8 *p = blk + 446 + 2 * 16;
    static const u8 chs[8] = { 0, 0xFE, 0xFF, 0xFF, 0, 0xFE, 0xFF, 0xFF };
    memcpy(p, chs, 8); p[4] = 0xDA; *(u32 *)(p + 8) = FS_DATA; *(u32 *)(p + 12) = nb * BS;   /* 3 : FarfaFS */
    p += 16; memcpy(p, chs, 8); p[4] = 0x0C; *(u32 *)(p + 8) = st; *(u32 *)(p + 12) = sz;    /* 4 : DONNEES */
    disk_write(0, 1, blk);
}
static int format(void) {
    data_partition();
    u32 sec = bdisks[0].sectors;
    if (!disk_read(0, 1, blk)) return 0;             /* disque dur installé : la partition des données de FarfaFS */
    for (int i = 0; i < 4; i++) {
        u8 *p = blk + 446 + i * 16;
        if (p[4] == 0xDA && *(u32 *)(p + 8) == FS_DATA) sec = FS_DATA + *(u32 *)(p + 12);
    }
    if (sec < FS_DATA + 64 * BS) return 0;
    nblk = (sec - FS_DATA) / BS;
    if (nblk > MAXBLK) nblk = MAXBLK;
    if (!alloc_tables()) return 0;
    memset(fs_dir, 0, FS_DIRS * 512);
    memset(shadow, 0xFF, FS_DIRS * 512);             /* tout le répertoire sera écrit */
    memset(fat, 0, fat_secs() * 512);
    memset(fdirty, 0, (FS_FATS + 7) / 8);
    fat[0] = EOC; fdirty[0] = 1;
    fat_hw = 0; hint = 1;
    count_free();
    if (!write_state() || !flush()) return 0;
    memset(blk, 0, 512);                             /* superbloc en dernier : formatage terminé */
    memcpy(blk, "FFS4", 4);
    *(u32 *)(blk + 16) = nblk; *(u32 *)(blk + 20) = BS;
    *(u32 *)(blk + 24) = FS_DIRL; *(u32 *)(blk + 28) = FS_FATL; *(u32 *)(blk + 32) = FS_DATA;
    if (!disk_write(FS_SB, 1, blk)) return 0;
    fs_ok = 1;
    user_dirs_init();
    samples_install();                               /* fichiers d'exemple (samples.c) */
    int b = fs_find(FS_ROOT, "Bureau");
    if (b >= 0) {
        const char *txt =
            "Bienvenue dans FarfaOS 2 !\n\n"
            "FarfaOS est un petit syst\xe8me d'exploitation 32 bits \xe9""crit en C et en assembleur.\n\n"
            "- Le menu D\xe9marrer (touche Windows ou bouton F de la barre des t\xe2""ches)\n"
            "  donne acc\xe8s aux applications.\n"
            "- Un double-clic ouvre les \xe9l\xe9ments du bureau. Le clic droit affiche un menu.\n"
            "- Les fichiers du bureau sont dans le dossier /Bureau.\n"
            "- Param\xe8tres : th\xe8me clair ou sombre, couleur d'accent, r\xe9solution, souris...\n\n"
            "Bonne d\xe9""couverte !\n";
        fs_write(b, "Bienvenue.txt", (const u8 *)txt, strlen(txt));
    }
    return 1;
}

int fs_mount(void) {
    if (!blk) blk = kalloc(BLK);
    fs_ok = 0;
    if (!disk_read(FS_SB, 1, blk)) return 0;
    if (memcmp(blk, "FFS4", 4) || *(u32 *)(blk + 20) != BS) { if (!format()) return 0; }
    else {
        nblk = *(u32 *)(blk + 16);
        if (nblk < 2 || nblk > MAXBLK || !alloc_tables()) return 0;
        if (!disk_read(FS_ST, 1, blk)) return 0;
        fat_hw = memcmp(blk, "FST4", 4) ? 0 : *(u32 *)(blk + 4);
        if (fat_hw > fat_secs()) fat_hw = fat_secs();
        if (!reload()) return 0;
        hint = 1;
    }
    fs_ok = 1;
    user_dirs_init();                    /* dossiers personnels manquants (anciennes installations) */
    return 1;
}

/* ---------- dossiers personnels ---------- */
static const char *const ud_names[NUD] = { "Bureau", "Documents", "Images", "Musique", "Vid\xe9os", "T\xe9l\xe9""chargements" };
const char *user_dir_name(int k) { return k >= 0 && k < NUD ? ud_names[k] : ""; }
int user_dir(int k) {                    /* le dossier, recréé s'il a été supprimé ; la racine en dernier recours */
    if (k < 0 || k >= NUD) return FS_ROOT;
    int e = fs_find(FS_ROOT, ud_names[k]);
    if (e >= 0 && !(FE(e)->flags & FS_F_DIR)) return FS_ROOT;
    if (e < 0 && fs_ok) e = fs_mkdir(FS_ROOT, ud_names[k]);
    return e < 0 ? FS_ROOT : e;
}
int user_dir_kind(int e) {
    if (e < 0 || e == FS_ROOT || vfs_range(e) || !FE(e)->name[0] || FE(e)->parent != FS_ROOT || !(FE(e)->flags & FS_F_DIR)) return -1;
    for (int k = 0; k < NUD; k++) if (!stricmp(FE(e)->name, ud_names[k])) return k;
    return -1;
}
void user_dirs_init(void) { for (int k = 0; k < NUD; k++) if (fs_find(FS_ROOT, ud_names[k]) < 0) fs_mkdir(FS_ROOT, ud_names[k]); }

u8 *fs_load(int idx, u32 limit, int *len) {
    fs_err = 0;
    if (idx < 0 || !FE(idx)->name[0]) { fs_err = E_NF; return NULL; }
    u32 sz = FE(idx)->size;
    if (sz > limit || sz > FS_MAXFILE) { fs_err = E_BIG; return NULL; }
    u8 *b = kalloc_try(sz + 16);
    if (!b) { fs_err = E_NOMEM; return NULL; }
    int n = fs_read(idx, b, sz);
    if (n < 0) { kfree(b); return NULL; }
    memset(b + n, 0, 16);
    *len = n;
    return b;
}

/* pour l'installateur */
void fs_layout(u32 *nblocks, u32 *fathw, const u32 **table) { *nblocks = nblk; *fathw = fat_hw; *table = fat; }

static int cmp_entries(int a, int b) {
    int da = fs_dir[a].flags & 1, db = fs_dir[b].flags & 1;
    if (da != db) return db - da;
    return stricmp(fs_dir[a].name, fs_dir[b].name);
}

int fs_list(int dir, u16 *out, int max) {
    if (vfs_range(dir)) return vfs_list(dir, out, max);
    int n = 0;
    for (int i = 0; i < FS_NENT && n < max; i++) {
        if (!fs_dir[i].name[0] || fs_dir[i].parent != dir || (fs_dir[i].flags & (FS_F_TRASH | (fs_show_hidden ? 0 : FS_F_HIDDEN)))) continue;
        int p = n++;
        while (p > 0 && cmp_entries(out[p - 1], i) > 0) { out[p] = out[p - 1]; p--; }
        out[p] = i;
    }
    if (dir == FS_ROOT) {                           /* dossiers personnels en tête, dans leur ordre */
        int k = 0;
        for (int u = 0; u < NUD; u++)
            for (int i = k; i < n; i++)
                if (user_dir_kind(out[i]) == u) { u16 t = out[i]; memmove(out + k + 1, out + k, (i - k) * sizeof *out); out[k++] = t; break; }
        n += vfs_roots(out + n, max - n);           /* clés USB à la fin */
    }
    return n;
}

/* lit ou écrit une chaîne de blocs : directement dans le tampon de l'appelant,
 * sauf le dernier bloc s'il est incomplet */
static int io_chain(int write, u32 first, u8 *buf, u32 size) {
    u32 b = first, done = 0, nb = (size + BLK - 1) / BLK, full = size / BLK;
    while (done < nb) {
        if (!valid_blk(b)) { fs_err = E_DISK; return 0; }
        if (done >= full) {                          /* fin du fichier : bloc incomplet */
            u32 rest = size - done * BLK;
            if (write) {
                memcpy(blk, buf + done * BLK, rest); memset(blk + rest, 0, BLK - rest);
                if (!disk_write(FS_DATA + b * BS, BS, blk)) { fs_err = E_DISK; return 0; }
            } else {
                if (!disk_read(FS_DATA + b * BS, BS, blk)) { fs_err = E_DISK; return 0; }
                memcpy(buf + done * BLK, blk, rest);
            }
            return 1;
        }
        u32 start = b, run = 1;
        while (done + run < full && fat[b] == b + 1 && run < RUNMAX) { b = fat[b]; run++; }
        int ok = write ? disk_write(FS_DATA + start * BS, run * BS, buf + done * BLK)
                       : disk_read(FS_DATA + start * BS, run * BS, buf + done * BLK);
        if (!ok) { fs_err = E_DISK; return 0; }
        done += run;
        b = fat[b];
    }
    return 1;
}

int fs_read(int idx, u8 *buf, u32 max) {
    if (vfs_range(idx)) return vfs_read(idx, buf, max);
    fs_err = 0;
    if (idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0]) { fs_err = E_NF; return -1; }
    if (fs_dir[idx].flags & 1) { fs_err = E_ISDIR; return -1; }
    u32 size = fs_dir[idx].size;
    if (size > FS_MAXFILE || size > max) { fs_err = E_BIG; return -1; }
    if (size && !io_chain(0, fs_dir[idx].first, buf, size)) return -1;
    return size;
}

int fs_read_head(int idx, u8 *buf, u32 n) {         /* les n premiers octets d'un fichier de FarfaFS */
    if (vfs_range(idx) || idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0] || (fs_dir[idx].flags & 1)) return -1;
    if (n > fs_dir[idx].size) n = fs_dir[idx].size;
    if (n && !io_chain(0, fs_dir[idx].first, buf, n)) return -1;
    return n;
}

int fs_write(int parent, const char *name, const u8 *data, u32 size) {
    if (vfs_range(parent)) return vfs_write(parent, name, data, size);
    fs_err = 0;
    if (!fs_valid_name(name)) { fs_err = E_NAME; return -1; }
    if (size > FS_MAXFILE) { fs_err = E_BIG; return -1; }
    u32 need = (size + BLK - 1) / BLK;
    int idx = fs_find(parent, name);
    if (idx >= 0) {
        if (fs_dir[idx].flags & 1) { fs_err = E_ISDIR; return -1; }
        if (free_blocks() + chain_len(fs_dir[idx].first) < need) { fs_err = E_SPACE; return -1; }
        free_chain(fs_dir[idx].first);
    } else {
        idx = new_entry();
        if (idx < 0) { fs_err = E_FULL; return -1; }
        if (free_blocks() < need) { fs_err = E_SPACE; return -1; }
        memset(&fs_dir[idx], 0, sizeof fs_dir[idx]);
        strlcpy(fs_dir[idx].name, name, FS_NAME);
        fs_dir[idx].parent = parent;
        set_created(&fs_dir[idx], now_minutes());
    }
    u32 first = alloc_chain(need);
    fs_dir[idx].first = first;
    fs_dir[idx].size = size;
    fs_dir[idx].flags &= FS_F_HIDDEN;
    stamp(&fs_dir[idx]);
    if ((need && !io_chain(1, first, (u8 *)data, size)) || !flush()) { fs_err = E_DISK; reload(); return -1; }
    return idx;
}

int fs_mkdir(int parent, const char *name) {
    if (vfs_range(parent)) return vfs_mkdir(parent, name);
    fs_err = 0;
    if (!fs_valid_name(name)) { fs_err = E_NAME; return -1; }
    if (fs_find(parent, name) >= 0) { fs_err = E_EXIST; return -1; }
    int idx = new_entry();
    if (idx < 0) { fs_err = E_FULL; return -1; }
    memset(&fs_dir[idx], 0, sizeof fs_dir[idx]);
    strlcpy(fs_dir[idx].name, name, FS_NAME);
    fs_dir[idx].parent = parent;
    fs_dir[idx].flags = 1;
    fs_dir[idx].first = EOC;
    stamp(&fs_dir[idx]);
    set_created(&fs_dir[idx], now_minutes());
    if (!flush()) { reload(); return -1; }
    return idx;
}

int fs_delete(int idx) {
    fs_err = 0;
    if (vfs_range(idx)) return vfs_purge(idx);
    if (idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0]) { fs_err = E_NF; return -1; }
    if ((fs_dir[idx].flags & 1) && has_children(idx)) { fs_err = E_NOTEMPTY; return -1; }
    if (!(fs_dir[idx].flags & 1)) free_chain(fs_dir[idx].first);
    memset(&fs_dir[idx], 0, sizeof fs_dir[idx]);
    if (!flush()) { reload(); return -1; }
    return 0;
}

int fs_rename(int idx, const char *name) {
    fs_err = 0;
    if (vfs_range(idx)) return vfs_rename(idx, name);
    if (!fs_valid_name(name)) { fs_err = E_NAME; return -1; }
    int o = fs_find(fs_dir[idx].parent, name);
    if (o >= 0 && o != idx) { fs_err = E_EXIST; return -1; }
    strlcpy(fs_dir[idx].name, name, FS_NAME);
    stamp(&fs_dir[idx]);
    if (!flush()) { reload(); return -1; }
    return 0;
}

static void fit_name(const char *in, char *out) {      /* nom long -> 39 caractères, extension gardée */
    int l = strlen(in);
    if (l < FS_NAME) { strcpy(out, in); return; }
    const char *dot = NULL;
    for (const char *p = in; *p; p++) if (*p == '.') dot = p;
    int el = dot ? strlen(dot) : 0;
    if (el > 8) el = 0;
    int keep = FS_NAME - 2 - el;
    memcpy(out, in, keep); out[keep] = '~';
    if (el) memcpy(out + keep + 1, dot, el);
    out[keep + 1 + el] = 0;
}
int fs_move(int idx, int parent) {
    fs_err = 0;
    if (vfs_range(idx) || vfs_range(parent)) {
        if (vfs_range(idx) && vfs_range(parent) && vfs_vol(idx) == vfs_vol(parent)) return vfs_move(idx, parent);
        for (int d = parent; vfs_range(d) || (d >= 0 && d < FS_NENT); d = FE(d)->parent)   /* dans lui-même ? */
            if (d == idx) { fs_err = E_LOOP; return -1; }
        char nm[FS_NAME * 7];
        strlcpy(nm, fs_name(idx), sizeof nm);
        if (fs_copy(idx, parent, nm) < 0) return -1;      /* d'un disque à l'autre : copie puis suppression */
        return vfs_range(idx) ? vfs_purge(idx) : fs_purge(idx);
    }
    for (int d = parent; d != FS_ROOT; d = fs_dir[d].parent)
        if (d == idx) { fs_err = E_LOOP; return -1; }
    if (fs_find(parent, fs_dir[idx].name) >= 0) { fs_err = E_EXIST; return -1; }
    fs_dir[idx].parent = parent;
    if (!flush()) { reload(); return -1; }
    return 0;
}

int fs_copy(int idx, int parent, const char *name) {
    char fit[FS_NAME];
    if (!vfs_range(parent)) { fit_name(name, fit); name = fit; }   /* FarfaFS : 39 caractères au plus */
    if (FE(idx)->flags & 1) {                        /* dossier : copie récursive */
        int d = fs_mkdir(parent, name);
        if (d < 0) return -1;
        u16 *items = kalloc_try(FS_LISTMAX * 2);
        if (!items) { fs_err = E_NOMEM; return -1; }
        int n = fs_list(idx, items, FS_LISTMAX);
        char *nm = kalloc_try(FS_NAME * 7);
        if (!nm) { kfree(items); fs_err = E_NOMEM; return -1; }
        for (int i = 0; i < n; i++) {
            strlcpy(nm, fs_name(items[i]), FS_NAME * 7);
            if (items[i] == d) continue;
            if (fs_copy(items[i], d, nm) < 0) { kfree(nm); kfree(items); return -1; }
        }
        kfree(nm); kfree(items);
        return d;
    }
    u32 sz = FE(idx)->size;
    if (sz > FS_MAXFILE) { fs_err = E_BIG; return -1; }
    u8 *buf = kalloc_try(sz + 512);                  /* tampon temporaire, rendu après la copie */
    if (!buf) { fs_err = E_NOMEM; return -1; }
    int n = fs_read(idx, buf, sz);
    int r = n < 0 ? -1 : fs_write(parent, name, buf, n);
    kfree(buf);
    return r;
}

void fs_path(int dir, char *out, int max) {
    int stack[32], n = 0;
    for (int d = dir; d != FS_ROOT && d != FS_TRASHV && n < 32 && FE(d)->name[0]; d = FE(d)->parent) stack[n++] = d;
    strlcpy(out, "/", max);
    for (int i = n - 1; i >= 0; i--) {
        strlcat(out, fs_name(stack[i]), max);
        if (i) strlcat(out, "/", max);
    }
}

/* résout un chemin de dossier (absolu ou relatif, avec ..) */
int fs_resolve(int cwd, const char *path) {
    int d = cwd;
    if (*path == '/') { d = FS_ROOT; path++; }
    char part[256];
    while (*path) {
        int n = 0;
        while (*path && *path != '/' && n < 255) part[n++] = *path++;
        part[n] = 0;
        if (*path == '/') path++;
        if (!n || !strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) { if (d != FS_ROOT) d = FE(d)->parent; continue; }
        int e = fs_find(d, part);
        if (e < 0) { fs_err = E_NF; return -1; }
        if (!(FE(e)->flags & 1)) { fs_err = E_NOTDIR; return -1; }
        d = e;
    }
    return d;
}

void fs_fmt_date(int i, char *out) {
    u8 *d = FE(i)->date;
    if (!d[1]) { out[0] = 0; return; }
    sprintf(out, "%02d/%02d/%d %02d:%02d", d[2], d[1], 2000 + d[0], d[3], d[4]);
}

/* ---------- corbeille ---------- */
/* un élément supprimé garde sa place (dossier parent, nom) et reçoit le drapeau FS_F_TRASH ;
 * la date de suppression est rangée dans pad3. */
int fs_in_trash(int i) {
    if (vfs_range(i)) return 0;
    for (int g = 0; i != FS_ROOT && i >= 0 && i < FS_NENT && g < 64; i = fs_dir[i].parent, g++)
        if (fs_dir[i].flags & FS_F_TRASH) return 1;
    return 0;
}

int fs_trash(int idx) {
    fs_err = 0;
    if (vfs_range(idx)) { fs_err = E_RO; return -1; }   /* pas de corbeille sur les clés */
    if (idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0]) { fs_err = E_NF; return -1; }
    u64 v = meta_new(&fs_dir[idx]) ? meta_get(&fs_dir[idx]) & 0x3FFFFFF : 0;   /* la date de création est gardée */
    meta_put(&fs_dir[idx], v | ((u64)(now_minutes() & 0x3FFFFFF) << 26) | (META_MAGIC << 52));
    fs_dir[idx].flags |= FS_F_TRASH;
    if (!flush()) { reload(); return -1; }
    return 0;
}

int fs_restore(int idx) {
    fs_err = 0;
    if (idx < 0 || idx >= FS_NENT || !(fs_dir[idx].flags & FS_F_TRASH)) { fs_err = E_NF; return -1; }
    int p = fs_dir[idx].parent;
    if (p != FS_ROOT && (p >= FS_NENT || !fs_dir[p].name[0] || !(fs_dir[p].flags & 1) || fs_in_trash(p))) {
        p = FS_ROOT;                                 /* dossier d'origine disparu : retour à la racine */
        fs_dir[idx].parent = p;
    }
    char nm[FS_NAME];
    strlcpy(nm, fs_dir[idx].name, FS_NAME);
    for (int k = 2; fs_find(p, nm) >= 0 && k < 100; k++) {      /* nom déjà pris : « nom (2).txt » */
        char base[FS_NAME], ext[FS_NAME] = "";
        strlcpy(base, fs_dir[idx].name, FS_NAME - 6);
        char *dot = NULL;
        for (char *q = base; *q; q++) if (*q == '.') dot = q;
        if (dot && dot != base && !(fs_dir[idx].flags & 1)) { strlcpy(ext, dot, FS_NAME); *dot = 0; }
        sprintf(nm, "%s (%d)%s", base, k, ext);
    }
    strlcpy(fs_dir[idx].name, nm, FS_NAME);
    fs_dir[idx].flags &= ~FS_F_TRASH;
    if (meta_new(&fs_dir[idx])) meta_put(&fs_dir[idx], (meta_get(&fs_dir[idx]) & 0x3FFFFFF) | (META_MAGIC << 52));
    else { fs_dir[idx].pad = 0; memset(fs_dir[idx].pad3, 0, 6); }
    if (!flush()) { reload(); return -1; }
    return 0;
}

static void purge_nf(int idx) {                      /* suppression récursive, sans écriture */
    if (fs_dir[idx].flags & 1)
        for (int i = 0; i < FS_NENT; i++)
            if (fs_dir[i].name[0] && fs_dir[i].parent == idx && i != idx) purge_nf(i);
    if (!(fs_dir[idx].flags & 1)) free_chain(fs_dir[idx].first);
    memset(&fs_dir[idx], 0, sizeof fs_dir[idx]);
}

int fs_purge(int idx) {
    fs_err = 0;
    if (vfs_range(idx)) return vfs_purge(idx);
    if (idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0]) { fs_err = E_NF; return -1; }
    purge_nf(idx);
    if (!flush()) { reload(); return -1; }
    return 0;
}

int fs_list_trash(u16 *out, int max) {
    int n = 0;
    for (int i = 0; i < FS_NENT && n < max; i++) {
        if (!fs_dir[i].name[0] || !(fs_dir[i].flags & FS_F_TRASH)) continue;
        int p = n++;
        while (p > 0 && cmp_entries(out[p - 1], i) > 0) { out[p] = out[p - 1]; p--; }
        out[p] = i;
    }
    return n;
}

int fs_empty_trash(void) {
    fs_err = 0;
    for (int i = 0; i < FS_NENT; i++)
        if (fs_dir[i].name[0] && (fs_dir[i].flags & FS_F_TRASH)) purge_nf(i);
    if (!flush()) { reload(); return -1; }
    return 0;
}

u32 fs_size_of(int idx) {                            /* taille, dossiers compris */
    if (vfs_range(idx)) return FE(idx)->size;
    if (!(fs_dir[idx].flags & 1)) return fs_dir[idx].size;
    u32 t = 0;
    for (int i = 0; i < FS_NENT; i++)
        if (fs_dir[i].name[0] && fs_dir[i].parent == idx && i != idx) t += fs_size_of(i);
    return t;
}

void fs_fmt_deleted(int i, char *out) {
    u8 buf[6], *d = fs_dir[i].pad3;
    if (meta_new(&fs_dir[i])) {
        u32 m = (u32)((meta_get(&fs_dir[i]) >> 26) & 0x3FFFFFF);
        if (!m) { out[0] = 0; return; }
        from_minutes(m, buf); d = buf;
    }
    if (!d[1]) { out[0] = 0; return; }
    sprintf(out, "%02d/%02d/%d %02d:%02d", d[2], d[1], 2000 + d[0], d[3], d[4]);
}

int fs_deleted(int i, u8 *out) {                     /* date de suppression ; 0 si inconnue */
    if (vfs_range(i) || i < 0 || i >= FS_NENT) return 0;
    if (meta_new(&fs_dir[i])) {
        u32 m = (u32)((meta_get(&fs_dir[i]) >> 26) & 0x3FFFFFF);
        if (!m) return 0;
        from_minutes(m, out); return 1;
    }
    if (!fs_dir[i].pad3[1]) return 0;
    memcpy(out, fs_dir[i].pad3, 6); return 1;
}
int fs_set_hidden(int idx, int hidden) {
    if (idx < 0 || idx >= FS_NENT || !fs_dir[idx].name[0]) { fs_err = E_NF; return -1; }
    if (hidden) fs_dir[idx].flags |= FS_F_HIDDEN; else fs_dir[idx].flags &= ~FS_F_HIDDEN;
    if (!flush()) { reload(); return -1; }
    return 0;
}
