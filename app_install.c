/* app_install.c - Installer FarfaOS sur un disque dur.
 *
 * Copie le système et FarfaFS (répertoire, table d'allocation et blocs utilisés, donc les
 * fichiers de l'utilisateur) au début du disque choisi ; FarfaFS y est agrandi (14 Go au plus).
 * Table de partitions :
 *   1 : FarfaOS (type DAh, active), du secteur 1 à la fin de FarfaFS ;
 *   2 : « DONNEES » en FAT32 sur le reste du disque (facultatif, 128 Go au plus).
 * Tout le contenu précédent du disque est perdu (l'utilisateur doit taper EFFACER). */
#include "ui.h"

#define SYS_SECT   1024                 /* secteur de démarrage, système, réglages, superbloc */
#define FFS_SB     1016                 /* disposition de FarfaFS 4 (voir fs.c) */
#define FFS_ST     1017
#define FFS_DIRL   1024
#define FFS_DIRS   (FS_NENT * 64 / 512)
#define FFS_FATL   1536
#define FFS_DATA   100352
#define FFS_BS     8
#define FFS_MAXBLK (28672u * 128)
#define EXT_LBA    30208                /* module complémentaire (ext.c) */
#define EXT_SECT   4096
#define EXT_ESP    34816                /* partition système EFI */
#define ESP_SECTS  65536
#define DISK_MIN   524288u              /* 256 Mo */
#define CHUNK      64
#define DATA_MIN   (2u * 1024 * 1024)   /* 1 Go */
#define DATA_MAX   (256u * 1024 * 1024) /* 128 Go */

int bdisk_write_raw(int dn, u32 lba, u32 count, const void *buf);
void vfs_forget_disk(int d);
void vfs_disk_labels(int d, char *out, int max);
extern u8 boot_sig[1024];

static struct {
    struct window *win;
    int disks[MAX_BDISKS], nd, sel, data, hover, press;
    char desc[MAX_BDISKS][120];
    /* installation en cours */
    int state;                          /* 0 choix, 1 en cours, 2 terminé, 3 erreur */
    int target, phase;
    u32 pos, done, total;
    u32 nblk, src_nblk, src_hw, hw, fsend; /* FarfaFS : blocs sur le disque cible, source */
    const u32 *sfat;
    u8 *buf, *chk;
    u32 dstart, dsize, spc, fatsz, nclus;
    char err[120];
} I;

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static u32 tsc32(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return lo ^ hi; }

/* ---------- description des disques ---------- */
static const char *ptype(u8 t) {
    switch (t) {
    case 0x07: return "NTFS";
    case 0x01: case 0x04: case 0x06: case 0x0E: return "FAT16";
    case 0x0B: case 0x0C: return "FAT32";
    case 0x27: return "r\xc3\xa9""cup\xc3\xa9ration";
    case 0x83: return "Linux";
    case 0x82: return "Linux (swap)";
    case 0x05: case 0x0F: return "\xc3\xa9tendue";
    case 0xDA: return "FarfaOS";
    }
    return "autre";
}
void disk_describe(int d, char *o) {
    static u8 s[512];
    struct bdisk *b = &bdisks[d];
    u32 go10 = ((b->sectors / 2048) * 10 + 512) / 1024;
    const char *bus = b->kind == 1 ? "USB" : b->iface[0] ? b->iface : "disque interne";
    sprintf(o, "Disque %d \xe2\x80\x94 %u,%u Go (%s)\n", d, go10 / 10, go10 % 10, bus);
    if (!bdisk_read(d, 0, 1, s)) { strlcat(o, "Illisible", 120); return; }
    int zero = 1;
    for (int i = 0; i < 512; i++) if (s[i]) { zero = 0; break; }
    if (zero) { strlcat(o, "Vide", 120); return; }
    if (!memcmp(s, boot_sig, 446)) { strlcat(o, "Contient FarfaOS", 120); return; }
    if (s[510] != 0x55 || s[511] != 0xAA) { strlcat(o, "Contenu inconnu", 120); return; }
    if ((s[0] == 0xEB || s[0] == 0xE9) && (!memcmp(s + 0x36, "FAT", 3) || !memcmp(s + 0x52, "FAT", 3))) {
        strlcat(o, "FAT sans partition", 120);
    } else {
        char l[80] = ""; int n = 0;
        for (int i = 0; i < 4; i++) {
            u8 t = s[446 + i * 16 + 4];
            if (!t) continue;
            if (n++) strlcat(l, ", ", sizeof l);
            if (t == 0xEE) { strlcat(l, "GPT (UEFI, souvent Windows 10/11)", sizeof l); continue; }
            strlcat(l, ptype(t), sizeof l);
        }
        strlcat(o, n ? "Partitions : " : "Aucune partition", 120);
        strlcat(o, l, 120);
    }
    char lab[60];
    vfs_disk_labels(d, lab, sizeof lab);
    if (lab[0]) { strlcat(o, " \xe2\x80\x94 ", 120); strlcat(o, lab, 120); }
}
static void scan(void) {
    I.nd = 0;
    for (int d = 1; d < nbdisks; d++) {
        struct bdisk *b = &bdisks[d];
        if (b->gone || b->sectors < DISK_MIN) continue;
        I.disks[I.nd] = d;
        disk_describe(d, I.desc[I.nd]);
        I.nd++;
    }
    if (I.sel >= I.nd) I.sel = -1;
}

