/* fat.c - pilote FAT12 / FAT16 / FAT32 (clés USB, format Windows)
 * Accès par secteurs de 512 octets via bdisk_read / bdisk_write (INT 13h).
 * Noms longs (VFAT) en lecture et en écriture ; caractères Latin-1 <-> UTF-16. */
#include "ui.h"
#include "fat.h"

struct fatvol fatvols[FAT_MAXVOL];
static int strchr_c(const char *s, u8 c) { for (; *s; s++) if ((u8)*s == c) return 1; return 0; }

/* ---------- lecture de petites valeurs ---------- */
static u32 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void wr16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* ---------- montage ---------- */
static int bpb_ok(const u8 *b) {
    if (b[510] != 0x55 || b[511] != 0xAA) return 0;
    if (b[0] != 0xEB && b[0] != 0xE9) return 0;
    u32 bps = rd16(b + 11), spc = b[13];
    if (bps != 512 || !spc || (spc & (spc - 1)) || !b[16] || b[16] > 2 || !rd16(b + 14)) return 0;
    return 1;
}

static int mount_at(int disk, u32 base, int writable) {
    static u8 b[512];
    if (!bdisk_read(disk, base, 1, b) || !bpb_ok(b)) return -1;
    int vi = -1;
    for (int i = 0; i < FAT_MAXVOL; i++) if (!fatvols[i].used) { vi = i; break; }
    if (vi < 0) return -1;
    struct fatvol *v = &fatvols[vi];
    memset(v, 0, sizeof *v);
    v->disk = disk; v->base = base;
    v->spc = b[13]; v->rsvd = rd16(b + 14); v->nfats = b[16];
    v->rootent = rd16(b + 17);
    u32 tot = rd16(b + 19); if (!tot) tot = rd32(b + 32);
    v->fatsz = rd16(b + 22); if (!v->fatsz) v->fatsz = rd32(b + 36);
    if (!v->fatsz || !tot) return -1;
    v->rootsecs = (v->rootent * 32 + 511) / 512;
    v->rootlba = v->rsvd + v->nfats * v->fatsz;            /* relatif au début du volume */
    v->datalba = v->rootlba + v->rootsecs;
    if (tot <= v->datalba) return -1;
    v->nclus = (tot - v->datalba) / v->spc;
    v->type = v->nclus < 4085 ? 12 : v->nclus < 65525 ? 16 : 32;
    const u8 *lab;
    if (v->type == 32) {
        v->rootclus = rd32(b + 44);
        v->fsinfo = rd16(b + 48);
        lab = b + 71;
    } else lab = b + 43;
    memcpy(v->label, lab, 11); v->label[11] = 0;
    for (int i = 10; i >= 0 && v->label[i] == ' '; i--) v->label[i] = 0;
    if (!strcmp(v->label, "NO NAME")) v->label[0] = 0;
    v->free = 0xFFFFFFFF; v->nextfree = 2;
    if (v->type == 32 && v->fsinfo && v->fsinfo < v->rsvd) {
        if (bdisk_read(disk, base + v->fsinfo, 1, b) && rd32(b) == 0x41615252 && rd32(b + 484) == 0x61417272) {
            u32 fc = rd32(b + 488), nf = rd32(b + 492);
            if (fc <= v->nclus) v->free = fc;
            if (nf >= 2 && nf < v->nclus + 2) v->nextfree = nf;
        }
    }
    /* l'étiquette peut aussi être une entrée du dossier racine (Windows l'y met) */
    v->writable = writable && bdisks[disk].writable_hint;
    v->used = 1;
    if (v->free == 0xFFFFFFFF) fat_count_free(v);
    fat_root_label(v);
    return vi;
}

