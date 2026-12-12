/* usbhid.c - clavier et souris USB (protocole d'amorçage « boot »).
 * Les touches sont converties en codes de balayage PS/2 (jeu 1) et injectées dans kbd.c :
 * la disposition AZERTY, les touches mortes et AltGr fonctionnent donc comme au clavier PS/2. */
#include "usb.h"

void kbd_scancode(u8 s);
void mouse_inject(int dx, int dy_up, int wheel, int buttons);
extern int mouse_present;
int usb_mice;
u64 usb_deadline(u32 ms);
int usb_expired(u64 dl);

struct hif { struct usb_ep ep; int kbd; u8 *buf; u8 prev[8]; int len; u8 rep_key; u64 rep_at; };
struct hid { struct hif f[2]; int n; };

/* code d'usage HID (page clavier) -> code de balayage jeu 1 ; 0x100 = préfixe E0 */
static const u16 u2s[0x68] = {
    0, 0, 0, 0, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,      /* 00 a..l */
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, 0x02, 0x03, /* m..z 1 2 */
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, /* 3..0 entrée échap ret tab esp - = [ */
    0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, /* ] \ # ; ' ` , . / verr F1..F7 */
    0x41, 0x42, 0x43, 0x44, 0x57, 0x58, 0x137, 0x46, 0, 0x152, 0x147, 0x149, 0x153, 0x14F, 0x151, 0x14D, /* F8..F12 impr arrêt pause ins début pg+ suppr fin pg- droite */
    0x14B, 0x150, 0x148, 0x45, 0x135, 0x37, 0x4A, 0x4E, 0x11C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, /* gauche bas haut verrnum / * - + entrée 1 2 3 4 5 6 7 */
    0x48, 0x49, 0x52, 0x53, 0x56, 0x15D, 0, 0                                                        /* 8 9 0 . <> menu */
};
static const u16 mod2s[8] = { 0x1D, 0x2A, 0x38, 0x15B, 0x11D, 0x36, 0x138, 0x15C };

static void emit(u16 sc, int up) {
    if (!sc) return;
    if (sc & 0x100) kbd_scancode(0xE0);
    kbd_scancode((sc & 0x7F) | (up ? 0x80 : 0));
}

static void kbd_report(struct hif *f, const u8 *r) {
    u8 pm = f->prev[0], m = r[0];
    for (int i = 0; i < 8; i++) if (((pm ^ m) >> i) & 1) emit(mod2s[i], !((m >> i) & 1));
    if (r[2] == 1) return;                                    /* trop de touches : rapport ignoré */
    for (int i = 2; i < 8; i++) {                             /* relâchées */
        u8 k = f->prev[i];
        if (k < 4 || k >= 0x68) continue;
        int still = 0;
        for (int j = 2; j < 8; j++) if (r[j] == k) still = 1;
        if (!still) { emit(u2s[k], 1); if (f->rep_key == k) f->rep_key = 0; }
    }
    for (int i = 2; i < 8; i++) {                             /* enfoncées */
        u8 k = r[i];
        if (k < 4 || k >= 0x68) continue;
        int was = 0;
        for (int j = 2; j < 8; j++) if (f->prev[j] == k) was = 1;
        if (!was) { emit(u2s[k], 0); f->rep_key = k; f->rep_at = usb_deadline(500); }
    }
    memcpy(f->prev, r, 8);
}

int hid_init(struct usb_dev *d, const u8 *cfg, int len) {
    struct hid *h = kalloc_try(sizeof *h);
    if (!h) return 0;
    memset(h, 0, sizeof *h);
    int cur = -1, ifn = 0, proto = 0;
    struct usb_ep eps[2];
    for (int i = 0; i < len && cfg[i] && h->n < 2; i += cfg[i]) {
        if (cfg[i + 1] == 4) {
            cur = (cfg[i + 5] == 3 && cfg[i + 6] == 1 && (cfg[i + 7] == 1 || cfg[i + 7] == 2)) ? 1 : -1;
            ifn = cfg[i + 2]; proto = cfg[i + 7];
        } else if (cfg[i + 1] == 5 && cur == 1 && (cfg[i + 2] & 0x80) && (cfg[i + 3] & 3) == 3) {
            struct hif *f = &h->f[h->n];
            f->ep.addr = cfg[i + 2]; f->ep.type = 3; f->ep.mps = (cfg[i + 4] | cfg[i + 5] << 8) & 0x7FF;
            f->ep.interval = cfg[i + 6];
            f->kbd = proto == 1;
            f->len = MIN(f->ep.mps, 8);
            usb_control(d, 0x21, 0x0B, 0, ifn, NULL, 0);          /* SET_PROTOCOL : boot */
            usb_control(d, 0x21, 0x0A, 0, ifn, NULL, 0);          /* SET_IDLE */
            eps[h->n] = f->ep;
            h->n++; cur = 0;
        }
    }
    if (!h->n || d->hc->ops->config_eps(d, eps, h->n) < 0) { kfree(h); return 0; }
    for (int i = 0; i < h->n; i++) {
        struct hif *f = &h->f[i];
        f->ep.hc = eps[i].hc;
        f->buf = dma_alloc(64, 64);
        if (f->buf) d->hc->ops->int_submit(d, &f->ep, f->buf, f->len);
        if (!f->kbd) { mouse_present = 1; usb_mice++; }
        usb_log("%s USB", f->kbd ? "clavier" : "souris");
    }
    d->drv = h;
    return 1;
}

void hid_poll(struct usb_dev *d) {
    struct hid *h = d->drv;
    if (!h) return;
    for (int i = 0; i < h->n; i++) {
        struct hif *f = &h->f[i];
        if (!f->buf) continue;
        int r = d->hc->ops->int_check(d, &f->ep);
        if (r == -1) {
            if (f->kbd && f->rep_key && usb_expired(f->rep_at)) {   /* répétition automatique */
                emit(u2s[f->rep_key], 0);
                f->rep_at = usb_deadline(35);
            }
            continue;
        }
        if (r >= 3) {
            const u8 *b = f->buf;
            if (f->kbd) { if (r >= 8) kbd_report(f, b); }
            else mouse_inject((s8)b[1], -(s8)b[2], r >= 4 ? -(s8)b[3] : 0, b[0] & 7);
        }
        d->hc->ops->int_submit(d, &f->ep, f->buf, f->len);
    }
}

void hid_remove(struct usb_dev *d) {
    struct hid *h = d->drv;
    if (!h) return;
    for (int i = 0; i < h->n; i++) {
        if (h->f[i].kbd) { for (int j = 0; j < 8; j++) if (((h->f[i].prev[0] >> j) & 1)) emit(mod2s[j], 1); }  /* relâche les modificateurs */
        else if (usb_mice > 0) usb_mice--;
        dma_free(h->f[i].buf);
    }
    kfree(h); d->drv = NULL;
}
