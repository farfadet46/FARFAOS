/* ============================================================
 * kernel.h - définitions communes du noyau FarfaOS 1.0 (32 bits)
 * ============================================================ */
#ifndef KERNEL_H
#define KERNEL_H

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long u64;
typedef signed long long s64;
typedef signed char    s8;
typedef signed short   s16;
typedef signed int     s32;
typedef u32 size_t;
#define NULL ((void *)0)
#define TRUE 1
#define FALSE 0
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, a, b) ((v) < (a) ? (a) : ((v) > (b) ? (b) : (v)))
#define ABS(a) ((a) < 0 ? -(a) : (a))

/* ---------- ports d'entrée/sortie ---------- */
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void io_wait(void) { outb(0x80, 0); }
static inline void cli(void) { __asm__ volatile("cli"); }
static inline void sti(void) { __asm__ volatile("sti"); }
static inline void hlt(void) { __asm__ volatile("hlt"); }
static inline u32 irq_save(void) { u32 f; __asm__ volatile("pushfl; popl %0; cli" : "=r"(f)); return f; }
static inline void irq_restore(u32 f) { __asm__ volatile("pushl %0; popfl" : : "r"(f)); }

/* ---------- passerelle vers le BIOS (stub.asm) ---------- */
struct regs16 {
    u32 eax, ebx, ecx, edx, esi, edi, ebp, eflags;
    u16 ds, es;
} __attribute__((packed));
#define BIOS_CALL   ((void (*)(int, struct regs16 *))0x8010)
#define BOOT_DRIVE  (*(volatile u8 *)0x8020)
#define PM_MASK1    (*(volatile u8 *)0x8021)
#define PM_MASK2    (*(volatile u8 *)0x8022)
#define EXT_KB      (*(volatile u32 *)0x8024)
#define LOW_VBE     0x0500          /* tampons en mémoire basse pour le BIOS */
#define LOW_MODE    0x0700
#define LOW_DISK    0x90000         /* tampon disque (32 Ko, sous la zone du BIOS en 0x9F000) */
#define LOW_DISK_SECT 64
void bios_int(int n, struct regs16 *r);

/* ---------- bibliothèque (lib.c) ---------- */
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strstr(const char *h, const char *n);
int stricmp(const char *a, const char *b);
char *strcpy(char *d, const char *s);
void strlcpy(char *d, const char *s, size_t n);
void strlcat(char *d, const char *s, size_t n);
int is_space(int c);
int to_lower(int c);
int sprintf(char *buf, const char *fmt, ...);
int vsprintf(char *buf, const char *fmt, __builtin_va_list ap);
void *kalloc(u32 size);
void *kalloc_try(u32 size);
void kfree(void *p);
u32 heap_free(void);             /* allocation définitive, alignée sur 16 */
u32 heap_used(void);
u32 heap_total(void);
void heap_init(void);
void paging_init(void);
int paging_wc(u32 base, u32 size);
u32 mmio_map(u64 phys, u32 size);
u32 pci_bar_mmio(int b, int d, int f, int off);   /* 0 si inutilisable */
void heap_init_ranges(const u32 *base, const u32 *end, int n);
extern int uefi;                         /* démarré par le chargeur UEFI (sinon : BIOS) */
u32 rand32(void);
void unpack(const u8 *src, u8 *dst, u32 size);     /* décompression LZ (tools/lzpack.py) */

/* ---------- interruptions (idt.c) ---------- */
struct iframe {
    u32 gs, fs, es, ds;
    u32 edi, esi, ebp, esp0, ebx, edx, ecx, eax;
    u32 vec, err;
    u32 eip, cs, eflags;
};
void idt_init(void);
void irq_set_handler(int irq, void (*h)(void));
extern volatile u32 ticks;          /* 18,2 par seconde */
#define TICKS_PER_SEC 18
u32 ms_now(void);
void sleep_ticks(u32 n);
void panic(const char *msg);

/* ---------- clavier (kbd.c) ---------- */
enum {
    K_NONE = 0, K_UP = 0x100, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN,
    K_INS, K_DEL, K_F1, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9, K_F10, K_F11, K_F12, K_WIN, K_PRINT,
    K_ENTER = 13, K_BACK = 8, K_TAB = 9, K_ESC = 27
};
#define MOD_SHIFT 1
#define MOD_CTRL  2
#define MOD_ALT   4
#define MOD_ALTGR 8
#define MOD_WIN   16             /* touche Windows tenue (Win+E, Win+D...) */
struct key_event { u16 code; u8 ch; u8 mods; };
void kbd_init(void);
int kbd_get(struct key_event *e);   /* 1 si une touche est disponible */
void serial_log(const char *s);        /* port série COM1 (tests automatiques) */
int kbd_held(int code);              /* touche maintenue enfoncée (jeux) */
void kbd_release_all(void);

/* ---------- souris (mouse.c) ---------- */
struct mouse_state { s32 dx, dy, wheel; u8 buttons; u8 changed; };
int mouse_init(void);
int mouse_take(struct mouse_state *m);
extern int mouse_present, mouse_wheel_ok;

/* ---------- horloge CMOS (rtc.c) ---------- */
struct datetime { int year, month, day, hour, min, sec; };
void rtc_read(struct datetime *t);
void rtc_write(const struct datetime *t);
int days_in_month(int m, int y);

/* ---------- disque (disk.c) ---------- */
int disk_init(void);
int disk_read(u32 lba, u32 count, void *buf);
int disk_write(u32 lba, u32 count, const void *buf);
#define MAX_BDISKS 8
struct bdisk {
    u8 drive, lba, removable, is_usb, writable, writable_hint;
    u8 kind;                        /* 0 : BIOS (INT 13h), 1 : pilote USB, 2 : AHCI (SATA), 3 : NVMe */
    u8 gone;                        /* retiré */
    u8 usb_dev;                     /* découvert par le pilote USB */
    u8 ejected;                     /* éjecté par l'utilisateur : ne pas remonter */
    void *usb;                      /* stockage USB (usbmsc.c) */
    u16 spt, heads;
    u32 sectors;
    char iface[9];                  /* « USB », « ATA », « SATA »... (EDD 3.0), vide si inconnu */
    u8 installed;                      /* disque où FarfaOS est installé (partition DAh) */
};
extern struct bdisk bdisks[MAX_BDISKS];
extern int nbdisks;
int bdisk_read(int d, u32 lba, u32 count, void *buf);
int bdisk_write(int d, u32 lba, u32 count, const void *buf);
int bdisk_attach(int kind, void *drv, u32 sectors, const char *iface);   /* disque d'un pilote natif (UEFI) */
int ahci_rw(void *p, int write, u32 lba, u32 count, void *buf);
int nvme_rw(void *p, int write, u32 lba, u32 count, void *buf);
void ahci_init(void);
void nvme_init(void);
extern int disk_lba;
extern u32 disk_sectors_read, disk_sectors_written;
const char *cpu_brand(void);
void i8042_poll(void);
extern u32 ram_kb;
extern int mem_source;
void mem_detect(void);

/* ---------- énergie (power.c) ---------- */
void sys_poweroff(void);
void sys_reboot(void);

#endif