/* Explore un disque : « superdisquette » (FAT sans table) ou partitions MBR / GPT. */
int fat_probe_disk(int disk) {
    static u8 s[512];
    if (!bdisk_read(disk, 0, 1, s)) return 0;
    struct bdisk *d = &bdisks[disk];
    if (bpb_ok(s) && (memcmp(s + 0x36, "FAT", 3) == 0 || memcmp(s + 0x52, "FAT", 3) == 0)) {
        d->writable_hint = 1;                               /* une clé formatée sans partition */
        return mount_at(disk, 0, 1) >= 0;
    }
    if (s[510] != 0x55 || s[511] != 0xAA) return 0;
    u32 starts[8]; int ns = 0, other = 0;
    for (int i = 0; i < 4; i++) {
        const u8 *p = s + 446 + i * 16;
        u8 t = p[4];
        u32 st = rd32(p + 8), n = rd32(p + 12);
        if (!t || !n) continue;
        if (t == 0x01 || t == 0x04 || t == 0x06 || t == 0x0B || t == 0x0C || t == 0x0E) { if (ns < 8) starts[ns++] = st; }
        else if (t == 0xDA && st == 1) d->installed = 1;      /* FarfaOS installé : ses partitions FAT restent modifiables */
        else if (t == 0xDA || (disk == 0 && (t == 0x17 || t == 0xEF))) ;   /* partitions de FarfaOS lui-même */
        else if (t == 0xEE) {                                /* disque GPT */
            static u8 h[512], e[512];
            if (!bdisk_read(disk, 1, 1, h) || memcmp(h, "EFI PART", 8)) return 0;
            u32 elba = rd32(h + 72), ne = rd32(h + 80), esz = rd32(h + 84);
            if (esz != 128 || ne > 128) return 0;
            static const u8 basic[16] = { 0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7 };
            for (u32 k = 0; k < ne; k++) {
                if (k % 4 == 0 && !bdisk_read(disk, elba + k / 4, 1, e)) break;
                const u8 *g = e + (k % 4) * 128;
                int empty = 1;
                for (int z = 0; z < 16; z++) if (g[z]) empty = 0;
                if (empty) continue;
                if (!memcmp(g, basic, 16) && !rd32(g + 36) && ns < 8) starts[ns++] = rd32(g + 32);
                else other = 1;                              /* EFI, MSR, Linux... : disque système */
            }
        } else other = 1;                                   /* NTFS, Linux, cachées... */
    }
    d->writable_hint = d->writable || !other;              /* que du FAT : c'est une clé */
    int n = 0;
    for (int i = 0; i < ns; i++) if (mount_at(disk, starts[i], 1) >= 0) n++;
    return n;
}

void fat_unmount(int vi) { fat_sync(&fatvols[vi]); fatvols[vi].used = 0; }

/* ---------- table FAT (cache de 2 secteurs, écriture différée) ---------- */
static int cache_load(struct fatvol *v, u32 sec) {
    if (v->cvalid && v->cs == sec) return 1;
    if (!fat_flush_cache(v)) return 0;
    u32 n = sec + 1 < v->fatsz ? 2 : 1;
    if (!bdisk_read(v->disk, v->base + v->rsvd + sec, n, v->cbuf)) { v->cvalid = 0; return 0; }
    v->cs = sec; v->cvalid = 1; v->cdirty = 0;
    return 1;
}
int fat_flush_cache(struct fatvol *v) {
    if (!v->cvalid || !v->cdirty) return 1;
    u32 n = v->cs + 1 < v->fatsz ? 2 : 1;
    for (u32 k = 0; k < v->nfats; k++)
        if (!bdisk_write(v->disk, v->base + v->rsvd + k * v->fatsz + v->cs, n, v->cbuf)) return 0;
    v->cdirty = 0;
    return 1;
}
static u32 fat_off(struct fatvol *v, u32 c) { return v->type == 32 ? c * 4 : v->type == 16 ? c * 2 : c + c / 2; }
u32 fat_get(struct fatvol *v, u32 c) {
    u32 off = fat_off(v, c);
    if (!cache_load(v, off / 512)) return 0x0FFFFFF7;
    const u8 *p = v->cbuf + off % 512;
    if (v->type == 32) return rd32(p) & 0x0FFFFFFF;
    if (v->type == 16) return rd16(p);
    u32 x = rd16(p);
    return (c & 1) ? x >> 4 : x & 0xFFF;
}
static int fat_set(struct fatvol *v, u32 c, u32 val) {
    u32 off = fat_off(v, c);
    if (!cache_load(v, off / 512)) return 0;
    u8 *p = v->cbuf + off % 512;
    if (v->type == 32) wr32(p, (rd32(p) & 0xF0000000) | (val & 0x0FFFFFFF));
    else if (v->type == 16) wr16(p, val);
    else {
        u32 x = rd16(p);
        x = (c & 1) ? (x & 0x000F) | (val << 4) : (x & 0xF000) | (val & 0xFFF);
        wr16(p, x);
    }
    v->cdirty = 1;
    return 1;
}
static int is_eoc(struct fatvol *v, u32 x) {
    return v->type == 32 ? x >= 0x0FFFFFF8 : v->type == 16 ? x >= 0xFFF8 : x >= 0xFF8;
}
static u32 eoc(struct fatvol *v) { return v->type == 32 ? 0x0FFFFFFF : v->type == 16 ? 0xFFFF : 0xFFF; }
static int valid_clus(struct fatvol *v, u32 c) { return c >= 2 && c < v->nclus + 2; }

