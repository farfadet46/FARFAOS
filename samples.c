/* samples.c - fichiers d'exemple (dossier exemples/ des sources), copiés dans les dossiers
 * personnels quand FarfaFS vient d'être créé (premier démarrage d'une clé).
 * build.sh les range dans la partition EFI (\FARFAOS\EXEMPLES.BIN) et écrit au secteur 34303
 * (dernier secteur de la zone du module) : « FXEP », secteur de début, taille, somme FNV-1a.
 * Contenu : « FXEX », nombre de fichiers, puis pour chacun : longueur du chemin (2 octets),
 * chemin en Latin-1 (« Images/Fractale.jpg »), taille (4 octets), données. */
#include "ui.h"

#define EXAMPLES_PTR 34303
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

void samples_install(void) {
    static u8 h[512];
    if (!disk_read(EXAMPLES_PTR, 1, h) || memcmp(h, "FXEP", 4)) return;
    u32 lba = rd32(h + 4), size = rd32(h + 8), sum = rd32(h + 12);
    if (size < 8 || size > (32u << 20) || lba < 34816) return;
    u32 ns = (size + 511) / 512;
    u8 *b = kalloc_try(ns * 512);
    if (!b) return;
    for (u32 s = 0; s < ns; s += 64)
        if (!disk_read(lba + s, MIN(64, ns - s), b + s * 512)) { kfree(b); return; }
    u32 f = 2166136261u;
    for (u32 i = 0; i < size; i++) f = (f ^ b[i]) * 16777619u;
    if (f != sum || memcmp(b, "FXEX", 4)) { kfree(b); return; }
    u32 n = rd32(b + 4), p = 8;
    for (u32 k = 0; k < n && p + 6 <= size; k++) {
        u32 pl = b[p] | b[p + 1] << 8;
        if (pl == 0 || pl > 200 || p + 2 + pl + 4 > size) break;
        char path[204];
        memcpy(path, b + p + 2, pl); path[pl] = 0;
        u32 len = rd32(b + p + 2 + pl), at = p + 6 + pl;
        if (len > size - at) break;
        p = at + len;
        int dir = FS_ROOT;
        char *c = path;
        for (char *s = path; *s; s++) {
            if (*s != '/') continue;
            *s = 0;
            int e = fs_find(dir, c);
            if (e < 0) e = fs_mkdir(dir, c);
            if (e < 0) { dir = -1; break; }
            dir = e; c = s + 1;
        }
        if (dir == -1 || !*c || fs_find(dir, c) >= 0) continue;
        fs_write(dir, c, b + at, len);
    }
    kfree(b);
}
