/* vfs.c - volumes FAT (clés USB) présentés comme des éléments du système de fichiers.
 * Chaque fichier ou dossier vu sur une clé reçoit un « nœud » dont le numéro (>= VBASE)
 * s'utilise comme un numéro d'élément FarfaFS : FE(n) donne ses informations. */
#include "ui.h"
#include "fat.h"

struct vnode { struct fs_entry e; u8 used, vol, listed, seen; u32 clus; char *lname; };
static struct vnode *vn;
static struct fs_entry dummy;

int vfs_range(int id) { return id >= VBASE && id < VBASE + NVN; }
static struct vnode *V(int id) { return (vn && vfs_range(id) && vn[id - VBASE].used) ? &vn[id - VBASE] : NULL; }
struct fs_entry *FE(int id) {
    if (id >= 0 && id < FS_NENT) return &fs_dir[id];
    struct vnode *n = V(id);
    if (n) return &n->e;
    memset(&dummy, 0, sizeof dummy);
    return &dummy;
}
const char *fs_name(int id) { struct vnode *n = V(id); return n ? n->lname : FE(id)->name; }
int vfs_vol(int id) { struct vnode *n = V(id); return n ? n->vol : -1; }

/* ---------- nœuds ---------- */
static int vn_alloc(void) {
    for (int i = 0; i < NVN; i++) if (!vn[i].used) { memset(&vn[i], 0, sizeof vn[i]); vn[i].used = 1; return VBASE + i; }
    return -1;
}
static void vn_free(int id) {                       /* libère un nœud et ses descendants */
    struct vnode *n = V(id);
    if (!n) return;
    for (int i = 0; i < NVN; i++) if (vn[i].used && vn[i].e.parent == id && VBASE + i != id) vn_free(VBASE + i);
    kfree(n->lname);
    n->lname = NULL; n->used = 0;
}
static void set_name(struct vnode *n, const char *name) {
    kfree(n->lname);
    int l = strlen(name);
    n->lname = kalloc_try(l + 1);
    if (n->lname) memcpy(n->lname, name, l + 1);
    if (l < FS_NAME) strcpy(n->e.name, name);
    else { memcpy(n->e.name, name, FS_NAME - 2); n->e.name[FS_NAME - 2] = (char)0x85; n->e.name[FS_NAME - 1] = 0; }   /* … */
}
static void set_date(struct fs_entry *e, u16 d, u16 t) {
    int y = (d >> 9) + 1980;
    e->date[0] = y < 2000 ? 0 : y - 2000; e->date[1] = (d >> 5) & 15; e->date[2] = d & 31;
    e->date[3] = t >> 11; e->date[4] = (t >> 5) & 63; e->date[5] = (t & 31) * 2;
    if (!e->date[1]) e->date[1] = 1;
    if (!e->date[2]) e->date[2] = 1;
}

/* ---------- montage des volumes ---------- */
static int root_of[FAT_MAXVOL];
static void make_root(int vi) {
    struct fatvol *v = &fatvols[vi];
    int id = vn_alloc();
    if (id < 0) return;
    struct vnode *n = V(id);
    n->vol = vi; n->clus = fat_root(v);
    n->e.parent = FS_ROOT;
    n->e.flags = FS_F_DIR | FS_F_VOLUME | (v->writable ? 0 : FS_F_RO);
    char nm[FS_NAME];
    if (v->label[0]) {                              /* étiquette en majuscules -> « Macle » plus lisible ? non : on la garde */
        strlcpy(nm, v->label, sizeof nm);
    } else strcpy(nm, bdisks[v->disk].writable_hint && !bdisks[v->disk].installed ? "Cl\xe9 USB" : "Disque");
    /* noms uniques à la racine */
    char base[FS_NAME]; strlcpy(base, nm, sizeof base);
    for (int k = 2; k < 10; k++) {
        int clash = fs_find_root_minifs(nm) >= 0;
        for (int i = 0; i < FAT_MAXVOL && !clash; i++) if (i != vi && root_of[i] && !stricmp(V(root_of[i])->lname, nm)) clash = 1;
        if (!clash) break;
        sprintf(nm, "%s (%d)", base, k);
    }
    set_name(n, nm);
    struct datetime t; rtc_read(&t);
    n->e.date[0] = t.year - 2000; n->e.date[1] = t.month; n->e.date[2] = t.day;
    root_of[vi] = id;
}

