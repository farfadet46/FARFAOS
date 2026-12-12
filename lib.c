/* lib.c - fonctions de base : mémoire, chaînes, formatage, tas */
#include "kernel.h"
#include <stdarg.h>

void *memset(void *d, int c, size_t n) {
    u8 *p = d;
    u32 v = (u8)c * 0x01010101u;
    while (n && ((u32)p & 3)) { *p++ = (u8)c; n--; }
    u32 *q = (u32 *)p;
    while (n >= 4) { *q++ = v; n -= 4; }
    p = (u8 *)q;
    while (n--) *p++ = (u8)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    u32 dw = n >> 2, rb = n & 3;
    __asm__ volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(dw) : : "memory");
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(rb) : : "memory");
    return r;
}
void *memmove(void *d, const void *s, size_t n) {
    u8 *dp = d; const u8 *sp = s;
    if (dp == sp || n == 0) return d;
    if (dp < sp || dp >= sp + n) {
        while (n--) *dp++ = *sp++;
    } else {
        dp += n; sp += n;
        while (n--) *--dp = *--sp;
    }
    return d;
}
int memcmp(const void *a, const void *b, size_t n) {
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) { if (*a != *b) return (u8)*a - (u8)*b; if (!*a) return 0; }
    return 0;
}
int to_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;   /* majuscules accentuées */
    return c;
}
int stricmp(const char *a, const char *b) {
    while (*a && to_lower((u8)*a) == to_lower((u8)*b)) { a++; b++; }
    return to_lower((u8)*a) - to_lower((u8)*b);
}
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)); return r; }
void strlcpy(char *d, const char *s, size_t n) {
    if (!n) return;
    while (--n && *s) *d++ = *s++;
    *d = 0;
}
void strlcat(char *d, const char *s, size_t n) {
    size_t l = strlen(d);
    if (l < n) strlcpy(d + l, s, n - l);
}
int is_space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* sprintf minimal : %d %u %x %X %s %c %02d %5d %-10s %.40s %.*s */
static char *put_num(char *o, u32 v, int base, int neg, int width, int zero, int left) {
    char tmp[16]; int n = 0, up = base < 0;
    if (up) base = -base;
    do { int d = v % base; tmp[n++] = d < 10 ? '0' + d : (up ? 'A' : 'a') + d - 10; v /= base; } while (v);
    if (neg) tmp[n++] = '-';
    int pad = width - n;
    if (!left) while (pad-- > 0) *o++ = zero ? '0' : ' ';
    if (neg && zero && 0) {}
    while (n) *o++ = tmp[--n];
    if (left) while (pad-- > 0) *o++ = ' ';
    return o;
}
int vsprintf(char *buf, const char *fmt, va_list ap) {
    char *o = buf;
    for (; *fmt; fmt++) {
        if (*fmt != '%') { *o++ = *fmt; continue; }
        fmt++;
        int left = 0, zero = 0, width = 0;
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int prec = -1;
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        switch (*fmt) {
        case 'd': { int v = va_arg(ap, int); o = put_num(o, v < 0 ? -v : v, 10, v < 0, width, zero, left); break; }
        case 'u': o = put_num(o, va_arg(ap, u32), 10, 0, width, zero, left); break;
        case 'x': o = put_num(o, va_arg(ap, u32), 16, 0, width, zero, left); break;
        case 'X': o = put_num(o, va_arg(ap, u32), -16, 0, width, zero, left); break;
        case 'c': *o++ = (char)va_arg(ap, int); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int l = strlen(s);
            if (prec >= 0 && l > prec) l = prec;
            int pad = width - l;
            if (!left) while (pad-- > 0) *o++ = ' ';
            for (int k = 0; k < l; k++) *o++ = *s++;
            if (left) while (pad-- > 0) *o++ = ' ';
            break;
        }
        case '%': *o++ = '%'; break;
        default: *o++ = *fmt;
        }
    }
    *o = 0;
    return o - buf;
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}

