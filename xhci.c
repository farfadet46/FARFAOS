/* xhci.c - contrôleur USB 3 (xHCI), utilisé par interrogation (sans interruptions).
 * Anneaux de 64 TRB alignés sur 4 Ko (jamais à cheval sur une limite de 64 Ko). */
#include "usb.h"

#define RING_N 64
#define EV_N 256
#define XMAXSLOT 32

struct xtrb { volatile u32 p0, p1, st, ctl; };
struct xring { struct xtrb *t; int idx, cyc; };
struct xep {
    struct xring ring;
    int dci;
    volatile int done, cc;
    u32 last;                       /* adresse du TRB qui termine l'opération */
    u32 trb[3], len[3]; int ntrb;   /* pour calculer les octets réellement transférés */
    volatile u32 hit, residual;     /* TRB signalé par l'événement */
    int is_int; volatile int idone, icc; volatile u32 ires; int ilen;
};
struct xdev { int slot; u8 *in, *out; struct xep ep[32]; };
struct xhc {
    u32 base, op, rt, db;
    int csz, maxslots, nports, ppc;
    u32 *dcbaa;                     /* 64 bits par entrée : mot bas, mot haut */
    struct xring cmd;
    struct xtrb *ev; int ev_idx, ev_cyc;
    volatile int cmd_done, cmd_cc, cmd_slot; u32 cmd_trb;
    struct xdev *slots[XMAXSLOT + 1];
    struct usb_dev *port_dev[64];
    u8 port_fail[64], usb3[64];
    u64 next_scan;
    struct usb_hc *hc;
};
u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);
#define OP(h, r) MMIO32((h)->op + (r))
#define PORTSC(h, p) MMIO32((h)->op + 0x400 + 0x10 * ((p) - 1))
#define BARRIER() __asm__ volatile("" ::: "memory")

/* ---------- anneaux ---------- */
static int ring_init(struct xring *r) {
    r->t = dma_alloc(RING_N * 16, 4096);
    if (!r->t) return 0;
    r->idx = 0; r->cyc = 1;
    r->t[RING_N - 1].p0 = (u32)r->t;
    r->t[RING_N - 1].ctl = (6 << 10) | 2;            /* lien vers le début, bascule du bit de cycle */
    return 1;
}
static u32 ring_put(struct xring *r, u32 p0, u32 p1, u32 st, u32 ctl) {
    struct xtrb *t = &r->t[r->idx];
    t->p0 = p0; t->p1 = p1; t->st = st;
    BARRIER();
    t->ctl = (ctl & ~1u) | r->cyc;
    u32 a = (u32)t;
    if (++r->idx == RING_N - 1) {                    /* TRB de lien : prend le bit « chaîne » du TRB précédent */
        struct xtrb *l = &r->t[RING_N - 1];
        l->ctl = (6 << 10) | 2 | (ctl & 0x10) | r->cyc;
        r->idx = 0; r->cyc ^= 1;
    }
    return a;
}

/* ---------- événements ---------- */
static void events(struct xhc *h) {
    int n = 0;
    for (;;) {
        struct xtrb *e = &h->ev[h->ev_idx];
        u32 ctl = e->ctl;
        if ((ctl & 1) != (u32)h->ev_cyc) break;
        u32 type = (ctl >> 10) & 63, cc = e->st >> 24;
        if (type == 33) {                            /* fin d'une commande */
            if (e->p0 == h->cmd_trb) { h->cmd_cc = cc; h->cmd_slot = ctl >> 24; h->cmd_done = 1; }
        } else if (type == 32) {                     /* fin d'un transfert */
            int slot = ctl >> 24, dci = (ctl >> 16) & 31;
            struct xdev *x = slot <= XMAXSLOT ? h->slots[slot] : NULL;
            if (x) {
                struct xep *ep = &x->ep[dci];
                if (ep->is_int) { ep->icc = cc; ep->ires = e->st & 0xFFFFFF; ep->idone = 1; }
                else if (!ep->done) {
                    if (cc == 13) { ep->hit = e->p0; ep->residual = e->st & 0xFFFFFF; }
                    if (e->p0 == ep->last || (cc != 1 && cc != 13) || (cc == 13 && dci != 1)) {
                        if (cc != 13) { ep->hit = e->p0; ep->residual = e->st & 0xFFFFFF; }
                        ep->cc = cc; ep->done = 1;
                    }
                }
            }
        }
        /* type 34 (changement d'état d'un port) : les ports sont relus régulièrement */
        if (++h->ev_idx == EV_N) { h->ev_idx = 0; h->ev_cyc ^= 1; }
        n++;
    }
    if (n) {
        u32 rt = h->rt + 0x20;
        MMIO32(rt + 0x18) = (u32)&h->ev[h->ev_idx] | 8;   /* ERDP, efface « occupé » */
        MMIO32(rt + 0x1C) = 0;
    }
}

