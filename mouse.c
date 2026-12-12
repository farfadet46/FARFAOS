/* mouse.c - souris PS/2 par le contrôleur 8042 (IRQ12), avec molette si possible.
 * Sur les portables, le BIOS émule ce contrôleur pour les pavés tactiles et
 * souris USB ("USB Legacy") : en mode protégé, FarfaOS reçoit seul les données. */
#include "kernel.h"

int mouse_present, mouse_wheel_ok;
static u8 pkt[4];
static int pidx, psize = 3;
static volatile s32 acc_dx, acc_dy, acc_wh;
static volatile u8 btns, chg;

static int wait_in(void) { for (int i = 0; i < 200000; i++) if (!(inb(0x64) & 2)) return 1; return 0; }
static int wait_out(void) { for (int i = 0; i < 200000; i++) if (inb(0x64) & 1) return 1; return 0; }
static void ctl(u8 c) { wait_in(); outb(0x64, c); }
static int aux(u8 v) {                       /* octet vers la souris, renvoie l'accusé */
    wait_in(); outb(0x64, 0xD4);
    wait_in(); outb(0x60, v);
    if (!wait_out()) return -1;
    return inb(0x60);
}
static int aux_read(void) { if (!wait_out()) return -1; return inb(0x60); }

/* déplacement (dy positif vers le haut, comme le PS/2), molette, boutons : PS/2 ou USB */
void mouse_inject(int dx, int dy, int wheel, int b) {
    acc_dx += dx; acc_dy -= dy; acc_wh += wheel;
    u8 nb = b;
    if (nb != btns) { btns = nb; chg = 1; }
}
static void mouse_byte(void) {
    u8 b = inb(0x60);
    if (pidx == 0 && !(b & 0x08)) return;     /* resynchronisation */
    pkt[pidx++] = b;
    if (pidx < psize) return;
    pidx = 0;
    s32 dx = pkt[1], dy = pkt[2];
    if (pkt[0] & 0x10) dx -= 256;
    if (pkt[0] & 0x20) dy -= 256;
    if (pkt[0] & 0x40) dx = (pkt[0] & 0x10) ? -255 : 255;     /* débordement : valeur maximale */
    if (pkt[0] & 0x80) dy = (pkt[0] & 0x20) ? -255 : 255;
    if (ABS(dx) + ABS(dy) > 12) { dx += dx / 2; dy += dy / 2; }   /* accélération, paquet par paquet */
    mouse_inject(dx, dy, psize == 4 ? (s8)(pkt[3] << 4) >> 4 : 0, pkt[0] & 7);
}

int mouse_init(void) {
    u32 f = irq_save();
    while (inb(0x64) & 1) inb(0x60);
    ctl(0xA8);                                /* port souris actif */
    ctl(0x20);
    int cfg = aux_read();
    if (cfg < 0) cfg = 0x47;
    cfg |= 0x03;                              /* IRQ1 et IRQ12 */
    cfg &= ~0x20;                             /* horloge souris active */
    ctl(0x60); wait_in(); outb(0x60, (u8)cfg);
    int ok = aux(0xF6) == 0xFA;               /* valeurs par défaut */
    if (ok) {                                 /* molette (IntelliMouse) : 200, 100, 80 */
        aux(0xF3); aux(200); aux(0xF3); aux(100); aux(0xF3); aux(80);
        if (aux(0xF2) == 0xFA) {
            int id = aux_read();
            if (id == 3 || id == 4) { psize = 4; mouse_wheel_ok = 1; }
        }
        aux(0xF3); aux(100);                  /* 100 mesures par seconde */
        aux(0xE8); aux(2);                    /* 4 points par mm */
        ok = aux(0xF4) == 0xFA;
    }
    while (inb(0x64) & 1) inb(0x60);
    mouse_present = ok;
    irq_set_handler(12, i8042_poll);
    irq_restore(f);
    return ok;
}

int mouse_take(struct mouse_state *m) {
    u32 f = irq_save();
    m->dx = acc_dx; m->dy = acc_dy; m->wheel = acc_wh;
    m->buttons = btns; m->changed = chg;
    acc_dx = acc_dy = acc_wh = 0; chg = 0;
    irq_restore(f);
    return m->dx || m->dy || m->wheel || m->changed;
}

/* Octets restés dans le contrôleur 8042 sans interruption (par exemple pendant un appel au BIOS) :
 * on les lit ici, sinon le clavier et la souris resteraient bloqués. */
void kbd_irq_poll(void);
void i8042_poll(void) {
    u32 f = irq_save();
    for (int i = 0; i < 32; i++) {
        u8 st = inb(0x64);
        if (!(st & 1)) break;
        if (st & 0x20) mouse_byte(); else kbd_irq_poll();
    }
    irq_restore(f);
}
