/* usbmsc.c - stockage de masse USB (clés, disques), protocole « Bulk-Only » et commandes SCSI.
 * Chaque clé devient un disque (bdisk) ; le pilote FAT et les volumes s'y montent ensuite. */
#include "ui.h"
#include "usb.h"
#include "fat.h"

struct msc {
    struct usb_dev *d;
    struct usb_ep ep[2];            /* 0 : entrée, 1 : sortie */
    int in, out, iface;
    u32 tag, blocks, bsize;
    int disk;                       /* numéro de bdisk */
    u8 *cbw, *csw;
};
extern u8 boot_sig[1024];           /* secteurs 0 et 1016 du disque de démarrage (lus avant la reprise) */
extern u32 boot_sig_lba[2];
extern int usb_booting;
void usb_disk_added(int disk, const char *name);
void usb_disk_removed(int disk);

static int bulk(struct msc *m, int dir, void *buf, int len) {
    struct usb_ep *e = &m->ep[dir == 0 ? 0 : 1];
    return m->d->hc->ops->bulk(m->d, e, buf, len, 8000);
}
static void reset_recovery(struct msc *m) {
    usb_control(m->d, 0x21, 0xFF, 0, m->iface, NULL, 0);    /* Bulk-Only Mass Storage Reset */
    m->d->hc->ops->clear_halt(m->d, &m->ep[0]);
    m->d->hc->ops->clear_halt(m->d, &m->ep[1]);
}

/* commande SCSI : 0 si réussie, 1 si le périphérique répond « échec », <0 si erreur de transport */
static int scsi(struct msc *m, const u8 *cdb, int cdblen, void *data, u32 len, int in) {
    u8 *c = m->cbw;
    memset(c, 0, 31);
    c[0] = 'U'; c[1] = 'S'; c[2] = 'B'; c[3] = 'C';
    u32 tag = ++m->tag;
    memcpy(c + 4, &tag, 4); memcpy(c + 8, &len, 4);
    c[12] = in ? 0x80 : 0; c[13] = 0; c[14] = cdblen;
    memcpy(c + 15, cdb, cdblen);
    if (bulk(m, 1, c, 31) != 31) { reset_recovery(m); return -1; }
    if (len) {
        int r = bulk(m, in ? 0 : 1, data, len);
        if (r == USB_ERR_STALL) m->d->hc->ops->clear_halt(m->d, &m->ep[in ? 0 : 1]);
        else if (r < 0) { reset_recovery(m); return -1; }
    }
    int r = bulk(m, 0, m->csw, 13);
    if (r == USB_ERR_STALL) { m->d->hc->ops->clear_halt(m->d, &m->ep[0]); r = bulk(m, 0, m->csw, 13); }
    if (r != 13 || memcmp(m->csw, "USBS", 4)) { reset_recovery(m); return -1; }
    u32 t; memcpy(&t, m->csw + 4, 4);
    if (t != tag || m->csw[12] == 2) { reset_recovery(m); return -1; }
    return m->csw[12] ? 1 : 0;
}

int msc_rw(void *mp, int write, u32 lba, u32 count, void *buf) {
    struct msc *m = mp;
    if (!m || !m->d) return 0;
    u8 *p = buf;
    while (count) {
        u32 n = MIN(count, 64);
        u8 cdb[10] = { write ? 0x2A : 0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, n >> 8, n, 0 };
        int r = -1;
        for (int t = 0; t < 3 && r; t++) {
            r = scsi(m, cdb, 10, p, n * 512, !write);
            if (r == 1) { u8 sense[18], rs[6] = { 3, 0, 0, 0, 18, 0 }; scsi(m, rs, 6, sense, 18, 1); }
            if (!m->d) return 0;
        }
        if (r) { usb_log("cle : %s du secteur %u en echec", write ? "ecriture" : "lecture", lba); return 0; }
        p += n * 512; lba += n; count -= n;
    }
    return 1;
}

