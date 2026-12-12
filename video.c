/* video.c - modes VBE en 32, 24 ou 16 bits par pixel, copie vers l'écran */
#include "gfx.h"

int scr_bpp;
struct vmode vmodes[32];
int nvmodes, cur_vmode = -1;
static u32 fb, pitch;
static u16 mode_list[256];

static int mode_info(u16 m, u16 *w, u16 *h, u16 *bpp, u32 *lfb, u32 *pit) {
    struct regs16 r = { 0 };
    u8 *mi = (u8 *)LOW_MODE;
    memset(mi, 0, 256);
    r.eax = 0x4F01; r.ecx = m; r.edi = LOW_MODE; r.es = 0;
    bios_int(0x10, &r);
    if ((r.eax & 0xFFFF) != 0x004F) return 0;
    u16 attr = *(u16 *)mi;
    if ((attr & 0x99) != 0x99) return 0;            /* supporté, couleur, graphique, linéaire */
    *w = *(u16 *)(mi + 0x12); *h = *(u16 *)(mi + 0x14); *bpp = mi[0x19];
    u8 model = mi[0x1B];
    if (model != 6 && model != 4) return 0;          /* couleurs directes */
    if (*bpp == 16 && (mi[0x1F] != 5 || mi[0x21] != 6)) return 0;   /* 5:6:5 seulement */
    if (*bpp != 32 && *bpp != 24 && *bpp != 16) return 0;
    *lfb = *(u32 *)(mi + 0x28);
    *pit = *(u16 *)(mi + 0x10);
    if (*(u16 *)(LOW_VBE + 4) >= 0x300 && *(u16 *)(mi + 0x32)) *pit = *(u16 *)(mi + 0x32);
    return *lfb != 0;
}

/* relève les modes utilisables (une seule profondeur par taille : la meilleure) */
static void enum_modes(void) {
    struct regs16 r = { 0 };
    u8 *vi = (u8 *)LOW_VBE;
    memset(vi, 0, 512);
    memcpy(vi, "VBE2", 4);
    r.eax = 0x4F00; r.edi = LOW_VBE; r.es = 0;
    bios_int(0x10, &r);
    if ((r.eax & 0xFFFF) != 0x004F || memcmp(vi, "VESA", 4)) return;
    u32 lp = ((u32)*(u16 *)(vi + 0x10) << 4) + *(u16 *)(vi + 0x0E);
    int n = 0;
    for (u16 *p = (u16 *)lp; *p != 0xFFFF && n < 255; p++) mode_list[n++] = *p;
    nvmodes = 0;
    for (int i = 0; i < n; i++) {
        u16 w, h, bpp; u32 lfb, pit;
        if (!mode_info(mode_list[i], &w, &h, &bpp, &lfb, &pit)) continue;
        if (w < 640 || h < 480 || w > 1920 || h > 1200) continue;
        int k;
        for (k = 0; k < nvmodes; k++) if (vmodes[k].w == w && vmodes[k].h == h) break;
        if (k < nvmodes) {
            if (bpp > vmodes[k].bpp) { vmodes[k].bpp = bpp; vmodes[k].mode = mode_list[i]; }
            continue;
        }
        if (nvmodes >= 32) continue;
        vmodes[nvmodes].w = w; vmodes[nvmodes].h = h;
        vmodes[nvmodes].bpp = bpp; vmodes[nvmodes].mode = mode_list[i];
        nvmodes++;
    }
    for (int i = 0; i < nvmodes; i++)                /* tri par taille */
        for (int j = i + 1; j < nvmodes; j++)
            if (vmodes[j].w * vmodes[j].h < vmodes[i].w * vmodes[i].h) {
                struct vmode t = vmodes[i]; vmodes[i] = vmodes[j]; vmodes[j] = t;
            }
}

/* ---------- mémoire vidéo en « écriture combinée » ----------
 * Sans cela, chaque écriture dans la mémoire de la carte graphique part seule sur le bus :
 * redessiner l'écran prend des dizaines de millisecondes et l'on voit l'image se construire.
 * 1) pagination (paging.c) et table PAT : l'entrée 1 devient WC ; les pages de l'écran
 *    l'utilisent. Elle l'emporte même si le BIOS a déclaré la zone « non cachée ».
 * 2) sinon (processeur sans PAT) : un registre MTRR libre. */