static int installed_disk(int d) {                  /* table de partitions d'un FarfaOS installé ? */
    static u8 s[512];
    if (!bdisk_read(d, 0, 1, s) || s[510] != 0x55 || s[511] != 0xAA) return 0;
    for (int i = 0; i < 4; i++) {                      /* partition DAh qui commence au secteur 1 */
        const u8 *p = s + 446 + i * 16;
        if (p[4] == 0xDA && p[8] == 1 && !p[9] && !p[10] && !p[11]) return 1;
    }
    return 0;
}
static int data_disk(int d) {                       /* clé FarfaOS avec une partition DONNEES (FAT32) ? */
    static u8 s[512];
    if (!bdisk_read(d, 0, 1, s) || s[510] != 0x55 || s[511] != 0xAA) return 0;
    for (int i = 0; i < 4; i++) if (s[446 + i * 16 + 4] == 0x0C) return 1;
    return 0;
}
int vfs_mount_all(void) {
    /* disque de démarrage : seulement s'il porte un FarfaOS installé ou une partition DONNEES */
    int inst = bdisks[0].installed || installed_disk(0);
    if (inst) bdisks[0].installed = 1;
    int d0 = inst || data_disk(0);
    if (nbdisks <= 1 && !d0) return 0;
    if (!vn) { vn = kalloc_try(NVN * sizeof *vn); if (!vn) return 0; }
    int n = 0;
    for (int d = d0 ? 0 : 1; d < nbdisks; d++) {
        if (bdisks[d].gone || bdisks[d].ejected) continue;
        int already = 0;
        for (int i = 0; i < FAT_MAXVOL; i++) if (fatvols[i].used && fatvols[i].disk == d) already = 1;
        if (!already) fat_probe_disk(d);
    }
    for (int i = 0; i < FAT_MAXVOL; i++)
        if (fatvols[i].used) { if (!root_of[i] || !V(root_of[i])) make_root(i); n++; }
    return n;
}

int vfs_roots(u16 *out, int max) {
    int n = 0;
    for (int i = 0; i < FAT_MAXVOL && n < max; i++) if (fatvols[i].used && root_of[i] && V(root_of[i])) out[n++] = root_of[i];
    return n;
}

int vfs_eject(int id) {                             /* démonte le volume qui contient id */
    struct vnode *n = V(id);
    if (!n) return -1;
    int vi = n->vol;
    if (fatvols[vi].disk == 0) { fs_err = E_RO; return -1; }    /* partition du disque de démarrage : jamais éjectée */
    bdisks[fatvols[vi].disk].ejected = 1;
    fat_unmount(vi);
    for (int i = 0; i < NVN; i++) if (vn[i].used && vn[i].vol == vi) { kfree(vn[i].lname); vn[i].lname = NULL; vn[i].used = 0; }
    root_of[vi] = 0;
    return 0;
}
const char *vfs_label(int id) { struct vnode *n = V(id); return n ? fatvols[n->vol].label : ""; }
u32 vfs_total_kb(int id) { struct vnode *n = V(id); return n ? fat_total_kb(&fatvols[n->vol]) : 0; }
u32 vfs_free_kb(int id) { struct vnode *n = V(id); return n ? fat_free_kb(&fatvols[n->vol]) : 0; }
int vfs_type(int id) { struct vnode *n = V(id); return n ? fatvols[n->vol].type : 0; }
u32 vfs_clus_bytes(int id) { struct vnode *n = V(id); return n ? fatvols[n->vol].spc * 512 : 512; }
int vfs_writable(int id) { struct vnode *n = V(id); return n && fatvols[n->vol].writable; }
int vfs_root_of(int id) { struct vnode *n = V(id); return n ? root_of[n->vol] : -1; }