/* ---------- installation (par étapes, depuis la boucle du bureau) ---------- */
static void fail(const char *m) {
    I.state = 3; strlcpy(I.err, m, sizeof I.err);
    kfree(I.buf); kfree(I.chk); I.buf = I.chk = NULL;
    if (I.win) win_invalidate(I.win);
}

static u32 align2048(u32 x) { return (x + 2047) & ~2047u; }
static int plan(void) {
    u32 total = bdisks[I.target].sectors;
    if (total == 0xFFFFFFFF || total > 0xF0000000u) total = 0xF0000000u;   /* au-delà de 2 To : ignoré */
    fs_layout(&I.src_nblk, &I.src_hw, &I.sfat);
    u32 used_end = 1, used = 0;                    /* blocs utilisés : le dernier, et leur nombre */
    for (u32 b = 1; b < I.src_nblk; b++) if (I.sfat[b]) { used_end = b + 1; used++; }
    I.dsize = 0;
    u32 room = (total - 64 - FFS_DATA) / FFS_BS;  /* blocs possibles sans partition DONNEES */
    if (I.data && total >= DISK_MIN * 4) {
        u32 nb = (total / 4 - FFS_DATA) / FFS_BS;  /* FarfaFS : le quart du disque */
        if (nb > FFS_MAXBLK) nb = FFS_MAXBLK;
        if (nb < used_end + 256) nb = used_end + 256;
        u32 st = align2048(FFS_DATA + nb * FFS_BS);
        if (st + 64 + DATA_MIN <= total) {
            u32 sz = total - st - 64;
            if (sz > DATA_MAX) sz = DATA_MAX;
            I.nblk = nb; I.dstart = st; I.dsize = sz;
            I.spc = sz <= 16777216 ? 8 : sz <= 33554432 ? 16 : sz <= 67108864 ? 32 : 64;   /* 4 à 32 Ko */
            u32 tmp1 = sz - 32, tmp2 = (256 * I.spc + 2) / 2;
            I.fatsz = (tmp1 + tmp2 - 1) / tmp2;
            I.nclus = (sz - 32 - 2 * I.fatsz) / I.spc;
        }
    }
    if (!I.dsize) I.nblk = room > FFS_MAXBLK ? FFS_MAXBLK : room;
    if (I.nblk < used_end) return 0;
    I.fsend = FFS_DATA + I.nblk * FFS_BS;
    u32 secs = (I.nblk * 4 + 511) / 512;
    I.hw = I.src_hw < secs ? I.src_hw : secs;
    I.total = SYS_SECT + EXT_SECT + ESP_SECTS + FFS_DIRS + I.hw + used * FFS_BS + 64 + (I.dsize ? 32 + 2 * I.fatsz + I.spc : 0);
    return 1;
}

