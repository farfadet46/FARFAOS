/* format.c - formatage d'une clé USB (ou d'un disque amovible) en FAT32, ou FAT16 si elle est petite.
 * Table de partitions MBR, une partition alignée sur 1 Mo, comme Windows. Tout le contenu est perdu. */
#include "ui.h"

int bdisk_write_raw(int dn, u32 lba, u32 count, const void *buf);
void vfs_forget_disk(int d);
void disk_describe(int d, char *o);

#define CHUNK 64
static void w16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void w32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static u32 rnd(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo * 2654435761u ^ hi; }

/* disque qu'on a le droit de formater : pas le disque système, et seulement un disque amovible / USB */
int disk_formattable(int d) {
    if (d <= 0 || d >= nbdisks) return 0;
    struct bdisk *b = &bdisks[d];
    if (b->gone || b->installed || b->sectors < 4096) return 0;
    return b->kind == 1 || b->is_usb || b->removable;
}

static int zero_range(int d, u32 lba, u32 n, u8 *z, void (*prog)(int), u32 *done, u32 total) {
    while (n) {
        u32 k = MIN(n, (u32)CHUNK);
        if (!bdisk_write_raw(d, lba, k, z)) return 0;
        lba += k; n -= k; *done += k;
        if (prog) prog((int)(*done * 100 / total));
    }
    return 1;
}

