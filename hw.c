/* hw.c - horloge CMOS, disque (par le BIOS), extinction et redémarrage */
#include "kernel.h"

/* ---------- horloge CMOS ---------- */
static u8 cmos(u8 r) { outb(0x70, r); return inb(0x71); }
static void cmos_w(u8 r, u8 v) { outb(0x70, r); outb(0x71, v); }
static int bcd(u8 v) { return (v >> 4) * 10 + (v & 15); }
static u8 tobcd(int v) { return (u8)(((v / 10) << 4) | (v % 10)); }

void rtc_read(struct datetime *t) {
    for (int i = 0; i < 100000 && (cmos(0x0A) & 0x80); i++) ;
    u8 b = cmos(0x0B);
    int s = cmos(0), mi = cmos(2), h = cmos(4), d = cmos(7), mo = cmos(8), y = cmos(9), c = cmos(0x32);
    if (!(b & 4)) {
        s = bcd(s); mi = bcd(mi); d = bcd(d); mo = bcd(mo); y = bcd(y);
        int pm = h & 0x80; h = bcd(h & 0x7F); if (pm) h |= 0x80; c = bcd(c);
    }
    if (!(b & 2) && (h & 0x80)) h = ((h & 0x7F) + 12) % 24;
    h &= 0x7F;
    if (c < 19 || c > 21) c = 20;
    t->sec = s; t->min = mi; t->hour = h; t->day = d; t->month = mo; t->year = c * 100 + y;
}

void rtc_write(const struct datetime *t) {
    u8 b = cmos(0x0B);
    cmos_w(0x0B, b | 0x80);                     /* arrêt des mises à jour */
    int bin = b & 4;
#define W(r, v) cmos_w(r, bin ? (u8)(v) : tobcd(v))
    W(0, t->sec); W(2, t->min); W(4, t->hour); W(7, t->day); W(8, t->month);
    W(9, t->year % 100); W(0x32, t->year / 100);
    cmos_w(0x0B, b & 0x7F);
}

int days_in_month(int m, int y) {
    static const u8 d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[(m - 1) % 12];
}

/* ---------- disques par INT 13h ----------
 * Le disque 0 est celui de démarrage (FarfaFS). Les autres sont ceux que le BIOS a trouvés au
 * démarrage : autres clés USB (émulation « USB Legacy ») ou disques internes. */
struct bdisk bdisks[MAX_BDISKS];
int nbdisks;
int disk_lba;                                       /* disque de démarrage en LBA ? */
u32 disk_sectors_read, disk_sectors_written;        /* compteurs pour le Gestionnaire des tâches */

static void probe(struct bdisk *d) {
    struct regs16 r = { 0 };
    r.eax = 0x4100; r.ebx = 0x55AA; r.edx = d->drive;
    bios_int(0x13, &r);
    d->lba = !(r.eflags & 1) && (r.ebx & 0xFFFF) == 0xAA55 && (r.ecx & 1);
    memset(&r, 0, sizeof r);
    r.eax = 0x0800; r.edx = d->drive;
    bios_int(0x13, &r);
    if (!(r.eflags & 1)) {
        d->spt = r.ecx & 0x3F; d->heads = ((r.edx >> 8) & 0xFF) + 1;
        u32 cyl = ((r.ecx >> 8) & 0xFF) | ((r.ecx & 0xC0) << 2);
        d->sectors = (cyl + 1) * d->heads * d->spt;
    }
    if (!d->spt) { d->spt = 63; d->heads = 255; }
    if (d->lba) {                                   /* paramètres étendus (EDD) */
        u8 *b = (u8 *)0x7000;
        memset(b, 0, 0x4A);
        *(u16 *)b = 0x4A;
        memset(&r, 0, sizeof r);
        r.eax = 0x4800; r.edx = d->drive; r.esi = 0x7000; r.ds = 0;
        bios_int(0x13, &r);
        if (!(r.eflags & 1)) {
            if (*(u32 *)(b + 0x14) == 0 && *(u32 *)(b + 0x10)) d->sectors = *(u32 *)(b + 0x10);
            else if (*(u32 *)(b + 0x14)) d->sectors = 0xFFFFFFFF;
            d->removable = (*(u16 *)(b + 2) >> 2) & 1;
            if (*(u16 *)(b + 0x1E) == 0xBEDD && *(u16 *)b >= 0x42) {
                memcpy(d->iface, b + 0x28, 8); d->iface[8] = 0;
                for (int i = 7; i >= 0 && (d->iface[i] == ' ' || !d->iface[i]); i--) d->iface[i] = 0;
            }
        }
    }
    /* écriture autorisée seulement sur ce qui ressemble à une clé : interface USB, ou disque amovible */
    if (!strcmp(d->iface, "USB")) d->is_usb = 1;
    d->writable = d->is_usb || (d->removable && !d->iface[0]);
}