static void begin(void) {
    I.buf = kalloc_try(CHUNK * 512); I.chk = kalloc_try(CHUNK * 512);
    if (!I.buf || !I.chk) { fail("M\xc3\xa9moire insuffisante."); return; }
    vfs_forget_disk(I.target);                     /* volumes de ce disque : démontés */
    if (!plan()) { fail("Ce disque est trop petit pour vos fichiers."); return; }
    I.state = 1; I.phase = 0; I.pos = 0; I.done = 0;
}

static void mbr_patch(u8 *s) {
    memset(s + 446, 0, 64);
    u8 *p = s + 446;
    static const u8 chs[8] = { 0, 0xFE, 0xFF, 0xFF, 0, 0xFE, 0xFF, 0xFF };
    memcpy(p, chs, 8); p[4] = 0xEF;                  /* 1 : partition système EFI */
    wr32(p + 8, EXT_ESP); wr32(p + 12, ESP_SECTS);
    p += 16; memcpy(p, chs, 8); p[0] = 0x80; p[4] = 0xDA;   /* 2 : système FarfaOS (démarrage BIOS) */
    wr32(p + 8, 1); wr32(p + 12, EXT_ESP - 1);
    p += 16; memcpy(p, chs, 8); p[4] = 0xDA;         /* 3 : données de FarfaFS */
    wr32(p + 8, FFS_DATA); wr32(p + 12, I.fsend - FFS_DATA);
    if (I.dsize) {
        p += 16; memcpy(p, chs, 8); p[4] = 0x0C;     /* 4 : DONNEES (FAT32) */
        wr32(p + 8, I.dstart); wr32(p + 12, I.dsize);
    }
    wr32(s + 440, tsc32());                        /* signature du disque */
    s[510] = 0x55; s[511] = 0xAA;
}

static int put(u32 lba, u32 n, const u8 *b) {    /* écrit puis relit pour vérifier */
    if (!bdisk_write_raw(I.target, lba, n, b)) return 0;
    if (!bdisk_read(I.target, lba, n, I.chk)) return 0;
    return !memcmp(b, I.chk, n * 512);
}

static void fat32_boot(u8 *s) {
    memset(s, 0, 512);
    s[0] = 0xEB; s[1] = 0x58; s[2] = 0x90; memcpy(s + 3, "FARFAOS ", 8);
    wr16(s + 11, 512); s[13] = I.spc; wr16(s + 14, 32); s[16] = 2;
    s[21] = 0xF8; wr16(s + 24, 63); wr16(s + 26, 255);
    wr32(s + 28, I.dstart); wr32(s + 32, I.dsize); wr32(s + 36, I.fatsz);
    wr32(s + 44, 2); wr16(s + 48, 1); wr16(s + 50, 6);
    s[64] = 0x80; s[66] = 0x29; wr32(s + 67, tsc32());
    memcpy(s + 71, "DONNEES    ", 11); memcpy(s + 82, "FAT32   ", 8);
    s[510] = 0x55; s[511] = 0xAA;
}

