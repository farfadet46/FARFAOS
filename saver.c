/* saver.c - économiseur d'écran
 *
 * Démarre après quelques minutes sans clavier ni souris (Paramètres > Personnalisation).
 * Quatre modèles : Lucioles (la nuit des farfadets), Étoiles, Horloge, Écran noir.
 * L'image entière est redessinée à chaque pas ; seuls les pixels changés partent à l'écran. */
#include "ui.h"

const char *saver_names[NSAVERS] = { "Lucioles", "\xc3\x89toiles", "Horloge", "\xc3\x89""cran noir" };
static const u8 delays[] = { 1, 2, 3, 5, 10, 15, 30, 60, 255 };   /* minutes ; 255 : jamais */

int saver_delay_min(void) { return cfg.saver_min ? cfg.saver_min : 5; }   /* 0 : réglage d'usine (5 min) */
int saver_step_delay(int dir) {                  /* valeur suivante ou précédente de la liste */
    int cur = saver_delay_min(), k = 0;
    while (k < (int)sizeof delays - 1 && delays[k] < cur) k++;
    k += dir;
    if (k < 0) k = 0;
    if (k >= (int)sizeof delays) k = sizeof delays - 1;
    return delays[k];
}

static int on, kind, preview;
static u32 t_last, t_start;
static u32 seed = 0x12345678;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static float frnd(void) { return (rnd() & 0xFFFF) / 65535.0f; }     /* 0..1 */
static float fsin(float x) { float r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }

/* ---------- Lucioles ---------- */
#define NFLY 46
static struct { float x, y, vx, vy, ph, dph; u32 col; } fly[NFLY];
static u32 *night;                               /* ciel, étoiles et collines (calculé une fois) */
static int night_w, night_h;
static u8 glow[33 * 33];