void fat_count_free(struct fatvol *v) {          /* lecture de la table par blocs de 64 secteurs */
    u32 n = 0;
    if (v->type == 12) {
        for (u32 c = 2; c < v->nclus + 2; c++) if (fat_get(v, c) == 0) n++;
        v->free = n; return;
    }
    u8 *b = kalloc_try(64 * 512);
    if (!b) { v->free = 0xFFFFFFFF; return; }
    u32 per = v->type == 32 ? 128 : 256, last = v->nclus + 2;
    for (u32 s = 0; s < v->fatsz && s * per < last; s += 64) {
        u32 k = MIN(64, v->fatsz - s);
        if (!bdisk_read(v->disk, v->base + v->rsvd + s, k, b)) { kfree(b); v->free = 0xFFFFFFFF; return; }
        for (u32 i = 0; i < k * per; i++) {
            u32 c = s * per + i;
            if (c < 2) continue;
            if (c >= last) break;
            u32 x = v->type == 32 ? (rd32(b + i * 4) & 0x0FFFFFFF) : rd16(b + i * 2);
            if (!x) n++;
        }
    }
    kfree(b);
    v->free = n;
}

static u32 alloc_clus(struct fatvol *v, u32 prev) {   /* un cluster, chaîné après prev (0 : aucun) */
    u32 c = v->nextfree;
    for (u32 i = 0; i < v->nclus; i++, c++) {
        if (!valid_clus(v, c)) c = 2;
        if (fat_get(v, c) == 0) {
            if (!fat_set(v, c, eoc(v))) return 0;
            if (prev && !fat_set(v, prev, c)) return 0;
            v->nextfree = c + 1;
            if (v->free != 0xFFFFFFFF && v->free) v->free--;
            return c;
        }
    }
    return 0;
}
static void free_chain(struct fatvol *v, u32 c) {
    for (u32 guard = 0; valid_clus(v, c) && guard < v->nclus; guard++) {
        u32 n = fat_get(v, c);
        fat_set(v, c, 0);
        if (v->free != 0xFFFFFFFF) v->free++;
        if (is_eoc(v, n) || n < 2) break;
        c = n;
    }
}

int fat_sync(struct fatvol *v) {
    if (!v->used || !v->writable) return 1;
    if (!fat_flush_cache(v)) return 0;
    if (v->type == 32 && v->fsinfo) {
        static u8 b[512];
        if (bdisk_read(v->disk, v->base + v->fsinfo, 1, b) && rd32(b) == 0x41615252) {
            wr32(b + 488, v->free); wr32(b + 492, v->nextfree);
            bdisk_write(v->disk, v->base + v->fsinfo, 1, b);
        }
    }
    return 1;
}

static u32 clus_lba(struct fatvol *v, u32 c) { return v->base + v->datalba + (c - 2) * v->spc; }

/* ---------- dossiers ---------- */
/* Charge un dossier entier en mémoire ; garde l'adresse disque de chaque secteur pour réécrire. */
struct dirbuf { u8 *d; u32 *lba; u32 nsec; u32 clus; u32 last; };
static void dir_free(struct dirbuf *b) { kfree(b->d); kfree(b->lba); b->d = 0; b->lba = 0; }
static int dir_load(struct fatvol *v, u32 clus, struct dirbuf *b) {
    memset(b, 0, sizeof *b);
    b->clus = clus;
    u32 n = 0;
    if (!clus && v->type != 32) n = v->rootsecs;
    else {
        if (!clus) clus = v->rootclus;
        b->clus = clus;
        for (u32 c = clus, g = 0; valid_clus(v, c) && g < 65536; g++) {
            n += v->spc; b->last = c;
            u32 nx = fat_get(v, c);
            if (is_eoc(v, nx) || nx < 2) break;
            c = nx;
        }
    }
    if (!n || n > 8192) return 0;
    b->d = kalloc_try(n * 512); b->lba = kalloc_try(n * 4);
    if (!b->d || !b->lba) { dir_free(b); return 0; }
    b->nsec = n;
    if (!b->clus) {
        for (u32 i = 0; i < n; i++) b->lba[i] = v->base + v->rootlba + i;
        if (!bdisk_read(v->disk, v->base + v->rootlba, n, b->d)) { dir_free(b); return 0; }
    } else {
        u32 i = 0;
        for (u32 c = b->clus; valid_clus(v, c) && i < n; ) {
            if (!bdisk_read(v->disk, clus_lba(v, c), v->spc, b->d + i * 512)) { dir_free(b); return 0; }
            for (u32 k = 0; k < v->spc; k++) b->lba[i + k] = clus_lba(v, c) + k;
            i += v->spc;
            u32 nx = fat_get(v, c);
            if (is_eoc(v, nx) || nx < 2) break;
            c = nx;
        }
    }
    return 1;
}
static int dir_write_slots(struct fatvol *v, struct dirbuf *b, u32 first, u32 count) {
    u32 s0 = first * 32 / 512, s1 = (first + count) * 32 / 512 + ((first + count) * 32 % 512 ? 1 : 0);
    for (u32 s = s0; s < s1 && s < b->nsec; s++)
        if (!bdisk_write(v->disk, b->lba[s], 1, b->d + s * 512)) return 0;
    return 1;
}