int disk_format(int d, const char *label_in, void (*prog)(int pct), char *err, int errmax) {
    if (!disk_formattable(d)) { strlcpy(err, "Ce disque ne peut pas \xc3\xaatre format\xc3\xa9 ici.", errmax); return -1; }
    struct bdisk *b = &bdisks[d];
    u8 *z = kalloc_try(CHUNK * 512), *s = kalloc_try(512 * 8);
    if (!z || !s) { kfree(z); kfree(s); strlcpy(err, "M\xc3\xa9moire insuffisante.", errmax); return -1; }
    memset(z, 0, CHUNK * 512);
    /* étiquette : 11 caractères, majuscules, sans caractères interdits */
    char label[12];
    memset(label, ' ', 11); label[11] = 0;
    int ln = 0;
    for (const u8 *p = (const u8 *)label_in; *p && ln < 11; p++) {
        u8 c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= 0xE0 && c <= 0xFE && c != 0xF7) c -= 32;            /* é -> É (Latin-1) */
        if (c < 32 || c == '"' || c == '*' || c == '/' || c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|' || c == '.') c = '_';
        label[ln++] = c;
    }
    if (!ln) memcpy(label, "CLE USB    ", 11);
    /* géométrie */
    u32 total = b->sectors, start = 2048;
    if (total > 0xFFFFFFFFu - 4096) total = 0xFFFFFFFFu - 4096;    /* MBR : 2 To au plus */
    u32 size = total - start - 8;                                   /* un peu de marge en fin de disque */
    int fat32 = size >= 131072;                                     /* 64 Mo et plus : FAT32 */
    u32 spc, rsvd, fatsz, rootsec = 0, nclus;
    if (fat32) {
        spc = size <= 532480 ? 1 : size <= 16777216 ? 8 : size <= 33554432 ? 16 : size <= 67108864 ? 32 : 64;
        rsvd = 32;
        u32 tmp1 = size - rsvd, tmp2 = (256 * spc + 2) / 2;
        fatsz = (tmp1 + tmp2 - 1) / tmp2;
        nclus = (size - rsvd - 2 * fatsz) / spc;
    } else {
        rsvd = 4; rootsec = 32;                                         /* 512 entrées à la racine */
        for (spc = 1; spc < 64; spc *= 2) {
            u32 tmp1 = size - rsvd - rootsec, tmp2 = 256 * spc + 2;
            fatsz = (tmp1 + tmp2 - 1) / tmp2;
            nclus = (size - rsvd - rootsec - 2 * fatsz) / spc;
            if (nclus < 65525) break;
        }
        u32 tmp1 = size - rsvd - rootsec, tmp2 = 256 * spc + 2;
        fatsz = (tmp1 + tmp2 - 1) / tmp2;
        nclus = (size - rsvd - rootsec - 2 * fatsz) / spc;
        if (nclus < 4085) { kfree(z); kfree(s); strlcpy(err, "Disque trop petit.", errmax); return -1; }
    }
    u32 sys_end = rsvd + 2 * fatsz + (fat32 ? spc : rootsec);         /* secteurs à écrire dans la partition */
    u32 work = 64 + 2 + 34 + sys_end, done = 0;
    vfs_forget_disk(d);                                             /* plus aucun volume de ce disque n'est utilisé */
    int ok = 0;
    /* 1. début du disque (ancien MBR, ancienne table GPT) et fin du disque (GPT de secours) */
    if (!zero_range(d, 0, 64, z, prog, &done, work)) goto io;
    if (!zero_range(d, 1016, 2, z, prog, &done, work)) goto io;     /* superbloc d'un ancien FarfaFS */
    if (!zero_range(d, b->sectors - 34, 34, z, prog, &done, work)) goto io;
    /* 2. zone système de la partition : à zéro */
    if (!zero_range(d, start, sys_end, z, prog, &done, work)) goto io;
    /* 3. secteur de démarrage */
    memset(s, 0, 512 * 8);
    u8 *bs = s;
    bs[0] = 0xEB; bs[1] = fat32 ? 0x58 : 0x3C; bs[2] = 0x90; memcpy(bs + 3, "MSWIN4.1", 8);
    w16(bs + 11, 512); bs[13] = spc; w16(bs + 14, rsvd); bs[16] = 2;
    w16(bs + 17, fat32 ? 0 : 512); bs[21] = 0xF8; w16(bs + 24, 63); w16(bs + 26, 255);
    w32(bs + 28, start);
    if (!fat32 && size < 65536) w16(bs + 19, size); else w32(bs + 32, size);
    u32 serial = rnd();
    if (fat32) {
        w32(bs + 36, fatsz); w32(bs + 44, 2); w16(bs + 48, 1); w16(bs + 50, 6);
        bs[64] = 0x80; bs[66] = 0x29; w32(bs + 67, serial); memcpy(bs + 71, label, 11); memcpy(bs + 82, "FAT32   ", 8);
    } else {
        w16(bs + 22, fatsz);
        bs[36] = 0x80; bs[38] = 0x29; w32(bs + 39, serial); memcpy(bs + 43, label, 11); memcpy(bs + 54, "FAT16   ", 8);
    }
    bs[510] = 0x55; bs[511] = 0xAA;
    if (fat32) {
        u8 *fi = s + 512;                                           /* FSInfo */
        w32(fi, 0x41615252); w32(fi + 484, 0x61417272); w32(fi + 488, nclus - 1); w32(fi + 492, 3); w32(fi + 508, 0xAA550000);
        memcpy(s + 6 * 512, s, 1024);                               /* copies de secours */
        if (!bdisk_write_raw(d, start, 8, s)) goto io;
    } else if (!bdisk_write_raw(d, start, 1, s)) goto io;
    /* 4. début des deux FAT */
    memset(s, 0, 512);
    if (fat32) { w32(s, 0x0FFFFFF8); w32(s + 4, 0x0FFFFFFF); w32(s + 8, 0x0FFFFFFF); }
    else { w16(s, 0xFFF8); w16(s + 2, 0xFFFF); }
    if (!bdisk_write_raw(d, start + rsvd, 1, s) || !bdisk_write_raw(d, start + rsvd + fatsz, 1, s)) goto io;
    /* 5. racine : étiquette du volume */
    memset(s, 0, 512);
    memcpy(s, label, 11); s[11] = 0x08;
    if (!bdisk_write_raw(d, start + rsvd + 2 * fatsz, 1, s)) goto io;
    /* 6. table de partitions */
    memset(s, 0, 512);
    w32(s + 440, rnd());
    u8 *pe = s + 446;
    pe[0] = 0x00; pe[1] = 0xFE; pe[2] = 0xFF; pe[3] = 0xFF; pe[4] = fat32 ? 0x0C : 0x0E; pe[5] = 0xFE; pe[6] = 0xFF; pe[7] = 0xFF;
    w32(pe + 8, start); w32(pe + 12, size);
    s[510] = 0x55; s[511] = 0xAA;
    if (!bdisk_write_raw(d, 0, 1, s)) goto io;
    ok = 1;
io:
    kfree(z); kfree(s);
    b->ejected = 0;
    vfs_mount_all();
    files_refresh_all();
    if (!ok) { strlcpy(err, "\xc3\x89""criture impossible : la cl\xc3\xa9 est peut-\xc3\xaatre prot\xc3\xa9g\xc3\xa9""e ou d\xc3\xa9""branch\xc3\xa9""e.", errmax); return -1; }
    return 0;
}

/* Partition DONNEES d'une clé FarfaOS (fs.c, premier démarrage) : formate en FAT32 la zone
 * [start, start + size) du disque d, sans toucher au reste ; 0 si tout va bien. */