/* ---------- tas : blocs avec en-tête, premier bloc libre qui convient, fusion à la libération ----------
 * Chaque bloc commence par un en-tête de 16 octets ; la zone rendue est alignée sur 16 octets. */
#define HEAP_START 0x400000                 /* noyau en 1 Mo, pile sous 4 Mo */
#define HMAGIC 0x4B4D454Du                       /* « MEMK » */
struct hblock { u32 size, used, prev, magic; };  /* size : taille totale ; prev : taille du bloc précédent */
static u32 heap_end = 0x1000000, heap_inuse;

static struct hblock *hb_next(struct hblock *b) { return (struct hblock *)((u32)b + b->size); }
static int hb_last(struct hblock *b) { return (u32)b + b->size >= heap_end; }

static u32 heap_holes;
void heap_init(void) {
    u32 kb = EXT_KB;                        /* mémoire au-dessus de 1 Mo */
    if (kb >= 4 * 1024) heap_end = 0x100000 + kb * 1024;
    if (heap_end > 0xC0000000) heap_end = 0xC0000000;
    heap_end &= ~15u;
    struct hblock *b = (struct hblock *)HEAP_START;
    b->size = heap_end - HEAP_START; b->used = 0; b->prev = 0; b->magic = HMAGIC;
    heap_inuse = 0;
}
/* UEFI : la mémoire utilisable a des trous (tables ACPI, micrologiciel...). Chaque trou devient un bloc
 * « occupé » pour toujours ; son en-tête est posé juste avant le trou, dans la mémoire utilisable. */
void heap_init_ranges(const u32 *base, const u32 *end, int n) {
    u32 start = HEAP_START, last = 0;
    struct hblock *prev = 0;
    heap_inuse = 0; heap_holes = 0;
    for (int i = 0; i < n; i++) {
        u32 b = (base[i] + 15) & ~15u, e = end[i] & ~15u;
        if (e <= start + 256) continue;
        if (b < start) b = start;
        if (e - b < 4096) continue;
        if (!prev) {                                 /* première zone : doit commencer en 4 Mo */
            if (b != start) return;                  /* (le chargeur l'a vérifié) */
            prev = (struct hblock *)b; prev->size = e - b; prev->used = 0; prev->prev = 0; prev->magic = HMAGIC;
            last = e; continue;
        }
        /* trou [last, b) : le bloc libre précédent cède ses 64 derniers octets à un bloc occupé */
        if (prev->size < 128) continue;
        prev->size -= 64;
        struct hblock *h = (struct hblock *)(last - 64);
        h->size = b - (last - 64); h->used = 1; h->prev = prev->size; h->magic = HMAGIC;
        heap_holes += h->size;
        struct hblock *f = (struct hblock *)b;
        f->size = e - b; f->used = 0; f->prev = h->size; f->magic = HMAGIC;
        prev = f; last = e;
    }
    if (prev) heap_end = last;
}