/* ---------- liste d'un dossier ---------- */
struct lctx { int dir; int vol; int err; };
static void list_cb(const struct fat_ent *fe, void *user) {
    struct lctx *c = user;
    int found = -1;
    for (int i = 0; i < NVN; i++)
        if (vn[i].used && vn[i].e.parent == c->dir && vn[i].lname && !strcmp(vn[i].lname, fe->name)) { found = VBASE + i; break; }
    if (found < 0) {
        found = vn_alloc();
        if (found < 0) { c->err = E_FULL; return; }
        struct vnode *n = V(found);
        n->vol = c->vol; n->e.parent = c->dir;
        set_name(n, fe->name);
    }
    struct vnode *n = V(found);
    n->seen = 1;
    n->clus = fe->clus;
    n->e.flags = (fe->attr & 0x10) ? FS_F_DIR : 0;
    if (fe->attr & 0x02) n->e.flags |= FS_F_HIDDEN;
    if (fe->attr & 0x04) n->e.flags |= FS_F_HIDDEN;
    if (!fatvols[c->vol].writable || (fe->attr & 0x01)) n->e.flags |= FS_F_RO;
    n->e.size = (fe->attr & 0x10) ? 0 : fe->size;
    set_date(&n->e, fe->date, fe->time);
    if ((fe->cdate >> 5) & 15)                      /* date de création (certains systèmes ne la remplissent pas) */
        fs_ent_set_created(&n->e, (fe->cdate >> 9) + 1980, (fe->cdate >> 5) & 15, fe->cdate & 31, fe->ctime >> 11, (fe->ctime >> 5) & 63);
}
static int cmp(int a, int b) {
    int da = FE(a)->flags & 1, db = FE(b)->flags & 1;
    if (da != db) return db - da;
    return stricmp(fs_name(a), fs_name(b));
}
static int refresh(int dir) {
    struct vnode *d = V(dir);
    if (!d || !(d->e.flags & FS_F_DIR)) { fs_err = E_NOTDIR; return -1; }
    for (int i = 0; i < NVN; i++) if (vn[i].used && vn[i].e.parent == dir) vn[i].seen = 0;
    struct lctx c = { dir, d->vol, 0 };
    int r = fat_list(&fatvols[d->vol], d->clus, list_cb, &c);
    if (r) { fs_err = r; return -1; }
    for (int i = 0; i < NVN; i++) if (vn[i].used && vn[i].e.parent == dir && !vn[i].seen && VBASE + i != dir) vn_free(VBASE + i);
    d->listed = 1;
    if (c.err) { fs_err = c.err; }
    return 0;
}
int vfs_list(int dir, u16 *out, int max) {
    if (refresh(dir) < 0) return 0;
    int n = 0;
    for (int i = 0; i < NVN && n < max; i++) {
        if (!vn[i].used || vn[i].e.parent != dir || VBASE + i == dir || (vn[i].e.flags & FS_F_HIDDEN && !fs_show_hidden)) continue;
        int p = n++;
        while (p > 0 && cmp(out[p - 1], VBASE + i) > 0) { out[p] = out[p - 1]; p--; }
        out[p] = VBASE + i;
    }
    return n;
}
int vfs_find(int dir, const char *name) {
    struct vnode *d = V(dir);
    if (!d) { fs_err = E_NF; return -1; }
    if (!d->listed && refresh(dir) < 0) return -1;
    for (int i = 0; i < NVN; i++)
        if (vn[i].used && vn[i].e.parent == dir && VBASE + i != dir && vn[i].lname && !stricmp(vn[i].lname, name)) return VBASE + i;
    fs_err = E_NF;
    return -1;
}

