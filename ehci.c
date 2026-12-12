/* ehci.c - contrôleur USB 2 (EHCI), interrogé sans interruptions.
 *
 * - liste asynchrone (QH + qTD) pour les transferts de contrôle et « bulk » ;
 * - liste périodique réduite à une chaîne de QH parcourue à chaque trame (1 ms) pour les
 *   points d'accès interruption (clavier, souris) ;
 * - transactions « split » pour les périphériques 12 et 1,5 Mbit/s placés derrière un
 *   concentrateur haute vitesse : c'est le cas de tous les ports des PC Intel à partir de 2010
 *   (concentrateur interne « rate matching hub ») ;
 * - sur les anciens chipsets à contrôleurs compagnons (UHCI/OHCI), les périphériques lents
 *   branchés directement sont rendus au compagnon (resté sous le contrôle du BIOS). */
#include "usb.h"

u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);
#define BARRIER() __asm__ volatile("" ::: "memory")

/* ---------- structures matérielles ---------- */
struct qtd {                    /* 32 octets (+ 20 pour les adresses 64 bits) */
    volatile u32 next, alt, token, buf[5], bufhi[5];
    u32 pad[3];
};
struct qh {                     /* 48 octets (+ 20) */
    volatile u32 link, ch, caps, cur;
    volatile u32 next, alt, token, buf[5], bufhi[5];
    u32 pad[11];
};
#define T_BIT 1u
#define TYPE_QH (1u << 1)
#define TK_ACTIVE 0x80
#define TK_HALTED 0x40
#define TK_ERRMASK 0x7C         /* arrêté, tampon, babble, transaction, micro-trame manquée */
#define PID_OUT 0
#define PID_IN 1
#define PID_SETUP 2

struct ehc {
    u32 cap, op;
    int nports, ppc, ncc, b, d, f;
    struct qh *ahead;           /* tête de la liste asynchrone */
    struct qh *phead;           /* tête de la chaîne périodique */
    u32 *frames;                /* liste des 1024 trames */
    struct qtd *dummy;          /* qTD inactif : fin anticipée après un paquet court */
    u8 addr_used[128];
    struct usb_dev *port_dev[16];
    u8 port_fail[16], port_comp[16];
    u64 next_scan;
};
struct eep {                    /* un point d'accès */
    struct qh *qh;
    struct qtd *td;             /* interruption : qTD unique */
    int periodic, mps, ilen;
};
struct edev { struct eep ep0; struct eep *eps[USB_MAXEP]; int neps; };

#define USBCMD(h)    MMIO32((h)->op + 0x00)
#define USBSTS(h)    MMIO32((h)->op + 0x04)
#define USBINTR(h)   MMIO32((h)->op + 0x08)
#define CTRLSEG(h)   MMIO32((h)->op + 0x10)
#define PERIODIC(h)  MMIO32((h)->op + 0x14)
#define ASYNC(h)     MMIO32((h)->op + 0x18)
#define CONFIGFLAG(h) MMIO32((h)->op + 0x40)
#define PORTSC(h, p) MMIO32((h)->op + 0x44 + 4 * ((p) - 1))
#define PS_W1C 0x2A             /* bits « écrire 1 pour effacer » : CSC, PEC, OCC */

/* ---------- QH ---------- */
static u32 speed_bits(int s) { return s == USB_HS ? 2 : s == USB_LS ? 1 : 0; }

