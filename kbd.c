/* kbd.c - clavier PS/2 (IRQ1), disposition AZERTY française, Latin-1
 * Touches mortes ^ et ¨ (â ê î ô û, ä ë ï ö ü ÿ), AltGr pour ~ # { [ | ` \ ^ @ ] } ¤ */
#include "kernel.h"

/* index = scancode (jeu 1) ; 0 = pas de caractère */
static const u8 km_norm[0x60] = {
    0, 27, '&', 0xE9, '"', '\'', '(', '-', 0xE8, '_', 0xE7, 0xE0, ')', '=', 8, 9,
    'a', 'z', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '^', '$', 13, 0, 'q', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', 'm', 0xF9, 0xB2, 0, '*', 'w', 'x', 'c', 'v',
    'b', 'n', ',', ';', ':', '!', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '<', 0, 0, 0, 0, 0, 0, 0, 0, 0
};
static const u8 km_shift[0x60] = {
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xB0, '+', 8, 9,
    'A', 'Z', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xA8, 0xA3, 13, 0, 'Q', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 'M', '%', 0, 0, 0xB5, 'W', 'X', 'C', 'V',
    'B', 'N', '?', '.', '/', 0xA7, 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6', '+', '1',
    '2', '3', '0', '.', 0, 0, '>', 0, 0, 0, 0, 0, 0, 0, 0, 0
};
static const u8 km_altgr[0x60] = {
    0, 0, 0, '~', '#', '{', '[', '|', '`', '\\', '^', '@', ']', '}', 0, 0,
    0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0xA4, 0, 0, 0, 0,   /* AltGr+E : € */
};

#define KQ 64
static struct key_event q[KQ];
static volatile int qh, qt;
static u8 shift_l, shift_r, ctrl, alt, altgr, caps, numlock = 1, e0, dead, winkey, win_used;
static u8 held[256];                    /* touches enfoncées : scancode (jeu 1), + 0x80 si préfixe E0 */

static void push(u16 code, u8 ch) {
    int n = (qh + 1) % KQ;
    if (n == qt) return;
    q[qh].code = code; q[qh].ch = ch;
    q[qh].mods = ((shift_l | shift_r) ? MOD_SHIFT : 0) | (ctrl ? MOD_CTRL : 0) |
                 (alt ? MOD_ALT : 0) | (altgr ? MOD_ALTGR : 0) | (winkey && code != K_WIN ? MOD_WIN : 0);
    if (winkey && code != K_WIN) win_used = 1;
    qh = n;
}

/* accent mort + voyelle */
static u8 compose(u8 d, u8 c) {
    static const char base[] = "aeiouAEIOU";
    static const u8 circ[] = { 0xE2, 0xEA, 0xEE, 0xF4, 0xFB, 0xC2, 0xCA, 0xCE, 0xD4, 0xDB };
    static const u8 trem[] = { 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xC4, 0xCB, 0xCF, 0xD6, 0xDC };
    for (int i = 0; base[i]; i++)
        if (base[i] == c) return d == '^' ? circ[i] : trem[i];
    if (d == 0xA8 && c == 'y') return 0xFF;
    return 0;
}