static u8 lfn_sum(const u8 *sn) { u8 s = 0; for (int i = 0; i < 11; i++) s = ((s & 1) << 7) + (s >> 1) + sn[i]; return s; }

static void short_to_name(const u8 *e, char *out) {
    int k = 0;
    int lb = e[12] & 0x08, le = e[12] & 0x10;               /* minuscules (Windows NT) */
    for (int i = 0; i < 8 && e[i] != ' '; i++) { u8 c = i == 0 && e[0] == 0x05 ? 0xE5 : e[i]; out[k++] = c >= 0x80 ? '_' : (lb ? to_lower(c) : c); }
    if (e[8] != ' ') {
        out[k++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++) out[k++] = e[i] >= 0x80 ? '_' : (le ? to_lower(e[i]) : e[i]);
    }
    out[k] = 0;
}

/* Parcourt les entrées : appelle cb pour chacune (hors « . » et « .. »). Arrêt si cb renvoie 1. */
typedef int (*dir_cb)(const char *name, const u8 *ent, u32 slot, u32 nlfn, void *ctx);
static void dir_walk(struct dirbuf *b, dir_cb cb, void *ctx) {
    static char lname[FAT_NAME];
    int have = 0, lcount = 0; u8 lsum = 0; u32 lstart = 0;
    u32 nslots = b->nsec * 16;
    for (u32 i = 0; i < nslots; i++) {
        u8 *e = b->d + i * 32;
        if (e[0] == 0) break;
        if (e[0] == 0xE5) { have = 0; continue; }
        if (e[11] == 0x0F) {                               /* entrée de nom long */
            int ord = e[0] & 0x3F;
            if (e[0] & 0x40) { have = 1; lcount = ord; lsum = e[13]; lstart = i; memset(lname, 0, sizeof lname); }
            if (!have || ord < 1 || ord > 20 || e[13] != lsum) { have = 0; continue; }
            static const u8 pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            for (int k = 0; k < 13; k++) {
                u32 ch = rd16(e + pos[k]);
                int at = (ord - 1) * 13 + k;
                if (at >= FAT_NAME - 1) continue;
                if (ch == 0 || ch == 0xFFFF) continue;
                lname[at] = ch == 0x20AC ? 0x80 : (ch < 32 || (ch >= 0x80 && ch < 0xA0) || ch > 255) ? '_' : ch;
            }
            continue;
        }
        if (e[11] & 0x08) { have = 0; continue; }          /* étiquette de volume */
        if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '))) { have = 0; continue; }
        char name[FAT_NAME];
        u32 nl = 0;
        if (have && lfn_sum(e) == lsum && i - lstart == (u32)lcount) {
            int len = 0; while (len < FAT_NAME - 1 && lname[len]) len++;
            memcpy(name, lname, len); name[len] = 0;
            nl = lcount;
        } else short_to_name(e, name);
        have = 0;
        if (cb(name, e, i, nl, ctx)) return;
    }
}

/* ---------- recherche ---------- */
struct found { const char *want; int ok; u8 ent[32]; u32 slot, nlfn; };
static int find_cb(const char *name, const u8 *e, u32 slot, u32 nl, void *ctx) {
    struct found *f = ctx;
    if (stricmp(name, f->want)) return 0;
    f->ok = 1; memcpy(f->ent, e, 32); f->slot = slot; f->nlfn = nl;
    return 1;
}
static u32 ent_clus(struct fatvol *v, const u8 *e) { return rd16(e + 26) | (v->type == 32 ? rd16(e + 20) << 16 : 0); }