static int command(struct xhc *h, u32 p0, u32 st, u32 ctl) {
    h->cmd_done = 0;
    h->cmd_trb = ring_put(&h->cmd, p0, 0, st, ctl);
    MMIO32(h->db) = 0;
    u64 dl = usb_deadline(2000);
    while (!h->cmd_done) { events(h); if (usb_expired(dl)) { usb_log("xHCI : commande %d sans reponse", (ctl >> 10) & 63); return -1; } }
    return h->cmd_cc;
}

/* ---------- contextes ---------- */
static u32 *ctx(struct xhc *h, u8 *base, int i) { return (u32 *)(base + i * h->csz); }
static void in_clear(struct xhc *h, struct xdev *x) { memset(x->in, 0, 33 * h->csz); }

static int ep_state(struct xhc *h, struct xdev *x, int dci) { return ctx(h, x->out, dci)[0] & 7; }

/* remet en marche un point d'accès arrêté (STALL, erreur ou délai dépassé) */
static void ep_recover(struct xhc *h, struct xdev *x, int dci) {
    int st = ep_state(h, x, dci);
    if (st == 2 || st == 4) command(h, 0, 0, (14 << 10) | (x->slot << 24) | (dci << 16));      /* Reset Endpoint */
    else if (st == 1) command(h, 0, 0, (15 << 10) | (x->slot << 24) | (dci << 16));            /* Stop Endpoint */
    struct xring *r = &x->ep[dci].ring;
    command(h, (u32)&r->t[r->idx] | r->cyc, 0, (16 << 10) | (x->slot << 24) | (dci << 16));   /* Set TR Dequeue */
}

static int wait_ep(struct xhc *h, struct xep *ep, int ms) {
    u64 dl = usb_deadline(ms);
    while (!ep->done) { events(h); if (usb_expired(dl)) return USB_ERR_TIMEOUT; }
    return 0;
}

/* ---------- opérations ---------- */
static int x_new_dev(struct usb_dev *d) {
    struct xhc *h = d->hc->priv;
    if (command(h, 0, 0, 9 << 10) != 1) return -1;           /* Enable Slot */
    int slot = h->cmd_slot;
    if (slot < 1 || slot > XMAXSLOT) return -1;
    struct xdev *x = kalloc_try(sizeof *x);
    if (!x) return -1;
    memset(x, 0, sizeof *x);
    x->slot = slot;
    x->out = dma_alloc(32 * h->csz, 4096);
    x->in = dma_alloc(33 * h->csz, 4096);
    if (!x->out || !x->in || !ring_init(&x->ep[1].ring)) { dma_free(x->out); dma_free(x->in); kfree(x); command(h, 0, 0, (10 << 10) | (slot << 24)); return -1; }
    x->ep[1].dci = 1;
    h->slots[slot] = x;
    d->hcd = x; d->addr = slot;
    h->dcbaa[slot * 2] = (u32)x->out; h->dcbaa[slot * 2 + 1] = 0;
    in_clear(h, x);
    ctx(h, x->in, 0)[1] = 3;                                 /* ajoute le contexte du créneau et EP0 */
    u32 *sc = ctx(h, x->in, 1);
    sc[0] = d->route | (d->speed << 20) | (1u << 27);
    sc[1] = d->root_port << 16;
    if (d->tt_hub && d->tt_hub->hcd) sc[2] = ((struct xdev *)d->tt_hub->hcd)->slot | (d->tt_port << 8);
    u32 *e0 = ctx(h, x->in, 2);
    e0[1] = (3 << 1) | (4 << 3) | ((u32)d->mps0 << 16);
    e0[2] = (u32)x->ep[1].ring.t | 1;
    e0[4] = 8;
    int cc = command(h, (u32)x->in, 0, (11 << 10) | (slot << 24));   /* Address Device */
    if (cc != 1) { usb_log("xHCI : Address Device code %d", cc); return -1; }
    mdelay(2);
    return 0;
}

