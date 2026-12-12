/* efi/loader.c - chargeur UEFI de FarfaOS (BOOTX64.EFI, 64 bits)
 *
 * 1. lit \FARFAOS\NOYAU.BIN (noyau compressé) et \FARFAOS\MODULE.BIN (module complémentaire)
 *    sur la partition EFI d'où il a été lancé ; \FARFAOS\ECRAN.TXT donne la résolution voulue ;
 * 2. choisit le mode d'écran (GOP), relève la carte mémoire et la table ACPI ;
 * 3. quitte les services de démarrage, place le noyau en 1 Mo et le module en 2,5 Mo,
 *    repasse en mode protégé 32 bits (efi/tramp.asm) et saute au noyau.
 * Compilé par clang (cible Windows : convention d'appel de l'UEFI), lié par lld-link. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef u64 UINTN;
typedef u64 EFI_STATUS;
typedef void *EFI_HANDLE;
typedef u16 CHAR16;
#include "../bootinfo.h"
#include "tramp.h"

#define EFI_ERR(s) ((long long)(s) < 0)
typedef struct { u32 a; u16 b, c; u8 d[8]; } EFI_GUID;
typedef struct { u64 sig; u32 rev, hsize, crc, res; } EFI_TABLE_HEADER;

typedef struct SIMPLE_TEXT_OUT {
    void *reset;
    EFI_STATUS (*OutputString)(struct SIMPLE_TEXT_OUT *, CHAR16 *);
} SIMPLE_TEXT_OUT;
typedef struct { u32 type, pad; u64 phys, virt, pages, attr; } EFI_MEMORY_DESCRIPTOR;
typedef struct {
    EFI_TABLE_HEADER hdr;
    void *RaiseTPL, *RestoreTPL;
    EFI_STATUS (*AllocatePages)(u32 type, u32 memtype, UINTN pages, u64 *addr);
    EFI_STATUS (*FreePages)(u64 addr, UINTN pages);
    EFI_STATUS (*GetMemoryMap)(UINTN *size, EFI_MEMORY_DESCRIPTOR *map, UINTN *key, UINTN *dsize, u32 *dver);
    EFI_STATUS (*AllocatePool)(u32 type, UINTN size, void **buf);
    EFI_STATUS (*FreePool)(void *buf);
    void *CreateEvent, *SetTimer, *WaitForEvent, *SignalEvent, *CloseEvent, *CheckEvent;
    void *InstallProtocolInterface, *ReinstallProtocolInterface, *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE, EFI_GUID *, void **);
    void *Reserved, *RegisterProtocolNotify, *LocateHandle, *LocateDevicePath, *InstallConfigurationTable;
    void *LoadImage, *StartImage, *Exit, *UnloadImage;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE, UINTN key);
    void *GetNextMonotonicCount;
    EFI_STATUS (*Stall)(UINTN us);
    EFI_STATUS (*SetWatchdogTimer)(UINTN, u64, UINTN, CHAR16 *);
    void *ConnectController, *DisconnectController, *OpenProtocol, *CloseProtocol, *OpenProtocolInformation;
    void *ProtocolsPerHandle;
    EFI_STATUS (*LocateHandleBuffer)(u32 type, EFI_GUID *, void *key, UINTN *n, EFI_HANDLE **buf);
    EFI_STATUS (*LocateProtocol)(EFI_GUID *, void *, void **);
} EFI_BOOT_SERVICES;
typedef struct { EFI_GUID guid; void *table; } EFI_CONFIG_TABLE;
typedef struct {
    EFI_TABLE_HEADER hdr;
    CHAR16 *vendor; u32 rev;
    EFI_HANDLE cin_h; void *cin;
    EFI_HANDLE cout_h; SIMPLE_TEXT_OUT *cout;
    EFI_HANDLE err_h; void *err;
    void *rt;
    EFI_BOOT_SERVICES *bs;
    UINTN ntables;
    EFI_CONFIG_TABLE *tables;
} EFI_SYSTEM_TABLE;
typedef struct { u32 rev; EFI_HANDLE parent; void *st; EFI_HANDLE device; } EFI_LOADED_IMAGE;
typedef struct EFI_FILE {
    u64 rev;
    EFI_STATUS (*Open)(struct EFI_FILE *, struct EFI_FILE **, CHAR16 *, u64 mode, u64 attr);
    EFI_STATUS (*Close)(struct EFI_FILE *);
    void *Delete;
    EFI_STATUS (*Read)(struct EFI_FILE *, UINTN *, void *);
    void *Write;
    EFI_STATUS (*GetPosition)(struct EFI_FILE *, u64 *);
    EFI_STATUS (*SetPosition)(struct EFI_FILE *, u64);
} EFI_FILE;
typedef struct { u64 rev; EFI_STATUS (*OpenVolume)(void *, EFI_FILE **); } EFI_SFS;
typedef struct { u32 mid; u8 removable, present, logical, ro, wcache, pad[3]; u32 bsize, align; u64 last; } EFI_BLOCK_MEDIA;
typedef struct {
    u64 rev; EFI_BLOCK_MEDIA *media; void *reset;
    EFI_STATUS (*ReadBlocks)(void *, u32 mid, u64 lba, UINTN size, void *buf);
} EFI_BLOCK_IO;
typedef struct { u32 ver, w, h, fmt, rmask, gmask, bmask, xmask, pitch; } GOP_INFO;
typedef struct { u32 maxmode, mode; GOP_INFO *info; UINTN info_size; u64 fb; UINTN fb_size; } GOP_MODE;
typedef struct GOP {
    EFI_STATUS (*QueryMode)(struct GOP *, u32, UINTN *, GOP_INFO **);
    EFI_STATUS (*SetMode)(struct GOP *, u32);
    void *Blt;
    GOP_MODE *mode;
} GOP;

static EFI_GUID G_LOADED = { 0x5B1B31A1, 0x9562, 0x11d2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static EFI_GUID G_SFS = { 0x964E5B22, 0x6459, 0x11d2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static EFI_GUID G_BLOCK = { 0x964E5B21, 0x6459, 0x11d2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static EFI_GUID G_GOP = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } };
static EFI_GUID G_ACPI2 = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };
static EFI_GUID G_ACPI1 = { 0xeb9d2d30, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } };

static EFI_SYSTEM_TABLE *ST;
static EFI_BOOT_SERVICES *BS;

static void *memcpy_(void *d, const void *s, UINTN n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
static void memset_(void *d, int c, UINTN n) { u8 *a = d; while (n--) *a++ = c; }
static int guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (int i = 0; i < 16; i++) if (x[i] != y[i]) return 0;
    return 1;
}
/* clang peut appeler memcpy et memset pour les copies de structures */
void *memcpy(void *d, const void *s, UINTN n) { return memcpy_(d, s, n); }
void *memset(void *d, int c, UINTN n) { memset_(d, c, n); return d; }