int disk_init(void) {
    nbdisks = 0;
    struct bdisk *b = &bdisks[nbdisks++];
    memset(b, 0, sizeof *b);
    b->drive = BOOT_DRIVE;
    probe(b);
    b->writable = 1;
    disk_lba = b->lba;
    struct regs16 r = { 0 };
    r.eax = 0x0800; r.edx = 0x80;
    bios_int(0x13, &r);
    int n = (r.eflags & 1) ? 0 : (r.edx & 0xFF);
    for (int i = 0; i < n && i < 8 && nbdisks < MAX_BDISKS; i++) {
        u8 drv = 0x80 + i;
        if (drv == BOOT_DRIVE) continue;
        struct bdisk *d = &bdisks[nbdisks];
        memset(d, 0, sizeof *d);
        d->drive = drv;
        probe(d);
        if (d->sectors) nbdisks++;
    }
    return 1;
}

static int xfer(struct bdisk *d, int write, u32 lba, u32 n) {   /* n secteurs, tampon LOW_DISK */
    if (write) disk_sectors_written += n; else disk_sectors_read += n;
    for (int tries = 0; tries < 3; tries++) {
        struct regs16 r = { 0 };
        if (d->lba) {
            u8 *dap = (u8 *)0x0800;                 /* paquet d'adresse en mémoire basse */
            memset(dap, 0, 16);
            dap[0] = 16; *(u16 *)(dap + 2) = n;
            *(u16 *)(dap + 4) = 0; *(u16 *)(dap + 6) = LOW_DISK >> 4;
            *(u32 *)(dap + 8) = lba;
            r.eax = write ? 0x4300 : 0x4200; r.edx = d->drive; r.esi = 0x0800; r.ds = 0;
            bios_int(0x13, &r);
            if (!(r.eflags & 1)) return 1;
        } else {
            int ok = 1;
            for (u32 i = 0; i < n && ok; i++) {
                u32 l = lba + i;
                u32 s = l % d->spt + 1, h = (l / d->spt) % d->heads, c = l / d->spt / d->heads;
                if (c > 1023) return 0;
                memset(&r, 0, sizeof r);
                r.eax = (write ? 0x0300 : 0x0200) | 1;
                r.ecx = ((c & 0xFF) << 8) | s | ((c >> 2) & 0xC0);
                r.edx = (h << 8) | d->drive;
                r.es = (LOW_DISK >> 4) + i * 32; r.ebx = 0;
                bios_int(0x13, &r);
                if (r.eflags & 1) ok = 0;
            }
            if (ok) return 1;
        }
        memset(&r, 0, sizeof r);                    /* réinitialisation puis nouvel essai */
        r.edx = d->drive;
        bios_int(0x13, &r);
    }
    return 0;
}

