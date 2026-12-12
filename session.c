/* session.c - mot de passe de session
 *
 * Seule une empreinte est gardée dans les réglages (secteur 1008) : SHA-256 d'un sel aléatoire
 * et du mot de passe, répétée 20 000 fois pour ralentir les essais en série.
 * Ce mot de passe empêche d'utiliser le bureau ; il ne chiffre pas les fichiers. */
#include "ui.h"
#include "crypto.h"

static void derive(const char *pw, const u8 *salt, u8 *out) {
    struct sha256 s;
    sha256_init(&s);
    sha256_update(&s, salt, 16);
    sha256_update(&s, pw, strlen(pw));
    sha256_final(&s, out);
    for (int i = 0; i < 20000; i++) {
        sha256_init(&s);
        sha256_update(&s, out, 32);
        sha256_update(&s, salt, 16);
        sha256_final(&s, out);
    }
}

int pw_check(const char *pw) {
    if (!cfg.pw_set) return 1;
    u8 h[32];
    derive(pw, cfg.pw_salt, h);
    u8 diff = 0;
    for (int i = 0; i < 32; i++) diff |= h[i] ^ cfg.pw_hash[i];
    memset(h, 0, sizeof h);
    return !diff;
}

void pw_set(const char *pw, const char *hint) {
    for (int i = 0; i < 16; i++) {               /* sel : compteur de cycles, horloge, souris */
        u32 lo, hi;
        __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
        cfg.pw_salt[i] = (u8)(lo ^ (lo >> 8) ^ hi ^ (now_ms >> (i & 7)) ^ (mouse_x * 31 + mouse_y) ^ i * 97);
        for (volatile int k = 0; k < (int)(lo & 63); k++) ;
    }
    derive(pw, cfg.pw_salt, cfg.pw_hash);
    strlcpy(cfg.pw_hint, hint ? hint : "", sizeof cfg.pw_hint);
    cfg.pw_set = 1;
    cfg_save();
}

void pw_clear(void) {
    cfg.pw_set = 0;
    memset(cfg.pw_salt, 0, sizeof cfg.pw_salt);
    memset(cfg.pw_hash, 0, sizeof cfg.pw_hash);
    memset(cfg.pw_hint, 0, sizeof cfg.pw_hint);
    cfg_save();
}