static void print(const char *s) {               /* texte (UTF-8 limité au Latin-1) vers la console */
    CHAR16 b[256]; int k = 0;
    while (*s && k < 250) {
        u8 c = *s++;
        if (c == '\n') { b[k++] = '\r'; b[k++] = '\n'; continue; }
        if ((c & 0xE0) == 0xC0 && *s) { b[k++] = (c & 0x1F) << 6 | (*s++ & 0x3F); continue; }
        b[k++] = c;
    }
    b[k] = 0;
    ST->cout->OutputString(ST->cout, b);
}
__attribute__((noreturn)) static void fail(const char *m) {
    print("\nFarfaOS ne peut pas d\xc3\xa9marrer : ");
    print(m);
    print("\nRed\xc3\xa9marrage dans 30 secondes.\n");
    BS->Stall(30000000);
    for (;;) __asm__ volatile("hlt");
}

/* décompression LZ (tools/lzpack.py) */
static void unpack(const u8 *s, u8 *d, u32 size) {
    u8 *end = d + size;
    while (d < end) {
        u32 t = *s++, l = t >> 4;
        if (l == 15) { u32 b; do { b = *s++; l += b; } while (b == 255); }
        while (l--) *d++ = *s++;
        if (d >= end) break;
        u32 off = s[0] | (s[1] << 8); s += 2;
        u32 m = t & 15;
        if (m == 15) { u32 b; do { b = *s++; m += b; } while (b == 255); }
        m += 4;
        const u8 *r = d - off;
        while (m--) *d++ = *r++;
    }
}

