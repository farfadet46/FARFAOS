/* nvme.c - disques NVMe (SSD M.2 des PC récents), pour le démarrage UEFI
 *
 * Une file d'administration et une file d'entrée-sortie de 16 commandes ; une commande à la fois,
 * attente active. Espace de noms 1 seulement, secteurs de 512 octets. */
#include "ui.h"
#include "usb.h"

#define QS 16
struct nvme {
    volatile u8 *r;
    u32 dstrd;
    u8 *asq, *acq, *iosq, *iocq, *prp;
    int asq_t, acq_h, acq_p, iosq_t, iocq_h, iocq_p;
    u16 cid;
    u8 *bounce;
};
static struct nvme ctl[4];
static int nctl;

static u32 r32(struct nvme *n, int o) { return *(volatile u32 *)(n->r + o); }
static void w32(struct nvme *n, int o, u32 v) { *(volatile u32 *)(n->r + o) = v; }
static void db(struct nvme *n, int idx, u32 v) { w32(n, 0x1000 + idx * (4 << n->dstrd), v); }

/* envoie une commande (64 octets) et attend sa fin ; 0 si erreur */
static int submit(struct nvme *n, int io, u32 *c) {
    u8 *sq = io ? n->iosq : n->asq, *cq = io ? n->iocq : n->acq;
    int *t = io ? &n->iosq_t : &n->asq_t, *h = io ? &n->iocq_h : &n->acq_h, *ph = io ? &n->iocq_p : &n->acq_p;
    c[0] = (c[0] & 0xFFFF) | (u32)(++n->cid) << 16;
    memcpy(sq + *t * 64, c, 64);
    *t = (*t + 1) % QS;
    db(n, io ? 2 : 0, *t);
    u64 dl = usb_deadline(5000);
    volatile u32 *e = (volatile u32 *)(cq + *h * 16);
    while (((e[3] >> 16) & 1) != (u32)*ph) { if (usb_expired(dl)) return 0; }
    u32 st = (e[3] >> 17) & 0x7FFF;
    *h = (*h + 1) % QS;
    if (!*h) *ph ^= 1;
    db(n, io ? 3 : 1, *h);
    return st == 0;
}

int nvme_rw(void *pp, int write, u32 lba, u32 count, void *buf) {
    struct nvme *n = pp;
    u8 *p = buf;
    while (count) {
        u32 k = MIN(count, 128);                      /* 64 Ko par commande */
        u32 bytes = k * 512;
        u8 *d = ((u32)p & 3) ? n->bounce : p;        /* adresse alignée sur 4 octets exigée */
        if (d != p && write) memcpy(d, p, bytes);
        u32 c[16] = { 0 };
        c[0] = write ? 0x01 : 0x02; c[1] = 1;
        c[6] = (u32)d;
        u32 first = 4096 - ((u32)d & 4095);           /* pages suivantes : PRP2 ou liste */
        if (bytes > first) {
            u32 rest = bytes - first, a = ((u32)d + first);
            if (rest <= 4096) c[8] = a;
            else {
                u64 *l = (u64 *)n->prp; int i = 0;
                for (; rest; a += 4096, rest -= MIN(rest, 4096u)) l[i++] = a;
                c[8] = (u32)n->prp;
            }
        }
        c[10] = lba; c[11] = 0; c[12] = k - 1;
        if (!submit(n, 1, c)) return 0;
        if (d != p && !write) memcpy(p, d, bytes);
        p += bytes; lba += k; count -= k;
    }
    return 1;
}

static u8 *page(void) {                             /* 4 Ko alignés sur 4 Ko */
    u8 *m = kalloc_try(8192);
    return m ? (u8 *)(((u32)m + 4095) & ~4095u) : 0;
}

static int probe(int b, int d, int f, u32 id, u32 cls, void *ctx) {
    (void)ctx;
    if ((cls >> 8) != 0x0108 || (cls & 0xFF) != 2 || nctl >= 4) return 0;
    u32 bar = pci_bar_mmio(b, d, f, 0x10);
    if (!bar) { usb_log("NVMe : registres inaccessibles"); return 0; }
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 6);
    struct nvme *n = &ctl[nctl];
    n->r = (volatile u8 *)bar;
    u32 caplo = r32(n, 0), caphi = r32(n, 4);
    n->dstrd = caphi & 15;
    u32 to = ((caplo >> 24) & 255) * 500 + 1000;
    w32(n, 0x14, r32(n, 0x14) & ~1u);                  /* arrêt */
    u64 dl = usb_deadline(to);
    while ((r32(n, 0x1C) & 1) && !usb_expired(dl)) udelay(100);
    n->asq = page(); n->acq = page(); n->iosq = page(); n->iocq = page(); n->prp = page();
    n->bounce = kalloc_try(128 * 512);
    if (!n->asq || !n->acq || !n->iosq || !n->iocq || !n->prp || !n->bounce) return 0;
    n->acq_p = n->iocq_p = 1;
    w32(n, 0x24, (QS - 1) << 16 | (QS - 1));
    w32(n, 0x28, (u32)n->asq); w32(n, 0x2C, 0);
    w32(n, 0x30, (u32)n->acq); w32(n, 0x34, 0);
    w32(n, 0x14, 1 | 6 << 16 | 4 << 20);              /* marche, entrées de 64 et 16 octets, pages de 4 Ko */
    dl = usb_deadline(to);
    while (!(r32(n, 0x1C) & 1)) { if (usb_expired(dl) || (r32(n, 0x1C) & 2)) { usb_log("NVMe %04x : ne d\xc3\xa9marre pas", id & 0xFFFF); return 0; } udelay(100); }
    u8 *ident = page();
    if (!ident) return 0;
    u32 c[16] = { 0 };
    c[0] = 0x06; c[1] = 1; c[6] = (u32)ident; c[10] = 0;  /* espace de noms 1 */
    if (!submit(n, 0, c)) { usb_log("NVMe : identification impossible"); return 0; }
    u64 nsze = *(u64 *)ident;
    int fl = ident[26] & 15;
    int lbads = (*(u32 *)(ident + 128 + fl * 4) >> 16) & 255;
    if (lbads != 9) { usb_log("NVMe : secteurs de %u octets non pris en charge", 1u << lbads); return 0; }
    memset(c, 0, sizeof c);                           /* file d'achèvement d'entrée-sortie */
    c[0] = 0x05; c[6] = (u32)n->iocq; c[10] = (QS - 1) << 16 | 1; c[11] = 1;
    if (!submit(n, 0, c)) return 0;
    memset(c, 0, sizeof c);                           /* file de soumission */
    c[0] = 0x01; c[6] = (u32)n->iosq; c[10] = (QS - 1) << 16 | 1; c[11] = 1 << 16 | 1;
    if (!submit(n, 0, c)) return 0;
    memset(c, 0, sizeof c);                           /* nom du modèle */
    c[0] = 0x06; c[6] = (u32)ident; c[10] = 1;
    char model[41] = "";
    if (submit(n, 0, c)) { memcpy(model, ident + 24, 40); model[40] = 0; for (int k = 39; k >= 0 && model[k] == ' '; k--) model[k] = 0; }
    u32 sec = nsze > 0xFFFFFFFFull ? 0xFFFFFFFF : (u32)nsze;
    usb_log("NVMe : %s, %u Mo", model, sec / 2048);
    nctl++;
    bdisk_attach(3, n, sec, "NVMe");
    return 0;
}
void nvme_init(void) { pci_scan(probe, NULL); }