static void qh_setup(struct usb_dev *d, struct qh *q, int epn, int mps, int control, int periodic) {
    u32 ch = (u32)d->addr | ((u32)(epn & 15) << 8) | (speed_bits(d->speed) << 12) | ((u32)mps << 16);
    if (control) ch |= 1u << 14;                            /* bascule DATA0/1 lue dans les qTD */
    if (control && d->speed != USB_HS) ch |= 1u << 27;      /* point d'accès de contrôle hors haute vitesse */
    if (!periodic) ch |= 4u << 28;                          /* relances NAK */
    u32 caps = 1u << 30;                                    /* 1 transaction par micro-trame */
    if (d->speed != USB_HS && d->tt_hub) caps |= ((u32)d->tt_port << 23) | ((u32)d->tt_hub->addr << 16);
    if (periodic) caps |= d->speed == USB_HS ? 0x01 : 0x1C01;   /* S-mask micro-trame 0 ; C-mask 2 à 4 (split) */
    q->ch = ch; q->caps = caps;
    q->cur = 0; q->next = T_BIT; q->alt = T_BIT; q->token = 0;
}

static void doorbell(struct ehc *h) {                       /* attend que le contrôleur ait oublié un QH retiré */
    if (!(USBCMD(h) & (1 << 5))) return;
    USBSTS(h) = 1 << 5;
    USBCMD(h) |= 1 << 6;
    u64 dl = usb_deadline(20);
    while (!(USBSTS(h) & (1 << 5)) && !usb_expired(dl)) udelay(5);
    USBSTS(h) = 1 << 5;
}
static void async_link(struct ehc *h, struct qh *q) {
    q->link = h->ahead->link; BARRIER();
    h->ahead->link = (u32)q | TYPE_QH;
}
static void periodic_link(struct ehc *h, struct qh *q) {
    q->link = h->phead->link; BARRIER();
    h->phead->link = (u32)q | TYPE_QH;
}
static void unlink(struct ehc *h, struct qh *q, int periodic) {
    struct qh *p = periodic ? h->phead : h->ahead;
    for (int guard = 0; guard < 4096; guard++) {
        u32 l = p->link;
        if (l & T_BIT) return;
        struct qh *n = (struct qh *)(l & ~31u);
        if (n == q) { p->link = q->link; break; }
        if (n == h->ahead) return;
        p = n;
    }
    BARRIER();
    if (periodic) mdelay(2); else doorbell(h);
}
/* remet un QH à l'état de repos (après une erreur, un délai dépassé ou un CLEAR_FEATURE) */
static void qh_reset(struct ehc *h, struct eep *e, int keep_toggle) {
    unlink(h, e->qh, e->periodic);
    u32 tog = keep_toggle ? (e->qh->token & 0x80000000u) : 0;
    e->qh->cur = 0; e->qh->next = T_BIT; e->qh->alt = T_BIT; e->qh->token = tog;
    BARRIER();
    if (e->periodic) periodic_link(h, e->qh); else async_link(h, e->qh);
}

/* ---------- qTD ---------- */
static void td_fill(struct qtd *t, u32 a, u32 n, int pid, int toggle, struct qtd *next, u32 alt, int ioc) {
    t->next = next ? (u32)next : T_BIT;
    t->alt = alt;
    t->buf[0] = a;
    for (int i = 1; i < 5; i++) t->buf[i] = (a & ~0xFFFu) + i * 0x1000;
    BARRIER();
    t->token = ((u32)toggle << 31) | (n << 16) | ((u32)ioc << 15) | (3u << 10) | ((u32)pid << 8) | TK_ACTIVE;
}
/* attend la fin d'une chaîne de qTD ; les qTD [df, dt[ portent les données.
 * Paquet court : en « bulk » le contrôleur saute au qTD factice (fin) ; en contrôle, à l'étape d'état. */
static int td_wait(struct ehc *h, struct eep *e, struct qtd *t, int n, const u32 *lens, int ms, int df, int dt) {
    u64 dl = usb_deadline(ms);
    for (;;) {
        int got = 0, i;
        for (i = 0; i < n; i++) {
            u32 tk = t[i].token;
            if (tk & TK_ACTIVE) break;
            if (tk & TK_ERRMASK) {
                int stall = (tk & TK_HALTED) && !(tk & 0x3C);
                qh_reset(h, e, !stall);
                return stall ? USB_ERR_STALL : USB_ERR;
            }
            if (i < df || i >= dt) continue;
            u32 left = (tk >> 16) & 0x7FFF;
            got += lens[i] - left;
            if (left) {
                if (dt == n) { qh_reset(h, e, 1); return got; }
                i = dt - 1;                                  /* étape d'état */
            }
        }
        if (i >= n) return got;
        if (usb_expired(dl)) { qh_reset(h, e, 1); return USB_ERR_TIMEOUT; }
        udelay(20);
    }
}