static int hill_y(int x) {
    return (int)(scr_h * 0.80f + 26 * fsin(x * 0.0042f + 1.3f) + 14 * fsin(x * 0.011f + 0.4f) + 5 * fsin(x * 0.037f));
}
static void build_night(void) {
    if (night && night_w == scr_w && night_h == scr_h) return;
    kfree(night);
    night = kalloc_try(scr_w * scr_h * 4);
    night_w = scr_w; night_h = scr_h;
    if (!night) return;
    for (int y = 0; y < scr_h; y++) {            /* bleu nuit vers presque noir */
        int t = y * 255 / scr_h;
        u32 r = 14 - 9 * t / 255, g = 18 - 12 * t / 255, b = 44 - 30 * t / 255;
        u32 c = r << 16 | g << 8 | b;
        for (int x = 0; x < scr_w; x++) night[y * scr_w + x] = c;
    }
    for (int i = 0; i < scr_w * scr_h / 5000; i++) {     /* étoiles fixes, discrètes */
        int x = rnd() % scr_w, y = rnd() % (scr_h * 3 / 4);
        u32 v = 70 + rnd() % 120;
        night[y * scr_w + x] = v << 16 | v << 8 | (v + 20 > 255 ? 255 : v + 20);
    }
    for (int x = 0; x < scr_w; x++) {            /* collines en ombre chinoise, avec des brins d'herbe */
        int h = hill_y(x);
        if ((rnd() & 7) == 0) h -= rnd() % 9;
        for (int y = h < 0 ? 0 : h; y < scr_h; y++) night[y * scr_w + x] = 0x03050A;
    }
    for (int j = 0; j < 33; j++)                 /* halo d'une luciole */
        for (int i = 0; i < 33; i++) {
            float dx = i - 16, dy = j - 16, d2 = (dx * dx + dy * dy) / 256.0f;
            float a = d2 >= 1 ? 0 : (1 - d2) * (1 - d2) * (1 - d2);
            glow[j * 33 + i] = (u8)(a * 255);
        }
}
static void fly_reset(int i) {
    fly[i].x = frnd() * scr_w;
    fly[i].y = scr_h * (0.35f + 0.55f * frnd());
    fly[i].vx = (frnd() - 0.5f) * 30; fly[i].vy = (frnd() - 0.5f) * 20;
    fly[i].ph = frnd() * 6.28f; fly[i].dph = 0.8f + frnd() * 1.6f;
    static const u32 cols[] = { 0xD8FF6A, 0xF4FF8A, 0xB8FF7A, 0xFFE27A };
    fly[i].col = cols[rnd() % 4];
}
static void add_px(u32 *p, u32 c, u32 a) {      /* lumière ajoutée */
    u32 r = (*p >> 16 & 255) + ((c >> 16 & 255) * a >> 8);
    u32 g = (*p >> 8 & 255) + ((c >> 8 & 255) * a >> 8);
    u32 b = (*p & 255) + ((c & 255) * a >> 8);
    *p = (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}
static void flies_step(float dt) {
    for (int i = 0; i < NFLY; i++) {
        fly[i].vx += (frnd() - 0.5f) * 60 * dt; fly[i].vy += (frnd() - 0.5f) * 50 * dt;
        float lim = 34;
        fly[i].vx = fly[i].vx > lim ? lim : fly[i].vx < -lim ? -lim : fly[i].vx;
        fly[i].vy = fly[i].vy > lim * 0.7f ? lim * 0.7f : fly[i].vy < -lim * 0.7f ? -lim * 0.7f : fly[i].vy;
        if (fly[i].y < scr_h * 0.3f) fly[i].vy += 20 * dt;              /* restent près des collines */
        if (fly[i].y > scr_h * 0.95f) fly[i].vy -= 20 * dt;
        fly[i].x += fly[i].vx * dt; fly[i].y += fly[i].vy * dt;
        if (fly[i].x < -20) fly[i].x = scr_w + 19;
        else if (fly[i].x > scr_w + 20) fly[i].x = -19;
        fly[i].ph += fly[i].dph * dt;
        if (fly[i].ph > 6.2832f) fly[i].ph -= 6.2832f;
    }
}
static void flies_draw(void) {
    if (night) memcpy(bb, night, scr_w * scr_h * 4);
    else memset(bb, 0, scr_w * scr_h * 4);
    for (int i = 0; i < NFLY; i++) {
        float s = 0.5f + 0.5f * fsin(fly[i].ph);
        u32 lum = (u32)(s * s * s * 255);        /* clignotement doux */
        if (lum < 4) continue;
        int cx = (int)fly[i].x, cy = (int)fly[i].y;
        for (int j = 0; j < 33; j++) {
            int y = cy - 16 + j;
            if (y < 0 || y >= scr_h) continue;
            u32 *row = bb + y * scr_w;
            for (int k = 0; k < 33; k++) {
                int x = cx - 16 + k;
                if (x < 0 || x >= scr_w) continue;
                u32 a = glow[j * 33 + k] * lum >> 8;
                if (a) add_px(row + x, fly[i].col, a * 3 / 4);
            }
        }
        for (int j = -1; j <= 1; j++)            /* cœur presque blanc */
            for (int k = -1; k <= 1; k++) {
                int x = cx + k, y = cy + j;
                if (x >= 0 && y >= 0 && x < scr_w && y < scr_h) add_px(bb + y * scr_w + x, 0xFFFFE0, (j || k) ? lum / 2 : lum);
            }
    }
}

/* ---------- Étoiles ---------- */
#define NSTAR 600
static struct { float x, y, z; } star[NSTAR];
static void star_reset(int i, int far) {
    star[i].x = frnd() * 2 - 1; star[i].y = frnd() * 2 - 1;
    star[i].z = far ? 0.85f + frnd() * 0.15f : 0.05f + frnd() * 0.95f;
}
static void stars_step(float dt) {
    for (int i = 0; i < NSTAR; i++) {
        star[i].z -= 0.22f * dt;
        if (star[i].z < 0.03f) star_reset(i, 1);
    }
}
static void stars_draw(void) {
    memset(bb, 0, scr_w * scr_h * 4);
    float k = scr_w * 0.45f;
    for (int i = 0; i < NSTAR; i++) {
        int x = scr_w / 2 + (int)(star[i].x / star[i].z * k), y = scr_h / 2 + (int)(star[i].y / star[i].z * k);
        if (x < 0 || y < 0 || x >= scr_w - 1 || y >= scr_h - 1) { star_reset(i, 1); continue; }
        float n = 1 - star[i].z;
        u32 v = (u32)(n * 230) + 25;
        u32 c = v << 16 | v << 8 | (v + 25 > 255 ? 255 : v + 25);
        u32 *p = bb + y * scr_w + x;
        p[0] = c;
        if (star[i].z < 0.4f) { p[1] = c; p[scr_w] = c; p[scr_w + 1] = c; }
    }
}

/* ---------- Horloge ---------- */
static float cx_, cy_, cvx, cvy;
static void clock_texts(char *a, char *b) {
    static const char *days[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *months[] = { "janvier", "f\xc3\xa9vrier", "mars", "avril", "mai", "juin", "juillet",
                                    "ao\xc3\xbbt", "septembre", "octobre", "novembre", "d\xc3\xa9""cembre" };
    struct datetime t; rtc_read(&t);
    int m = t.month, y = t.year;
    if (m < 3) { m += 12; y--; }
    int dow = (t.day + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7;
    sprintf(a, "%02d:%02d", t.hour, t.min);
    sprintf(b, "%s %d %s", days[dow], t.day, months[(t.month - 1) % 12]);
}
static void clock_step(float dt) {
    int bw = 360, bh = 100;
    cx_ += cvx * dt; cy_ += cvy * dt;
    if (cx_ < 20) { cx_ = 20; cvx = -cvx; }
    if (cx_ > scr_w - bw - 20) { cx_ = scr_w - bw - 20; cvx = -cvx; }
    if (cy_ < 20) { cy_ = 20; cvy = -cvy; }
    if (cy_ > scr_h - bh - 20) { cy_ = scr_h - bh - 20; cvy = -cvy; }
}
static void clock_draw(void) {
    memset(bb, 0, scr_w * scr_h * 4);
    char a[16], b[64];
    clock_texts(a, b);
    int bw = 360, x = (int)cx_, y = (int)cy_;
    int w1 = text_w(&font_huge, a), w2 = text_w(&font_title, b);
    gfx_text(&font_huge, x + (bw - w1) / 2, y, HEX(0xD8DCE8), a);
    gfx_text(&font_title, x + (bw - w2) / 2, y + 58, HEX(0x8088A0), b);
}

/* ---------- vignettes (Paramètres) ---------- */
void saver_thumb(int k, int x, int y, int w, int h) {
    static const u8 pts[][2] = { {12,20},{30,48},{52,30},{70,56},{88,18},{104,42},{20,62},{116,64},{62,12},{96,70} };
    struct rect old = gfx_get_clip(), c = { x, y, w, h };
    if (!rect_intersect(&c, old)) return;
    gfx_clip_rect(c);
    if (k == 0) {
        for (int j = 0; j < h; j++) gfx_fill(x, y + j, w, 1, HEX(0x0E122C - (j * 8 / h) * 0x010102));
        gfx_fill(x, y + h * 4 / 5, w, h - h * 4 / 5, HEX(0x03050A));
        gfx_circle(x + w / 3, y + h * 4 / 5 + 2, 18, HEX(0x03050A));
        gfx_circle(x + w * 3 / 4, y + h * 4 / 5 + 4, 22, HEX(0x03050A));
        for (int i = 0; i < 6; i++) {
            int px = x + pts[i][0] * w / 128, py = y + 22 + pts[i][1] * h / 160;
            gfx_circle(px, py, 5, RGBA(216, 255, 106, 45));
            gfx_circle(px, py, 3, RGBA(216, 255, 106, 90));
            gfx_circle(px, py, 1, HEX(0xF6FFC0));
        }
    } else if (k == 1) {
        gfx_fill(x, y, w, h, HEX(0x000000));
        for (int i = 0; i < 10; i++) {
            int px = x + pts[i][0] * w / 128, py = y + pts[i][1] * h / 80;
            gfx_fill(px, py, i & 1 ? 1 : 2, i & 1 ? 1 : 2, HEX(0xE0E4FF));
        }
        gfx_fill(x + w / 2, y + h / 2, 1, 1, HEX(0x8088A0));
    } else if (k == 2) {
        gfx_fill(x, y, w, h, HEX(0x000000));
        const char *a = "12:00";
        gfx_text(&font_title, x + 24, y + 22, HEX(0xD8DCE8), a);
        gfx_fill(x + 24, y + 50, 50, 3, HEX(0x50586A));
    } else gfx_fill(x, y, w, h, HEX(0x000000));
    gfx_clip_rect(old);
}

/* ---------- commandes ---------- */
int saver_active(void) { return on; }
int saver_ignoring(void) { return on && now_ms - t_start < (preview ? 1200u : 300u); }
void saver_start(int prev) {
    if (on) return;
    on = 1; preview = prev; kind = cfg.saver < NSAVERS ? cfg.saver : 0;
    t_start = t_last = now_ms;
    seed ^= now_ms * 2654435761u;
    if (kind == 0) { build_night(); for (int i = 0; i < NFLY; i++) fly_reset(i); }
    if (kind == 1) for (int i = 0; i < NSTAR; i++) star_reset(i, 0);
    if (kind == 2) { cx_ = frnd() * (scr_w - 400) + 20; cy_ = frnd() * (scr_h - 140) + 20; cvx = 24; cvy = 17; }
    invalidate_screen();
}
int saver_stop(void) {                           /* 1 : il faut verrouiller */
    if (!on) return 0;
    on = 0;
    invalidate_screen();
    return !preview && (cfg.saver_lock || cfg.pw_set);   /* avec un mot de passe : toujours */
}
/* appelé par la boucle du bureau : 1 si l'image a changé */
int saver_tick(void) {
    u32 el = now_ms - t_last;
    if (kind == 3) return 0;
    if (el < (kind == 2 ? 100u : 33u)) return 0;
    t_last = now_ms;
    float dt = (el > 100 ? 100 : el) / 1000.0f;
    if (kind == 0) flies_step(dt); else if (kind == 1) stars_step(dt); else clock_step(dt);
    return 1;
}
void saver_draw(void) {
    gfx_noclip();
    if (kind == 0) flies_draw();
    else if (kind == 1) stars_draw();
    else if (kind == 2) clock_draw();
    else memset(bb, 0, scr_w * scr_h * 4);
}
