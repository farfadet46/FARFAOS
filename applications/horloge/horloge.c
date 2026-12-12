/* horloge.c - Horloge : cadran analogique, heure numérique et chronomètre */
#include "farfa.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
static struct {
    Fenetre *win;
    int tab;                    /* 0 horloge, 1 chronomètre */
    int running;
    unsigned start, acc;        /* ms */
    unsigned laps[8]; int nlaps;
    int hover;
    unsigned last;
} K;

static float fsin(float a) { float r; __asm__("fsin" : "=t"(r) : "0"(a)); return r; }
static float fcos(float a) { float r; __asm__("fcos" : "=t"(r) : "0"(a)); return r; }
#define PI 3.14159265f
static const char *mois[] = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
    "août", "septembre", "octobre", "novembre", "décembre" };
static const char *jours[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
static const char *tabs[] = { "Horloge", "Chronomètre" };

static unsigned sw_now(void) { return K.acc + (K.running ? farfa->ms() - K.start : 0); }
static void fmt_sw(unsigned ms, char *o) { formater(o, "%02u:%02u:%02u,%u", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms / 100 % 10); }
static void hand(int cx, int cy, float ang, float len, float back, float wd, couleur c) {
    float s = fsin(ang), co = fcos(ang);
    farfa->ligne(cx - s * back, cy + co * back, cx + s * len, cy - co * len, wd, c);
}

static void dessiner(Fenetre *f) {
    const Theme *t = farfa->theme();
    int W = farfa->fenetre_largeur(f), H = farfa->fenetre_hauteur(f);
    farfa->fond(t->cote);
    int tx = 16;
    for (int i = 0; i < 2; i++) {
        int tw = farfa->texte_largeur(POLICE_NORMALE, tabs[i]) + 28;
        if (K.hover == 10 + i && K.tab != i) farfa->rect_arrondi(tx, 10, tw, 32, 4, t->survol);
        farfa->texte(K.tab == i ? POLICE_GRASSE : POLICE_NORMALE, tx + 14, 19, K.tab == i ? t->texte : t->texte2, tabs[i]);
        if (K.tab == i) farfa->rect_arrondi(tx + tw / 2 - 8, 38, 16, 3, 1, t->accent);
        tx += tw + 4;
    }
    int top = 54;
    couleur cadran = t->sombre ? HEXA(0x2B2B2B) : HEXA(0xFFFFFF);
    if (K.tab == 0) {
        Date d; farfa->date(&d);
        int r = MAX(MIN(W - 40, H - 54 - 120) / 2, 40);
        int cx = W / 2, cy = top + 10 + r;
        farfa->cercle(cx, cy, r + 6, cadran);
        farfa->anneau(cx, cy, r + 6, 1, t->bordure_carte);
        for (int i = 0; i < 60; i++) {
            float a = i * PI / 30, s = fsin(a), c = fcos(a);
            float r0 = i % 5 ? r - 6 : r - 14;
            farfa->ligne(cx + s * r0, cy - c * r0, cx + s * (r - 2), cy - c * (r - 2), i % 5 ? 1.0f : 2.2f, i % 5 ? t->texte3 : t->texte);
        }
        if (r > 70)
            for (int i = 1; i <= 12; i++) {
                char n[4]; formater(n, "%d", i);
                float a = i * PI / 6, rr = r - 30;
                int p = r > 120 ? POLICE_GRANDE : POLICE_NORMALE;
                farfa->texte(p, cx + fsin(a) * rr - farfa->texte_largeur(p, n) / 2, cy - fcos(a) * rr - farfa->police_hauteur(p) / 2, t->texte, n);
            }
        float hs = d.seconde, hm = d.minute + hs / 60, hh = (d.heure % 12) + hm / 60;
        hand(cx, cy, hh * PI / 6, r * 0.52f, 0, 5.0f, t->texte);
        hand(cx, cy, hm * PI / 30, r * 0.78f, 0, 3.4f, t->texte);
        hand(cx, cy, hs * PI / 30, r * 0.86f, r * 0.15f, 1.4f, t->accent);
        farfa->cercle(cx, cy, 5, t->accent);
        farfa->cercle(cx, cy, 2, cadran);
        char s[64];
        formater(s, "%02d:%02d:%02d", d.heure, d.minute, d.seconde);
        int yy = cy + r + 18;
        farfa->texte(POLICE_ENORME, (W - farfa->texte_largeur(POLICE_ENORME, s)) / 2, yy, t->texte, s);
        int m = d.mois, yr = d.annee; if (m < 3) { m += 12; yr--; }
        int wd = (d.jour + 13 * (m + 1) / 5 + yr + yr / 4 - yr / 100 + yr / 400 + 6) % 7;
        formater(s, "%s %d %s %d", jours[wd], d.jour, mois[(d.mois + 11) % 12], d.annee);
        farfa->texte(POLICE_NORMALE, (W - farfa->texte_largeur(POLICE_NORMALE, s)) / 2, yy + 50, t->texte2, s);
    } else {
        char s[32];
        fmt_sw(sw_now(), s);
        int cy = top + 40;
        farfa->texte(POLICE_ENORME, (W - farfa->texte_largeur(POLICE_ENORME, s)) / 2, cy, t->texte, s);
        farfa->texte(POLICE_PETITE, W / 2 - 110, cy + 50, t->texte3, "h");
        farfa->texte(POLICE_PETITE, W / 2 - 40, cy + 50, t->texte3, "min");
        farfa->texte(POLICE_PETITE, W / 2 + 34, cy + 50, t->texte3, "s");
        int by = cy + 84, bx = W / 2;
        for (int i = 0; i < 3; i++) {
            int px = bx + (i - 1) * 64, py = by + 24;
            if (i == 1) {
                farfa->cercle(px, py, 24, K.hover == 21 ? t->accent_survol : t->accent);
                if (K.running) { farfa->rect(px - 7, py - 8, 5, 16, t->sur_accent); farfa->rect(px + 2, py - 8, 5, 16, t->sur_accent); }
                else for (int k = 0; k < 16; k++) farfa->rect(px - 5 + k * 13 / 16, py - 8 + k / 2, 1, 16 - k, t->sur_accent);
            } else {
                farfa->cercle(px, py, 24, K.hover == 20 + i ? t->controle_survol : t->controle);
                farfa->anneau(px, py, 24, 1, t->bordure_controle);
                if (i == 0) {                                   /* remettre à zéro */
                    farfa->anneau(px, py, 8, 1, t->texte);
                    farfa->rect(px - 1, py - 10, 4, 4, t->sombre ? HEXA(0x2D2D2D) : HEXA(0xFBFBFB));
                    farfa->ligne(px, py - 8, px + 4, py - 11, 1.3f, t->texte);
                } else {                                        /* tour */
                    farfa->rect(px - 6, py - 9, 2, 18, t->texte);
                    farfa->rect(px - 4, py - 9, 11, 7, t->texte);
                }
            }
        }
        int ly = by + 70;
        for (int i = 0; i < K.nlaps && ly + 26 < H; i++, ly += 30) {
            int k = K.nlaps - 1 - i;
            char a[16], dd[40];
            formater(a, "Tour %d", k + 1);
            fmt_sw(K.laps[k] - (k ? K.laps[k - 1] : 0), dd);
            farfa->carte(24, ly, W - 48, 26);
            farfa->texte(POLICE_NORMALE, 36, ly + 6, t->texte2, a);
            fmt_sw(K.laps[k], s);
            farfa->texte(POLICE_NORMALE, W / 2 - farfa->texte_largeur(POLICE_NORMALE, dd) / 2, ly + 6, t->texte, dd);
            farfa->texte(POLICE_NORMALE, W - 36 - farfa->texte_largeur(POLICE_NORMALE, s), ly + 6, t->texte2, s);
        }
    }
}

static int hit(Fenetre *f, int mx, int my) {
    int tx = 16;
    for (int i = 0; i < 2; i++) {
        int tw = farfa->texte_largeur(POLICE_NORMALE, tabs[i]) + 28;
        if (mx >= tx && mx < tx + tw && my >= 10 && my < 42) return 10 + i;
        tx += tw + 4;
    }
    if (K.tab == 1) {
        int by = 54 + 40 + 84 + 24, bx = farfa->fenetre_largeur(f) / 2;
        for (int i = 0; i < 3; i++) {
            int dx = mx - (bx + (i - 1) * 64), dy = my - by;
            if (dx * dx + dy * dy <= 26 * 26) return 20 + i;
        }
    }
    return -1;
}
static void start_stop(void) {
    if (K.running) { K.acc += farfa->ms() - K.start; K.running = 0; }
    else { K.start = farfa->ms(); K.running = 1; }
}
static void lap(void) {
    if (!K.running) return;
    if (K.nlaps == 8) { memmove(K.laps, K.laps + 1, 7 * sizeof K.laps[0]); K.nlaps--; }
    K.laps[K.nlaps++] = sw_now();
}
static int souris(Fenetre *f, int ev, int mx, int my, int arg) {
    int h = ev == SOURIS_SORTIE ? -1 : hit(f, mx, my);
    if (ev == SOURIS_APPUI) {
        if (h == 10 || h == 11) K.tab = h - 10;
        else if (h == 21) start_stop();
        else if (h == 20) { K.running = 0; K.acc = 0; K.nlaps = 0; }
        else if (h == 22) lap();
        return 1;
    }
    if (h != K.hover) { K.hover = h; return 1; }
    (void)arg;
    return 0;
}
static void clavier(Fenetre *f, const Touche *k) {
    if (k->code == TOUCHE_TAB) K.tab ^= 1;
    else if (k->car == ' ' && K.tab == 1) start_stop();
    else return;
    farfa->fenetre_redessiner(f);
}
static void seconde(Fenetre *f) { if (K.tab == 0) farfa->fenetre_redessiner(f); }
static void animer(Fenetre *f) {                   /* chronomètre : 10 images par seconde */
    if (K.tab == 1 && K.running && farfa->ms() - K.last >= 100) { K.last = farfa->ms(); farfa->fenetre_redessiner(f); }
}
static int fermer(Fenetre *f) { (void)f; K.win = 0; return 1; }

enum { HM_CLOSE = 1, HM_CLOCK, HM_SW, HM_START, HM_LAP, HM_RESET };
static ElementMenu hm_file[] = { { "Fermer\tAlt+F4", HM_CLOSE, 0 } };
static ElementMenu hm_view[] = { { "Horloge", HM_CLOCK, 0 }, { "Chronomètre", HM_SW, 0 } };
static ElementMenu hm_sw[] = { { "Démarrer\tEspace", HM_START, 0 }, { "Tour", HM_LAP, 0 }, { "Remettre à zéro", HM_RESET, 0 } };
static const Menu hm_bar[] = { { "Fichier", hm_file, 1 }, { "Affichage", hm_view, 2 }, { "Chronomètre", hm_sw, 3 } };
static void preparer_menu(Fenetre *f) {
    hm_view[0].drapeaux = K.tab == 0 ? MENU_COCHE : 0; hm_view[1].drapeaux = K.tab == 1 ? MENU_COCHE : 0;
    hm_sw[0].texte = K.running ? "Arrêter\tEspace" : "Démarrer\tEspace";
    hm_sw[1].drapeaux = K.running ? 0 : MENU_INACTIF;
    hm_sw[2].drapeaux = K.running || K.acc ? 0 : MENU_INACTIF;
    (void)f;
}
static void menu(Fenetre *f, int id) {
    switch (id) {
    case HM_CLOSE: farfa->fenetre_fermer(f); return;
    case HM_CLOCK: K.tab = 0; break;
    case HM_SW: K.tab = 1; break;
    case HM_START: K.tab = 1; start_stop(); break;
    case HM_LAP: lap(); break;
    case HM_RESET: K.running = 0; K.acc = 0; K.nlaps = 0; break;
    }
    farfa->fenetre_redessiner(f);
}
static const Rappels rappels = { dessiner, souris, clavier, fermer, seconde, animer, menu, preparer_menu };

void principal(int fichier) {
    (void)fichier;
    if (K.win) { farfa->fenetre_premier_plan(K.win); return; }
    K.hover = -1;
    K.win = farfa->fenetre_ouvrir("Horloge", 420, 560, &rappels, 0);
    if (K.win) { farfa->fenetre_menus(K.win, hm_bar, 3); farfa->fenetre_limites(K.win, 320, 440, 1); }
}
