/* fat.h - pilote FAT12/16/32 */
#ifndef FAT_H
#define FAT_H
#define FAT_MAXVOL 4
#define FAT_NAME 256

struct fatvol {
    int used, disk, writable, type;     /* type : 12, 16 ou 32 */
    u32 base;                           /* premier secteur du volume */
    u32 spc, rsvd, nfats, fatsz, rootent, rootlba, rootsecs, datalba, nclus, rootclus, fsinfo;
    u32 free, nextfree;                 /* clusters libres (0xFFFFFFFF : inconnu) */
    char label[12];
    u32 cs; int cvalid, cdirty;         /* cache de la table FAT : 2 secteurs */
    u8 cbuf[1024];
};
extern struct fatvol fatvols[FAT_MAXVOL];

struct fat_ent { const char *name; u8 attr; u32 clus, size; u16 date, time, cdate, ctime; };
typedef void (*fat_list_cb)(const struct fat_ent *e, void *user);

int fat_probe_disk(int disk);           /* monte les volumes FAT d'un disque ; renvoie leur nombre */
void fat_unmount(int vi);
int fat_sync(struct fatvol *v);
int fat_flush_cache(struct fatvol *v);
void fat_count_free(struct fatvol *v);
void fat_root_label(struct fatvol *v);
u32 fat_get(struct fatvol *v, u32 c);
u32 fat_size_clusters(struct fatvol *v, u32 c);
u32 fat_root(struct fatvol *v);
u32 fat_total_kb(struct fatvol *v), fat_free_kb(struct fatvol *v);
int fat_name_ok(const char *n);
int fat_list(struct fatvol *v, u32 dirclus, fat_list_cb cb, void *user);
int fat_read(struct fatvol *v, u32 clus, u32 size, u8 *buf);
int fat_write_file(struct fatvol *v, u32 dirclus, const char *name, const u8 *data, u32 size);
int fat_mkdir(struct fatvol *v, u32 dirclus, const char *name);
int fat_remove(struct fatvol *v, u32 dirclus, const char *name);
int fat_rename(struct fatvol *v, u32 dirclus, const char *old, const char *nw);
int fat_move(struct fatvol *v, u32 src, const char *name, u32 dst);
#endif
