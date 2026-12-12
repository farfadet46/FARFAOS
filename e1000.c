/* e1000.c - cartes Ethernet Intel PRO/1000 (82540 à 82574) et Intel des PC portables
 * (82579, I217, I218, I219 : « e1000e »). Descripteurs classiques, interrogation. */
#include "net.h"
#include "usb.h"

#define NRX 32
#define NTX 16
#define BUFSZ 2048

#define CTRL   0x0000
#define STATUS 0x0008
#define EERD   0x0014
#define CTRL_EXT 0x0018
#define ICR    0x00C0
#define IMC    0x00D8
#define RCTL   0x0100
#define TCTL   0x0400
#define TIPG   0x0410
#define RDBAL  0x2800
#define RDBAH  0x2804
#define RDLEN  0x2808
#define RDH    0x2810
#define RDT    0x2818
#define TDBAL  0x3800
#define TDBAH  0x3804
#define TDLEN  0x3808
#define TDH    0x3810
#define TDT    0x3818
#define MTA    0x5200
#define RAL0   0x5400
#define RAH0   0x5404
#define FWSM   0x5B54
#define MDIC   0x0020
#define EXTCNF 0x0F00
#define FEXTNVM3 0x003C

struct rxd { volatile u32 lo, hi; volatile u16 len, csum; volatile u8 status, err; volatile u16 special; };
struct txd { volatile u32 lo, hi; volatile u16 len; volatile u8 cso, cmd, status, css; volatile u16 special; };
struct e1k {
    u32 mmio;
    struct rxd *rx; struct txd *tx;
    u8 *rxb[NRX], *txb[NTX];
    int rxi, txi;
    char name[40];
};
#define R(e, r) MMIO32((e)->mmio + (r))

/* cartes intégrées au chipset (« PCH ») : 82577/82578/82579, I217, I218, I219 */
static int is_pch(u16 dev) {
    static const u16 ids[] = { 0x10EA, 0x10EB, 0x10EF, 0x10F0, 0x1502, 0x1503, 0x153A, 0x153B, 0x155A, 0x1559, 0x15A0,
        0x15A1, 0x15A2, 0x15A3, 0x156F, 0x1570, 0x15B7, 0x15B8, 0x15B9, 0x15BB, 0x15BC, 0x15BD, 0x15BE, 0x15D6, 0x15D7,
        0x15D8, 0x15E3, 0x15DF, 0x15E0, 0x15E1, 0x15E2, 0x0D4C, 0x0D4D, 0x0D4E, 0x0D4F, 0x0D53, 0x0D55, 0x15F4, 0x15F5,
        0x15F9, 0x15FA, 0x15FB, 0x15FC, 0x1A1C, 0x1A1D, 0x1A1E, 0x1A1F, 0x0DC5, 0x0DC6, 0x0DC7, 0x0DC8, 0x550A, 0x550B,
        0x550C, 0x550D, 0x550E, 0x550F, 0x5510, 0x5511, 0x57A0, 0x57A1, 0x57B3, 0x57B4, 0x57B5, 0x57B6, 0x57B7, 0x57B8, 0x57B9, 0x57BA };
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) if (ids[i] == dev) return 1;
    return 0;
}
/* registres du PHY (puce qui gère le câble), par l'interface MDIO */
static int phy_lock(struct e1k *e, int pch) {
    if (!pch) return 1;
    for (int i = 0; i < 100; i++) {
        R(e, EXTCNF) |= 1u << 5;
        if (R(e, EXTCNF) & (1u << 5)) return 1;
        mdelay(1);
    }
    return 0;
}
static void phy_unlock(struct e1k *e, int pch) { if (pch) R(e, EXTCNF) &= ~(1u << 5); }
static int phy_rw(struct e1k *e, int phy, int reg, int write, u16 val) {
    R(e, MDIC) = (write ? val : 0) | ((u32)reg << 16) | ((u32)phy << 21) | ((write ? 1u : 2u) << 26);
    for (int i = 0; i < 640; i++) {
        udelay(50);
        u32 v = R(e, MDIC);
        if (v & (1u << 28)) return (v & (1u << 30)) ? -1 : (int)(v & 0xFFFF);
    }
    return -1;
}
static int e_link(struct netif *n) { struct e1k *e = n->priv; return (R(e, STATUS) & 2) != 0; }