static u64 alloc_low(UINTN bytes, u32 type) {   /* sous 4 Go */
    u64 a = 0xFFFFFFFFull;
    if (EFI_ERR(BS->AllocatePages(1, type, (bytes + 4095) / 4096, &a))) fail("m\xc3\xa9moire insuffisante.");
    return a;
}
static u8 *read_file(EFI_FILE *root, CHAR16 *name, u32 *size, int optional) {
    EFI_FILE *f;
    if (EFI_ERR(root->Open(root, &f, name, 1, 0))) { if (optional) return 0; fail("fichier manquant dans \\FARFAOS sur la partition EFI."); }
    u64 sz = 0;
    f->SetPosition(f, 0xFFFFFFFFFFFFFFFFull);
    f->GetPosition(f, &sz);
    f->SetPosition(f, 0);
    u8 *buf = (u8 *)alloc_low(sz + 16, 2);
    UINTN n = sz;
    if (EFI_ERR(f->Read(f, &n, buf)) || n != sz) fail("lecture d'un fichier impossible.");
    f->Close(f);
    buf[sz] = 0;
    *size = (u32)sz;
    return buf;
}
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st) {
    ST = st; BS = st->bs;
    BS->SetWatchdogTimer(0, 0, 0, 0);
    print("FarfaOS 2 : chargement...\n");
    u64 kzone = 0x100000;                          /* réserve 1 à 4 Mo : rien d'autre n'y sera placé */
    BS->AllocatePages(2, 2, 768, &kzone);
    struct fbi *bi = (struct fbi *)alloc_low(sizeof(struct fbi), 2);
    memset_(bi, 0, sizeof *bi);
    bi->magic = FBI_MAGIC; bi->size = sizeof *bi;

    /* fichiers de la partition EFI */
    EFI_LOADED_IMAGE *li;
    EFI_SFS *sfs;
    EFI_FILE *root = 0;
    if (EFI_ERR(BS->HandleProtocol(image, &G_LOADED, (void **)&li))) fail("image introuvable.");
    if (EFI_ERR(BS->HandleProtocol(li->device, &G_SFS, (void **)&sfs)) || EFI_ERR(sfs->OpenVolume(sfs, &root)))
        fail("partition EFI illisible.");
    u32 klen, xlen, slen;
    u8 *kz = read_file(root, (CHAR16 *)L"\\FARFAOS\\NOYAU.BIN", &klen, 0);
    u8 *xz = read_file(root, (CHAR16 *)L"\\FARFAOS\\MODULE.BIN", &xlen, 1);
    u8 *scr = read_file(root, (CHAR16 *)L"\\FARFAOS\\ECRAN.TXT", &slen, 1);
    EFI_BLOCK_IO *bio;                             /* premier secteur de la partition : le disque de démarrage */
    if (!EFI_ERR(BS->HandleProtocol(li->device, &G_BLOCK, (void **)&bio)) && bio->media->bsize == 512) {
        u8 *s = (u8 *)alloc_low(4096, 2);
        if (!EFI_ERR(bio->ReadBlocks(bio, bio->media->mid, 0, 512, s))) memcpy_(bi->esp_sect, s, 512);
    }
    /* réglages de FarfaOS (secteur 1008 du disque) : résolution choisie dans Paramètres */
    u32 cfg_w = 0, cfg_h = 0;
    {
        UINTN nh = 0; EFI_HANDLE *hs = 0;
        u8 *s = (u8 *)alloc_low(4096, 2);
        if (!EFI_ERR(BS->LocateHandleBuffer(2, &G_BLOCK, 0, &nh, &hs)))
            for (UINTN i = 0; i < nh; i++) {
                EFI_BLOCK_IO *b;
                if (EFI_ERR(BS->HandleProtocol(hs[i], &G_BLOCK, (void **)&b))) continue;
                if (b->media->logical || !b->media->present || b->media->bsize != 512 || b->media->last < ESP_LBA) continue;
                if (EFI_ERR(b->ReadBlocks(b, b->media->mid, ESP_LBA, 512, s))) continue;
                int same = 1;
                for (int k = 0; k < 512; k++) if (s[k] != bi->esp_sect[k]) { same = 0; break; }
                if (!same || EFI_ERR(b->ReadBlocks(b, b->media->mid, 1008, 512, s))) continue;
                if (s[0] == 'M' && s[1] == 'C' && s[2] == 'F' && s[3] == '3') { cfg_w = s[4] | s[5] << 8; cfg_h = s[6] | s[7] << 8; }
                break;
            }
    }
    /* noyau : taille sur 4 octets puis données LZ */
    u32 kraw = rd32(kz);
    if (kraw < 4096 || kraw > 0x180000) fail("NOYAU.BIN endommag\xc3\xa9.");
    u8 *kern = (u8 *)alloc_low(kraw, 2);
    unpack(kz + 4, kern, kraw);
    /* module : en-tête « FXT1 » (512 octets), puis données LZ */
    u8 *ext = 0;
    if (xz && xlen > 512 && rd32(xz) == 0x31545846u) {
        u32 raw = rd32(xz + 4);
        if (raw <= 0x140000) {
            ext = (u8 *)alloc_low(raw, 2);
            unpack(xz + 512, ext, raw);
            bi->ext_size = raw; bi->ext_sum = rd32(xz + 12);
        }
    }
    /* écran */
    GOP *gop;
    if (EFI_ERR(BS->LocateProtocol(&G_GOP, 0, (void **)&gop))) fail("pas d'affichage graphique (GOP).");
    u32 want_w = cfg_w, want_h = cfg_h;
    if (scr) {                                     /* « 1280x720 » : prioritaire */
        const u8 *p = scr;
        want_w = want_h = 0;
        while (*p >= '0' && *p <= '9') want_w = want_w * 10 + (*p++ - '0');
        if (*p == 'x' || *p == 'X') p++;
        while (*p >= '0' && *p <= '9') want_h = want_h * 10 + (*p++ - '0');
    }
    int best = -1, cur_ok = 0; u32 bw = 0, bh = 0;
    for (u32 m = 0; m < gop->mode->maxmode; m++) {
        GOP_INFO *in; UINTN sz;
        if (EFI_ERR(gop->QueryMode(gop, m, &sz, &in))) continue;
        if (in->fmt > 1 || in->w < 640 || in->h < 480 || in->w > 2560 || in->h > 1600) continue;
        if (bi->nmodes < FBI_MAXMODE) { bi->modes[bi->nmodes].w = in->w; bi->modes[bi->nmodes].h = in->h; bi->nmodes++; }
        if (in->w == want_w && in->h == want_h) { best = m; bw = in->w; bh = in->h; break; }
        if (m == gop->mode->mode) cur_ok = 1;
    }
    if (best < 0 && cur_ok && gop->mode->info->w <= 1920 && gop->mode->info->w >= 800) best = gop->mode->mode;
    if (best < 0) {                                /* sinon : le plus grand jusqu'à 1920 x 1080 */
        for (u32 m = 0; m < gop->mode->maxmode; m++) {
            GOP_INFO *in; UINTN sz;
            if (EFI_ERR(gop->QueryMode(gop, m, &sz, &in)) || in->fmt > 1) continue;
            if (in->w <= 1920 && in->h <= 1080 && (u64)in->w * in->h > (u64)bw * bh) { best = m; bw = in->w; bh = in->h; }
        }
    }
    if (best < 0) fail("aucun mode d'\xc3\xa9""cran en 32 bits.");
    if ((u32)best != gop->mode->mode && EFI_ERR(gop->SetMode(gop, best))) fail("changement de mode d'\xc3\xa9""cran impossible.");
    if (gop->mode->fb >> 32) fail("m\xc3\xa9moire d'\xc3\xa9""cran au-del\xc3\xa0 de 4 Go.");
    bi->fb = (u32)gop->mode->fb; bi->fb_size = (u32)gop->mode->fb_size;
    bi->fb_w = gop->mode->info->w; bi->fb_h = gop->mode->info->h;
    bi->fb_pitch = gop->mode->info->pitch * 4; bi->fb_rgb = gop->mode->info->fmt == 0;
    for (u32 i = 0; i < bi->nmodes; i++) if (bi->modes[i].w == bi->fb_w && bi->modes[i].h == bi->fb_h) bi->mode_cur = i;
    /* table ACPI */
    for (UINTN i = 0; i < st->ntables; i++)
        if (guid_eq(&st->tables[i].guid, &G_ACPI2) && (u64)st->tables[i].table < 0x100000000ull) { bi->rsdp = (u32)(u64)st->tables[i].table; break; }
    if (!bi->rsdp)
        for (UINTN i = 0; i < st->ntables; i++)
            if (guid_eq(&st->tables[i].guid, &G_ACPI1)) { bi->rsdp = (u32)(u64)st->tables[i].table; break; }
    /* passerelle vers le mode 32 bits : une page de code sous 4 Go (code, puis GDT en +0x800) */
    u8 *tp = (u8 *)alloc_low(4096, 1);
    memcpy_(tp, tramp_bin, sizeof tramp_bin);
    u64 *gdt = (u64 *)(tp + 0x800);
    gdt[0] = 0;
    gdt[1] = 0x00CF9A000000FFFFull;                /* 0x08 : code 32 bits */
    gdt[2] = 0x00CF92000000FFFFull;                /* 0x10 : données */
    gdt[3] = 0x00009A000000FFFFull;                /* 0x18 : code 16 bits */
    gdt[4] = 0x000092000000FFFFull;                /* 0x20 : données 16 bits */
    gdt[5] = 0x00AF9A000000FFFFull;                /* 0x28 : code 64 bits */
    struct { u16 lim; u64 base; } __attribute__((packed)) gdtr = { 6 * 8 - 1, (u64)gdt };

    /* carte mémoire, puis fin des services de démarrage */
    UINTN msize = 0, key, dsize; u32 dver;
    EFI_MEMORY_DESCRIPTOR *map = 0;
    BS->GetMemoryMap(&msize, 0, &key, &dsize, &dver);
    msize += 8 * 1024;
    if (EFI_ERR(BS->AllocatePool(2, msize, (void **)&map))) fail("m\xc3\xa9moire insuffisante.");
    print("FarfaOS 2 : d\xc3\xa9marrage du noyau...\n");
    for (int tries = 0; ; tries++) {
        UINTN sz = msize;
        if (EFI_ERR(BS->GetMemoryMap(&sz, map, &key, &dsize, &dver))) fail("carte m\xc3\xa9moire illisible.");
        /* zone du noyau (1 à 4 Mo) : doit être de la mémoire ordinaire */
        int ok = 1;
        bi->nmem = 0;
        for (UINTN o = 0; o < sz; o += dsize) {
            EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((u8 *)map + o);
            int usable = d->type == 1 || d->type == 2 || d->type == 3 || d->type == 4 || d->type == 7;
            u64 end = d->phys + d->pages * 4096;
            if (!usable && d->phys < 0x400000 && end > 0x100000) ok = 0;
            if (usable && bi->nmem < FBI_MAXMEM) {
                struct fbi_mem *m = &bi->mem[bi->nmem];
                if (bi->nmem && bi->mem[bi->nmem - 1].base + bi->mem[bi->nmem - 1].len == d->phys) bi->mem[bi->nmem - 1].len += d->pages * 4096;
                else { m->base = d->phys; m->len = d->pages * 4096; m->usable = 1; bi->nmem++; }
            }
        }
        if (!ok) fail("la zone de 1 \xc3\xa0 4 Mo de la m\xc3\xa9moire n'est pas libre sur ce PC.");
        if (!EFI_ERR(BS->ExitBootServices(image, key))) break;
        if (tries) fail("ExitBootServices refus\xc3\xa9.");
    }
    /* plus de services UEFI à partir d'ici */
    __asm__ volatile("cli");
    memcpy_((void *)0x100000, kern, kraw);
    if (ext) memcpy_((void *)0x280000, ext, bi->ext_size);
    __asm__ volatile(
        "lgdt %0\n"
        "pushq $0x08\n"
        "pushq %1\n"
        "lretq\n"
        : : "m"(gdtr), "r"((u64)tp), "b"((u64)bi) : "memory");
    for (;;) ;
}