/* ---------- liste ---------- */
struct list_ctx { struct fatvol *v; fat_list_cb cb; void *user; };
static int list_cb(const char *name, const u8 *e, u32 slot, u32 nl, void *ctx) {
    (void)slot; (void)nl;
    struct list_ctx *l = ctx;
    struct fat_ent fe;
    fe.name = name; fe.attr = e[11]; fe.clus = ent_clus(l->v, e); fe.size = rd32(e + 28);
    fe.date = rd16(e + 24); fe.time = rd16(e + 22);
    fe.cdate = rd16(e + 16); fe.ctime = rd16(e + 14);
    l->cb(&fe, l->user);
    return 0;
}
int fat_list(struct fatvol *v, u32 dirclus, fat_list_cb cb, void *user) {
    struct dirbuf b;
    if (!dir_load(v, dirclus, &b)) return E_DISK;
    struct list_ctx l = { v, cb, user };
    dir_walk(&b, list_cb, &l);
    dir_free(&b);
    return 0;
}

/* ---------- lecture ---------- */
int fat_read(struct fatvol *v, u32 clus, u32 size, u8 *buf) {
    u32 csize = v->spc * 512, done = 0;
    static u8 *tmp;
    if (!tmp) tmp = kalloc(128 * 512);
    for (u32 c = clus, g = 0; done < size && valid_clus(v, c) && g < v->nclus; g++) {
        /* regroupe les clusters consécutifs */
        u32 run = 1, last = c;
        while (done + run * csize < size && (run + 1) * v->spc <= 128) {
            u32 nx = fat_get(v, last);
            if (nx != last + 1) break;
            last = nx; run++;
        }
        u32 bytes = MIN(run * csize, size - done);
        u32 secs = (bytes + 511) / 512;
        if (bytes % 512 == 0) { if (!bdisk_read(v->disk, clus_lba(v, c), secs, buf + done)) return E_DISK; }
        else {
            if (!bdisk_read(v->disk, clus_lba(v, c), secs, tmp)) return E_DISK;
            memcpy(buf + done, tmp, bytes);
        }
        done += bytes;
        u32 nx = fat_get(v, last);
        if (is_eoc(v, nx) || nx < 2) break;
        c = nx;
    }
    return done < size ? E_DISK : 0;
}

