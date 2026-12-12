/* rtl.c - cartes Ethernet Realtek : RTL8139 (ancienne, 100 Mbit/s) et RTL8169/8111/8168
 * (gigabit, très répandues sur les PC portables). Accès par les ports d'E/S, interrogation. */
#include "net.h"
#include "usb.h"

static int io_bar(int b, int d, int f) {
    for (int k = 0; k < 6; k++) {
        u32 bar = pci_read32(b, d, f, 0x10 + 4 * k);
        if (bar & 1) return bar & ~3u;
    }
    return 0;
}
static u8 inb_(u16 p) { return inb(p); }

/* ---------- RTL8139 ---------- */
struct r39 { u16 io; u8 *rx; u32 rxo; u8 *tx[4]; int txi; };
#define RX39 8192
static int r39_link(struct netif *n) { struct r39 *r = n->priv; return !(inb_(r->io + 0x58) & 4); }
static int r39_send(struct netif *n, const void *f, int len) {
    struct r39 *r = n->priv;
    u16 tsd = r->io + 0x10 + 4 * r->txi;
    u64 dl = usb_deadline(20);
    while (!(inl(tsd) & (1 << 13)) && inl(tsd) && !usb_expired(dl)) ;   /* OWN : tampon libre */
    memcpy(r->tx[r->txi], f, len);
    outl(r->io + 0x20 + 4 * r->txi, (u32)r->tx[r->txi]);
    outl(tsd, len & 0x1FFF);
    r->txi = (r->txi + 1) & 3;
    return 0;
}
static void r39_poll(struct netif *n) {
    struct r39 *r = n->priv;
    for (int k = 0; k < 32 && !(inb(r->io + 0x37) & 1); k++) {
        u8 *h = r->rx + r->rxo;
        u16 st = h[0] | h[1] << 8, len = h[2] | h[3] << 8;
        if (!(st & 1) || len < 18 || len > 1600) {                  /* anneau incohérent : on repart */
            outb(r->io + 0x37, 0x04); outb(r->io + 0x37, 0x0C); r->rxo = 0; outw(r->io + 0x38, 0xFFF0);
            break;
        }
        static u8 f[1600];
        for (int i = 0; i < len - 4; i++) f[i] = r->rx[(r->rxo + 4 + i) % RX39];
        net_rx(n, f, len - 4);
        r->rxo = (r->rxo + len + 4 + 3) & ~3u;
        r->rxo %= RX39;
        outw(r->io + 0x38, (r->rxo - 16) & 0xFFFF);
    }
    outw(r->io + 0x3E, 0xFFFF);
}
int rtl8139_probe(int b, int d, int f, u32 id) {
    (void)id;
    int io = io_bar(b, d, f);
    if (!io) return 0;
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 5);
    struct r39 *r = kalloc_try(sizeof *r);
    if (!r) return 0;
    r->io = io;
    outb(io + 0x52, 0);
    outb(io + 0x37, 0x10);
    u64 dl = usb_deadline(100);
    while ((inb(io + 0x37) & 0x10) && !usb_expired(dl)) ;
    r->rx = dma_alloc(RX39 + 16 + 1600, 16);
    for (int i = 0; i < 4; i++) r->tx[i] = dma_alloc(1600, 16);
    if (!r->rx || !r->tx[3]) return 0;
    outl(io + 0x30, (u32)r->rx);
    outw(io + 0x3C, 0);
    outb(io + 0x37, 0x0C);
    outl(io + 0x44, 0x0E | (1 << 7) | (7 << 8));                    /* diffusion + multidiffusion + moi, WRAP */
    outl(io + 0x40, 0x03000600);
    struct netif *n = net_register("Realtek RTL8139", "Ethernet");
    if (!n) return 0;
    for (int i = 0; i < 6; i++) n->mac[i] = inb(io + i);
    n->link = r39_link; n->send = r39_send; n->poll = r39_poll; n->priv = r;
    net_log("Realtek RTL8139 : port %x", io);
    return 1;
}