int msc_rw(void *m, int write, u32 lba, u32 count, void *buf);
int bdisk_read(int dn, u32 lba, u32 count, void *buf) {
    struct bdisk *d = &bdisks[dn];
    if (d->gone) return 0;
    if (d->kind == 1) { disk_sectors_read += count; return msc_rw(d->usb, 0, lba, count, buf); }
    if (d->kind == 2) { disk_sectors_read += count; return ahci_rw(d->usb, 0, lba, count, buf); }
    if (d->kind == 3) { disk_sectors_read += count; return nvme_rw(d->usb, 0, lba, count, buf); }
    u8 *p = buf;
    while (count) {
        u32 n = MIN(count, LOW_DISK_SECT);
        if (!xfer(d, 0, lba, n)) return 0;
        memcpy(p, (void *)LOW_DISK, n * 512);
        p += n * 512; lba += n; count -= n;
    }
    return 1;
}

int bdisk_write(int dn, u32 lba, u32 count, const void *buf) {
    struct bdisk *d = &bdisks[dn];
    if (d->gone) return 0;
    if (!d->writable && !d->writable_hint && dn) return 0;   /* disque interne : jamais d'écriture */
    if (d->kind == 1) { disk_sectors_written += count; return msc_rw(d->usb, 1, lba, count, (void *)buf); }
    if (d->kind == 2) { disk_sectors_written += count; return ahci_rw(d->usb, 1, lba, count, (void *)buf); }
    if (d->kind == 3) { disk_sectors_written += count; return nvme_rw(d->usb, 1, lba, count, (void *)buf); }
    const u8 *p = buf;
    while (count) {
        u32 n = MIN(count, LOW_DISK_SECT);
        memcpy((void *)LOW_DISK, p, n * 512);
        if (!xfer(d, 1, lba, n)) return 0;
        p += n * 512; lba += n; count -= n;
    }
    return 1;
}
/* disques des pilotes natifs (démarrage UEFI) : le disque de démarrage prend la place 0 */
extern u8 boot_sig[1024];
extern u32 boot_sig_lba[2];
int bdisk_attach(int kind, void *drv, u32 sectors, const char *iface) {
    static u8 s[512];
    int (*rw)(void *, int, u32, u32, void *) = kind == 2 ? ahci_rw : nvme_rw;
    if (bdisks[0].gone && rw(drv, 0, boot_sig_lba[0], 1, s) && !memcmp(s, boot_sig, 512) &&
        rw(drv, 0, boot_sig_lba[1], 1, s) && !memcmp(s, boot_sig + 512, 512)) {
        struct bdisk *b = &bdisks[0];
        memset(b, 0, sizeof *b);
        b->kind = kind; b->usb = drv; b->sectors = sectors; b->lba = 1; b->writable = 1;
        strlcpy(b->iface, iface, sizeof b->iface);
        return 0;
    }
    if (nbdisks >= MAX_BDISKS) return -1;
    struct bdisk *b = &bdisks[nbdisks];
    memset(b, 0, sizeof *b);
    b->kind = kind; b->usb = drv; b->sectors = sectors; b->lba = 1;
    strlcpy(b->iface, iface, sizeof b->iface);
    return nbdisks++;
}

/* installation : écriture autorisée sur un disque interne (après confirmation de l'utilisateur) */
int bdisk_write_raw(int dn, u32 lba, u32 count, const void *buf) {
    struct bdisk *d = &bdisks[dn];
    u8 w = d->writable;
    d->writable = 1;
    int r = bdisk_write(dn, lba, count, buf);
    d->writable = w;
    return r;
}
int disk_read(u32 lba, u32 count, void *buf) { return bdisk_read(0, lba, count, buf); }
int disk_write(u32 lba, u32 count, const void *buf) { return bdisk_write(0, lba, count, buf); }

/* ---------- extinction : ACPI, puis APM ---------- */
static u32 find_rsdp(u32 start, u32 len) {
    for (u32 a = start; a < start + len; a += 16)
        if (!memcmp((void *)a, "RSD PTR ", 8)) return a;
    return 0;
}