void *kalloc_try(u32 size) {                     /* NULL si la mémoire manque */
    u32 need = ((size + 15) & ~15u) + sizeof(struct hblock);
    if (size > heap_end) return 0;
    for (struct hblock *b = (struct hblock *)HEAP_START; ; b = hb_next(b)) {
        if (b->magic != HMAGIC) panic("Tas endommage");
        if (!b->used && b->size >= need) {
            if (b->size - need >= 64) {               /* découpe : le reste devient un bloc libre */
                struct hblock *r = (struct hblock *)((u32)b + need);
                r->size = b->size - need; r->used = 0; r->prev = need; r->magic = HMAGIC;
                if (!hb_last(r)) hb_next(r)->prev = r->size;
                b->size = need;
            }
            b->used = 1;
            heap_inuse += b->size;
            void *p = b + 1;
            memset(p, 0, b->size - sizeof *b);
            return p;
        }
        if (hb_last(b)) return 0;
    }
}
void *kalloc(u32 size) {
    void *p = kalloc_try(size);
    if (!p) panic("Memoire insuffisante (avec QEMU : option -m 64 ou plus)");
    return p;
}
void kfree(void *p) {
    if (!p) return;
    struct hblock *b = (struct hblock *)p - 1;
    if (b->magic != HMAGIC || !b->used) panic("Liberation invalide");
    b->used = 0;
    heap_inuse -= b->size;
    if (!hb_last(b)) {                               /* fusion avec le suivant */
        struct hblock *n = hb_next(b);
        if (!n->used) { b->size += n->size; n->magic = 0; }
    }
    if (b->prev) {                                   /* fusion avec le précédent */
        struct hblock *pr = (struct hblock *)((u32)b - b->prev);
        if (!pr->used) { pr->size += b->size; b->magic = 0; b = pr; }
    }
    if (!hb_last(b)) hb_next(b)->prev = b->size;
}
/* pour les bibliothèques de lib/ (module complémentaire) */
void *malloc(u32 n) { return kalloc_try(n ? n : 1); }
void *calloc(u32 n, u32 m) { u32 t = n * m; return kalloc_try(t ? t : 1); }
void free(void *p) { kfree(p); }
void *realloc(void *p, u32 n) {
    if (!p) return kalloc_try(n ? n : 1);
    struct hblock *b = (struct hblock *)p - 1;
    u32 have = b->size - sizeof *b;
    if (n <= have) return p;
    void *q = kalloc_try(n);
    if (!q) return 0;
    memcpy(q, p, have);
    kfree(p);
    return q;
}
u32 heap_used(void) { return heap_inuse; }
u32 heap_free(void) {                            /* plus grand bloc libre */
    u32 best = 0;
    for (struct hblock *b = (struct hblock *)HEAP_START; ; b = hb_next(b)) {
        if (!b->used && b->size > best) best = b->size;
        if (hb_last(b)) break;
    }
    return best > sizeof(struct hblock) ? best - sizeof(struct hblock) : 0;
}
u32 heap_total(void) { return heap_end - HEAP_START - heap_holes; }

static u32 seed = 0x12345678;
u32 rand32(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

void pit_set(int fast);
int pit_is_fast(void);
extern int uefi;
void bios_int(int n, struct regs16 *r) {
    if (uefi) { r->eflags |= 1; r->eax = 0xFFFF; return; }   /* pas de BIOS : l'appel « échoue » */
    int f = pit_is_fast();
    if (f) pit_set(0);                          /* le BIOS compte ses délais à 18,2 Hz */
    BIOS_CALL(n, r);
    if (f) pit_set(1);
}

/* décompression du format de tools/lzpack.py */
void unpack(const u8 *s, u8 *d, u32 size) {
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

char *strstr(const char *h, const char *n) {
    size_t l = strlen(n);
    if (!l) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, l)) return (char *)h;
    return NULL;
}

/* divisions sur 64 bits (appelées par gcc pour les « u64 / u32 ») */
u64 __udivmoddi4(u64 n, u64 d, u64 *rem) {
    u64 q = 0, r = 0;
    if (!d) { if (rem) *rem = 0; return 0; }
    if (!(d >> 32) && !(n >> 32)) { if (rem) *rem = (u32)n % (u32)d; return (u32)n / (u32)d; }
    for (int i = 63; i >= 0; i--) {
        r = r << 1 | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (u64)1 << i; }
    }
    if (rem) *rem = r;
    return q;
}
u64 __udivdi3(u64 n, u64 d) { return __udivmoddi4(n, d, 0); }
u64 __umoddi3(u64 n, u64 d) { u64 r; __udivmoddi4(n, d, &r); return r; }
s64 __divdi3(s64 n, s64 d) {
    int neg = (n < 0) != (d < 0);
    u64 q = __udivmoddi4(n < 0 ? -(u64)n : (u64)n, d < 0 ? -(u64)d : (u64)d, 0);
    return neg ? -(s64)q : (s64)q;
}
s64 __moddi3(s64 n, s64 d) {
    u64 r; __udivmoddi4(n < 0 ? -(u64)n : (u64)n, d < 0 ? -(u64)d : (u64)d, &r);
    return n < 0 ? -(s64)r : (s64)r;
}
