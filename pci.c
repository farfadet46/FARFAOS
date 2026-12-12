/* pci.c - accès à l'espace de configuration PCI (mécanisme 1, ports CF8/CFC) */
#include "kernel.h"
#include "usb.h"

static u32 addr(int b, int d, int f, int off) { return 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC); }
u32 pci_read32(int b, int d, int f, int off) { outl(0xCF8, addr(b, d, f, off)); return inl(0xCFC); }
void pci_write32(int b, int d, int f, int off, u32 v) { outl(0xCF8, addr(b, d, f, off)); outl(0xCFC, v); }
u16 pci_read16(int b, int d, int f, int off) { return pci_read32(b, d, f, off) >> ((off & 2) * 8); }
void pci_write16(int b, int d, int f, int off, u16 v) {
    u32 x = pci_read32(b, d, f, off), sh = (off & 2) * 8;
    pci_write32(b, d, f, off, (x & ~(0xFFFFu << sh)) | ((u32)v << sh));
}
u8 pci_read8(int b, int d, int f, int off) { return pci_read32(b, d, f, off) >> ((off & 3) * 8); }

/* parcourt tous les périphériques ; cb renvoie 1 pour arrêter */
void pci_scan(int (*cb)(int b, int d, int f, u32 id, u32 cls, void *ctx), void *ctx) {
    for (int b = 0; b < 256; b++)
        for (int d = 0; d < 32; d++) {
            u32 id = pci_read32(b, d, 0, 0);
            if ((id & 0xFFFF) == 0xFFFF) continue;
            int nf = (pci_read8(b, d, 0, 0x0E) & 0x80) ? 8 : 1;
            for (int f = 0; f < nf; f++) {
                id = pci_read32(b, d, f, 0);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                if (cb(b, d, f, id, pci_read32(b, d, f, 8) >> 8, ctx)) return;
            }
        }
}