static int e_send(struct netif *n, const void *f, int len) {
    struct e1k *e = n->priv;
    struct txd *d = &e->tx[e->txi];
    u64 dl = usb_deadline(20);
    while (d->cmd && !(d->status & 1) && !usb_expired(dl)) ;   /* descripteur encore utilisé */
    memcpy(e->txb[e->txi], f, len);
    d->lo = (u32)e->txb[e->txi]; d->hi = 0;
    d->len = len; d->cso = 0; d->status = 0; d->css = 0; d->special = 0;
    d->cmd = 0x01 | 0x02 | 0x08;                                    /* EOP, IFCS, RS */
    e->txi = (e->txi + 1) % NTX;
    __asm__ volatile("" ::: "memory");
    R(e, TDT) = e->txi;
    return 0;
}

static void e_poll(struct netif *n) {
    struct e1k *e = n->priv;
    for (int k = 0; k < NRX; k++) {
        struct rxd *d = &e->rx[e->rxi];
        if (!(d->status & 1)) break;
        if ((d->status & 2) && !d->err && d->len >= 14) net_rx(n, e->rxb[e->rxi], d->len);
        d->status = 0;
        int old = e->rxi;
        e->rxi = (e->rxi + 1) % NRX;
        __asm__ volatile("" ::: "memory");
        R(e, RDT) = old;
    }
}