/* ---------- création d'entrées ---------- */
static int valid_char(u8 c) { return c >= 32 && !strchr_c("\"*/:<>?\\|", c) && c != 127; }
int fat_name_ok(const char *n) {
    int l = strlen(n);
    if (!l || l >= FAT_NAME - 1) return 0;
    for (int i = 0; i < l; i++) if (!valid_char((u8)n[i])) return 0;
    if (n[l - 1] == ' ' || n[l - 1] == '.') return 0;
    return 1;
}
static int sn_char(u8 c) {                                  /* caractère admis dans un nom court */
    if (c >= 'a' && c <= 'z') return c - 32;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    if (strchr_c("$%'-_@~`!(){}^#&", c)) return c;
    return 0;
}
struct sn_check { const u8 *sn; int clash; };
static int sn_cb(const char *name, const u8 *e, u32 s, u32 nl, void *ctx) {
    (void)name; (void)s; (void)nl;
    struct sn_check *k = ctx;
    if (!memcmp(e, k->sn, 11)) { k->clash = 1; return 1; }
    return 0;
}
/* fabrique le nom court (8.3) ; renvoie 1 si un nom long est nécessaire */
static int make_short(struct dirbuf *b, const char *name, u8 *sn) {
    memset(sn, ' ', 11);
    const char *dot = NULL;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    if (dot == name) dot = NULL;
    int lossy = 0, cased = 0, bl = 0, el = 0;      /* cased : seules les minuscules diffèrent */
    for (const char *p = name; *p && p != dot; p++) {
        if (*p == ' ' || *p == '.') { lossy = 1; continue; }
        int c = sn_char((u8)*p);
        if (!c) { c = '_'; lossy = 1; }
        else if ((u8)*p != c) cased = 1;
        if (bl < 8) sn[bl++] = c; else lossy = 1;
    }
    if (dot)
        for (const char *p = dot + 1; *p; p++) {
            int c = sn_char((u8)*p);
            if (!c) { c = '_'; lossy = 1; }
            else if ((u8)*p != c) cased = 1;
            if (el < 3) sn[8 + el++] = c; else lossy = 1;
        }
    if (!bl) { sn[0] = '_'; bl = 1; lossy = 1; }
    if (sn[0] == 0xE5) sn[0] = 0x05;
    struct sn_check k = { sn, 0 };
    dir_walk(b, sn_cb, &k);
    if (!lossy && !k.clash) return cased;            /* « essai » -> ESSAI + nom long pour la casse */
    for (int n = 1; n < 1000000; n++) {                    /* NOM~1, NOM~2... */
        char tail[8]; int tl = sprintf(tail, "~%d", n);
        int keep = MIN(bl, 8 - tl);
        for (int i = 0; i < tl; i++) sn[keep + i] = tail[i];
        for (int i = keep + tl; i < 8; i++) sn[i] = ' ';
        k.clash = 0;
        dir_walk(b, sn_cb, &k);
        if (!k.clash) break;
    }
    return 1;
}
static void fat_stamp(u8 *e) {
    struct datetime t; rtc_read(&t);
    u32 d = ((t.year - 1980) << 9) | (t.month << 5) | t.day, tm = (t.hour << 11) | (t.min << 5) | (t.sec / 2);
    wr16(e + 14, tm); wr16(e + 16, d); wr16(e + 18, d); wr16(e + 22, tm); wr16(e + 24, d);
}
static int extend_dir(struct fatvol *v, struct dirbuf *b) {   /* ajoute un cluster vide au dossier */
    if (!b->clus) return 0;                                 /* racine FAT12/16 : taille fixe */
    u32 c = alloc_clus(v, b->last);
    if (!c) return 0;
    static u8 z[512];
    memset(z, 0, 512);
    for (u32 k = 0; k < v->spc; k++) if (!bdisk_write(v->disk, clus_lba(v, c) + k, 1, z)) return 0;
    return 1;
}
/* écrit les entrées (noms longs + nom court) ; tmpl : 32 octets (attributs, cluster, taille, dates) */
static int add_entry(struct fatvol *v, u32 dirclus, const char *name, const u8 *tmpl) {
    for (int attempt = 0; attempt < 2; attempt++) {
        struct dirbuf b;
        if (!dir_load(v, dirclus, &b)) return E_DISK;
        u8 sn[11];
        int lfn = make_short(&b, name, sn);
        int len = strlen(name), nl = lfn ? (len + 12) / 13 : 0, need = nl + 1;
        u32 nslots = b.nsec * 16, run = 0, start = 0, found = 0;
        for (u32 i = 0; i < nslots; i++) {
            u8 c = b.d[i * 32];
            if (c == 0 || c == 0xE5) { if (!run) start = i; if (++run == (u32)need) { found = 1; break; } }
            else run = 0;
        }
        if (!found) {
            dir_free(&b);
            if (attempt || !extend_dir(v, &b)) return b.clus || v->type == 32 ? E_SPACE : E_FULL;
            if (!fat_flush_cache(v)) return E_DISK;
            continue;
        }
        u8 sum = lfn_sum(sn);
        for (int k = 0; k < nl; k++) {                      /* entrées de nom long, de la fin vers le début */
            u8 *e = b.d + (start + k) * 32;
            int ord = nl - k;
            memset(e, 0, 32);
            e[0] = ord | (k == 0 ? 0x40 : 0); e[11] = 0x0F; e[13] = sum;
            static const u8 pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            for (int j = 0; j < 13; j++) {
                int at = (ord - 1) * 13 + j;
                u32 ch = at < len ? (u8)name[at] : at == len ? 0 : 0xFFFF;
                if (ch == 0x80) ch = 0x20AC;
                wr16(e + pos[j], ch);
            }
        }
        u8 *e = b.d + (start + nl) * 32;
        memcpy(e, tmpl, 32);
        memcpy(e, sn, 11);
        e[12] = 0;
        int r = dir_write_slots(v, &b, start, need) ? 0 : E_DISK;
        dir_free(&b);
        return r;
    }
    return E_FULL;
}
static int del_slots(struct fatvol *v, u32 dirclus, u32 slot, u32 nlfn) {
    struct dirbuf b;
    if (!dir_load(v, dirclus, &b)) return E_DISK;
    for (u32 i = slot - nlfn; i <= slot; i++) b.d[i * 32] = 0xE5;
    int r = dir_write_slots(v, &b, slot - nlfn, nlfn + 1) ? 0 : E_DISK;
    dir_free(&b);
    return r;
}
static int lookup(struct fatvol *v, u32 dirclus, const char *name, struct found *f) {
    struct dirbuf b;
    memset(f, 0, sizeof *f);
    f->want = name;
    if (!dir_load(v, dirclus, &b)) return E_DISK;
    dir_walk(&b, find_cb, f);
    dir_free(&b);
    return f->ok ? 0 : E_NF;
}

/* ---------- opérations publiques (0 = réussi, sinon code E_*) ---------- */
static int done(struct fatvol *v, int r) { if (!fat_sync(v) && !r) r = E_DISK; return r; }