/* ---------- opérations ---------- */
static int e_control(struct usb_dev *d, const u8 *s, void *data, int len, int ms);

static int e_new_dev(struct usb_dev *d) {
    struct ehc *h = d->hc->priv;
    struct edev *x = kalloc_try(sizeof *x);
    if (!x) return -1;
    x->ep0.qh = dma_alloc(sizeof(struct qh), 64);
    if (!x->ep0.qh) { kfree(x); return -1; }
    d->hcd = x;
    int a = 0;
    for (int i = 1; i < 128; i++) if (!h->addr_used[i]) { a = i; break; }
    if (!a) return -1;
    d->addr = 0;
    qh_setup(d, x->ep0.qh, 0, d->mps0, 1, 0);
    async_link(h, x->ep0.qh);
    u8 s[8] = { 0x00, 5, (u8)a, 0, 0, 0, 0, 0 };                /* SET_ADDRESS */
    int r = e_control(d, s, NULL, 0, 1000);
    if (r < 0) { mdelay(20); r = e_control(d, s, NULL, 0, 1000); }
    if (r < 0) return -1;
    h->addr_used[a] = 1;
    d->addr = a;
    mdelay(10);
    x->ep0.qh->ch = (x->ep0.qh->ch & ~0x7Fu) | (u32)a;
    return 0;
}

static int e_set_mps0(struct usb_dev *d, int mps) {
    struct edev *x = d->hcd;
    x->ep0.qh->ch = (x->ep0.qh->ch & ~(0x7FFu << 16)) | ((u32)mps << 16);
    return 0;
}

static int e_control(struct usb_dev *d, const u8 *s, void *data, int len, int ms) {
    struct ehc *h = d->hc->priv; struct edev *x = d->hcd;
    int in = s[0] & 0x80;
    int ndata = len ? (len + 0x3FFF) / 0x4000 : 0;
    if (ndata > 4) return USB_ERR;
    struct qtd *t = dma_alloc(sizeof(struct qtd) * (ndata + 2) + 8, 32);
    u8 *setup = dma_alloc(8, 32);
    u8 *bounce = len ? dma_alloc(len, 64) : NULL;
    if (!t || !setup || (len && !bounce)) { dma_free(t); dma_free(setup); dma_free(bounce); return USB_ERR; }
    memcpy(setup, s, 8);
    if (len && !in) memcpy(bounce, data, len);
    u32 lens[6] = { 8 };
    struct qtd *st = &t[ndata + 1];
    td_fill(st, 0, 0, in && len ? PID_OUT : PID_IN, 1, NULL, T_BIT, 1);
    int tog = 1; u32 a = (u32)bounce; int left = len;
    for (int i = 0; i < ndata; i++) {
        u32 n = MIN((u32)left, 0x4000u);
        lens[i + 1] = n;
        td_fill(&t[i + 1], a, n, in ? PID_IN : PID_OUT, tog, i + 1 < ndata ? &t[i + 2] : st, (u32)st, 0);
        tog ^= ((n + d->mps0 - 1) / d->mps0) & 1;
        a += n; left -= n;
    }
    td_fill(&t[0], (u32)setup, 8, PID_SETUP, 0, ndata ? &t[1] : st, T_BIT, 0);
    BARRIER();
    x->ep0.qh->next = (u32)&t[0];
    int r = td_wait(h, &x->ep0, t, ndata + 2, lens, ms, 1, ndata + 1);
    if (r >= 0 && len && in) memcpy(data, bounce, r);
    dma_free(t); dma_free(setup); dma_free(bounce);
    return r;
}

