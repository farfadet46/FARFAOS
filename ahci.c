/* ahci.c - disques SATA par le contrôleur AHCI (démarrage UEFI : plus de BIOS pour lire les disques)
 *
 * Un emplacement de commande par port, une seule commande à la fois, attente active.
 * Lecture et écriture DMA en LBA 48 bits, par paquets de 128 secteurs (64 Ko). */
#include "ui.h"
#include "usb.h"

struct aport {
    volatile u8 *p;                     /* registres du port */
    u32 *clb;                           /* liste de commandes */
    u8 *ct;                             /* table de commande (FIS + une entrée PRDT) */
    u8 *bounce;                         /* tampon pour les adresses non paires */
};
static struct aport ports[8];
static int nports;

static u32 pr(struct aport *a, int o) { return *(volatile u32 *)(a->p + o); }
static void pw(struct aport *a, int o, u32 v) { *(volatile u32 *)(a->p + o) = v; }

static int wait_clear(struct aport *a, int o, u32 bits, u32 ms) {
    u64 dl = usb_deadline(ms);
    while (pr(a, o) & bits) { if (usb_expired(dl)) return 0; udelay(10); }
    return 1;
}

static int cmd(struct aport *a, u8 op, u64 lba, u32 count, void *buf, u32 bytes, int write) {
    if (!wait_clear(a, 0x20, 0x88, 2000)) return 0;     /* BSY, DRQ */
    u8 *fis = a->ct;
    memset(fis, 0, 0x80 + 16);
    fis[0] = 0x27; fis[1] = 0x80; fis[2] = op;
    fis[4] = lba; fis[5] = lba >> 8; fis[6] = lba >> 16; fis[7] = 0x40;
    fis[8] = lba >> 24; fis[9] = lba >> 32; fis[10] = lba >> 40;
    fis[12] = count; fis[13] = count >> 8;
    u32 *prd = (u32 *)(a->ct + 0x80);
    prd[0] = (u32)buf; prd[1] = 0; prd[2] = 0; prd[3] = bytes - 1;
    a->clb[0] = 5 | (write ? 1 << 6 : 0) | (bytes ? 1u << 16 : 0);
    a->clb[1] = 0;
    a->clb[2] = (u32)a->ct; a->clb[3] = 0;
    pw(a, 0x10, 0xFFFFFFFF);                            /* efface les états */
    pw(a, 0x38, 1);                                     /* lance l'emplacement 0 */
    u64 dl = usb_deadline(5000);
    while (pr(a, 0x38) & 1) {
        if (pr(a, 0x10) & (1u << 30)) return 0;         /* erreur de transfert */
        if (usb_expired(dl)) return 0;
    }
    return !(pr(a, 0x20) & 1);
}

int ahci_rw(void *pp, int write, u32 lba, u32 count, void *buf) {
    struct aport *a = pp;
    u8 *p = buf;
    while (count) {
        u32 n = MIN(count, 128);
        int odd = (u32)p & 1;                          /* le DMA veut une adresse paire */
        if (odd && write) memcpy(a->bounce, p, n * 512);
        if (!cmd(a, write ? 0x35 : 0x25, lba, n, odd ? a->bounce : p, n * 512, write)) return 0;
        if (odd && !write) memcpy(p, a->bounce, n * 512);
        p += n * 512; lba += n; count -= n;
    }
    return 1;
}

static void port_init(volatile u8 *abar, int i) {
    struct aport *a = &ports[nports];
    a->p = abar + 0x100 + i * 0x80;
    u32 ssts = pr(a, 0x28);
    if ((ssts & 15) != 3) return;                       /* rien de branché */
    if (pr(a, 0x24) != 0x00000101) return;              /* pas un disque SATA (lecteur optique...) */
    pw(a, 0x18, pr(a, 0x18) & ~1u);                     /* arrêt du port */
    wait_clear(a, 0x18, 1 << 15, 500);
    pw(a, 0x18, pr(a, 0x18) & ~(1u << 4));
    wait_clear(a, 0x18, 1 << 14, 500);
    u8 *m = kalloc_try(1023 + 1024 + 256 + 256);   /* alignement sur 1 Ko, liste, FIS reçus, table */
    a->bounce = kalloc_try(128 * 512);
    if (!m || !a->bounce) return;
    u32 base = ((u32)m + 1023) & ~1023u;
    a->clb = (u32 *)base;
    u8 *fb = (u8 *)(base + 1024);
    a->ct = (u8 *)(base + 1024 + 256);
    pw(a, 0x00, (u32)a->clb); pw(a, 0x04, 0);
    pw(a, 0x08, (u32)fb); pw(a, 0x0C, 0);
    pw(a, 0x30, 0xFFFFFFFF);                            /* SERR */
    pw(a, 0x10, 0xFFFFFFFF);
    pw(a, 0x14, 0);                                     /* pas d'interruption */
    pw(a, 0x18, pr(a, 0x18) | (1 << 4));                /* réception des FIS */
    pw(a, 0x18, pr(a, 0x18) | 1);                       /* marche */
    u16 *id = kalloc_try(512);
    if (!id) return;
    if (!cmd(a, 0xEC, 0, 0, id, 512, 0)) { usb_log("SATA %d : pas de r\xc3\xa9ponse", i); kfree(id); return; }
    u64 n = (id[83] & (1 << 10)) ? (u64)id[100] | (u64)id[101] << 16 | (u64)id[102] << 32 : (u32)(id[60] | id[61] << 16);
    char model[41];
    for (int k = 0; k < 20; k++) { model[k * 2] = id[27 + k] >> 8; model[k * 2 + 1] = id[27 + k]; }
    model[40] = 0;
    for (int k = 39; k >= 0 && model[k] == ' '; k--) model[k] = 0;
    kfree(id);
    u32 sec = n > 0xFFFFFFFFull ? 0xFFFFFFFF : (u32)n;
    usb_log("SATA %d : %s, %u Mo", i, model, sec / 2048);
    nports++;
    bdisk_attach(2, a, sec, "SATA");
}

static int probe(int b, int d, int f, u32 id, u32 cls, void *ctx) {
    (void)id; (void)ctx;
    if ((cls >> 8) != 0x0106 || (cls & 0xFF) != 1) return 0;
    u32 bar = pci_bar_mmio(b, d, f, 0x24);
    if (!bar) return 0;
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 6);
    volatile u8 *abar = (volatile u8 *)bar;
    volatile u32 *g = (volatile u32 *)abar;
    if (g[0x24 / 4] & 1) {                              /* prise en main (BIOS/OS handoff) */
        g[0x28 / 4] |= 2;
        u64 dl = usb_deadline(200);
        while ((g[0x28 / 4] & 1) && !usb_expired(dl)) udelay(100);
    }
    g[0x04 / 4] |= 1u << 31;                            /* mode AHCI */
    g[0x04 / 4] &= ~2u;                                 /* pas d'interruption */
    u32 pi = g[0x0C / 4];
    for (int i = 0; i < 32 && nports < 8; i++) if (pi & (1u << i)) port_init(abar, i);
    return 0;
}
void ahci_init(void) { pci_scan(probe, NULL); }