int fat_write_file(struct fatvol *v, u32 dirclus, const char *name, const u8 *data, u32 size) {
    if (!v->writable) return E_RO;
    if (!fat_name_ok(name)) return E_NAME;
    struct found f;
    int r = lookup(v, dirclus, name, &f);
    if (r == E_DISK) return r;
    if (f.ok && (f.ent[11] & 0x10)) return E_ISDIR;
    u32 csize = v->spc * 512, ncl = (size + csize - 1) / csize;
    if (v->free != 0xFFFFFFFF && ncl > v->free + (f.ok ? (fat_size_clusters(v, ent_clus(v, f.ent))) : 0)) return E_SPACE;
    if (f.ok) {                                              /* remplace l'ancien contenu */
        free_chain(v, ent_clus(v, f.ent));
        r = del_slots(v, dirclus, f.slot, f.nlfn);
        if (r) return done(v, r);
    }
    u32 first = 0, prev = 0;
    static u8 *pad;
    if (!pad) pad = kalloc(128 * 512);
    for (u32 i = 0; i < ncl; i++) {
        u32 c = alloc_clus(v, prev);
        if (!c) { if (first) free_chain(v, first); return done(v, E_SPACE); }
        if (!first) first = c;
        prev = c;
        u32 off = i * csize, n = MIN(csize, size - off);
        int ok;
        if (n == csize) ok = bdisk_write(v->disk, clus_lba(v, c), v->spc, data + off);
        else { memset(pad, 0, csize); memcpy(pad, data + off, n); ok = bdisk_write(v->disk, clus_lba(v, c), v->spc, pad); }
        if (!ok) { free_chain(v, first); return done(v, E_DISK); }
    }
    u8 t[32]; memset(t, 0, 32);
    if (f.ok) memcpy(t, f.ent, 32);
    t[11] = f.ok ? (f.ent[11] & ~0x10) | 0x20 : 0x20;        /* archive */
    fat_stamp(t);
    wr16(t + 26, first & 0xFFFF); wr16(t + 20, v->type == 32 ? first >> 16 : 0); wr32(t + 28, size);
    r = add_entry(v, dirclus, name, t);
    if (r) free_chain(v, first);
    return done(v, r);
}

u32 fat_size_clusters(struct fatvol *v, u32 c) {
    u32 n = 0;
    for (u32 g = 0; valid_clus(v, c) && g < v->nclus; g++) { n++; u32 nx = fat_get(v, c); if (is_eoc(v, nx) || nx < 2) break; c = nx; }
    return n;
}

int fat_mkdir(struct fatvol *v, u32 dirclus, const char *name) {
    if (!v->writable) return E_RO;
    if (!fat_name_ok(name)) return E_NAME;
    struct found f;
    if (lookup(v, dirclus, name, &f) == 0) return E_EXIST;
    u32 c = alloc_clus(v, 0);
    if (!c) return done(v, E_SPACE);
    static u8 s[512];
    for (u32 k = 0; k < v->spc; k++) {
        memset(s, 0, 512);
        if (k == 0) {
            u8 *d = s, *dd = s + 32;
            memset(d, ' ', 11); d[0] = '.'; d[11] = 0x10; fat_stamp(d);
            wr16(d + 26, c & 0xFFFF); wr16(d + 20, v->type == 32 ? c >> 16 : 0);
            memset(dd, ' ', 11); dd[0] = '.'; dd[1] = '.'; dd[11] = 0x10; fat_stamp(dd);
            u32 pc = (v->type == 32 && dirclus == v->rootclus) ? 0 : dirclus;
            wr16(dd + 26, pc & 0xFFFF); wr16(dd + 20, v->type == 32 ? pc >> 16 : 0);
        }
        if (!bdisk_write(v->disk, clus_lba(v, c) + k, 1, s)) { free_chain(v, c); return done(v, E_DISK); }
    }
    u8 t[32]; memset(t, 0, 32);
    t[11] = 0x10; fat_stamp(t);
    wr16(t + 26, c & 0xFFFF); wr16(t + 20, v->type == 32 ? c >> 16 : 0);
    int r = add_entry(v, dirclus, name, t);
    if (r) free_chain(v, c);
    return done(v, r);
}