static int e_config_eps(struct usb_dev *d, struct usb_ep *eps, int n) {
    struct ehc *h = d->hc->priv; struct edev *x = d->hcd;
    for (int i = 0; i < n && x->neps < USB_MAXEP; i++) {
        struct eep *e = kalloc_try(sizeof *e);
        if (!e) return -1;
        e->qh = dma_alloc(sizeof(struct qh), 64);
        if (!e->qh) { kfree(e); return -1; }
        e->periodic = eps[i].type == 3;
        e->mps = eps[i].mps ? eps[i].mps : 64;
        qh_setup(d, e->qh, eps[i].addr, e->mps, 0, e->periodic);
        e->td = dma_alloc(sizeof(struct qtd), 32);                 /* transferts « à la demande » (int_submit) */
        if (!e->td) { dma_free(e->qh); kfree(e); return -1; }
        if (e->periodic) periodic_link(h, e->qh); else async_link(h, e->qh);
        x->eps[x->neps++] = e;
        eps[i].hc = e;
    }
    return 0;
}

static int e_bulk(struct usb_dev *d, struct usb_ep *ue, void *buf, int len, int ms) {
    struct ehc *h = d->hc->priv;
    struct eep *e = ue->hc;
    if (!e) return USB_ERR;
    int in = ue->addr & 0x80;
    /* découpe en qTD : au plus 5 pages, en multiples de la taille de paquet */
    int ntd = 0; u32 a = (u32)buf; int left = len;
    u32 lens[16];
    struct qtd *t = dma_alloc(sizeof(struct qtd) * 16, 32);
    if (!t) return USB_ERR;
    do {
        u32 room = 0x5000 - (a & 0xFFF);
        room -= room % (u32)e->mps;
        u32 n = MIN((u32)left, room);
        if (ntd >= 16) { dma_free(t); return USB_ERR; }
        lens[ntd] = n;
        td_fill(&t[ntd], a, n, in ? PID_IN : PID_OUT, 0, NULL, (u32)h->dummy, 0);
        if (ntd) t[ntd - 1].next = (u32)&t[ntd];
        ntd++; a += n; left -= n;
    } while (left > 0);
    BARRIER();
    e->qh->next = (u32)&t[0];
    int r = td_wait(h, e, t, ntd, lens, ms, 0, ntd);
    dma_free(t);
    return r;
}

static int e_int_submit(struct usb_dev *d, struct usb_ep *ue, void *buf, int len) {
    (void)d;
    struct eep *e = ue->hc;
    if (!e || !e->td) return -1;
    e->ilen = len;
    td_fill(e->td, (u32)buf, len, PID_IN, 0, NULL, T_BIT, 0);
    BARRIER();
    e->qh->next = (u32)e->td;
    return 0;
}
static int e_int_check(struct usb_dev *d, struct usb_ep *ue) {
    struct ehc *h = d->hc->priv;
    struct eep *e = ue->hc;
    if (!e || !e->td) return -2;
    u32 tk = e->td->token;
    if (tk & TK_ACTIVE) return -1;
    if (tk & TK_ERRMASK) { qh_reset(h, e, 1); return -2; }
    return e->ilen - (int)((tk >> 16) & 0x7FFF);
}

static int e_clear_halt(struct usb_dev *d, struct usb_ep *ue) {
    struct ehc *h = d->hc->priv;
    struct eep *e = ue->hc;
    if (e) qh_reset(h, e, 0);                                /* reprend en DATA0 */
    return usb_control(d, 0x02, 1, 0, ue->addr, NULL, 0);
}