static int x_set_mps0(struct usb_dev *d, int mps) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    in_clear(h, x);
    ctx(h, x->in, 0)[1] = 2;
    u32 *e0 = ctx(h, x->in, 2);
    memcpy(e0, ctx(h, x->out, 1), 32);
    e0[1] = (e0[1] & 0xFFFF) | ((u32)mps << 16);
    return command(h, (u32)x->in, 0, (13 << 10) | (x->slot << 24)) == 1 ? 0 : -1;    /* Evaluate Context */
}

static int x_control(struct usb_dev *d, const u8 *s, void *data, int len, int ms) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    struct xep *ep = &x->ep[1];
    int in = s[0] & 0x80;
    ep->done = 0; ep->hit = 0; ep->residual = 0;
    u32 p0 = s[0] | s[1] << 8 | s[2] << 16 | (u32)s[3] << 24, p1 = s[4] | s[5] << 8 | s[6] << 16 | (u32)s[7] << 24;
    u32 trt = len ? (in ? 3 : 2) : 0;
    ring_put(&ep->ring, p0, p1, 8, (2 << 10) | (1 << 6) | (trt << 16));          /* Setup (données immédiates) */
    u32 dtrb = 0;
    if (len) dtrb = ring_put(&ep->ring, (u32)data, 0, len, (3 << 10) | (1 << 2) | (in ? 1 << 16 : 0));   /* Data, ISP */
    ep->last = ring_put(&ep->ring, 0, 0, 0, (4 << 10) | (1 << 5) | ((len && in) ? 0 : 1 << 16));   /* Status, IOC */
    BARRIER();
    MMIO32(h->db + 4 * x->slot) = 1;
    int r = wait_ep(h, ep, ms);
    if (r < 0 || (ep->cc != 1 && ep->cc != 13)) {
        int cc = ep->cc;
        ep_recover(h, x, 1);
        return r < 0 ? r : cc == 6 ? USB_ERR_STALL : USB_ERR;
    }
    if (len && ep->hit == dtrb) return len - ep->residual;
    return len;
}

static int dci_of(struct usb_ep *e) { return (e->addr & 15) * 2 + ((e->addr & 0x80) ? 1 : 0); }

static int x_config_eps(struct usb_dev *d, struct usb_ep *eps, int n) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    in_clear(h, x);
    u32 *icc = ctx(h, x->in, 0);
    icc[1] = 1;
    int maxdci = 1;
    for (int i = 0; i < n; i++) {
        int dci = dci_of(&eps[i]);
        struct xep *ep = &x->ep[dci];
        if (!ep->ring.t && !ring_init(&ep->ring)) return -1;
        ep->dci = dci;
        ep->is_int = eps[i].type == 3;
        eps[i].hc = ep;
        icc[1] |= 1u << dci;
        if (dci > maxdci) maxdci = dci;
        u32 *c = ctx(h, x->in, dci + 1);
        int in = eps[i].addr & 0x80;
        u32 type = eps[i].type == 2 ? (in ? 6 : 2) : (in ? 7 : 3);
        u32 iv = 0;
        if (eps[i].type == 3) {
            if (d->speed >= USB_HS) iv = eps[i].interval ? eps[i].interval - 1 : 0;
            else { u32 f = eps[i].interval * 8; iv = 0; while ((2u << iv) <= f && iv < 10) iv++; if (iv < 3) iv = 3; }
            if (iv > 15) iv = 15;
        }
        c[0] = iv << 16;
        c[1] = (3 << 1) | (type << 3) | ((u32)eps[i].mps << 16);
        c[2] = (u32)ep->ring.t | 1;
        c[4] = eps[i].mps | (eps[i].type == 3 ? (u32)eps[i].mps << 16 : 0);
    }
    u32 *sc = ctx(h, x->in, 1);
    memcpy(sc, ctx(h, x->out, 0), 32);
    sc[3] = 0;
    int ce = (sc[0] >> 27) & 31;
    if (maxdci > ce) ce = maxdci;
    sc[0] = (sc[0] & 0x07FFFFFF) | ((u32)ce << 27);
    int cc = command(h, (u32)x->in, 0, (12 << 10) | (x->slot << 24));            /* Configure Endpoint */
    if (cc != 1) usb_log("xHCI : Configure Endpoint code %d", cc);
    return cc == 1 ? 0 : -1;
}