int video_wc;                           /* 0 : non, 1 : MTRR, 2 : PAT */
int screen_w, screen_h;                     /* taille réelle de l'écran (scr_w et scr_h changent pendant le dessin d'une fenêtre dans son cache) */
static void cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}
static int mtrr_wc(u32 base, u32 size) {
    u32 a, b, c, d;
    cpuid(1, &a, &b, &c, &d);
    if (!(d & (1 << 12))) return 0;
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xFE));
    int cnt = lo & 0xFF;
    if (!(lo & (1 << 10))) return 0;                 /* type WC non géré */
    u32 sz = 1;
    while (sz < size) sz <<= 1;
    if (base & (sz - 1)) return 0;                   /* doit être aligné */
    u32 maskhi = 0xF;                                /* bits d'adresse au-delà de 4 Go */
    cpuid(0x80000000, &a, &b, &c, &d);
    if (a >= 0x80000008) { cpuid(0x80000008, &a, &b, &c, &d); int pa = a & 0xFF; if (pa > 32 && pa <= 52) maskhi = (1u << (pa - 32)) - 1; }
    for (int i = 0; i < cnt; i++) {
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x201 + 2 * i));
        if (lo & 0x800) {                            /* déjà utilisé : même zone ? */
            u32 bl, bh;
            __asm__ volatile("rdmsr" : "=a"(bl), "=d"(bh) : "c"(0x200 + 2 * i));
            if ((bl & 0xFFFFF000) == base) return (bl & 0xFF) == 1;
            continue;
        }
        u32 f = irq_save();
        __asm__ volatile("wbinvd");
        __asm__ volatile("wrmsr" : : "c"(0x200 + 2 * i), "a"(base | 1), "d"(0));
        __asm__ volatile("wrmsr" : : "c"(0x201 + 2 * i), "a"((~(sz - 1) & 0xFFFFF000) | 0x800), "d"(maskhi));
        __asm__ volatile("wbinvd");
        irq_restore(f);
        return 1;
    }
    return 0;
}
static void set_wc(u32 base, u32 size) {
    if (paging_wc(base, size)) video_wc = 2;
    else video_wc = mtrr_wc(base, size);
}

/* copie de ce qui est affiché (en mémoire ordinaire) : seuls les pixels changés sont envoyés */
static u32 *front;
static int front_ok;

/* démarrage UEFI : l'écran est déjà réglé par le chargeur (GOP), on ne peut plus en changer */
#include "bootinfo.h"
extern struct fbi fbi;
static int fb_rgb;                       /* ordre R, V, B en mémoire : il faut échanger */
int video_init_gop(void) {
    if (!fbi.fb || !fbi.fb_w) return 0;
    nvmodes = 0;
    for (u32 i = 0; i < fbi.nmodes && nvmodes < 32; i++) {
        int k;
        for (k = 0; k < nvmodes; k++) if (vmodes[k].w == fbi.modes[i].w && vmodes[k].h == fbi.modes[i].h) break;
        if (k < nvmodes) continue;
        vmodes[nvmodes].w = fbi.modes[i].w; vmodes[nvmodes].h = fbi.modes[i].h; vmodes[nvmodes].bpp = 32; vmodes[nvmodes].mode = i;
        nvmodes++;
    }
    for (int i = 0; i < nvmodes; i++)
        for (int j = i + 1; j < nvmodes; j++)
            if (vmodes[j].w * vmodes[j].h < vmodes[i].w * vmodes[i].h) { struct vmode t = vmodes[i]; vmodes[i] = vmodes[j]; vmodes[j] = t; }
    cur_vmode = 0;
    for (int i = 0; i < nvmodes; i++) if (vmodes[i].w == fbi.fb_w && vmodes[i].h == fbi.fb_h) cur_vmode = i;
    fb = fbi.fb; pitch = fbi.fb_pitch; scr_bpp = 32; fb_rgb = fbi.fb_rgb;
    scr_w = fbi.fb_w; scr_h = fbi.fb_h;
    screen_w = scr_w; screen_h = scr_h;
    bb = kalloc((u32)scr_w * scr_h * 4);
    front = kalloc_try((u32)scr_w * scr_h * 4);
    front_ok = 0;
    set_wc(fb, pitch * scr_h);
    gfx_noclip();
    return 1;
}

int video_set(int idx) {
    if (idx < 0 || idx >= nvmodes) return 0;
    if (uefi) return idx == cur_vmode;          /* UEFI : la résolution change au prochain démarrage */
    u16 w, h, bpp; u32 lfb, pit;
    if (!mode_info(vmodes[idx].mode, &w, &h, &bpp, &lfb, &pit)) return 0;
    struct regs16 r = { 0 };
    r.eax = 0x4F02; r.ebx = vmodes[idx].mode | 0x4000;
    bios_int(0x10, &r);
    if ((r.eax & 0xFFFF) != 0x004F) return 0;
    fb = lfb; pitch = pit; scr_bpp = bpp;
    scr_w = w; scr_h = h; cur_vmode = idx;
    screen_w = w; screen_h = h;
    static u32 bb_size;
    if (!bb || (u32)w * h * 4 != bb_size) {
        kfree(bb); kfree(front);
        bb_size = (u32)w * h * 4; bb = kalloc(bb_size);
        front = kalloc_try(bb_size);
    }
    front_ok = 0;
    set_wc(fb, pitch * h);
    gfx_noclip();
    return 1;
}