static void e_free_dev(struct usb_dev *d) {
    struct ehc *h = d->hc->priv; struct edev *x = d->hcd;
    if (!x) return;
    for (int i = 0; i < x->neps; i++) {
        struct eep *e = x->eps[i];
        unlink(h, e->qh, e->periodic);
        dma_free(e->qh); dma_free(e->td); kfree(e);
    }
    unlink(h, x->ep0.qh, 0);
    dma_free(x->ep0.qh);
    if (d->addr > 0 && d->addr < 128) h->addr_used[d->addr] = 0;
    kfree(x); d->hcd = NULL;
}

/* ---------- ports racine ---------- */
static void port_write(struct ehc *h, int p, u32 set, u32 clr) {
    u32 v = PORTSC(h, p);
    PORTSC(h, p) = ((v & ~PS_W1C) | set) & ~clr;           /* n'efface pas les bits W1C */
}
static void to_companion(struct ehc *h, int p, const char *why) {
    if (h->ncc) {
        port_write(h, p, 1u << 13, 0);
        usb_log("EHCI port %d : %s, confie au controleur compagnon", p, why);
    } else usb_log("EHCI port %d : %s, non pris en charge", p, why);
    h->port_comp[p] = 1;
}

static void e_poll(struct usb_hc *hc) {
    struct ehc *h = hc->priv;
    if (!usb_expired(h->next_scan)) return;
    h->next_scan = usb_deadline(200);
    for (int p = 1; p <= h->nports; p++) {
        u32 v = PORTSC(h, p);
        if (v & (1u << 13)) continue;                          /* confié au compagnon */
        int con = v & 1;
        if (v & PS_W1C) PORTSC(h, p) = v;                   /* acquitte les changements */
        if (!con) {
            h->port_fail[p] = 0; h->port_comp[p] = 0;
            if (h->port_dev[p]) { usb_detach(h->port_dev[p]); h->port_dev[p] = NULL; }
            continue;
        }
        if (h->port_dev[p] && (v & 2)) { usb_detach(h->port_dev[p]); h->port_dev[p] = NULL; }
        if (h->port_dev[p] || h->port_fail[p] || h->port_comp[p]) continue;
        mdelay(100);
        v = PORTSC(h, p);
        if (!(v & 1)) continue;
        if (((v >> 10) & 3) == 1) { to_companion(h, p, "peripherique 1,5 Mbit/s"); continue; }
        port_write(h, p, 1u << 8, 4u);                         /* réinitialisation (PE à 0) */
        mdelay(50);
        port_write(h, p, 0, 1u << 8);
        u64 dl = usb_deadline(5);
        while ((PORTSC(h, p) & (1u << 8)) && !usb_expired(dl)) udelay(50);
        mdelay(5);
        v = PORTSC(h, p);
        if (!(v & 1)) continue;
        if (!(v & 4)) { to_companion(h, p, "peripherique 12 Mbit/s"); continue; }
        mdelay(10);
        h->port_dev[p] = usb_attach(hc, NULL, p, USB_HS);
        if (!h->port_dev[p]) h->port_fail[p] = 1;
    }
}

static const struct usb_hc_ops eops = {
    e_new_dev, e_set_mps0, e_control, e_config_eps, NULL, e_bulk, e_int_submit, e_int_check, e_clear_halt, e_free_dev, e_poll
};