static int x_set_hub(struct usb_dev *d, int nports, int ttt, int mtt) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    in_clear(h, x);
    ctx(h, x->in, 0)[1] = 1;
    u32 *sc = ctx(h, x->in, 1);
    memcpy(sc, ctx(h, x->out, 0), 32);
    sc[3] = 0;
    sc[0] |= (1u << 26) | (mtt ? 1u << 25 : 0);
    sc[1] = (sc[1] & 0x00FFFFFF) | ((u32)nports << 24);
    if (d->speed == USB_HS) sc[2] = (sc[2] & ~(3u << 16)) | ((u32)ttt << 16);
    int cc = command(h, (u32)x->in, 0, (12 << 10) | (x->slot << 24));
    return cc == 1 ? 0 : -1;
}

static int x_bulk(struct usb_dev *d, struct usb_ep *e, void *buf, int len, int ms) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    struct xep *ep = e->hc;
    if (!ep) return USB_ERR;
    ep->done = 0; ep->hit = 0; ep->residual = 0; ep->ntrb = 0;
    u32 a = (u32)buf; int left = len;
    do {
        u32 n = MIN((u32)left, 0x10000 - (a & 0xFFFF));
        int last = (int)n == left;
        u32 t = ring_put(&ep->ring, a, 0, n, (1 << 10) | (1 << 2) | (last ? 1 << 5 : 1 << 4));
        if (ep->ntrb < 3) { ep->trb[ep->ntrb] = t; ep->len[ep->ntrb] = n; ep->ntrb++; }
        if (last) ep->last = t;
        a += n; left -= n;
    } while (left > 0);
    BARRIER();
    MMIO32(h->db + 4 * x->slot) = ep->dci;
    int r = wait_ep(h, ep, ms);
    if (r < 0 || (ep->cc != 1 && ep->cc != 13)) {
        int cc = ep->cc;
        ep_recover(h, x, ep->dci);
        if (r < 0) usb_log("xHCI : delai depasse (EP %d)", ep->dci);
        return r < 0 ? r : cc == 6 ? USB_ERR_STALL : USB_ERR;
    }
    if (ep->cc == 13) {                              /* paquet court : octets avant le TRB concerné + reçu */
        u32 got = 0;
        for (int i = 0; i < ep->ntrb; i++) {
            if (ep->trb[i] == ep->hit) { got += ep->len[i] - ep->residual; break; }
            got += ep->len[i];
        }
        return got;
    }
    return len;
}

static int x_int_submit(struct usb_dev *d, struct usb_ep *e, void *buf, int len) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    struct xep *ep = e->hc;
    if (!ep) return -1;
    ep->idone = 0; ep->ilen = len; ep->is_int = 1;              /* aussi pour un « bulk » interrogé (réseau USB) */
    ring_put(&ep->ring, (u32)buf, 0, len, (1 << 10) | (1 << 2) | (1 << 5));
    BARRIER();
    MMIO32(h->db + 4 * x->slot) = ep->dci;
    return 0;
}
static int x_int_check(struct usb_dev *d, struct usb_ep *e) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    struct xep *ep = e->hc;
    if (!ep) return -2;
    events(h);
    if (!ep->idone) return -1;
    ep->idone = 0;
    if (ep->icc == 1 || ep->icc == 13) return ep->ilen - ep->ires;
    ep_recover(h, x, ep->dci);
    return -2;
}
static int x_clear_halt(struct usb_dev *d, struct usb_ep *e) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    struct xep *ep = e->hc;
    if (ep) ep_recover(h, x, ep->dci);
    return usb_control(d, 0x02, 1, 0, e->addr, NULL, 0);    /* CLEAR_FEATURE(ENDPOINT_HALT) */
}

static void x_free_dev(struct usb_dev *d) {
    struct xhc *h = d->hc->priv; struct xdev *x = d->hcd;
    if (!x) return;
    command(h, 0, 0, (10 << 10) | (x->slot << 24));          /* Disable Slot */
    h->dcbaa[x->slot * 2] = 0;
    h->slots[x->slot] = NULL;
    for (int i = 0; i < 32; i++) dma_free(x->ep[i].ring.t);
    dma_free(x->in); dma_free(x->out);
    kfree(x);
    d->hcd = NULL;
}