void kbd_scancode(u8 s);
void i8042_poll(void);
static void kbd_irq(void) { i8042_poll(); }   /* lit l'état d'abord : l'octet a pu être déjà pris */
void kbd_scancode(u8 s) {                       /* aussi appelé par le clavier USB */
    if (s == 0xE0) { e0 = 1; return; }
    if (s == 0xE1) { e0 = 0; return; }
    int up = s & 0x80;
    u8 k = s & 0x7F;
    int ext = e0; e0 = 0;
    held[k | (ext ? 0x80 : 0)] = !up;              /* état des touches : jeux (kbd_held) */
    switch (k) {
    case 0x2A: if (!ext) shift_l = !up; return;
    case 0x36: shift_r = !up; return;
    case 0x1D: ctrl = !up; return;
    case 0x38: if (ext) altgr = !up; else alt = !up; return;
    }
    if (ext && (k == 0x5B || k == 0x5C)) {        /* seule : menu Démarrer au relâchement ; sinon modificateur */
        if (!up) { if (!winkey) { winkey = 1; win_used = 0; } return; }
        winkey = 0;
        if (!win_used) push(K_WIN, 0);
        return;
    }
    if (up) return;
    if (k == 0x3A) { caps = !caps; return; }
    if (k == 0x45) { numlock = !numlock; return; }
    if (k >= 0x3B && k <= 0x44) { push(K_F1 + (k - 0x3B), 0); return; }
    if (k == 0x57) { push(K_F11, 0); return; }
    if (k == 0x58) { push(K_F12, 0); return; }
    if (k >= 0x47 && k <= 0x53 && (ext || !numlock || (shift_l | shift_r))) {
        if (k == 0x4A || k == 0x4E) goto chr;          /* - et + du pavé */
        static const u16 nav[] = { K_HOME, K_UP, K_PGUP, 0, K_LEFT, 0, K_RIGHT, 0, K_END,
                                   K_DOWN, K_PGDN, K_INS, K_DEL };
        u16 c = nav[k - 0x47];
        if (c) push(c, 0);
        return;
    }
    if (ext && k == 0x1C) { push(K_ENTER, 13); return; }
    if (ext && k == 0x37) { push(K_PRINT, 0); return; }        /* Impr. écran */
    if (ext && k == 0x35) { push('/', '/'); return; }
chr:
    if (k >= 0x60) return;
    u8 c;
    int sh = shift_l | shift_r;
    if (altgr || (ctrl && alt)) c = km_altgr[k < 0x20 ? k : 0];
    else {
        c = sh ? km_shift[k] : km_norm[k];
        int letter = (km_norm[k] >= 'a' && km_norm[k] <= 'z');
        if (caps && letter) c = sh ? km_norm[k] : km_shift[k];
    }
    if (!c) return;
    if (ctrl && !altgr && !alt) {            /* Ctrl + lettre : code de la lettre AZERTY */
        u8 l = km_norm[k];
        push(l >= 'a' && l <= 'z' ? l : c, l >= 'a' && l <= 'z' ? l : c);
        return;
    }
    if (!altgr && (c == '^' || c == 0xA8) && k == 0x1A) {   /* touche morte */
        if (dead) { push(dead, dead); dead = 0; }
        dead = c;
        return;
    }
    if (dead) {
        u8 d = dead; dead = 0;
        if (c == ' ') { push(d, d); return; }
        u8 r = compose(d, c);
        if (r) { push(r, r); return; }
        push(d, d);
    }
    push(c, c);
}

void kbd_init(void) {
    while (inb(0x64) & 1) inb(0x60);
    irq_set_handler(1, kbd_irq);
}
void kbd_irq_poll(void) { kbd_scancode(inb(0x60)); }

int kbd_get(struct key_event *e) {
    u32 f = irq_save();
    if (qt == qh) { irq_restore(f); return 0; }
    *e = q[qt];
    qt = (qt + 1) % KQ;
    irq_restore(f);
    return 1;
}
int kbd_shift_held(void) { return shift_l | shift_r; }
int kbd_mods(void) { return ((shift_l | shift_r) ? MOD_SHIFT : 0) | (ctrl ? MOD_CTRL : 0) | (alt ? MOD_ALT : 0) | (altgr ? MOD_ALTGR : 0); }

/* Touche maintenue enfoncée ? code : K_HAUT..., caractère de la touche (disposition AZERTY, minuscule),
 * ou 0x200 Maj, 0x201 Ctrl, 0x202 Alt. Les flèches et Origine/Fin du pavé numérique comptent aussi. */
int kbd_held(int code) {
    switch (code) {
    case K_UP: return held[0xC8] || held[0x48];
    case K_DOWN: return held[0xD0] || held[0x50];
    case K_LEFT: return held[0xCB] || held[0x4B];
    case K_RIGHT: return held[0xCD] || held[0x4D];
    case K_HOME: return held[0xC7] || held[0x47];
    case K_END: return held[0xCF] || held[0x4F];
    case K_PGUP: return held[0xC9] || held[0x49];
    case K_PGDN: return held[0xD1] || held[0x51];
    case K_INS: return held[0xD2];
    case K_DEL: return held[0xD3];
    case K_ENTER: return held[0x1C] || held[0x9C];
    case 0x200: return held[0x2A] || held[0x36];
    case 0x201: return held[0x1D] || held[0x9D];
    case 0x202: return held[0x38] || held[0xB8];
    }
    if (code >= K_F1 && code <= K_F10) return held[0x3B + code - K_F1];
    if (code == K_F11) return held[0x57];
    if (code == K_F12) return held[0x58];
    if (code <= 0 || code > 255) return 0;
    if (code >= 'A' && code <= 'Z') code += 32;
    for (int k = 1; k < 0x47; k++)                  /* rangées principales (pas le pavé numérique) */
        if (km_norm[k] == code || km_shift[k] == code) return held[k];
    return 0;
}
void kbd_release_all(void) { for (int i = 0; i < 256; i++) held[i] = 0; }