int fat32_format_part(int d, u32 start, u32 size, const char *label) {
    if (size < 131072) return -1;
    u8 *z = kalloc_try(CHUNK * 512), *s = kalloc_try(512 * 8);
    if (!z || !s) { kfree(z); kfree(s); return -1; }
    memset(z, 0, CHUNK * 512);
    u32 spc = size <= 532480 ? 1 : size <= 16777216 ? 8 : size <= 33554432 ? 16 : size <= 67108864 ? 32 : 64, rsvd = 32;
    u32 tmp2 = (256 * spc + 2) / 2, fatsz = (size - rsvd + tmp2 - 1) / tmp2, nclus = (size - rsvd - 2 * fatsz) / spc;
    u32 done = 0, sys_end = rsvd + 2 * fatsz + spc;
    int ok = zero_range(d, start, sys_end, z, NULL, &done, sys_end);
    memset(s, 0, 512 * 8);
    s[0] = 0xEB; s[1] = 0x58; s[2] = 0x90; memcpy(s + 3, "MSWIN4.1", 8);
    w16(s + 11, 512); s[13] = spc; w16(s + 14, rsvd); s[16] = 2; s[21] = 0xF8; w16(s + 24, 63); w16(s + 26, 255);
    w32(s + 28, start); w32(s + 32, size); w32(s + 36, fatsz); w32(s + 44, 2); w16(s + 48, 1); w16(s + 50, 6);
    s[64] = 0x80; s[66] = 0x29; w32(s + 67, rnd()); memcpy(s + 71, label, 11); memcpy(s + 82, "FAT32   ", 8);
    s[510] = 0x55; s[511] = 0xAA;
    u8 *fi = s + 512;
    w32(fi, 0x41615252); w32(fi + 484, 0x61417272); w32(fi + 488, nclus - 1); w32(fi + 492, 3); w32(fi + 508, 0xAA550000);
    memcpy(s + 6 * 512, s, 1024);
    ok = ok && bdisk_write_raw(d, start, 8, s);
    memset(s, 0, 512);
    w32(s, 0x0FFFFFF8); w32(s + 4, 0x0FFFFFFF); w32(s + 8, 0x0FFFFFFF);
    ok = ok && bdisk_write_raw(d, start + rsvd, 1, s) && bdisk_write_raw(d, start + rsvd + fatsz, 1, s);
    memset(s, 0, 512); memcpy(s, label, 11); s[11] = 0x08;
    ok = ok && bdisk_write_raw(d, start + rsvd + 2 * fatsz, 1, s);
    kfree(z); kfree(s);
    return ok ? 0 : -1;
}

/* ---------- boîtes de dialogue (Paramètres, Explorateur) ---------- */
static int fmt_disk;
static struct window *fmt_win;
static char fmt_label[16];
static void fmt_progress(int pct) {
    static int last = -1;
    if (pct / 5 == last / 5 && pct != 100) return;
    last = pct;
    char m[64]; sprintf(m, "Formatage en cours... %d %%", pct);
    show_toast(m); wm_flush();
}
static void fmt_confirm(int r, void *ctx) {
    (void)ctx;
    if (r != R_YES) return;
    char err[120];
    show_toast("Formatage en cours..."); wm_flush();
    if (disk_format(fmt_disk, fmt_label, fmt_progress, err, sizeof err) < 0) { if (fmt_win) msgbox(fmt_win, "Formater", err, MB_OK, NULL, NULL); return; }
    char m[80]; sprintf(m, "Cl\xc3\xa9 format\xc3\xa9""e : \xc2\xab %s \xc2\xbb", fmt_label[0] ? fmt_label : "CLE USB");
    show_toast(m);
    invalidate_all();
}
static void fmt_named(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !fmt_win) return;
    strlcpy(fmt_label, text, sizeof fmt_label);
    char desc[120], q[300];
    disk_describe(fmt_disk, desc);
    char *nl = desc; while (*nl && *nl != '\n') nl++;
    if (*nl) *nl++ = 0;
    sprintf(q, "Tout le contenu de ce disque sera d\xc3\xa9""finitivement effac\xc3\xa9 :\n%s\n%s\n\nIl sera format\xc3\xa9 en FAT32, ou FAT16 si elle est petite (lisible par Windows, macOS, Linux et les t\xc3\xa9l\xc3\xa9viseurs). Continuer ?", desc, nl);
    msgbox(fmt_win, "Formater la cl\xc3\xa9", q, MB_YESNO, fmt_confirm, NULL);
}
void format_dialog(struct window *parent, int d) {
    if (!disk_formattable(d)) { msgbox(parent, "Formater", "Seules les cl\xc3\xa9s USB et les disques amovibles peuvent \xc3\xaatre format\xc3\xa9s.", MB_OK, NULL, NULL); return; }
    fmt_disk = d; fmt_win = parent;
    char cur[64]; vfs_disk_labels(d, cur, sizeof cur);
    for (char *p = cur; *p; p++) if (*p == ',') { *p = 0; break; }
    inputbox(parent, "Formater la cl\xc3\xa9", "Nom de la cl\xc3\xa9 (11 caract\xc3\xa8res au plus) :", cur[0] ? cur : "CLE USB", fmt_named, NULL);
}