/* ---------- ports racine ---------- */
#define PS_NEUTRAL 0x4F00FFE9u                       /* bits à réécrire tels quels */
#define PS_CHANGES 0x00FE0000u
static void port_clear(struct xhc *h, int p) { u32 v = PORTSC(h, p); PORTSC(h, p) = (v & PS_NEUTRAL & ~2u) | (v & PS_CHANGES); }

static int port_reset(struct xhc *h, int p) {
    u32 v = PORTSC(h, p);
    PORTSC(h, p) = (v & PS_NEUTRAL & ~2u) | (1 << 4);       /* PR */
    u64 dl = usb_deadline(500);
    while (!(PORTSC(h, p) & (1 << 21))) if (usb_expired(dl)) break;   /* PRC */
    mdelay(20);
    port_clear(h, p);
    return (PORTSC(h, p) & 3) == 3;
}

static void x_poll(struct usb_hc *hc) {
    struct xhc *h = hc->priv;
    events(h);
    if (!usb_expired(h->next_scan)) return;
    h->next_scan = usb_deadline(200);
    for (int p = 1; p <= h->nports && p < 64; p++) {
        u32 v = PORTSC(h, p);
        int con = v & 1;
        if (v & PS_CHANGES) port_clear(h, p);
        if (!con) {
            h->port_fail[p] = 0;
            if (h->port_dev[p]) { usb_detach(h->port_dev[p]); h->port_dev[p] = NULL; }
            continue;
        }
        if (h->port_dev[p] && (v & (1 << 17))) {            /* débranché puis rebranché très vite */
            usb_detach(h->port_dev[p]); h->port_dev[p] = NULL;
        }
        if (h->port_dev[p] || h->port_fail[p]) continue;
        mdelay(100);                                         /* stabilisation (norme USB) */
        v = PORTSC(h, p);
        if (!(v & 1)) continue;
        if (!(v & 2) && !port_reset(h, p)) {
            /* port USB 3 sans liaison : le périphérique USB 2 est sur le port jumeau */
            if (h->usb3[p]) continue;
            h->port_fail[p] = 1; usb_log("xHCI port %d : reinitialisation impossible", p); continue;
        }
        v = PORTSC(h, p);
        int speed = (v >> 10) & 15;
        mdelay(10);
        h->port_dev[p] = usb_attach(hc, NULL, p, speed);
        if (!h->port_dev[p]) h->port_fail[p] = 1;
    }
}

static const struct usb_hc_ops xops = {
    x_new_dev, x_set_mps0, x_control, x_config_eps, x_set_hub, x_bulk, x_int_submit, x_int_check, x_clear_halt, x_free_dev, x_poll
};