u32 uefi_rsdp(void);
static u32 acpi_fadt(void) {                    /* table FACP (RSDT, ou XSDT si l'UEFI ne donne que celle-ci) */
    u32 r = uefi_rsdp();
    if (!r) r = find_rsdp((u32)(*(u16 *)0x40E) << 4, 1024);
    if (!r) r = find_rsdp(0xE0000, 0x20000);
    if (!r || memcmp((void *)r, "RSD PTR ", 8)) return 0;
    u32 rsdt = *(u32 *)(r + 16);
    if (rsdt && !memcmp((void *)rsdt, "RSDT", 4)) {
        u32 n = (*(u32 *)(rsdt + 4) - 36) / 4;
        for (u32 i = 0; i < n; i++) {
            u32 t = *(u32 *)(rsdt + 36 + i * 4);
            if (!memcmp((void *)t, "FACP", 4)) return t;
        }
    }
    if (*(u8 *)(r + 15) >= 2 && !*(u32 *)(r + 28)) {
        u32 x = *(u32 *)(r + 24);
        if (x && !memcmp((void *)x, "XSDT", 4)) {
            u32 n = (*(u32 *)(x + 4) - 36) / 8;
            for (u32 i = 0; i < n; i++) {
                u32 t = *(u32 *)(x + 36 + i * 8);
                if (!*(u32 *)(x + 40 + i * 8) && t && !memcmp((void *)t, "FACP", 4)) return t;
            }
        }
    }
    return 0;
}
static void acpi_off(void) {
    u32 fadt = acpi_fadt();
    if (!fadt) return;
    u32 dsdt = *(u32 *)(fadt + 40);
    if (!dsdt && *(u32 *)(fadt + 4) >= 148 && !*(u32 *)(fadt + 144)) dsdt = *(u32 *)(fadt + 140);   /* X_DSDT */
    u16 smi = *(u32 *)(fadt + 48), pm1a = *(u32 *)(fadt + 64), pm1b = *(u32 *)(fadt + 68);
    u8 en = *(u8 *)(fadt + 52);
    if (!dsdt || memcmp((void *)dsdt, "DSDT", 4) || !pm1a) return;
    u8 *p = (u8 *)dsdt + 36, *end = (u8 *)dsdt + *(u32 *)(dsdt + 4);
    u8 slpa = 0, slpb = 0;
    for (; p < end; p++) {
        if (!memcmp(p, "_S5_", 4) && p[4] == 0x12) {
            p += 5;
            p += ((*p) >> 6) + 2;                   /* longueur du paquet + nombre d'éléments */
            if (*p == 0x0A) p++;
            slpa = *p++;
            if (*p == 0x0A) p++;
            slpb = *p;
            break;
        }
    }
    if (p >= end) return;
    if (!(inw(pm1a) & 1) && smi && en) {            /* passe en mode ACPI */
        outb(smi, en);
        for (int i = 0; i < 3000000 && !(inw(pm1a) & 1); i++) io_wait();
    }
    outw(pm1a, (slpa << 10) | 0x2000);
    if (pm1b) outw(pm1b, (slpb << 10) | 0x2000);
    for (int i = 0; i < 3000000; i++) io_wait();
}

static void apm_off(void) {
    struct regs16 r = { 0 };
    r.eax = 0x5300; bios_int(0x15, &r);
    if (r.eflags & 1) return;
    memset(&r, 0, sizeof r); r.eax = 0x5304; bios_int(0x15, &r);
    memset(&r, 0, sizeof r); r.eax = 0x5301; bios_int(0x15, &r);
    if (r.eflags & 1) return;
    memset(&r, 0, sizeof r); r.eax = 0x530E; r.ecx = 0x0102; bios_int(0x15, &r);
    memset(&r, 0, sizeof r); r.eax = 0x5308; r.ebx = 1; r.ecx = 1; bios_int(0x15, &r);
    memset(&r, 0, sizeof r); r.eax = 0x5307; r.ebx = 1; r.ecx = 3; bios_int(0x15, &r);
}