static void step(void) {
    u32 t0 = now_ms;
    while (I.state == 1 && now_ms - t0 < 40) {
        if (I.phase == 0) {                        /* copie du système */
            u32 n = MIN(CHUNK, SYS_SECT - I.pos);
            if (!bdisk_read(0, I.pos, n, I.buf)) { fail("Lecture du disque de d\xc3\xa9marrage impossible."); return; }
            if (I.pos == 0) mbr_patch(I.buf);
            if (I.pos <= FFS_SB && FFS_ST < I.pos + n) {   /* superbloc (taille, marque d'installation) et état */
                u8 *sb = I.buf + (FFS_SB - I.pos) * 512;
                memcpy(sb + 4, "INST", 4); wr32(sb + 8, tsc32()); wr32(sb + 16, I.nblk);
                u8 *st = I.buf + (FFS_ST - I.pos) * 512;
                memset(st, 0, 512); memcpy(st, "FST4", 4); wr32(st + 4, I.hw);
            }
            if (!put(I.pos, n, I.buf)) { fail("\xc3\x89""criture sur le disque impossible (ou v\xc3\xa9rification en \xc3\xa9""chec)."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= SYS_SECT) { I.phase = 9; I.pos = 0; }
        } else if (I.phase == 9) {                 /* module complémentaire (images, son, vidéo) */
            u32 n = MIN(CHUNK, EXT_SECT - I.pos);
            if (!bdisk_read(0, EXT_LBA + I.pos, n, I.buf)) { fail("Lecture du module compl\xc3\xa9mentaire impossible."); return; }
            if (!put(EXT_LBA + I.pos, n, I.buf)) { fail("\xc3\x89""criture du module compl\xc3\xa9mentaire impossible."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= EXT_SECT) { I.phase = 8; I.pos = 0; }
        } else if (I.phase == 8) {                 /* partition système EFI (démarrage UEFI) */
            u32 n = MIN(CHUNK, ESP_SECTS - I.pos);
            if (!bdisk_read(0, EXT_ESP + I.pos, n, I.buf)) { fail("Lecture de la partition EFI impossible."); return; }
            if (I.pos == 0) wr32(I.buf + 0x27, tsc32());   /* numéro de volume propre à ce disque */
            if (!put(EXT_ESP + I.pos, n, I.buf)) { fail("\xc3\x89""criture de la partition EFI impossible."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= ESP_SECTS) { I.phase = 10; I.pos = 0; }
        } else if (I.phase == 10) {                /* répertoire de FarfaFS */
            u32 n = MIN(CHUNK, FFS_DIRS - I.pos);
            if (!put(FFS_DIRL + I.pos, n, (const u8 *)fs_dir + I.pos * 512)) { fail("\xc3\x89""criture du r\xc3\xa9pertoire impossible."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= FFS_DIRS) { I.phase = 11; I.pos = 0; }
        } else if (I.phase == 11) {                /* table d'allocation */
            u32 n = MIN(CHUNK, I.hw - I.pos);
            if (n && !put(FFS_FATL + I.pos, n, (const u8 *)I.sfat + I.pos * 512)) { fail("\xc3\x89""criture de la table d'allocation impossible."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= I.hw) { I.phase = 12; I.pos = 1; }
        } else if (I.phase == 12) {                /* blocs utilisés, par groupes consécutifs */
            while (I.pos < I.src_nblk && !I.sfat[I.pos]) I.pos++;
            if (I.pos >= I.src_nblk) { I.phase = 1; I.pos = 0; continue; }
            u32 b = I.pos, run = 1;
            while (run < CHUNK / FFS_BS && b + run < I.src_nblk && I.sfat[b + run]) run++;
            u32 lba = FFS_DATA + b * FFS_BS;
            if (!bdisk_read(0, lba, run * FFS_BS, I.buf)) { fail("Lecture de vos fichiers impossible."); return; }
            if (!put(lba, run * FFS_BS, I.buf)) { fail("\xc3\x89""criture de vos fichiers impossible."); return; }
            I.pos += run; I.done += run * FFS_BS;
        } else if (I.phase == 1) {                 /* fin du disque : ancienne table GPT de secours */
            memset(I.buf, 0, CHUNK * 512);
            u32 total = bdisks[I.target].sectors;
            if (total < 0xF0000000u && !bdisk_write_raw(I.target, total - 64, 64, I.buf)) { fail("\xc3\x89""criture en fin de disque impossible."); return; }
            I.done += 64;
            I.phase = I.dsize ? 2 : 4; I.pos = 0;
        } else if (I.phase == 2) {                 /* FAT32 : secteurs réservés */
            memset(I.buf, 0, CHUNK * 512);
            fat32_boot(I.buf);
            u8 *fi = I.buf + 512;
            wr32(fi, 0x41615252); wr32(fi + 484, 0x61417272);
            wr32(fi + 488, I.nclus - 1); wr32(fi + 492, 3); wr32(fi + 508, 0xAA550000);
            memcpy(I.buf + 6 * 512, I.buf, 1024);  /* copie de secours (secteurs 6 et 7) */
            if (!put(I.dstart, 32, I.buf)) { fail("Formatage impossible (secteurs r\xc3\xa9serv\xc3\xa9s)."); return; }
            I.done += 32; I.phase = 3; I.pos = 0;
        } else if (I.phase == 3) {                 /* deux FAT, puis le dossier racine */
            u32 fats = 2 * I.fatsz, end = fats + I.spc;
            u32 n = MIN(CHUNK, end - I.pos);
            memset(I.buf, 0, n * 512);
            if (I.pos == 0 || I.pos == I.fatsz) {  /* début de chaque FAT : clusters 0, 1 et 2 (racine) */
                wr32(I.buf, 0x0FFFFFF8); wr32(I.buf + 4, 0x0FFFFFFF); wr32(I.buf + 8, 0x0FFFFFFF);
            }
            if (I.pos < I.fatsz && I.pos + n > I.fatsz) n = I.fatsz - I.pos;   /* ne pas chevaucher les deux FAT */
            if (I.pos < fats && I.pos + n > fats) n = fats - I.pos;
            if (I.pos >= fats) {                   /* racine : étiquette du volume */
                memset(I.buf, 0, n * 512);
                if (I.pos == fats) { memcpy(I.buf, "DONNEES    ", 11); I.buf[11] = 0x08; }
            }
            if (!bdisk_write_raw(I.target, I.dstart + 32 + I.pos, n, I.buf)) { fail("Formatage impossible."); return; }
            I.pos += n; I.done += n;
            if (I.pos >= end) I.phase = 4;
        } else {                                   /* terminé */
            kfree(I.buf); kfree(I.chk); I.buf = I.chk = NULL;
            bdisks[I.target].ejected = 0;
            vfs_mount_all();
            files_refresh_all();
            I.state = 2;
        }
    }
    if (I.win) win_invalidate(I.win);
}
void install_step(void) { if (I.state == 1) step(); }
int install_busy(void) { return I.state == 1; }

/* ---------- fenêtre ---------- */
#define LIST_Y 112
#define ROW_H 64
static int btn_y(struct window *w) { return CH(w) - 56; }

static void text_lines(int x, int y, color c, const char *s) {
    char l[200];
    while (*s) {
        int n = 0;
        while (s[n] && s[n] != '\n' && n < 199) n++;
        memcpy(l, s, n); l[n] = 0;
        gfx_text(&font_ui, x, y, c, l);
        y += 22; s += n; if (*s == '\n') s++;
    }
}

static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w);
    gfx_round_ex(x, y, W, H, w->max ? 0 : 8, T.win, 12);
    gfx_text(&font_title, x + 24, y + 18, T.text, "Installer FarfaOS sur un disque");
    if (I.state == 0) {
        text_lines(x + 24, y + 54, T.text2,
            "FarfaOS et vos fichiers (Bureau, Documents, Images...) seront copi\xc3\xa9s sur le disque choisi.\n"
            "Tout ce que contient ce disque sera d\xc3\xa9""finitivement effac\xc3\xa9.");
        int ly = y + LIST_Y;
        if (!I.nd) {
            ui_card(x + 24, ly, W - 48, 76);
            text_lines(x + 40, ly + 14, T.text,
                "Aucun autre disque d\xc3\xa9tect\xc3\xa9 (256 Mo au moins).\n"
                "Le disque dur doit \xc3\xaatre visible par le BIOS (mode Legacy / CSM).");
        }
        for (int i = 0; i < I.nd; i++, ly += ROW_H + 8) {
            ui_card(x + 24, ly, W - 48, ROW_H);
            if (I.hover == i && I.sel != i) gfx_round(x + 25, ly + 1, W - 50, ROW_H - 2, 6, T.hover);
            ui_radio(x + 40, ly + ROW_H / 2 - 10, I.sel == i, I.hover == i);
            int d = I.disks[i];
            gfx_blit(icon(bdisks[d].kind == 1 ? IC_USB : IC_DRIVE, 32), 32, 32, x + 72, ly + 16, 255);
            char a[120]; strlcpy(a, I.desc[i], sizeof a);
            char *nl = a; while (*nl && *nl != '\n') nl++;
            if (*nl) *nl++ = 0;
            gfx_text(&font_uib, x + 118, ly + 12, T.text, a);
            gfx_text_ul(&font_ui, x + 118, ly + 34, T.text2, nl, W - 48 - 110);
        }
        int cy = btn_y(w) - 44;
        ui_check(x + 24, cy, I.data, I.hover == 50);
        gfx_text(&font_ui, x + 56, cy + 1, T.text,
                 "Cr\xc3\xa9""er une partition \xc2\xab DONNEES \xc2\xbb (FAT32) sur le reste du disque (128 Go au plus)");
        ui_button(x + W - 252, y + btn_y(w), 110, 32, "Installer",
                  UI_ACCENT | (I.sel < 0 ? UI_OFF : 0) | (I.hover == 60 ? UI_HOVER : 0));
        ui_button(x + W - 134, y + btn_y(w), 110, 32, "Fermer", I.hover == 61 ? UI_HOVER : 0);
    } else if (I.state == 1) {
        int pct = I.total ? (int)(I.done * 100 / I.total) : 0;
        const char *ph = I.phase == 0 || I.phase >= 8 ? "Copie de FarfaOS et de vos fichiers..." :
                         I.phase == 1 ? "Effacement de l'ancienne table de partitions..." : "Formatage de la partition DONNEES...";
        gfx_text(&font_ui, x + 24, y + 80, T.text, ph);
        gfx_round(x + 24, y + 112, W - 48, 8, 4, T.ctl_border);
        gfx_round(x + 24, y + 112, MAX(8, (W - 48) * pct / 100), 8, 4, T.accent);
        char p[16]; sprintf(p, "%d %%", pct);
        gfx_text(&font_ui, x + 24, y + 132, T.text2, p);
        gfx_text(&font_ui, x + 24, y + 170, T.text3, "N'\xc3\xa9teignez pas l'ordinateur.");
    } else if (I.state == 2) {
        gfx_blit(icon(IC_INFO, 32), 32, 32, x + 24, y + 70, 255);
        text_lines(x + 72, y + 72, T.text,
            "FarfaOS est install\xc3\xa9 et v\xc3\xa9rifi\xc3\xa9.\n\n"
            "Pour d\xc3\xa9marrer dessus : retirez la cl\xc3\xa9 USB, puis red\xc3\xa9marrez.\n"
            "Sinon, choisissez le disque dur dans le menu de d\xc3\xa9marrage du PC.\n"
            "Il d\xc3\xa9marre en UEFI comme en Legacy / CSM.");
        if (I.dsize) gfx_text(&font_ui, x + 72, y + 196, T.text2,
            "La partition DONNEES appara\xc3\xaet dans Ce PC.");
        ui_button(x + W - 252, y + btn_y(w), 110, 32, "Red\xc3\xa9marrer", UI_ACCENT | (I.hover == 62 ? UI_HOVER : 0));
        ui_button(x + W - 134, y + btn_y(w), 110, 32, "Fermer", I.hover == 61 ? UI_HOVER : 0);
    } else {
        text_lines(x + 24, y + 72, T.text, "L'installation a \xc3\xa9""chou\xc3\xa9.");
        gfx_text(&font_ui, x + 24, y + 100, T.text2, I.err);
        gfx_text(&font_ui, x + 24, y + 130, T.text2, "Le disque dur n'est sans doute plus d\xc3\xa9marrable : relancez l'installation.");
        ui_button(x + W - 134, y + btn_y(w), 110, 32, "Fermer", I.hover == 61 ? UI_HOVER : 0);
    }
}

static int hit(struct window *w, int mx, int my) {
    int W = CW(w), by = btn_y(w);
    if (I.state == 0) {
        for (int i = 0; i < I.nd; i++) if (ui_hit(mx, my, 24, LIST_Y + i * (ROW_H + 8), W - 48, ROW_H)) return i;
        if (ui_hit(mx, my, 24, by - 48, W - 48, 28)) return 50;
        if (ui_hit(mx, my, W - 252, by, 110, 32)) return 60;
    }
    if (I.state == 2 && ui_hit(mx, my, W - 252, by, 110, 32)) return 62;
    if (I.state != 1 && ui_hit(mx, my, W - 134, by, 110, 32)) return 61;
    return -1;
}

static void confirm_cb(int ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok || !I.win) return;
    if (stricmp(text, "EFFACER")) {
        msgbox(I.win, "Installer FarfaOS", "Installation annul\xc3\xa9""e : le mot tap\xc3\xa9 n'est pas EFFACER.", MB_OK, NULL, NULL);
        return;
    }
    I.target = I.disks[I.sel];
    begin();
    win_invalidate(I.win);
}

static void warn_cb(int r, void *ctx) {
    (void)ctx;
    if (r == R_YES && I.win) inputbox(I.win, "Confirmer l'effacement", "Pour confirmer, tapez EFFACER :", "", confirm_cb, NULL);
}
static void start(struct window *w) {
    static char q[300];
    char d[120]; strlcpy(d, I.desc[I.sel], sizeof d);
    char *nl = d; while (*nl && *nl != '\n') nl++;
    if (*nl) *nl++ = 0;
    d[0] = 'd';                                    /* « Disque 1 » -> « disque 1 » */
    sprintf(q, "Tout le contenu du %s sera d\xc3\xa9""finitivement effac\xc3\xa9.\n%s\n\nContinuer ?", d, nl);
    msgbox(w, "Effacer le disque ?", q, MB_YESNO, warn_cb, NULL);
}

static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    (void)arg;
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_DOWN) { I.press = h; return 0; }
    if (ev == EV_UP) {
        int p = I.press; I.press = -1;
        if (p < 0 || p != h) return 0;
        if (p < MAX_BDISKS) { I.sel = p; return 1; }
        if (p == 50) { I.data = !I.data; return 1; }
        if (p == 60 && I.sel >= 0) { start(w); return 1; }
        if (p == 61) { win_close(w); return 0; }
        if (p == 62) { sys_reboot(); return 0; }
        return 0;
    }
    if (h != I.hover) { I.hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    if (k->code == K_ESC && I.state != 1) win_close(w);
}
static void tick(struct window *w) {             /* disques branchés ou retirés */
    if (I.state != 0) return;
    static u32 last;
    u32 key = nbdisks;
    for (int d = 0; d < nbdisks; d++) key = key * 3 + bdisks[d].gone;
    if (key != last) { last = key; scan(); win_invalidate(w); }
}
static int close(struct window *w) {
    (void)w;
    if (I.state == 1) return 0;                    /* pas pendant l'installation */
    I.win = NULL;
    if (I.state != 1) I.state = 0;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, tick };

void install_open(void) {
    if (I.win) { win_focus(I.win); return; }
    I.sel = -1; I.hover = -1; I.press = -1; I.data = 1; I.state = 0;
    scan();
    if (I.nd == 1) I.sel = 0;
    I.win = win_create(APP_INSTALL, "Installer FarfaOS", IC_INSTALL, 720, 520, &ops, NULL);
    if (I.win) { I.win->minw = 620; I.win->minh = 420; }
}