/* ---------- lecture, écriture ---------- */
int vfs_read(int id, u8 *buf, u32 max) {
    struct vnode *n = V(id);
    if (!n) { fs_err = E_NF; return -1; }
    if (n->e.flags & FS_F_DIR) { fs_err = E_ISDIR; return -1; }
    if (n->e.size > max) { fs_err = E_BIG; return -1; }
    int r = fat_read(&fatvols[n->vol], n->clus, n->e.size, buf);
    if (r) { fs_err = r; return -1; }
    return n->e.size;
}
static int fail(int r) { fs_err = r; return -1; }
int vfs_write(int dir, const char *name, const u8 *data, u32 size) {
    struct vnode *d = V(dir);
    if (!d) return fail(E_NF);
    int r = fat_write_file(&fatvols[d->vol], d->clus, name, data, size);
    if (r) { refresh(dir); return fail(r); }
    refresh(dir);
    return vfs_find(dir, name);
}
int vfs_mkdir(int dir, const char *name) {
    struct vnode *d = V(dir);
    if (!d) return fail(E_NF);
    int r = fat_mkdir(&fatvols[d->vol], d->clus, name);
    if (r) return fail(r);
    refresh(dir);
    return vfs_find(dir, name);
}
int vfs_purge(int id) {
    struct vnode *n = V(id), *p = n ? V(n->e.parent) : NULL;
    if (!n || !p) return fail(n && n->e.parent == FS_ROOT ? E_RO : E_NF);
    int parent = n->e.parent;
    int r = fat_remove(&fatvols[n->vol], p->clus, n->lname);
    if (r) return fail(r);
    vn_free(id);
    refresh(parent);
    return 0;
}
int vfs_rename(int id, const char *name) {
    struct vnode *n = V(id), *p = n ? V(n->e.parent) : NULL;
    if (!n || !p) return fail(n ? E_RO : E_NF);
    int r = fat_rename(&fatvols[n->vol], p->clus, n->lname, name);
    if (r) return fail(r);
    set_name(n, name);                              /* garde le même numéro de nœud */
    refresh(n->e.parent);
    return 0;
}
int vfs_move(int id, int dst) {
    struct vnode *n = V(id), *p = n ? V(n->e.parent) : NULL, *d = V(dst);
    if (!n || !p || !d) return fail(E_NF);
    for (int x = dst; V(x); x = V(x)->e.parent) if (x == id) return fail(E_LOOP);
    int r = fat_move(&fatvols[n->vol], p->clus, n->lname, d->clus);
    if (r) return fail(r);
    int old = n->e.parent;
    n->e.parent = dst;
    refresh(old); refresh(dst);
    return 0;
}
int fatvols_disk(int id) { struct vnode *n = V(id); return n ? fatvols[n->vol].disk : 0; }

/* ---------- branchements USB à chaud ---------- */
u8 boot_sig[1024];          /* secteurs 0 et 1016 du disque de démarrage, pour le reconnaître */
u32 boot_sig_lba[2] = { 0, 1016 };          /* (UEFI : deux fois le premier secteur de la partition EFI) */
int usb_booting;
static u8 keylike[MAX_BDISKS];
static u32 sum0[MAX_BDISKS];                   /* empreinte du secteur 0 des disques BIOS */
static u32 sector_sum(const u8 *s) { u32 h = 2166136261u; for (int i = 0; i < 512; i++) h = (h ^ s[i]) * 16777619u; return h; }

static int looks_like_key(const u8 *s) {   /* que du FAT (ou FAT sans table) : sans doute une clé */
    if (s[510] != 0x55 || s[511] != 0xAA) return 0;
    if ((s[0] == 0xEB || s[0] == 0xE9) && (!memcmp(s + 0x36, "FAT", 3) || !memcmp(s + 0x52, "FAT", 3))) return 1;
    int any = 0;
    for (int i = 0; i < 4; i++) {
        u8 t = s[446 + i * 16 + 4];
        if (!t) continue;
        if (t == 0x01 || t == 0x04 || t == 0x06 || t == 0x0B || t == 0x0C || t == 0x0E) any = 1;
        else return 0;
    }
    return any;
}
void usb_prepare(void) {                    /* avant la reprise des contrôleurs par le pilote */
    if (!uefi) {
        bdisk_read(0, 0, 1, boot_sig);
        bdisk_read(0, 1016, 1, boot_sig + 512);
    }
    static u8 s[512];
    for (int d = 1; d < nbdisks; d++) {
        int ok = bdisk_read(d, 0, 1, s);
        keylike[d] = ok && looks_like_key(s);
        sum0[d] = ok ? sector_sum(s) : 0;
    }
    usb_booting = 1;
}
void usb_finish(int active) {
    usb_booting = 0;
    if (!active) return;
    /* les clés vues par le BIOS passent désormais par le pilote USB : on oublie l'accès BIOS */
    for (int d = 1; d < nbdisks; d++) if (bdisks[d].kind == 0 && keylike[d]) bdisks[d].gone = 1;
    /* tout disque BIOS retrouvé par le pilote USB (même taille, même secteur 0) est un doublon :
     * le BIOS n'y a plus accès depuis que le pilote a pris le contrôleur */
    static u8 s[512];
    for (int u = 1; u < nbdisks; u++) {
        if (bdisks[u].kind != 1 || bdisks[u].gone || !bdisk_read(u, 0, 1, s)) continue;
        u32 h = sector_sum(s);
        for (int d = 1; d < nbdisks; d++)               /* le BIOS peut arrondir la taille (géométrie CHS) */
            if (bdisks[d].kind == 0 && !bdisks[d].gone && sum0[d] == h &&
                bdisks[d].sectors <= bdisks[u].sectors && bdisks[d].sectors + 20000 >= bdisks[u].sectors) bdisks[d].gone = 1;
    }
}