int e1000_probe(int b, int dv, int f, u32 id) {
    u16 dev = id >> 16;
    u32 bar = pci_read32(b, dv, f, 0x10);
    if (bar & 1) return 0;                                          /* il faut la zone mémoire */
    u32 base = pci_bar_mmio(b, dv, f, 0x10);
    if (!base) { net_log("Intel %04x : registres inaccessibles", dev); return 0; }
    pci_write16(b, dv, f, 4, pci_read16(b, dv, f, 4) | 6);
    struct e1k *e = kalloc_try(sizeof *e);
    if (!e) return 0;
    e->mmio = base;
    /* adresse MAC : avant la remise à zéro (le BIOS l'a déjà chargée) */
    u8 mac[6];
    u32 lo = R(e, RAL0), hi = R(e, RAH0);
    for (int i = 0; i < 4; i++) mac[i] = lo >> (8 * i);
    mac[4] = hi; mac[5] = hi >> 8;
    if (!(hi & 0x80000000u) || (!lo && !(hi & 0xFFFF))) {           /* sinon : EEPROM (anciennes cartes) */
        for (int i = 0; i < 3; i++) {
            R(e, EERD) = 1 | (i << 8);
            u64 dl = usb_deadline(10);
            u32 v;
            while (!((v = R(e, EERD)) & 0x10) && !usb_expired(dl)) ;
            mac[i * 2] = v >> 16; mac[i * 2 + 1] = v >> 24;
        }
    }
    /* remise à zéro (sauf sur les cartes gérées par le micrologiciel de gestion : ME) */
    R(e, IMC) = 0xFFFFFFFF;
    R(e, RCTL) = 0; R(e, TCTL) = 0;
    int pch = is_pch(dev);
    int me = pch && (R(e, FWSM) & 0x8000);
    if (!pch) {                                                     /* cartes séparées : remise à zéro complète */
        R(e, CTRL) |= 1u << 26;
        mdelay(20);
        u64 dl = usb_deadline(100);
        while ((R(e, CTRL) & (1u << 26)) && !usb_expired(dl)) ;
        mdelay(10);
        R(e, IMC) = 0xFFFFFFFF;
    }
    (void)R(e, ICR);
    R(e, CTRL) = (R(e, CTRL) | (1 << 6) | (1 << 5)) & ~((1u << 3) | (1u << 31) | (1u << 7));   /* SLU, ASDE */
    R(e, CTRL_EXT) &= ~(1u << 6);                                   /* pas de mise en veille du PHY */
    if (pch) {
        /* Sur les cartes intégrées, le PHY peut être en veille profonde (ULP) ou inaccessible après
         * l'arrêt de Windows ou du BIOS : on le réveille (LANPHYPC), comme le pilote Linux. */
        int ok = phy_lock(e, 1);
        int id = ok ? phy_rw(e, 2, 2, 0, 0) : -1;
        if (id <= 0 || id == 0xFFFF) id = ok ? phy_rw(e, 1, 2, 0, 0) : -1;
        phy_unlock(e, 1);
        if (id <= 0 || id == 0xFFFF) {
            net_log("Intel %04x : PHY inaccessible, reveil", dev);
            R(e, FEXTNVM3) = (R(e, FEXTNVM3) & ~0x0C000000u) | 0x08000000u;   /* délai de 50 ms */
            u32 c = R(e, CTRL);
            R(e, CTRL) = (c | (1u << 16)) & ~(1u << 17);            /* LANPHYPC : forcer à 0 */
            udelay(20);
            R(e, CTRL) = c & ~((1u << 16) | (1u << 17));
            mdelay(60);
        }
    }
    /* PHY : sortie de veille et négociation automatique relancée */
    {
        int ok = phy_lock(e, pch), phy = 1, id = -1;
        for (int p = pch ? 2 : 1; p >= 1 && ok; p--) { id = phy_rw(e, p, 2, 0, 0); if (id > 0 && id != 0xFFFF) { phy = p; break; } }
        if (ok && id > 0 && id != 0xFFFF) {
            int bmcr = phy_rw(e, phy, 0, 0, 0);
            if (bmcr >= 0) phy_rw(e, phy, 0, 1, (bmcr & ~(0x0800 | 0x0400)) | 0x1000 | 0x0200);
            net_log("Intel %04x : PHY %d id %04x, BMCR %04x", dev, phy, id, bmcr);
        } else net_log("Intel %04x : PHY introuvable", dev);
        phy_unlock(e, pch);
    }
    /* adresse MAC */
    R(e, RAL0) = mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24;
    R(e, RAH0) = mac[4] | mac[5] << 8 | 0x80000000u;
    for (int i = 0; i < 128; i++) R(e, MTA + 4 * i) = 0;
    /* anneaux */
    e->rx = dma_alloc(NRX * 16, 128); e->tx = dma_alloc(NTX * 16, 128);
    if (!e->rx || !e->tx) return 0;
    for (int i = 0; i < NRX; i++) { e->rxb[i] = dma_alloc(BUFSZ, 16); if (!e->rxb[i]) return 0; e->rx[i].lo = (u32)e->rxb[i]; }
    for (int i = 0; i < NTX; i++) { e->txb[i] = dma_alloc(BUFSZ, 16); if (!e->txb[i]) return 0; }
    R(e, RDBAL) = (u32)e->rx; R(e, RDBAH) = 0; R(e, RDLEN) = NRX * 16;
    R(e, RDH) = 0; R(e, RDT) = NRX - 1;
    R(e, TDBAL) = (u32)e->tx; R(e, TDBAH) = 0; R(e, TDLEN) = NTX * 16;
    R(e, TDH) = 0; R(e, TDT) = 0;
    R(e, RCTL) = (1 << 1) | (1 << 15) | (1 << 26);                  /* EN, BAM (diffusion), SECRC ; tampons 2 Ko */
    R(e, TIPG) = 0x0060200A;
    R(e, TCTL) = (1 << 1) | (1 << 3) | (0x0F << 4) | (0x3F << 12);  /* EN, PSP, CT, COLD */
    struct netif *n = net_register(e->name, "Ethernet");
    if (!n) return 0;
    sprintf(e->name, "Intel Ethernet %04x", dev);
    memcpy(n->mac, mac, 6);
    n->link = e_link; n->send = e_send; n->poll = e_poll; n->priv = e;
    net_log("%s : %02x:%02x:%02x:%02x:%02x:%02x%s%s, STATUS %08x", e->name, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], pch ? " (chipset)" : "", me ? " (ME)" : "", R(e, STATUS));
    return 1;
}
