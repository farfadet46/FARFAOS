/* bootinfo.h - ce que le chargeur UEFI (efi/loader.c, 64 bits) transmet au noyau (32 bits)
 * Mêmes tailles des deux côtés : seulement des entiers de taille fixe, structure « packed ». */
#ifndef BOOTINFO_H
#define BOOTINFO_H

#define FBI_MAGIC   0x32494246u                /* « FBI2 » : démarrage UEFI */
#define FBI_EAX     0x46415246u                /* « FARF » dans eax à l'entrée du noyau */
#define FBI_MAXMEM  192
#define FBI_MAXMODE 64
#define ESP_LBA     34816                      /* partition système EFI de l'image (32 Mo) */
#define ESP_SECT    65536

struct fbi_mem { unsigned long long base, len; unsigned int usable, pad; } __attribute__((packed));
struct fbi_mode { unsigned short w, h; } __attribute__((packed));
struct fbi {
    unsigned int magic, size;
    unsigned int fb, fb_size, fb_w, fb_h, fb_pitch, fb_rgb;   /* fb_rgb : 1 si l'ordre est R, V, B */
    unsigned int nmodes, mode_cur;
    struct fbi_mode modes[FBI_MAXMODE];
    unsigned int rsdp;                          /* table ACPI (adresse physique, 0 si absente) */
    unsigned int ext_size, ext_sum;             /* module complémentaire copié en 0x280000 */
    unsigned int nmem;
    unsigned char esp_sect[512];                /* premier secteur de la partition EFI (reconnaître le disque) */
    struct fbi_mem mem[FBI_MAXMEM];
} __attribute__((packed));
#endif