/* ---------- RTL8169 / 8111 / 8168 ---------- */
static int r69_phy(u16 io, int reg, int write, u16 val) {          /* registres du PHY (PHYAR) */
    outl(io + 0x60, write ? (0x80000000u | (u32)(reg & 31) << 16 | val) : ((u32)(reg & 31) << 16));
    for (int i = 0; i < 200; i++) {
        udelay(25);
        u32 v = inl(io + 0x60);
        if (write ? !(v & 0x80000000u) : (v & 0x80000000u)) return v & 0xFFFF;
    }
    return -1;
}
#define NR 32
#define NT 16
struct desc { volatile u32 opts1, opts2, lo, hi; };
struct r69 { u16 io; struct desc *rx, *tx; u8 *rxb[NR], *txb[NT]; int rxi, txi; char name[32]; };
#define OWN (1u << 31)
#define EOR (1u << 30)
static int r69_link(struct netif *n) { struct r69 *r = n->priv; return (inb_(r->io + 0x6C) & 2) != 0; }
static int r69_send(struct netif *n, const void *f, int len) {
    struct r69 *r = n->priv;
    struct desc *d = &r->tx[r->txi];
    u64 dl = usb_deadline(20);
    while ((d->opts1 & OWN) && !usb_expired(dl)) ;
    memcpy(r->txb[r->txi], f, len);
    d->lo = (u32)r->txb[r->txi]; d->hi = 0; d->opts2 = 0;
    __asm__ volatile("" ::: "memory");
    d->opts1 = OWN | (1u << 29) | (1u << 28) | (r->txi == NT - 1 ? EOR : 0) | (len & 0xFFFF);
    r->txi = (r->txi + 1) % NT;
    outb(r->io + 0x38, 0x40);                                       /* envoi demandé */
    return 0;
}
static void r69_poll(struct netif *n) {
    struct r69 *r = n->priv;
    for (int k = 0; k < NR; k++) {
        struct desc *d = &r->rx[r->rxi];
        u32 o = d->opts1;
        if (o & OWN) break;
        int len = o & 0x3FFF;
        if ((o & (1u << 29)) && (o & (1u << 28)) && !(o & (1u << 21)) && len > 18) net_rx(n, r->rxb[r->rxi], len - 4);
        d->opts2 = 0;
        __asm__ volatile("" ::: "memory");
        d->opts1 = OWN | (r->rxi == NR - 1 ? EOR : 0) | 2048;
        r->rxi = (r->rxi + 1) % NR;
    }
    outw(r->io + 0x3E, 0xFFFF);
}
int rtl8169_probe(int b, int dv, int f, u32 id) {
    u16 dev = id >> 16;
    if (dev != 0x8161 && dev != 0x8167 && dev != 0x8168 && dev != 0x8169 && dev != 0x8136 && dev != 0x2502 && dev != 0x2600) return 0;
    int io = io_bar(b, dv, f);
    if (!io) return 0;
    pci_write16(b, dv, f, 4, pci_read16(b, dv, f, 4) | 5);
    struct r69 *r = kalloc_try(sizeof *r);
    if (!r) return 0;
    r->io = io;
    sprintf(r->name, "Realtek RTL%04x", dev == 0x8136 ? 0x8101 : dev == 0x8168 ? 0x8111 : dev);
    u8 mac[6];
    for (int i = 0; i < 6; i++) mac[i] = inb(io + i);
    outb(io + 0x37, 0x10);
    u64 dl = usb_deadline(100);
    while ((inb(io + 0x37) & 0x10) && !usb_expired(dl)) ;
    r->rx = dma_alloc(NR * 16, 256); r->tx = dma_alloc(NT * 16, 256);
    if (!r->rx || !r->tx) return 0;
    for (int i = 0; i < NR; i++) {
        r->rxb[i] = dma_alloc(2048, 16); if (!r->rxb[i]) return 0;
        r->rx[i].lo = (u32)r->rxb[i]; r->rx[i].opts1 = OWN | (i == NR - 1 ? EOR : 0) | 2048;
    }
    for (int i = 0; i < NT; i++) { r->txb[i] = dma_alloc(2048, 16); if (!r->txb[i]) return 0; }
    r->tx[NT - 1].opts1 = EOR;
    outb(io + 0x50, 0xC0);                                          /* déverrouille la configuration */
    outw(io + 0xE0, inw(io + 0xE0) & ~(3u << 5));                   /* pas de VLAN ni de somme de contrôle matérielle */
    outw(io + 0xDA, 2047);                                          /* taille maximale reçue */
    outb(io + 0xEC, 0x3F);                                          /* seuil d'envoi */
    outl(io + 0x20, (u32)r->tx); outl(io + 0x24, 0);
    outl(io + 0xE4, (u32)r->rx); outl(io + 0xE8, 0);
    outb(io + 0x37, 0x0C);                                          /* réception et envoi */
    outl(io + 0x40, 0x03000700);
    outl(io + 0x44, 0x0000E70E);
    outl(io + 0x08, 0xFFFFFFFF); outl(io + 0x0C, 0xFFFFFFFF);       /* multidiffusion */
    for (int i = 0; i < 6; i++) outb(io + i, mac[i]);
    outb(io + 0x50, 0x00);
    outw(io + 0x3C, 0);
    /* PHY : page 0, sortie de veille, négociation automatique relancée */
    outb(io + 0x6F, inb(io + 0x6F) | 0xC0);                         /* alimentation du PHY (8168) */
    r69_phy(io, 0x1F, 1, 0);
    int bmcr = r69_phy(io, 0, 0, 0);
    if (bmcr >= 0) r69_phy(io, 0, 1, (bmcr & ~(0x0800 | 0x0400)) | 0x1000 | 0x0200);
    net_log("%s : BMCR %04x, PHYstatus %02x", r->name, bmcr, inb(io + 0x6C));
    struct netif *n = net_register(r->name, "Ethernet");
    if (!n) return 0;
    memcpy(n->mac, mac, 6);
    n->link = r69_link; n->send = r69_send; n->poll = r69_poll; n->priv = r;
    net_log("%s : port %x", r->name, io);
    return 1;
}
