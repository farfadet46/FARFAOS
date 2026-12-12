/* ext.c - module complémentaire (images, son, vidéo)
 *
 * Le secteur de démarrage ne charge que le noyau (moins de 500 Ko compressés). Les bibliothèques
 * de décodage (ext_*.c) sont liées à part, en 2,5 Mo, et rangées sur le disque à partir du
 * secteur 30208 (2 Mo réservés entre la table d'allocation de FarfaFS et ses données).
 * Le noyau les charge au démarrage, par le BIOS, avant que le pilote USB ne prenne la main. */
#include "ui.h"

#define EXT_LBA 30208
#define EXT_MAXS 4096
extern char _ext_start[], _ext_bss[], _ext_end[];
extern const unsigned ext_build_id;
int ext_ok;
const char *ext_err = "module non charg\xc3\xa9";

#include "bootinfo.h"
extern struct fbi fbi;
static void ext_check(u32 raw, u32 sum) {
    if (raw != (u32)(_ext_bss - _ext_start)) { ext_err = "module d'une autre version"; return; }
    u32 s = 2166136261u;
    for (u32 i = 0; i < raw; i++) s = (s ^ (u8)_ext_start[i]) * 16777619u;
    if (s != sum) { ext_err = "module endommag\xc3\xa9"; return; }
    memset(_ext_bss, 0, _ext_end - _ext_bss);
    if (ext_build_id != BUILD_ID) { ext_err = "module d'une autre version"; return; }
    ext_ok = 1;
}
void ext_load(void) {
    static u8 h[512];
    if (uefi) {                                 /* déjà placé en 2,5 Mo par le chargeur UEFI */
        if (!fbi.ext_size) { ext_err = "MODULE.BIN absent de la partition EFI"; return; }
        ext_check(fbi.ext_size, fbi.ext_sum);
        return;
    }
    if (!disk_read(EXT_LBA, 1, h) || memcmp(h, "FXT1", 4)) { ext_err = "module absent du disque"; return; }
    u32 raw = *(u32 *)(h + 4), lz = *(u32 *)(h + 8), sum = *(u32 *)(h + 12);
    if (raw != (u32)(_ext_bss - _ext_start) || lz > (EXT_MAXS - 1) * 512) { ext_err = "module d'une autre version"; return; }
    u8 *buf = kalloc_try(lz + 512);
    if (!buf) { ext_err = "m\xc3\xa9moire insuffisante"; return; }
    if (!disk_read(EXT_LBA + 1, (lz + 511) / 512, buf)) { kfree(buf); ext_err = "lecture du module impossible"; return; }
    unpack(buf, (u8 *)_ext_start, raw);
    kfree(buf);
    u32 s = 2166136261u;
    for (u32 i = 0; i < raw; i++) s = (s ^ (u8)_ext_start[i]) * 16777619u;
    if (s != sum) { ext_err = "module endommag\xc3\xa9"; return; }
    memset(_ext_bss, 0, _ext_end - _ext_bss);
    if (ext_build_id != BUILD_ID) { ext_err = "module d'une autre version"; return; }
    ext_ok = 1;
}
