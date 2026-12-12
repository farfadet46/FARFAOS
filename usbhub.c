/* usbhub.c - concentrateurs USB 2 et USB 3 (dont les « rate matching hubs » internes des PC Intel).
 * L'état des ports est lu régulièrement par requêtes de contrôle (pas de point d'accès interruption). */
#include "usb.h"

u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);
struct hub { int nports, ss; u64 next; struct usb_dev *child[16]; u8 fail[16]; };

static int port_status(struct usb_dev *d, int p, u16 *st, u16 *ch) {
    u8 b[4];
    if (usb_control(d, 0xA3, 0, 0, p, b, 4) < 4) return -1;
    *st = b[0] | b[1] << 8; *ch = b[2] | b[3] << 8;
    return 0;
}
static void feat(struct usb_dev *d, int set, int f, int p) { usb_control(d, 0x23, set ? 3 : 1, f, p, NULL, 0); }

int hub_init(struct usb_dev *d, const u8 *cfg, int len) {
    (void)cfg; (void)len;
    struct hub *h = kalloc_try(sizeof *h);
    if (!h) return 0;
    memset(h, 0, sizeof *h);
    h->ss = d->speed == USB_SS;
    u8 desc[16];
    int r = usb_control(d, 0xA0, 6, (h->ss ? 0x2A : 0x29) << 8, 0, desc, sizeof desc);
    if (r < 7) { kfree(h); return 0; }
    h->nports = MIN(desc[2], 15);
    int ttt = (desc[3] >> 5) & 3, pwr = desc[5] * 2;
    if (d->hc->ops->set_hub) d->hc->ops->set_hub(d, h->nports, ttt, d->proto == 2);
    if (h->ss) usb_control(d, 0x20, 12, d->depth, 0, NULL, 0);      /* SET_HUB_DEPTH */
    for (int p = 1; p <= h->nports; p++) feat(d, 1, 8, p);         /* PORT_POWER */
    mdelay(MAX(pwr, 20) + 100);
    d->drv = h;
    usb_log("concentrateur : %d ports%s", h->nports, h->ss ? " (USB 3)" : "");
    return 1;
}

void hub_remove(struct usb_dev *d) {
    struct hub *h = d->drv;
    if (!h) return;
    for (int p = 1; p <= h->nports; p++) if (h->child[p]) { usb_detach(h->child[p]); h->child[p] = NULL; }
    kfree(h); d->drv = NULL;
}

void hub_poll(struct usb_dev *d) {
    struct hub *h = d->drv;
    if (!h || !usb_expired(h->next)) return;
    h->next = usb_deadline(300);
    for (int p = 1; p <= h->nports; p++) {
        u16 st, ch;
        if (port_status(d, p, &st, &ch) < 0) return;      /* concentrateur débranché : le parent s'en chargera */
        if (ch & 1) feat(d, 0, 16, p);                     /* C_PORT_CONNECTION */
        if (ch & 2) feat(d, 0, 17, p);
        if (ch & 8) feat(d, 0, 19, p);
        if (ch & 16) feat(d, 0, 20, p);
        if (h->ss && (ch & 0x20)) feat(d, 0, 29, p);       /* C_BH_PORT_RESET */
        if (h->ss && (ch & 0x40)) feat(d, 0, 25, p);       /* C_PORT_LINK_STATE */
        int con = st & 1;
        if (!con || (ch & 1)) {
            if (h->child[p]) { usb_detach(h->child[p]); h->child[p] = NULL; }
            if (!con) { h->fail[p] = 0; continue; }
        }
        if (h->child[p] || h->fail[p]) continue;
        mdelay(100);
        feat(d, 1, 4, p);                                  /* PORT_RESET */
        u64 dl = usb_deadline(800);
        int ok = 0;
        while (!usb_expired(dl)) {
            mdelay(10);
            if (port_status(d, p, &st, &ch) < 0) break;
            if (ch & 16) { ok = 1; break; }
        }
        feat(d, 0, 20, p);
        if (!ok || !(st & 2)) { h->fail[p] = 1; usb_log("concentrateur port %d : reinitialisation impossible", p); continue; }
        int speed = h->ss ? USB_SS : (st & 0x200) ? USB_LS : (st & 0x400) ? USB_HS : USB_FS;
        mdelay(10);
        h->child[p] = usb_attach(d->hc, d, p, speed);
        if (!h->child[p]) h->fail[p] = 1;
    }
}
