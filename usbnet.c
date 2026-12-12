/* usbnet.c - partage de connexion d'un téléphone par USB : RNDIS (Android) et CDC Ethernet (ECM).
 * Le téléphone reste en Wi-Fi ou en 4G/5G ; FarfaOS le voit comme une carte Ethernet. */
#include "usb.h"
#include "net.h"

struct unet {
    struct usb_dev *d;
    struct usb_ep in, out;
    int rndis, ctrl_if, data_if;
    u8 *rx; int rxlen;
    u8 *tx;
    u32 reqid;
    struct netif *nif;
    char name[48];
};

static void w32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static u32 r32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

/* ---------- RNDIS : messages de contrôle ---------- */
static int rndis_cmd(struct unet *u, u8 *msg, int len, u8 *resp, int rmax) {
    struct usb_dev *d = u->d;
    int sr = usb_control(d, 0x21, 0, 0, u->ctrl_if, msg, len);
    if (sr < 0) { usb_log("RNDIS : envoi %d refuse (%d)", msg[0], sr); return -1; }
    u32 want = msg[8] | msg[9] << 8 | msg[10] << 16 | (u32)msg[11] << 24;
    for (int tries = 0; tries < 50; tries++) {
        int n = usb_control(d, 0xA1, 1, 0, u->ctrl_if, resp, rmax);
        if (n >= 16) {
            u32 id = resp[8] | resp[9] << 8 | resp[10] << 16 | (u32)resp[11] << 24;
            if (id == want) return n;
        }
        mdelay(10);
    }
    return -1;
}

static int rndis_setup(struct unet *u, u8 *mac) {
    u8 *m = dma_alloc(1024, 64), *r = dma_alloc(1024, 64);
    if (!m || !r) { dma_free(m); dma_free(r); return 0; }
    int ok = 0;
    memset(m, 0, 64);
    w32(m, 2); w32(m + 4, 24); w32(m + 8, ++u->reqid); w32(m + 12, 1); w32(m + 16, 0); w32(m + 20, 16384);
    if (rndis_cmd(u, m, 24, r, 1024) < 16 || r32(r + 12) != 0) { usb_log("RNDIS : initialisation refusee"); goto out; }
    memset(m, 0, 128);                                              /* adresse MAC (tampon de 48 octets, comme Linux) */
    w32(m, 4); w32(m + 4, 76); w32(m + 8, ++u->reqid); w32(m + 12, 0x01010101); w32(m + 16, 48); w32(m + 20, 20);
    int n = rndis_cmd(u, m, 76, r, 1024);
    if (n < 24 || r32(r + 12) != 0) { usb_log("RNDIS : adresse MAC inconnue (%d, %x, %x)", n, n >= 16 ? r32(r + 12) : 0, n >= 4 ? r32(r) : 0); goto out; }
    u32 bl = r32(r + 16), off = r32(r + 20) + 8;
    if (bl < 6 || off + 6 > (u32)n) goto out;
    memcpy(mac, r + off, 6);
    memset(m, 0, 64);                                               /* filtre : moi, diffusion, multidiffusion */
    w32(m, 5); w32(m + 4, 32); w32(m + 8, ++u->reqid); w32(m + 12, 0x0001010E); w32(m + 16, 4); w32(m + 20, 20); w32(m + 28, 0x0F);
    if (rndis_cmd(u, m, 32, r, 1024) < 16 || r32(r + 12) != 0) { usb_log("RNDIS : filtre refuse"); goto out; }
    ok = 1;
out:
    dma_free(m); dma_free(r);
    return ok;
}

/* ---------- interface réseau ---------- */
static int un_link(struct netif *n) { (void)n; return 1; }
static int un_send(struct netif *n, const void *f, int len) {
    struct unet *u = n->priv;
    int tl = len;
    if (u->rndis) {
        memset(u->tx, 0, 44);
        w32(u->tx, 1); w32(u->tx + 4, 44 + len); w32(u->tx + 8, 36); w32(u->tx + 12, len);
        memcpy(u->tx + 44, f, len); tl = 44 + len;
    } else memcpy(u->tx, f, len);
    if (tl % u->out.mps == 0) u->tx[tl++] = 0;                      /* évite un paquet de taille exacte (pas de paquet vide) */
    if (u->rndis && tl != 44 + len) w32(u->tx + 4, tl);
    return u->d->hc->ops->bulk(u->d, &u->out, u->tx, tl, 200) < 0 ? -1 : 0;
}
static void un_poll(struct netif *n) {
    struct unet *u = n->priv;
    if (!u->d || !u->d->used) return;
    for (int k = 0; k < 8; k++) {
        int got = u->d->hc->ops->int_check(u->d, &u->in);
        if (got == -1) return;                                      /* rien de nouveau */
        if (got > 0) {
            if (!u->rndis) net_rx(n, u->rx, got);
            else {
                int p = 0;
                while (p + 44 <= got) {                             /* un ou plusieurs paquets RNDIS */
                    u32 t = r32(u->rx + p), ml = r32(u->rx + p + 4);
                    if (t != 1 || ml < 44 || p + (int)ml > got) break;
                    u32 off = r32(u->rx + p + 8) + 8, dl = r32(u->rx + p + 12);
                    if (off + dl <= ml) net_rx(n, u->rx + p + off, dl);
                    p += ml;
                }
            }
        }
        u->d->hc->ops->int_submit(u->d, &u->in, u->rx, u->rxlen);
    }
}

