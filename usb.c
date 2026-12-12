/* usb.c - cœur de la pile USB : temps, mémoire DMA, énumération des périphériques, branchements */
#include "ui.h"
#include "usb.h"

struct usb_dev usb_devs[USB_MAXDEV];
int usb_ndev, usb_active;
static struct usb_hc hcs[8];
static int nhc;

/* ---------- temps : compteur TSC du processeur ---------- */
static u32 cyc_us = 1000;                    /* cycles par microseconde */
static u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static int calibrated;
void time_calibrate(void) {             /* aussi utilisé par le réseau */
    if (calibrated) return;
    calibrated = 1;
    u32 t = ticks;
    while (ticks == t) __asm__ volatile("sti; hlt");
    u64 a = rdtsc();
    t = ticks;
    while (ticks - t < 4) __asm__ volatile("sti; hlt");
    u64 b = rdtsc();
    u32 d = (u32)((b - a) >> 4);              /* 4 tops de 54 925 µs */
    cyc_us = d / (219700 >> 4);
    if (cyc_us < 50) cyc_us = 50;
}
void udelay(u32 us) { u64 end = rdtsc() + (u64)us * cyc_us; while (rdtsc() < end) __asm__ volatile("pause"); }
void mdelay(u32 ms) { while (ms--) udelay(1000); }
static u64 clk_last;
static u32 clk_ms, clk_rem;             /* millisecondes, et microsecondes en plus */
u32 clock_ms(void) {                    /* millisecondes précises (compteur du processeur), pour l'animation */
    if (!calibrated) time_calibrate();
    u64 t = rdtsc(), d = t - clk_last;
    if (!clk_last || (d >> 32)) { clk_last = t; return clk_ms; }   /* premier appel, ou trou de plusieurs secondes */
    u32 us = (u32)d / cyc_us;
    clk_last += (u64)us * cyc_us;           /* le reste compte pour la fois suivante */
    clk_rem += us;
    clk_ms += clk_rem / 1000; clk_rem %= 1000;
    return clk_ms;
}
u32 perf_us(void) {                     /* microsecondes (pour les mesures ; reboucle toutes les ~90 s) */
    if (!calibrated) return 0;
    u32 t = (u32)(rdtsc() >> 6);
    return t / cyc_us * 64 + (t % cyc_us) * 64 / cyc_us;
}
u64 usb_time_us(void) { return (u32)(rdtsc() >> 10) / cyc_us * 1024ull; }   /* approximation suffisante */
/* échéances : comparer rdtsc à deadline() */
u64 usb_deadline(u32 ms) { return rdtsc() + (u64)ms * 1000 * cyc_us; }
int usb_expired(u64 dl) { return rdtsc() > dl; }

/* ---------- mémoire pour le DMA ---------- */
void *dma_alloc(u32 size, u32 align) {
    if (align < 16) align = 16;
    u8 *raw = kalloc_try(size + align + 16);
    if (!raw) return NULL;
    u32 a = ((u32)raw + 16 + align - 1) & ~(align - 1);
    ((u32 *)a)[-1] = (u32)raw;
    return (void *)a;
}
void dma_free(void *p) { if (p) kfree((void *)((u32 *)p)[-1]); }

/* ---------- journal ---------- */
char usb_logbuf[4096];
static int loglen;
void usb_log(const char *fmt, ...) {
    char b[200];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsprintf(b, fmt, ap);
    __builtin_va_end(ap);
    if (loglen + n + 2 >= (int)sizeof usb_logbuf) {    /* garde la seconde moitié */
        int keep = sizeof usb_logbuf / 2;
        memmove(usb_logbuf, usb_logbuf + loglen - keep, keep);
        loglen = keep;
    }
    memcpy(usb_logbuf + loglen, b, n); loglen += n;
    usb_logbuf[loglen++] = '\n'; usb_logbuf[loglen] = 0;
}
const char *usb_speed_name(int s) {
    return s == USB_LS ? "1,5 Mbit/s" : s == USB_FS ? "12 Mbit/s" : s == USB_HS ? "480 Mbit/s" : s == USB_SS ? "5 Gbit/s" : "?";
}

/* ---------- contrôleurs ---------- */
struct usb_hc *usb_register_hc(const struct usb_hc_ops *ops, const char *name, void *priv) {
    if (nhc >= 8) return NULL;
    struct usb_hc *h = &hcs[nhc];
    h->ops = ops; h->name = name; h->priv = priv; h->index = nhc++;
    usb_active = 1;
    return h;
}

static int scan_cb(int b, int d, int f, u32 id, u32 cls, void *ctx) {
    int pass = *(int *)ctx;
    (void)id;
    if ((cls >> 8) != 0x0C03) return 0;              /* contrôleur USB */
    int pif = cls & 0xFF;
    if (pass == 0 && pif == 0x30) xhci_probe(b, d, f);
    if (pass == 1 && pif == 0x20) ehci_probe(b, d, f);
    return 0;
}

void usb_init(void) {
    time_calibrate();
    usb_log("TSC : %u cycles/us", cyc_us);
    int pass = 0;
    pci_scan(scan_cb, &pass);                         /* xHCI d'abord (il peut reprendre les ports de l'EHCI) */
    pass = 1;
    pci_scan(scan_cb, &pass);
    /* premiers branchements : laisse le temps aux périphériques présents de se signaler */
    for (int i = 0; i < 6; i++) { usb_poll(); mdelay(50); }
}

/* ---------- requêtes ---------- */
int usb_control(struct usb_dev *d, u8 rt, u8 req, u16 val, u16 idx, void *data, u16 len) {
    u8 s[8] = { rt, req, val & 255, val >> 8, idx & 255, idx >> 8, len & 255, len >> 8 };
    return d->hc->ops->control(d, s, data, len, 2000);
}
static int get_desc(struct usb_dev *d, u8 type, u8 index, void *buf, u16 len) {
    return usb_control(d, 0x80, 6, (type << 8) | index, 0, buf, len);
}