/* ---------- démarrage du contrôleur ---------- */
int ehci_probe(int b, int d, int f) {
    u32 base = pci_bar_mmio(b, d, f, 0x10);
    if (!base) { usb_log("EHCI %d:%d.%d : registres inaccessibles", b, d, f); return 0; }
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 6);      /* mémoire + maître du bus */
    u32 hcs = MMIO32(base + 4), hcc = MMIO32(base + 8);
    /* reprise au BIOS (capacité « legacy support » dans l'espace PCI) */
    int eecp = (hcc >> 8) & 0xFF;
    for (int guard = 0; eecp >= 0x40 && guard < 16; guard++) {
        u32 c = pci_read32(b, d, f, eecp);
        if ((c & 0xFF) == 1) {
            if (c & (1u << 16)) {
                pci_write32(b, d, f, eecp, c | (1u << 24));
                u64 dl = usb_deadline(1000);
                while ((pci_read32(b, d, f, eecp) & (1u << 16)) && !usb_expired(dl)) mdelay(1);
                if (pci_read32(b, d, f, eecp) & (1u << 16)) usb_log("EHCI : le BIOS ne rend pas la main");
            } else pci_write32(b, d, f, eecp, c | (1u << 24));
            pci_write32(b, d, f, eecp + 4, 0xE0000000u);       /* plus d'interruptions SMI */
            break;
        }
        eecp = (c >> 8) & 0xFF;
    }
    struct ehc *h = kalloc_try(sizeof *h);
    if (!h) return 0;
    h->cap = base; h->op = base + (MMIO32(base) & 0xFF);
    h->nports = MIN((int)(hcs & 15), 15); h->ppc = (hcs >> 4) & 1; h->ncc = (hcs >> 12) & 15;
    h->b = b; h->d = d; h->f = f;
    /* arrêt puis remise à zéro */
    USBCMD(h) &= ~1u;
    u64 dl = usb_deadline(20);
    while (!(USBSTS(h) & (1 << 12)) && !usb_expired(dl)) udelay(50);
    USBCMD(h) = 2;
    dl = usb_deadline(250);
    while ((USBCMD(h) & 2) && !usb_expired(dl)) udelay(100);
    if (USBCMD(h) & 2) { usb_log("EHCI : reinitialisation impossible"); kfree(h); return 0; }
    /* structures */
    h->frames = dma_alloc(4096, 4096);
    h->ahead = dma_alloc(sizeof(struct qh), 64);
    h->phead = dma_alloc(sizeof(struct qh), 64);
    h->dummy = dma_alloc(sizeof(struct qtd), 32);
    if (!h->frames || !h->ahead || !h->phead || !h->dummy) { usb_log("EHCI : memoire insuffisante"); return 0; }
    h->ahead->link = (u32)h->ahead | TYPE_QH;
    h->ahead->ch = (1u << 15) | (2u << 12);                    /* tête de liste, haute vitesse */
    h->ahead->caps = 1u << 30;
    h->ahead->next = T_BIT; h->ahead->alt = T_BIT; h->ahead->token = TK_HALTED;
    h->phead->link = T_BIT; h->phead->caps = 1u << 30;
    h->phead->next = T_BIT; h->phead->alt = T_BIT; h->phead->token = TK_HALTED;
    h->dummy->next = T_BIT; h->dummy->alt = T_BIT; h->dummy->token = 0;
    for (int i = 0; i < 1024; i++) h->frames[i] = (u32)h->phead | TYPE_QH;
    BARRIER();
    if (hcc & 1) CTRLSEG(h) = 0;
    USBINTR(h) = 0;
    PERIODIC(h) = (u32)h->frames;
    ASYNC(h) = (u32)h->ahead;
    USBCMD(h) = (8u << 16) | (1u << 5) | (1u << 4) | 1u;     /* marche, listes asynchrone et périodique */
    dl = usb_deadline(20);
    while ((USBSTS(h) & (1 << 12)) && !usb_expired(dl)) udelay(50);
    CONFIGFLAG(h) = 1;                                         /* tous les ports vers l'EHCI */
    mdelay(5);
    if (h->ppc) for (int p = 1; p <= h->nports; p++) port_write(h, p, 1u << 12, 0);
    mdelay(20);
    struct usb_hc *hc = usb_register_hc(&eops, "EHCI", h);
    if (!hc) return 0;
    usb_log("EHCI %d:%d.%d : %d ports, %d compagnon(s)", b, d, f, h->nports, h->ncc);
    return 1;
}
