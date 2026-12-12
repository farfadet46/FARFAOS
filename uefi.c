/* uefi.c - démarrage par le chargeur UEFI (efi/loader.c)
 *
 * Plus de BIOS : la mémoire vient de la carte UEFI, l'écran du GOP, les disques des pilotes
 * natifs (USB, SATA, NVMe). Les interruptions passent encore par le contrôleur 8259 : l'APIC
 * locale est mise en « fil virtuel » et les entrées de l'IOAPIC sont masquées. */
#include "ui.h"
#include "bootinfo.h"

int uefi;
struct fbi fbi;

static void apic_virtual_wire(void) {
    u32 lo, hi, a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(d & (1 << 9))) return;                     /* pas d'APIC */
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1B));
    if (lo & (1 << 11)) {
        volatile u32 *l = (volatile u32 *)(lo & 0xFFFFF000);
        l[0x80 / 4] = 0;                             /* priorité des tâches : tout passe */
        l[0x320 / 4] = 1 << 16;                      /* minuterie de l'APIC : masquée */
        l[0x370 / 4] = 1 << 16;                      /* erreurs : masquées */
        l[0x350 / 4] = 7 << 8;                       /* LINT0 : ExtINT (le 8259) */
        l[0x360 / 4] = 4 << 8;                       /* LINT1 : NMI */
        l[0xF0 / 4] = (l[0xF0 / 4] & ~0xFFu) | 0x1FF;    /* APIC active, vecteur parasite 0xFF */
        l[0xB0 / 4] = 0;                             /* fin d'une éventuelle interruption en cours */
    }
    volatile u32 *io = (volatile u32 *)0xFEC00000;   /* IOAPIC : toutes les entrées masquées */
    io[0] = 1;
    u32 ver = io[4];
    int n = ((ver >> 16) & 0xFF) + 1;
    if (ver != 0xFFFFFFFF && n > 1 && n <= 120)
        for (int i = 0; i < n; i++) { io[0] = 0x10 + i * 2; io[4] = 1 << 16; }
    outb(0x22, 0x70); outb(0x23, 0x00);              /* IMCR : interruptions par le 8259 (vieux chipsets) */
}

/* carte mémoire : zones utilisables au-dessus de 4 Mo, triées, pour le tas */
void uefi_memory(void) {
    static u32 b[FBI_MAXMEM], e[FBI_MAXMEM];
    int n = 0;
    u64 total = 0;
    for (u32 i = 0; i < fbi.nmem && i < FBI_MAXMEM; i++) {
        u64 s = fbi.mem[i].base, en = s + fbi.mem[i].len;
        total += fbi.mem[i].len;
        if (en > 0xFFFFF000ull) en = 0xFFFFF000ull;
        if (s >= en || en <= 0x400000) continue;
        b[n] = (u32)s; e[n] = (u32)en; n++;
    }
    for (int i = 0; i < n; i++)                      /* tri par adresse */
        for (int j = i + 1; j < n; j++)
            if (b[j] < b[i]) { u32 t = b[i]; b[i] = b[j]; b[j] = t; t = e[i]; e[i] = e[j]; e[j] = t; }
    for (int i = 0; i + 1 < n; ) {                   /* zones collées : réunies */
        if (b[i + 1] <= e[i]) { if (e[i + 1] > e[i]) e[i] = e[i + 1]; for (int k = i + 1; k + 1 < n; k++) { b[k] = b[k + 1]; e[k] = e[k + 1]; } n--; }
        else i++;
    }
    heap_init_ranges(b, e, n);
    ram_kb = (u32)(total / 1024);
    mem_source = 2;
}

/* au tout début de kmain : reconnaît le démarrage UEFI et garde les informations du chargeur */
int uefi_detect(u32 magic, const struct fbi *info) {
    if (magic != FBI_EAX || !info || info->magic != FBI_MAGIC || info->size != sizeof(struct fbi)) return 0;
    memcpy(&fbi, info, sizeof fbi);
    uefi = 1;
    apic_virtual_wire();
    return 1;
}

/* disque de démarrage : celui dont le premier secteur de la partition EFI est celui que le chargeur a lu */
extern u8 boot_sig[1024];
extern u32 boot_sig_lba[2];
void uefi_disks(void) {
    nbdisks = 1;
    memset(&bdisks[0], 0, sizeof bdisks[0]);
    bdisks[0].gone = 1;
    memcpy(boot_sig, fbi.esp_sect, 512);
    memcpy(boot_sig + 512, fbi.esp_sect, 512);
    boot_sig_lba[0] = boot_sig_lba[1] = ESP_LBA;
}
u32 uefi_rsdp(void) { return uefi ? fbi.rsdp : 0; }