/* ---------- branchement d'un périphérique ---------- */
struct usb_dev *usb_attach(struct usb_hc *hc, struct usb_dev *parent, int port, int speed) {
    struct usb_dev *d = NULL;
    for (int i = 0; i < USB_MAXDEV; i++) if (!usb_devs[i].used) { d = &usb_devs[i]; break; }
    if (!d) { usb_log("trop de peripheriques"); return NULL; }
    memset(d, 0, sizeof *d);
    d->used = 1; d->hc = hc; d->parent = parent; d->port = port; d->speed = speed;
    d->depth = parent ? parent->depth + 1 : 0;
    d->root_port = parent ? parent->root_port : port;
    d->route = parent ? parent->route | ((u32)MIN(port, 15) << (4 * parent->depth)) : 0;
    if (parent && (speed == USB_FS || speed == USB_LS)) {
        if (parent->speed == USB_HS) { d->tt_hub = parent; d->tt_port = port; }
        else { d->tt_hub = parent->tt_hub; d->tt_port = parent->tt_port; }
    }
    d->mps0 = speed == USB_SS ? 512 : speed == USB_HS ? 64 : 8;
    usb_ndev++;
    u8 *buf = dma_alloc(1024, 64);
    if (!buf) goto fail;
    if (hc->ops->new_dev(d) < 0) { usb_log("%s port %d : adresse refusee", hc->name, port); goto fail; }
    int r = get_desc(d, 1, 0, buf, 8);
    if (r < 8) { mdelay(20); r = get_desc(d, 1, 0, buf, 8); }
    if (r < 8) { usb_log("%s port %d : pas de descripteur (%d)", hc->name, port, r); goto fail; }
    int mps = speed == USB_SS ? (1 << buf[7]) : buf[7];
    if (mps != d->mps0 && mps >= 8) { d->mps0 = mps; if (hc->ops->set_mps0) hc->ops->set_mps0(d, mps); }
    if (get_desc(d, 1, 0, buf, 18) < 18) goto fail;
    d->vid = buf[8] | buf[9] << 8; d->pid = buf[10] | buf[11] << 8;
    d->cls = buf[4]; d->sub = buf[5]; d->proto = buf[6];
    /* configurations : la première reconnue ; un partage de connexion (RNDIS, CDC) peut être dans la 2e */
    int ncfg = MAX(1, MIN(buf[17], 4)), kind = 0, total = 0;
    u8 cfgval = 1;
    for (int ci = 0; ci < ncfg && !kind; ci++) {
        if (get_desc(d, 2, ci, buf, 9) < 9) goto fail;
        total = MIN(buf[2] | buf[3] << 8, 1024);
        if (get_desc(d, 2, ci, buf, total) < total) goto fail;
        cfgval = buf[5];
        for (int i = 0; i < total; i += buf[i]) {
            if (!buf[i]) break;
            if (buf[i + 1] != 4) continue;
            u8 c = buf[i + 5], s = buf[i + 6], p = buf[i + 7];
            if (c == 9) { kind = 1; break; }
            if (c == 8 && s == 6 && p == 0x50) { kind = 2; break; }
            if ((c == 2 && s == 6) || (c == 2 && s == 2 && p == 0xFF) || (c == 0xE0 && s == 1 && p == 3) || (c == 0xEF && s == 4 && p == 1)) { kind = 5; break; }
            if (c == 3 && s == 1 && (p == 1 || p == 2) && !kind) kind = 3;
        }
        if (!kind && ci + 1 < ncfg) continue;
    }
    if (d->cls == 9) kind = 1;
    usb_log("%s port %d prof %d : %04x:%04x classe %d, %s", hc->name, port, d->depth, d->vid, d->pid, kind, usb_speed_name(speed));
    if (usb_control(d, 0x00, 9, cfgval, 0, NULL, 0) < 0) { usb_log("SET_CONFIGURATION refuse"); goto fail; }
    d->kind = kind;
    int ok = 0;
    if (kind == 1) ok = hub_init(d, buf, total);
    else if (kind == 2) ok = msc_init(d, buf, total);
    else if (kind == 3) ok = hid_init(d, buf, total);
    else if (kind == 5) ok = usbnet_init(d, buf, total);
    if (kind && !ok) { usb_log("pilote de classe en echec"); d->kind = 0; }
    dma_free(buf);
    return d;
fail:
    dma_free(buf);
    if (d->hcd) hc->ops->free_dev(d);
    d->used = 0; usb_ndev--;
    return NULL;
}

void usb_detach(struct usb_dev *d) {
    if (!d || !d->used) return;
    if (d->kind == 1) hub_remove(d);                 /* retire d'abord les enfants */
    else if (d->kind == 2) msc_remove(d);
    else if (d->kind == 3) hid_remove(d);
    else if (d->kind == 5) usbnet_remove(d);
    usb_log("%s port %d : retire (%04x:%04x)", d->hc->name, d->port, d->vid, d->pid);
    d->hc->ops->free_dev(d);
    d->used = 0; usb_ndev--;
}

/* ---------- interrogation régulière ---------- */
void usb_poll(void) {
    for (int i = 0; i < nhc; i++) hcs[i].ops->poll(&hcs[i]);
    for (int i = 0; i < USB_MAXDEV; i++) {
        struct usb_dev *d = &usb_devs[i];
        if (!d->used) continue;
        if (d->kind == 1) hub_poll(d);
        else if (d->kind == 3) hid_poll(d);
    }
}