int usbnet_init(struct usb_dev *d, const u8 *cfg, int len) {
    struct unet *u = kalloc_try(sizeof *u);
    if (!u) return 0;
    memset(u, 0, sizeof *u);
    u->d = d; u->ctrl_if = -1; u->data_if = -1;
    int cur = -1, alt = 0, cur_alt = 0, mac_idx = 0;
    for (int i = 0; i < len && cfg[i]; i += cfg[i]) {
        const u8 *p = cfg + i;
        if (p[1] == 4) {
            cur = p[2]; cur_alt = p[3];
            u8 c = p[5], s = p[6], pr = p[7];
            if ((c == 2 && s == 2 && pr == 0xFF) || (c == 0xE0 && s == 1 && pr == 3) || (c == 0xEF && s == 4 && pr == 1)) { u->rndis = 1; u->ctrl_if = cur; }
            else if (c == 2 && s == 6) u->ctrl_if = cur;
            if (c == 0x0A && u->data_if < 0) { u->data_if = cur; }
        } else if (p[1] == 0x24 && p[2] == 0x0F && cur == u->ctrl_if) mac_idx = p[3];   /* CDC : descripteur Ethernet */
        else if (p[1] == 5 && cur == u->data_if && (p[3] & 3) == 2) {
            struct usb_ep *e = (p[2] & 0x80) ? &u->in : &u->out;
            if (!e->addr) { e->addr = p[2]; e->type = 2; e->mps = (p[4] | p[5] << 8) & 0x7FF; e->interval = p[6]; alt = cur_alt; }
        }
    }
    if (u->ctrl_if < 0 || u->data_if < 0 || !u->in.addr || !u->out.addr) { usb_log("partage USB : interfaces incompletes"); kfree(u); return 0; }
    struct usb_ep eps[2] = { u->in, u->out };
    if (alt) usb_control(d, 0x01, 11, 0, u->data_if, NULL, 0);     /* ECM : alternative 0 puis 1 (active les données) */
    if (alt) usb_control(d, 0x01, 11, alt, u->data_if, NULL, 0);
    if (d->hc->ops->config_eps(d, eps, 2) < 0) { kfree(u); return 0; }
    u->in.hc = eps[0].hc; u->out.hc = eps[1].hc;
    u8 mac[6] = { 0x02, 0x46, 0x41, 0x52, 0x46, 0x01 };
    if (u->rndis) {
        if (!rndis_setup(u, mac)) { kfree(u); return 0; }  /* adresse à utiliser de notre côté (comme Linux) */
    } else if (mac_idx) {
        u8 *s = dma_alloc(64, 64);
        if (s && usb_control(d, 0x80, 6, 0x0300 | mac_idx, 0x0409, s, 64) >= 26) {
            for (int i = 0; i < 6; i++) {
                int v = 0;
                for (int k = 0; k < 2; k++) {
                    u8 c = s[2 + 2 * (2 * i + k)];
                    v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
                }
                mac[i] = v;
            }
        }
        dma_free(s);
        usb_control(d, 0x21, 0x43, 0x0E, u->ctrl_if, NULL, 0);      /* filtre de paquets */
    }
    u->rxlen = u->rndis ? 16384 : 2048;
    u->rx = dma_alloc(u->rxlen, 4096); u->tx = dma_alloc(2048, 64);
    if (!u->rx || !u->tx) { kfree(u); return 0; }
    sprintf(u->name, "Partage USB (%s)", u->rndis ? "RNDIS" : "CDC");
    u->nif = net_register(u->name, "Partage de connexion USB");
    if (!u->nif) { kfree(u); return 0; }
    memcpy(u->nif->mac, mac, 6);
    u->nif->link = un_link; u->nif->send = un_send; u->nif->poll = un_poll; u->nif->priv = u;
    d->drv = u;
    d->hc->ops->int_submit(d, &u->in, u->rx, u->rxlen);
    usb_log("partage de connexion %s : %02x:%02x:%02x:%02x:%02x:%02x", u->rndis ? "RNDIS" : "CDC", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    strlcpy(d->name, u->name, sizeof d->name);
    return 1;
}

void usbnet_remove(struct usb_dev *d) {
    struct unet *u = d->drv;
    if (!u) return;
    net_unregister(u->nif);
    dma_free(u->rx); dma_free(u->tx);
    kfree(u); d->drv = NULL;
}