int msc_init(struct usb_dev *d, const u8 *cfg, int len) {
    struct msc *m = kalloc_try(sizeof *m);
    if (!m) return 0;
    memset(m, 0, sizeof *m);
    m->d = d; m->disk = -1;
    /* interface 8/6/0x50 et ses deux points d'accès « bulk » */
    int found = 0, n = 0;
    for (int i = 0; i < len && cfg[i]; i += cfg[i]) {
        if (cfg[i + 1] == 4) {
            if (found) break;
            if (cfg[i + 5] == 8 && cfg[i + 6] == 6 && cfg[i + 7] == 0x50) { found = 1; m->iface = cfg[i + 2]; }
        } else if (cfg[i + 1] == 5 && found && (cfg[i + 3] & 3) == 2 && n < 2) {
            struct usb_ep e = { cfg[i + 2], 2, (u16)(cfg[i + 4] | cfg[i + 5] << 8) & 0x7FF, 0, 0 };
            if (e.addr & 0x80) m->ep[0] = e; else m->ep[1] = e;
            n++;
        }
    }
    m->cbw = dma_alloc(64, 64); m->csw = dma_alloc(64, 64);
    if (!found || !m->ep[0].addr || !m->ep[1].addr || !m->cbw || !m->csw) goto fail;
    struct usb_ep eps[2] = { m->ep[0], m->ep[1] };
    if (d->hc->ops->config_eps(d, eps, 2) < 0) goto fail;
    m->ep[0].hc = eps[0].hc; m->ep[1].hc = eps[1].hc;
    u8 *b = dma_alloc(512, 64);
    if (!b) goto fail;
    u8 inq[6] = { 0x12, 0, 0, 0, 36, 0 };
    if (scsi(m, inq, 6, b, 36, 1) < 0) { dma_free(b); goto fail; }
    char vend[9], prod[17];
    memcpy(vend, b + 8, 8); vend[8] = 0; memcpy(prod, b + 16, 16); prod[16] = 0;
    for (int i = 7; i >= 0 && vend[i] == ' '; i--) vend[i] = 0;
    for (int i = 15; i >= 0 && prod[i] == ' '; i--) prod[i] = 0;
    sprintf(d->name, "%s %s", vend, prod);
    int ready = 0;
    for (int t = 0; t < 30 && !ready; t++) {                /* lecteurs de cartes : jusqu'à 3 s */
        u8 tur[6] = { 0 };
        int r = scsi(m, tur, 6, NULL, 0, 0);
        if (r == 0) ready = 1;
        else { u8 rs[6] = { 3, 0, 0, 0, 18, 0 }; scsi(m, rs, 6, b, 18, 1); mdelay(100); }
    }
    u8 cap[10] = { 0x25, 0 };
    if (!ready || scsi(m, cap, 10, b, 8, 1) != 0) { usb_log("cle %s : pas de support", d->name); dma_free(b); goto fail; }
    m->blocks = ((u32)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]) + 1;
    m->bsize = (u32)b[4] << 24 | b[5] << 16 | b[6] << 8 | b[7];
    usb_log("cle %s : %u secteurs de %u o", d->name, m->blocks, m->bsize);
    if (m->bsize != 512) { usb_log("taille de secteur non prise en charge"); dma_free(b); goto fail; }
    d->drv = m;
    /* est-ce la clé de démarrage de FarfaOS ? (même secteur 0 et même superbloc) */
    int boot = 0;
    if ((usb_booting || bdisks[0].gone) && msc_rw(m, 0, boot_sig_lba[0], 1, b) && !memcmp(b, boot_sig, 512) &&
        msc_rw(m, 0, boot_sig_lba[1], 1, b) && !memcmp(b, boot_sig + 512, 512)) boot = 1;
    dma_free(b);
    if (boot) {
        bdisks[0].kind = 1; bdisks[0].usb = m; bdisks[0].gone = 0; bdisks[0].lba = 1; bdisks[0].writable = 1;
        if (uefi || !bdisks[0].sectors) { bdisks[0].sectors = m->blocks; strcpy(bdisks[0].iface, "USB"); bdisks[0].is_usb = 1; }
        m->disk = 0;
        usb_log("cle de demarrage reprise par le pilote USB");
        if (!usb_booting) show_toast("Cl\xc3\xa9 syst\xc3\xa8me rebranch\xc3\xa9""e");
        return 1;
    }
    int k = -1;
    for (int i = 1; i < MAX_BDISKS; i++) if (i >= nbdisks || bdisks[i].gone) { k = i; break; }
    if (k < 0) { usb_log("trop de disques"); return 1; }
    memset(&bdisks[k], 0, sizeof bdisks[k]);
    bdisks[k].kind = 1; bdisks[k].usb = m; bdisks[k].lba = 1; bdisks[k].sectors = m->blocks; bdisks[k].usb_dev = 1;
    strcpy(bdisks[k].iface, "USB");
    if (k >= nbdisks) nbdisks = k + 1;
    m->disk = k;
    usb_disk_added(k, d->name);
    return 1;
fail:
    dma_free(m->cbw); dma_free(m->csw);
    kfree(m);
    d->drv = NULL;
    return 0;
}

void msc_remove(struct usb_dev *d) {
    struct msc *m = d->drv;
    if (!m) return;
    if (m->disk >= 0) {
        bdisks[m->disk].gone = 1; bdisks[m->disk].usb = NULL;
        usb_disk_removed(m->disk);
    }
    m->d = NULL;
    dma_free(m->cbw); dma_free(m->csw);
    kfree(m);
    d->drv = NULL;
}