static void drop_disk_volumes(int disk, char *names, int max) {
    names[0] = 0;
    for (int vi = 0; vi < FAT_MAXVOL; vi++) {
        if (!fatvols[vi].used || fatvols[vi].disk != disk) continue;
        if (root_of[vi] && V(root_of[vi])) {
            if (names[0]) strlcat(names, ", ", max);
            strlcat(names, V(root_of[vi])->lname, max);
        }
        fatvols[vi].used = 0;                       /* plus d'écriture possible : rien à vider */
        for (int i = 0; i < NVN; i++) if (vn && vn[i].used && vn[i].vol == vi) { kfree(vn[i].lname); vn[i].lname = NULL; vn[i].used = 0; }
        root_of[vi] = 0;
    }
}

/* installation : oublie les volumes d'un disque qui va être effacé */
void vfs_forget_disk(int d) {
    static char names[80];
    drop_disk_volumes(d, names, sizeof names);
    bdisks[d].ejected = 1; bdisks[d].installed = 0;
    files_refresh_all();
}
/* noms des volumes montés d'un disque (« DATA, PHOTOS ») */
void vfs_disk_labels(int d, char *out, int max) {
    out[0] = 0;
    for (int vi = 0; vi < FAT_MAXVOL; vi++) {
        if (!fatvols[vi].used || fatvols[vi].disk != d || !root_of[vi] || !V(root_of[vi])) continue;
        if (out[0]) strlcat(out, ", ", max);
        strlcat(out, V(root_of[vi])->lname, max);
    }
}

void usb_disk_added(int disk, const char *name) {
    int before = 0, after = 0;
    for (int i = 0; i < FAT_MAXVOL; i++) before += fatvols[i].used;
    if (usb_booting) return;                        /* au démarrage : monté ensuite par vfs_mount_all */
    vfs_mount_all();
    for (int i = 0; i < FAT_MAXVOL; i++) after += fatvols[i].used;
    static char m[120];
    if (after > before) {
        int r = -1;
        for (int vi = 0; vi < FAT_MAXVOL; vi++) if (fatvols[vi].used && fatvols[vi].disk == disk) r = root_of[vi];
        sprintf(m, "Cl\xc3\xa9 USB \xc2\xab %s \xc2\xbb connect\xc3\xa9""e", r > 0 && V(r) ? V(r)->lname : name);
    } else sprintf(m, "Cl\xc3\xa9 USB connect\xc3\xa9""e, mais son format n'est pas reconnu (FAT32 attendu)");
    notify(m);
    files_refresh_all();
}

void usb_disk_removed(int disk) {
    static char names[80], m[160];
    drop_disk_volumes(disk, names, sizeof names);
    if (usb_booting) return;
    if (disk == 0) notify("Cl\xc3\xa9 syst\xc3\xa8me retir\xc3\xa9""e : rebranchez-la pour continuer \xc3\xa0 enregistrer");
    else if (names[0] && !bdisks[disk].ejected) { sprintf(m, "\xc2\xab %s \xc2\xbb retir\xc3\xa9""e sans avoir \xc3\xa9t\xc3\xa9 \xc3\xa9ject\xc3\xa9""e", names); notify(m); }
    else if (names[0] || bdisks[disk].ejected) notify("Cl\xc3\xa9 USB retir\xc3\xa9""e");
    files_refresh_all();
}