/* choisit le mode le plus proche de want_w x want_h */
int video_init(int want_w, int want_h) {
    enum_modes();
    if (!nvmodes) return 0;
    int best = -1;
    for (int i = 0; i < nvmodes; i++)
        if (vmodes[i].w == want_w && vmodes[i].h == want_h) best = i;
    if (best < 0)
        for (int i = 0; i < nvmodes; i++)
            if (vmodes[i].w == 1024 && vmodes[i].h == 768) best = i;
    if (best < 0) best = nvmodes - 1;
    while (best >= 0 && !video_set(best)) best--;
    return best >= 0;
}

static inline void put(u8 *d, u32 c) {
    if (scr_bpp == 32 && fb_rgb) *(u32 *)d = (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16;
    else if (scr_bpp == 32) *(u32 *)d = c;
    else if (scr_bpp == 24) { d[0] = c; d[1] = c >> 8; d[2] = c >> 16; }
    else *(u16 *)d = ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F);
}

/* filtre d'écran (réglages rapides) : luminosité et éclairage nocturne, par tables */
static u8 lut[3][256];
static int filt;
void video_filter(int dim, int night) {
    static const int warm[3] = { 100, 86, 64 };
    filt = dim || night;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++) lut[c][i] = i * (100 - dim) * (night ? warm[c] : 100) / 10000;
    front_ok = 0;                                   /* tout l'écran sera renvoyé */
}
static inline u32 filt_px(u32 c) { return lut[0][c >> 16 & 255] << 16 | lut[1][c >> 8 & 255] << 8 | lut[2][c & 255]; }
static void send(int x, int y, int n) {            /* n pixels de la ligne y, depuis bb */
    u32 *s = bb + y * scr_w + x;
    u8 *d = (u8 *)(fb + y * pitch + x * (scr_bpp / 8));
    if (filt) { int bp = scr_bpp / 8; for (int i = 0; i < n; i++, d += bp) put(d, filt_px(s[i])); }
    else if (scr_bpp == 32 && fb_rgb) for (int i = 0; i < n; i++) { u32 c = s[i]; ((u32 *)d)[i] = (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16; }
    else if (scr_bpp == 32) memcpy(d, s, n * 4);
    else if (scr_bpp == 24) for (int i = 0; i < n; i++, d += 3) put(d, s[i]);
    else for (int i = 0; i < n; i++, d += 2) put(d, s[i]);
}
u32 video_present_us;
u32 perf_us(void);
static void present(int x, int y, int w, int h);
void video_present(int x, int y, int w, int h) {
    u32 t0 = perf_us();
    present(x, y, w, h);
    video_present_us += perf_us() - t0;
}
/* comparaisons rapides (instructions de chaîne du processeur) */
static int first_diff(const u32 *a, const u32 *b, int n) {
    if (n <= 0) return 0;
    const u32 *p = a, *q = b; int c = n;
    __asm__ volatile("cld; repe cmpsl" : "+S"(p), "+D"(q), "+c"(c) : : "memory", "cc");
    int i = (int)(p - a);                        /* une position après le dernier comparé */
    return a[i - 1] != b[i - 1] ? i - 1 : n;
}
static int last_diff(const u32 *a, const u32 *b, int n) {
    const u32 *p = a + n - 1, *q = b + n - 1; int c = n;
    __asm__ volatile("pushfl; cli; std; repe cmpsl; cld; popfl" : "+S"(p), "+D"(q), "+c"(c) : : "memory", "cc");
    int i = (int)(p - a) + 1;
    return a[i] != b[i] ? i : -1;
}
static void present(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > scr_w) w = scr_w - x;
    if (y + h > scr_h) h = scr_h - y;
    if (w <= 0 || h <= 0) return;
    if (!front || !front_ok) {                       /* tout l'écran, une fois */
        for (int j = 0; j < scr_h; j++) send(0, j, scr_w);
        if (front) { memcpy(front, bb, scr_w * scr_h * 4); front_ok = 1; }
        return;
    }
    for (int j = y; j < y + h; j++) {
        u32 *s = bb + j * scr_w + x, *f = front + j * scr_w + x;
        int a = first_diff(s, f, w);             /* premier et dernier pixel changés de la ligne */
        if (a >= w) continue;
        int b = last_diff(s, f, w) + 1;
        memcpy(f + a, s + a, (b - a) * 4);
        send(x + a, j, b - a);
    }
}

void video_put_front(int x, int y, color c) {
    if (x < 0 || y < 0 || x >= scr_w || y >= scr_h) return;
    put((u8 *)(fb + y * pitch + x * (scr_bpp / 8)), filt ? filt_px(c) : c);
    if (front) front[y * scr_w + x] = c;
}