void sys_poweroff(void) { acpi_off(); apm_off(); }

void sys_reboot(void) {
    cli();
    u32 fadt = acpi_fadt();                       /* registre de redémarrage ACPI (port d'entrée-sortie) */
    if (fadt && *(u32 *)(fadt + 4) >= 129 && (*(u32 *)(fadt + 112) & (1 << 10)) && *(u8 *)(fadt + 116) == 1) {
        outb(*(u16 *)(fadt + 120), *(u8 *)(fadt + 128));
        for (int i = 0; i < 2000000; i++) io_wait();
    }
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) ;
    outb(0x64, 0xFE);
    for (int i = 0; i < 2000000; i++) io_wait();
    outb(0xCF9, 0x02); outb(0xCF9, 0x06);
    for (int i = 0; i < 2000000; i++) io_wait();
    struct { u16 l; u32 b; } __attribute__((packed)) z = { 0, 0 };
    __asm__ volatile("lidt %0; int $3" : : "m"(z));
}

/* nom du processeur (CPUID) */
const char *cpu_brand(void) {
    static char name[52];
    if (name[0]) return name;
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000));
    if (a >= 0x80000004) {
        u32 *o = (u32 *)name;
        for (u32 f = 0x80000002; f <= 0x80000004; f++) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(f));
            *o++ = a; *o++ = b; *o++ = c; *o++ = d;
        }
        name[48] = 0;
        char *p = name; while (*p == ' ') p++;
        memmove(name, p, strlen(p) + 1);
    } else {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
        u32 *o = (u32 *)name; o[0] = b; o[1] = d; o[2] = c; name[12] = 0;
    }
    if (!name[0]) strcpy(name, "Processeur x86");
    return name;
}

/* ---------- quantité de mémoire : carte E820 du BIOS ----------
 * La méthode E801 du chargeur ne voit parfois que les 16 premiers Mo. La carte E820
 * liste toutes les zones de mémoire vive ; on garde la zone continue qui commence à 1 Mo
 * (le tas du noyau doit être d'un seul tenant) et on additionne toutes les zones pour l'affichage. */
u32 ram_kb;                                     /* mémoire vive totale vue par FarfaOS */
int mem_source;                                 /* 0 : E801, 1 : E820 */
void mem_detect(void) {
    struct e820 { u32 base_lo, base_hi, len_lo, len_hi, type, attr; } *e = (struct e820 *)0x7000;
    u32 cont_end = 0, total = 0, n = 0;
    struct regs16 r;
    u32 cont = 0;
    do {
        memset(&r, 0, sizeof r);
        memset(e, 0, sizeof *e);
        e->attr = 1;
        r.eax = 0xE820; r.edx = 0x534D4150; r.ecx = 24; r.ebx = cont; r.edi = 0x7000; r.es = 0;
        bios_int(0x15, &r);
        if ((r.eflags & 1) || r.eax != 0x534D4150) break;
        cont = r.ebx;
        n++;
        if (e->type != 1 || !(e->attr & 1)) continue;          /* 1 = mémoire vive utilisable */
        if (e->base_hi) continue;                               /* au-delà de 4 Go : inaccessible en 32 bits */
        u32 base = e->base_lo, len = e->len_hi ? 0xFFFFFFFF - base : e->len_lo;
        if (len > 0xFFFFFFFF - base) len = 0xFFFFFFFF - base;
        total += len / 1024;
        if (base <= 0x100000 && base + len > 0x100000) cont_end = base + len;
        else if (cont_end && base == cont_end) cont_end = base + len;   /* zone collée à la précédente */
    } while (cont && n < 64);
    if (cont_end > 0x100000) {
        u32 kb = (cont_end - 0x100000) / 1024;
        if (kb > EXT_KB) { EXT_KB = kb; mem_source = 1; }
        ram_kb = total;
    }
    if (ram_kb < EXT_KB + 640) ram_kb = EXT_KB + 1024;
}
