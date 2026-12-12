/* paging.c - pagination « identité » en mode PAE (pages de 2 Mo) et table PAT
 *
 * Les 4 premiers Go sont vus tels quels. La pagination sert à deux choses :
 *  - la mémoire de l'écran en « écriture combinée » (entrée 1 de la PAT, bit PWT) ;
 *  - voir les registres des cartes que l'UEFI place au-delà de 4 Go : on leur prête une fenêtre
 *    de 2 Mo prise dans le tas (la mémoire vive dessous n'est alors plus utilisée). */
#include "kernel.h"
u32 pci_read32(int b, int d, int f, int off);

static u64 pdpt[4] __attribute__((aligned(32)));
static u64 pd[4][512] __attribute__((aligned(4096)));
int paging_on, paging_pat;

static void cpuid1(u32 *c, u32 *d) { u32 a, b; __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(*c), "=d"(*d) : "a"(1), "c"(0)); }
static void flush(void) { u32 v; __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(v) : : "memory"); }

void paging_init(void) {
    u32 c, d;
    cpuid1(&c, &d);
    if (!(d & (1 << 6))) return;                     /* pas de PAE */
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 512; j++) pd[i][j] = ((u64)(i * 512 + j) << 21) | 0x83;   /* présente, écriture, 2 Mo */
        pdpt[i] = (u32)pd[i] | 1;
    }
    u32 f = irq_save();
    if (d & (1 << 16)) {                             /* PAT : WB, WC, UC-, UC (deux fois) */
        __asm__ volatile("wbinvd");
        __asm__ volatile("wrmsr" : : "c"(0x277), "a"(0x00070106), "d"(0x00070106));
        paging_pat = 1;
    }
    u32 cr4, cr0;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4 | 0x20));
    __asm__ volatile("mov %0, %%cr3" : : "r"(pdpt));
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %0, %%cr0; jmp 1f; 1:" : : "r"(cr0 | 0x80000000u) : "memory");
    irq_restore(f);
    paging_on = 1;
}

/* écriture combinée sur [base, base + size) ; 1 si fait */
int paging_wc(u32 base, u32 size) {
    if (!paging_on || !paging_pat) return 0;
    for (u32 a = base & ~0x1FFFFFu; a < base + size && a >= (base & ~0x1FFFFFu); a += 0x200000) {
        u64 *e = &pd[a >> 30][(a >> 21) & 511];
        *e = (*e & ~0x18ull) | 0x08;                 /* PWT : entrée 1 = WC */
    }
    __asm__ volatile("wbinvd");
    flush();
    return 1;
}

/* registres d'une carte : adresse utilisable par le noyau (0 si impossible) */
u32 mmio_map(u64 phys, u32 size) {
    if (phys + size <= 0x100000000ull) return (u32)phys;
    if (!paging_on) return 0;
    u64 p0 = phys & ~0x1FFFFFull;
    u32 span = (u32)((phys + size - p0 + 0x1FFFFF) & ~0x1FFFFFull);
    u8 *m = kalloc_try(span + 0x200000);
    if (!m) return 0;
    u32 v = ((u32)m + 0x1FFFFF) & ~0x1FFFFFu;
    for (u32 k = 0; k < span; k += 0x200000) {
        u32 a = v + k;
        pd[a >> 30][(a >> 21) & 511] = (p0 + k) | 0x83 | 0x18;   /* PCD + PWT : non mis en cache */
    }
    flush();
    return v + (u32)(phys - p0);
}

/* barre mémoire d'un périphérique PCI (32 ou 64 bits) */
u32 pci_bar_mmio(int b, int d, int f, int off) {
    u32 lo = pci_read32(b, d, f, off);
    if (lo & 1) return 0;
    u64 a = lo & ~15u;
    if ((lo & 6) == 4) a |= (u64)pci_read32(b, d, f, off + 4) << 32;
    if (!a) return 0;
    return mmio_map(a, 0x10000);
}