static int remove_tree(struct fatvol *v, u32 clus, int depth);
#define RM_DIRS 512
#define RM_FILES 4096
struct rm_ctx { struct fatvol *v; int err; u32 dirs[RM_DIRS]; int nd; u32 files[RM_FILES]; int nf; };
static int rm_cb(const char *name, const u8 *e, u32 s, u32 nl, void *ctx) {
    (void)name; (void)s; (void)nl;
    struct rm_ctx *r = ctx;
    u32 c = ent_clus(r->v, e);
    if (e[11] & 0x10) { if (r->nd < RM_DIRS) r->dirs[r->nd++] = c; else r->err = E_FULL; }
    else if (c) { if (r->nf < RM_FILES) r->files[r->nf++] = c; else r->err = E_FULL; }
    return 0;
}
static int remove_tree(struct fatvol *v, u32 clus, int depth) {    /* libère le contenu d'un dossier */
    if (depth > 32) return E_LOOP;
    struct dirbuf b;
    if (!dir_load(v, clus, &b)) return E_DISK;
    struct rm_ctx *r = kalloc_try(sizeof *r);
    if (!r) { dir_free(&b); return E_DISK; }
    r->v = v;
    dir_walk(&b, rm_cb, r);
    dir_free(&b);
    if (r->err) { kfree(r); return E_FULL; }        /* trop d'éléments : rien n'est touché */
    for (int i = 0; i < r->nd; i++) {
        int e = remove_tree(v, r->dirs[i], depth + 1);
        if (e) { kfree(r); return e; }
        free_chain(v, r->dirs[i]);
    }
    for (int i = 0; i < r->nf; i++) free_chain(v, r->files[i]);
    kfree(r);
    return 0;
}

int fat_remove(struct fatvol *v, u32 dirclus, const char *name) {
    if (!v->writable) return E_RO;
    struct found f;
    int r = lookup(v, dirclus, name, &f);
    if (r) return r;
    u32 c = ent_clus(v, f.ent);
    if (f.ent[11] & 0x10) { r = remove_tree(v, c, 0); if (r) return done(v, r); }
    free_chain(v, c);
    return done(v, del_slots(v, dirclus, f.slot, f.nlfn));
}

int fat_rename(struct fatvol *v, u32 dirclus, const char *old, const char *nw) {
    if (!v->writable) return E_RO;
    if (!fat_name_ok(nw)) return E_NAME;
    struct found f, g;
    int r = lookup(v, dirclus, old, &f);
    if (r) return r;
    if (lookup(v, dirclus, nw, &g) == 0 && stricmp(old, nw)) return E_EXIST;
    r = del_slots(v, dirclus, f.slot, f.nlfn);
    if (r) return done(v, r);
    r = add_entry(v, dirclus, nw, f.ent);
    if (r) add_entry(v, dirclus, old, f.ent);                 /* remet l'ancien nom */
    return done(v, r);
}

int fat_move(struct fatvol *v, u32 src, const char *name, u32 dst) {
    if (!v->writable) return E_RO;
    struct found f, g;
    int r = lookup(v, src, name, &f);
    if (r) return r;
    if (lookup(v, dst, name, &g) == 0) return E_EXIST;
    r = add_entry(v, dst, name, f.ent);
    if (r) return done(v, r);
    r = del_slots(v, src, f.slot, f.nlfn);
    if (!r && (f.ent[11] & 0x10)) {                          /* met à jour « .. » */
        struct dirbuf b;
        u32 c = ent_clus(v, f.ent);
        if (dir_load(v, c, &b)) {
            u8 *dd = b.d + 32;
            if (dd[0] == '.' && dd[1] == '.') {
                u32 pc = (v->type == 32 && dst == v->rootclus) ? 0 : dst;
                wr16(dd + 26, pc & 0xFFFF); wr16(dd + 20, v->type == 32 ? pc >> 16 : 0);
                if (!dir_write_slots(v, &b, 1, 1)) r = E_DISK;
            }
            dir_free(&b);
        }
    }
    return done(v, r);
}

u32 fat_root(struct fatvol *v) { return v->type == 32 ? v->rootclus : 0; }
u32 fat_total_kb(struct fatvol *v) { return v->nclus * v->spc / 2; }
u32 fat_free_kb(struct fatvol *v) { return v->free == 0xFFFFFFFF ? 0 : v->free * v->spc / 2; }

/* étiquette rangée dans le dossier racine (prioritaire sur celle du secteur de démarrage) */
static int lab_cb(const char *name, const u8 *e, u32 s, u32 nl, void *ctx) { (void)name; (void)e; (void)s; (void)nl; (void)ctx; return 0; }
void fat_root_label(struct fatvol *v) {
    struct dirbuf b;
    (void)lab_cb;
    if (!dir_load(v, fat_root(v), &b)) return;
    for (u32 i = 0; i < b.nsec * 16; i++) {
        u8 *e = b.d + i * 32;
        if (e[0] == 0) break;
        if (e[0] != 0xE5 && e[11] != 0x0F && (e[11] & 0x08)) {
            memcpy(v->label, e, 11); v->label[11] = 0;
            for (int k = 10; k >= 0 && v->label[k] == ' '; k--) v->label[k] = 0;
            break;
        }
    }
    dir_free(&b);
}
