/* idt.c - table des interruptions, PIC, minuteur */
#include "kernel.h"

struct idt_entry { u16 off_lo, sel; u8 zero, flags; u16 off_hi; } __attribute__((packed));
static struct idt_entry idt[256];
static struct { u16 limit; u32 base; } __attribute__((packed)) idtr;
extern u32 isr_table[48];
static void (*irq_handlers[16])(void);
volatile u32 ticks;

static void pic_remap(u8 m1, u8 m2) {
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 4);    outb(0xA1, 2);
    outb(0x21, 1);    outb(0xA1, 1);
    outb(0x21, m1);   outb(0xA1, m2);
}

void irq_set_handler(int irq, void (*h)(void)) {
    irq_handlers[irq] = h;
    u8 m1 = PM_MASK1, m2 = PM_MASK2;
    if (irq < 8) m1 &= ~(1 << irq);
    else { m2 &= ~(1 << (irq - 8)); m1 &= ~(1 << 2); }
    PM_MASK1 = m1; PM_MASK2 = m2;           /* aussi utilisés par bios_call */
    outb(0x21, m1); outb(0xA1, m2);
}

/* L'horloge peut battre 10 fois plus vite (182 Hz) pour interroger souvent l'USB ;
 * « ticks » garde son rythme de 18,2 par seconde. */
static int timer_div = 1, timer_sub;
static void timer_irq(void) { if (++timer_sub >= timer_div) { timer_sub = 0; ticks++; } }
void pit_set(int fast) {
    u32 f = irq_save();
    u16 dv = fast ? 6554 : 0;                   /* 0 = 65536 : 18,2 Hz */
    outb(0x43, 0x36); outb(0x40, dv & 0xFF); outb(0x40, dv >> 8);
    timer_div = fast ? 10 : 1; timer_sub = 0;
    irq_restore(f);
}
int pit_is_fast(void) { return timer_div == 10; }

void idt_init(void) {
    for (int i = 0; i < 48; i++) {
        u32 a = isr_table[i];
        idt[i].off_lo = a & 0xFFFF; idt[i].off_hi = a >> 16;
        idt[i].sel = 0x08; idt[i].zero = 0; idt[i].flags = 0x8E;
    }
    idtr.limit = sizeof(idt) - 1; idtr.base = (u32)idt;
    __asm__ volatile("lidt %0" : : "m"(idtr));
    PM_MASK1 = 0xFF; PM_MASK2 = 0xFF;
    pic_remap(0xFF, 0xFF);
    irq_set_handler(0, timer_irq);
}

static const char *exc_names[] = {
    "Division par zero", "Debogage", "NMI", "Point d'arret", "Debordement", "Hors limites",
    "Instruction invalide", "Coprocesseur absent", "Double faute", "Segment coprocesseur",
    "TSS invalide", "Segment absent", "Faute de pile", "Protection generale", "Faute de page",
    "Reserve", "Erreur coprocesseur", "Alignement", "Machine", "SIMD"
};

void isr_dispatch(struct iframe *f) {
    if (f->vec < 32) {
        char buf[120];
        sprintf(buf, "Exception %u (%s) a l'adresse %x, code %x",
                f->vec, f->vec < 20 ? exc_names[f->vec] : "?", f->eip, f->err);
        panic(buf);
    }
    int irq = f->vec - 32;
    if (irq == 7 || irq == 15) {            /* interruptions parasites */
        outb(irq == 7 ? 0x20 : 0xA0, 0x0B);
        u8 isr = inb(irq == 7 ? 0x20 : 0xA0);
        if (!(isr & 0x80)) { if (irq == 15) outb(0x20, 0x20); return; }
    }
    if (irq_handlers[irq]) irq_handlers[irq]();
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

u32 ms_now(void) { return ticks * 55; }
void sleep_ticks(u32 n) { u32 t = ticks; while (ticks - t < n) hlt(); }