/* ---------- démarrage du contrôleur ---------- */
int xhci_probe(int b, int d, int f) {
    u32 base = pci_bar_mmio(b, d, f, 0x10);
    if (!base) { usb_log("xHCI %d:%d.%d : registres inaccessibles", b, d, f); return 0; }
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 6);     /* mémoire + maître du bus */
    u32 id = pci_read32(b, d, f, 0);
    if ((id & 0xFFFF) == 0x8086) {                           /* Intel 7 à 9 : ports USB vers le xHCI */
        u16 dev = id >> 16;
        if (dev == 0x1E31 || dev == 0x8C31 || dev == 0x9C31 || dev == 0x9CB1 || dev == 0x8CB1 || dev == 0x8D31) {
            pci_write32(b, d, f, 0xD8, pci_read32(b, d, f, 0xDC));
            pci_write32(b, d, f, 0xD0, pci_read32(b, d, f, 0xD4));
            usb_log("xHCI Intel %04x : ports bascules", dev);
        }
    }
    struct xhc *h = kalloc_try(sizeof *h);
    if (!h) return 0;
    memset(h, 0, sizeof *h);
    h->base = base;
    h->op = base + (MMIO32(base) & 0xFF);
    u32 hcs1 = MMIO32(base + 4), hcs2 = MMIO32(base + 8), hcc = MMIO32(base + 0x10);
    h->db = base + (MMIO32(base + 0x14) & ~3u);
    h->rt = base + (MMIO32(base + 0x18) & ~0x1Fu);
    h->csz = (hcc & 4) ? 64 : 32;
    h->nports = hcs1 >> 24;
    h->ppc = (hcc >> 3) & 1;
    h->maxslots = MIN(hcs1 & 0xFF, XMAXSLOT);
    /* capacités étendues : reprise au BIOS, protocoles des ports */
    u32 x = (hcc >> 16) << 2;
    for (int guard = 0; x && guard < 64; guard++) {
        u32 ca = base + x, v = MMIO32(ca);
        if ((v & 0xFF) == 1) {
            MMIO32(ca) = v | (1u << 24);
            u64 dl = usb_deadline(1000);
            while ((MMIO32(ca) & (1u << 16)) && !usb_expired(dl)) mdelay(1);
            if (MMIO32(ca) & (1u << 16)) { usb_log("xHCI : le BIOS ne rend pas la main, on force"); MMIO32(ca) &= ~(1u << 16); }
            u32 c = MMIO32(ca + 4);
            c &= ~((7u << 1) | (0xFFu << 5) | (7u << 17));
            MMIO32(ca + 4) = c | (7u << 29);
        } else if ((v & 0xFF) == 2) {
            u32 off = MMIO32(ca + 8) & 0xFF, cnt = (MMIO32(ca + 8) >> 8) & 0xFF;
            if ((v >> 24) == 3) for (u32 p = off; p < off + cnt && p < 64; p++) h->usb3[p] = 1;
        }
        u32 nx = (v >> 8) & 0xFF;
        x = nx ? x + nx * 4 : 0;
    }
    /* arrêt puis réinitialisation */
    OP(h, 0) &= ~1u;
    u64 dl = usb_deadline(100);
    while (!(OP(h, 4) & 1) && !usb_expired(dl));
    OP(h, 0) |= 2;
    dl = usb_deadline(1000);
    while ((OP(h, 0) & 2) || (OP(h, 4) & (1 << 11))) if (usb_expired(dl)) { usb_log("xHCI : reinitialisation impossible"); return 0; }
    mdelay(10);
    OP(h, 0x38) = h->maxslots;
    h->dcbaa = dma_alloc((XMAXSLOT + 1) * 8, 4096);
    if (!h->dcbaa) return 0;
    u32 nsp = ((hcs2 >> 27) & 0x1F) | (((hcs2 >> 21) & 0x1F) << 5);
    if (nsp) {
        u32 ps = (OP(h, 8) & 0xFFFF) << 12;
        u32 *arr = dma_alloc(nsp * 8, 4096);
        if (!arr) return 0;
        for (u32 i = 0; i < nsp; i++) { void *pg = dma_alloc(ps, ps); if (!pg) return 0; arr[i * 2] = (u32)pg; }
        h->dcbaa[0] = (u32)arr;
    }
    OP(h, 0x30) = (u32)h->dcbaa; OP(h, 0x34) = 0;
    if (!ring_init(&h->cmd)) return 0;
    OP(h, 0x18) = (u32)h->cmd.t | 1; OP(h, 0x1C) = 0;
    h->ev = dma_alloc(EV_N * 16, 4096);
    u32 *erst = dma_alloc(64, 64);
    if (!h->ev || !erst) return 0;
    erst[0] = (u32)h->ev; erst[1] = 0; erst[2] = EV_N;
    h->ev_cyc = 1;
    u32 ir = h->rt + 0x20;
    MMIO32(ir + 8) = 1;                                       /* ERSTSZ */
    MMIO32(ir + 0x18) = (u32)h->ev; MMIO32(ir + 0x1C) = 0;    /* ERDP */
    MMIO32(ir + 0x10) = (u32)erst; MMIO32(ir + 0x14) = 0;     /* ERSTBA */
    OP(h, 0) |= 1;                                            /* en marche */
    dl = usb_deadline(100);
    while ((OP(h, 4) & 1) && !usb_expired(dl));
    if (h->ppc) for (int p = 1; p <= h->nports; p++) { u32 v = PORTSC(h, p); if (!(v & (1 << 9))) PORTSC(h, p) = (v & PS_NEUTRAL & ~2u) | (1 << 9); }
    mdelay(20);
    h->hc = usb_register_hc(&xops, "xHCI", h);
    usb_log("xHCI %d:%d.%d : %d ports, %d creneaux, contextes %d o", b, d, f, h->nports, h->maxslots, h->csz);
    return h->hc != NULL;
}
