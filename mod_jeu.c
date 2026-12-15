/* mod_jeu.c - « kit jeux » des applications : sons mélangés, musique, sprites, dessin dans une
 * image, grand texte (polices TrueType). Appelé par mod_apps.c (API C) et mod_lua.c (via l'API).
 *
 * Son : jusqu'à 12 voix mélangées en 48 kHz stéréo, plus une musique lue au fil de l'eau (MP3 ou
 * WAV, en boucle). Le mélangeur est appelé par audio_poll() (hda.c) et garde une petite avance
 * dans l'anneau de la carte son : 50 ms quand l'horloge rapide est active (jeux), 120 ms sinon.
 * Les sons d'une application s'arrêtent quand elle se ferme (jeu_fin_appli).
 *
 * Fait partie du module complémentaire (ext.c). */
#include <stddef.h>
#include <stdint.h>
#include "ui.h"
#include "jeu.h"
#include "lib/minimp3.h"

int pit_is_fast(void);
extern void (*audio_mix_hook)(void);

/* ======================================================================
 * Sons
 * ====================================================================== */
#define NSND 256
#define NVOIX 12
#define SND_MAX_FRAMES (48000u * 60 * 3)            /* 3 minutes décodées au plus pour un son */
struct snd { int used, owner; s16 *pcm; u32 frames; u32 rate; int chans; u32 gen; };
struct voix { int used, owner, snd, vol, loop; u64 pos; u64 step; };
static struct snd sons[NSND];
static struct voix voix[NVOIX];
/* numéro d'un son : place + 256 x génération (un ancien numéro ne désigne jamais un nouveau son) */
static int snd_slot(int id) { int k = id & 255; return id > 0 && k > 0 && sons[k].used && (u32)(id >> 8) == sons[k].gen ? k : -1; }

struct mus {
    int on, owner, loop, vol, kind;                 /* kind : 1 WAV, 2 MP3 */
    const u8 *data; u32 len; u8 *own;
    u32 rate; int chans;
    /* WAV */
    const u8 *pcm; u32 frames, wpos; int bits;
    /* MP3 */
    mp3dec_t dec; u32 p, start;
    /* file d'attente du son décodé, stéréo, fréquence de la source */
    s16 q[2 * 8192]; u32 qr, qw;                    /* indices en trames, modulo 8192 */
    u64 frac;                                       /* position entre deux trames (16 bits) */
    s16 prev[2];
};
static struct mus M;

static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

/* WAV : PCM 8, 16, 24 bits ou flottant 32 bits ; renvoie 0 si ce n'en est pas un */
static int wav_parse(const u8 *b, u32 n, int *fmt, int *chans, u32 *rate, int *bits, const u8 **pcm, u32 *bytes) {
    if (n < 44 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) return 0;
    *fmt = 0; *pcm = NULL;
    for (u32 p = 12; p + 8 <= n;) {
        u32 l = rd32(b + p + 4);
        if (!memcmp(b + p, "fmt ", 4) && l >= 16 && p + 8 + 16 <= n) {
            *fmt = rd16(b + p + 8); *chans = rd16(b + p + 10); *rate = rd32(b + p + 12); *bits = rd16(b + p + 22);
            if (*fmt == 0xFFFE && l >= 26) *fmt = rd16(b + p + 8 + 24);          /* WAVE_FORMAT_EXTENSIBLE */
        } else if (!memcmp(b + p, "data", 4)) {
            *pcm = b + p + 8; *bytes = MIN(l, n - (p + 8));
            break;
        }
        if (l > n) break;
        p += 8 + l + (l & 1);
    }
    if (!*pcm || *chans < 1 || *chans > 2 || *rate < 4000 || *rate > 192000) return 0;
    if (!((*fmt == 1 && (*bits == 8 || *bits == 16 || *bits == 24)) || (*fmt == 3 && *bits == 32))) return 0;
    return 1;
}
static int wav_sample(const u8 *p, int fmt, int bits) {
    if (fmt == 3) {                                 /* flottant : -1..1 */
        union { u32 u; float f; } v; v.u = rd32(p);
        float f = v.f;
        if (f != f) f = 0;
        if (f > 1) f = 1;
        if (f < -1) f = -1;
        return (int)(f * 32767);
    }
    if (bits == 8) return ((int)p[0] - 128) << 8;
    if (bits == 16) return (s16)rd16(p);
    return (s16)(p[1] | p[2] << 8);                 /* 24 bits : les 16 bits du haut */
}
static int is_mp3(const u8 *b, u32 n) {
    if (n >= 3 && !memcmp(b, "ID3", 3)) return 1;
    return n >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0;
}

int jeu_son_charger(int owner, const void *data, int n) {
    const u8 *b = data;
    if (!b || n <= 0) return 0;
    int k = 1;
    while (k < NSND && sons[k].used) k++;
    if (k >= NSND) return 0;
    struct snd *s = &sons[k];
    int fmt, ch, bits; u32 rate, bytes; const u8 *pcm;
    if (wav_parse(b, n, &fmt, &ch, &rate, &bits, &pcm, &bytes)) {
        u32 fr = bytes / (ch * bits / 8);
        if (fr > SND_MAX_FRAMES) fr = SND_MAX_FRAMES;
        s->pcm = kalloc_try(fr * ch * 2 + 4);
        if (!s->pcm) return 0;
        for (u32 i = 0; i < fr * ch; i++) s->pcm[i] = wav_sample(pcm + i * (bits / 8), fmt, bits);
        s->frames = fr; s->rate = rate; s->chans = ch;
    } else if (is_mp3(b, n)) {
        static mp3dec_t dec; mp3dec_frame_info_t fi;
        static s16 fb[MINIMP3_MAX_SAMPLES_PER_FRAME];
        mp3dec_init(&dec);
        u32 cap = 48000, fr = 0; int chs = 0; u32 rt = 0;
        s16 *out = kalloc_try(cap * 4);
        if (!out) return 0;
        for (u32 p = 0; p < (u32)n;) {
            int got = mp3dec_decode_frame(&dec, b + p, MIN((u32)n - p, 16384), fb, &fi);
            if (!fi.frame_bytes) break;
            p += fi.frame_bytes;
            if (!got) continue;
            if (!chs) { chs = fi.channels; rt = fi.hz; }
            if (fi.channels != chs) continue;
            if (fr + got > cap) {
                if (cap >= SND_MAX_FRAMES) break;
                u32 nc = MIN(cap * 2, SND_MAX_FRAMES);
                s16 *o2 = kalloc_try(nc * 4);
                if (!o2) break;
                memcpy(o2, out, fr * chs * 2); kfree(out); out = o2; cap = nc;
            }
            u32 take = MIN((u32)got, cap - fr);
            memcpy(out + fr * chs, fb, take * chs * 2);
            fr += take;
        }
        if (!fr || chs < 1 || chs > 2) { kfree(out); return 0; }
        s->pcm = out; s->frames = fr; s->rate = rt; s->chans = chs;
    } else return 0;
    s->used = 1; s->owner = owner; s->gen = (s->gen + 1) & 0x3FFFFF;
    if (!s->gen) s->gen = 1;
    return k | s->gen << 8;
}
static void voix_stop(int v) { voix[v].used = 0; }
void jeu_son_liberer(int owner, int id) {
    id = snd_slot(id);
    if (id < 0 || sons[id].owner != owner) return;
    for (int v = 0; v < NVOIX; v++) if (voix[v].used && voix[v].snd == id) voix_stop(v);
    kfree(sons[id].pcm);
    u32 g = sons[id].gen;
    memset(&sons[id], 0, sizeof sons[id]);
    sons[id].gen = g;
}
static void mix_poll(void);
static void hook(void) { audio_mix_hook = mix_poll; }
/* renvoie un numéro de voix (> 0), 0 si impossible ; la voix la plus ancienne est reprise si besoin */
int jeu_son_jouer(int owner, int id, int vol, int loop) {
    id = snd_slot(id);
    if (id < 0 || sons[id].owner != owner || !audio_present()) return 0;
    hook();
    int v = -1;
    for (int k = 0; k < NVOIX && v < 0; k++) if (!voix[k].used) v = k;
    if (v < 0) {                                    /* toutes prises : la plus ancienne non en boucle */
        u64 best = ~0ull;
        for (int k = 0; k < NVOIX; k++) if (!voix[k].loop && voix[k].pos < best) { best = voix[k].pos; v = k; }
        if (v < 0) return 0;
    }
    struct voix *x = &voix[v];
    x->used = 1; x->owner = owner; x->snd = id; x->vol = CLAMP(vol, 0, 100); x->loop = !!loop;
    x->pos = 0; x->step = ((u64)sons[id].rate << 16) / 48000;
    return v + 1;
}
void jeu_son_arreter(int owner, int v) {
    for (int k = 0; k < NVOIX; k++)
        if (voix[k].used && voix[k].owner == owner && (v <= 0 || k == v - 1)) voix_stop(k);
}
void jeu_son_regler(int owner, int v, int vol) {
    if (v > 0 && v <= NVOIX && voix[v - 1].used && voix[v - 1].owner == owner) voix[v - 1].vol = CLAMP(vol, 0, 100);
}
int jeu_son_joue(int owner, int v) { return v > 0 && v <= NVOIX && voix[v - 1].used && voix[v - 1].owner == owner; }

/* ---------- musique ---------- */
static void mus_reset(void) {
    M.qr = M.qw = 0; M.frac = 0; M.prev[0] = M.prev[1] = 0;
    if (M.kind == 1) M.wpos = 0;
    else { mp3dec_init(&M.dec); M.p = M.start; }
}
/* remplit la file ; 0 à la fin des données */
static int mus_fill(void) {
    while (((M.qw - M.qr) & 0xFFFF) < 4096) {
        if (M.kind == 1) {
            if (M.wpos >= M.frames) return 0;
            int bps = M.bits / 8;
            u32 n = MIN(M.frames - M.wpos, 1024u);
            for (u32 i = 0; i < n; i++) {
                const u8 *p = M.pcm + (u64)(M.wpos + i) * M.chans * bps;
                int l = wav_sample(p, M.bits == 32 ? 3 : 1, M.bits), r = M.chans == 2 ? wav_sample(p + bps, M.bits == 32 ? 3 : 1, M.bits) : l;
                u32 w = (M.qw + i) & 8191;
                M.q[2 * w] = l; M.q[2 * w + 1] = r;
            }
            M.qw += n; M.wpos += n;
        } else {
            static s16 fb[MINIMP3_MAX_SAMPLES_PER_FRAME];
            mp3dec_frame_info_t fi;
            if (M.p >= M.len) return 0;
            int got = mp3dec_decode_frame(&M.dec, M.data + M.p, MIN(M.len - M.p, 16384u), fb, &fi);
            if (!fi.frame_bytes) return 0;
            M.p += fi.frame_bytes;
            if (!got) continue;
            if (!M.rate) { M.rate = fi.hz; M.chans = fi.channels; }
            for (int i = 0; i < got; i++) {
                u32 w = (M.qw + i) & 8191;
                int l = fb[i * fi.channels], r = fi.channels == 2 ? fb[i * 2 + 1] : l;
                M.q[2 * w] = l; M.q[2 * w + 1] = r;
            }
            M.qw += got;
        }
    }
    return 1;
}
int jeu_musique(int owner, const void *data, int n, int loop, int vol, int copy) {
    if (M.own) kfree(M.own);
    memset(&M, 0, sizeof M);
    const u8 *b = data;
    if (!b || n <= 0 || !audio_present()) return 0;
    int fmt, ch, bits; u32 rate, bytes; const u8 *pcm;
    if (wav_parse(b, n, &fmt, &ch, &rate, &bits, &pcm, &bytes)) M.kind = 1;
    else if (is_mp3(b, n)) M.kind = 2;
    else return 0;
    if (copy) {                                     /* données d'un programme Lua : gardées ici */
        M.own = kalloc_try(n);
        if (!M.own) return 0;
        memcpy(M.own, b, n); b = M.own;
        if (M.kind == 1) wav_parse(b, n, &fmt, &ch, &rate, &bits, &pcm, &bytes);
    }
    M.data = b; M.len = n; M.owner = owner; M.loop = !!loop; M.vol = CLAMP(vol, 0, 100);
    if (M.kind == 1) { M.pcm = pcm; M.bits = bits; M.chans = ch; M.rate = rate; M.frames = bytes / (ch * bits / 8); }
    else {
        M.start = 0;
        if (n > 10 && !memcmp(b, "ID3", 3))         /* étiquette ID3v2 sautée */
            M.start = 10 + ((b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127));
        if (M.start >= (u32)n) M.start = 0;
    }
    mus_reset();
    if (!mus_fill() && M.qw == M.qr) { if (M.own) kfree(M.own); memset(&M, 0, sizeof M); return 0; }
    if (!M.rate) M.rate = 44100;
    M.on = 1;
    hook();
    return 1;
}
void jeu_musique_arreter(int owner) {
    if (!M.on || M.owner != owner) return;
    if (M.own) kfree(M.own);
    memset(&M, 0, sizeof M);
}
void jeu_musique_volume(int owner, int vol) { if (M.on && M.owner == owner) M.vol = CLAMP(vol, 0, 100); }
int jeu_musique_joue(int owner) { return M.on && M.owner == owner; }

/* ---------- mélangeur ---------- */
static void mix_poll(void) {
    int any = M.on;
    for (int k = 0; k < NVOIX; k++) any |= voix[k].used;
    if (!any) return;
    u32 target = pit_is_fast() ? 50 : 120;
    static s16 out[2 * 256];
    static s32 acc[2 * 256];
    while (audio_queued_ms() < target && audio_space() >= 256) {
        memset(acc, 0, sizeof acc);
        for (int k = 0; k < NVOIX; k++) {
            struct voix *x = &voix[k];
            if (!x->used) continue;
            struct snd *s = &sons[x->snd];
            if (!s->used) { x->used = 0; continue; }
            int g = x->vol * 256 / 100;
            for (int i = 0; i < 256; i++) {
                u32 f = (u32)(x->pos >> 16);
                if (f + 1 >= s->frames) {
                    if (x->loop && s->frames > 1) { x->pos = 0; f = 0; }
                    else { x->used = 0; break; }
                }
                int t = (int)(x->pos & 0xFFFF);
                const s16 *a = s->pcm + f * s->chans, *b = a + s->chans;
                int l = a[0] + ((b[0] - a[0]) * t >> 16);
                int r = s->chans == 2 ? a[1] + ((b[1] - a[1]) * t >> 16) : l;
                acc[2 * i] += l * g >> 8; acc[2 * i + 1] += r * g >> 8;
                x->pos += x->step;
            }
        }
        if (M.on) {
            u64 step = ((u64)M.rate << 16) / 48000;
            int g = M.vol * 256 / 100;
            for (int i = 0; i < 256; i++) {
                if (((M.qw - M.qr) & 0xFFFF) < 2 && !mus_fill() && ((M.qw - M.qr) & 0xFFFF) < 2) {
                    if (M.loop) { mus_reset(); if (!mus_fill()) { M.on = 0; break; } }
                    else { M.on = 0; break; }
                }
                u32 a = M.qr & 8191, b = (M.qr + 1) & 8191;
                int t = (int)(M.frac & 0xFFFF);
                int l = M.q[2 * a] + ((M.q[2 * b] - M.q[2 * a]) * t >> 16);
                int r = M.q[2 * a + 1] + ((M.q[2 * b + 1] - M.q[2 * a + 1]) * t >> 16);
                acc[2 * i] += l * g >> 8; acc[2 * i + 1] += r * g >> 8;
                M.frac += step;
                M.qr += (u32)(M.frac >> 16); M.frac &= 0xFFFF;
            }
            if (!M.on && M.own) { kfree(M.own); M.own = NULL; }
            if (((M.qw - M.qr) & 0xFFFF) < 4096 && M.on) mus_fill();
        }
        for (int i = 0; i < 512; i++) {
            s32 v = acc[i];
            if (v > 32767) v = 32767;                /* écrêtage */
            if (v < -32768) v = -32768;
            out[i] = v;
        }
        audio_write(out, 256);
    }
}

/* ======================================================================
 * Sprites : partie d'une image, agrandie ou réduite, tournée, retournée
 * ====================================================================== */
/* (cx, cy) : centre de la destination ; dw, dh : taille de destination (avant rotation) ;
 * angle en degrés (sens des aiguilles d'une montre) ; flags : JEU_MIROIR_H, JEU_MIROIR_V, JEU_LISSE */
static float sinf_(float a) {                       /* sinus, |erreur| < 1e-4 */
    const float pi = 3.14159265f;
    while (a > pi) a -= 2 * pi;
    while (a < -pi) a += 2 * pi;
    float a2 = a * a;
    return a * (1 - a2 / 6 * (1 - a2 / 20 * (1 - a2 / 42 * (1 - a2 / 72 * (1 - a2 / 110)))));
}
static inline u32 px_at(const u32 *px, int iw, int x, int y) { return px[y * iw + x]; }
void jeu_sprite(const u32 *px, int iw, int ih, int sx, int sy, int sl, int sh,
                float cx, float cy, float dw, float dh, float angle, int flags, int opacity) {
    if (!px || iw <= 0 || ih <= 0) return;
    if (sl <= 0 || sh <= 0) { sx = 0; sy = 0; sl = iw; sh = ih; }
    if (sx < 0) { sl += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sl > iw) sl = iw - sx;
    if (sy + sh > ih) sh = ih - sy;
    if (sl <= 0 || sh <= 0 || dw < 0.5f || dh < 0.5f || opacity <= 0) return;
    if (opacity > 255) opacity = 255;
    float rad = angle * 3.14159265f / 180, sn = sinf_(rad), cs = sinf_(rad + 1.5707963f);
    if (angle == 0) { sn = 0; cs = 1; }
    /* boîte englobante à l'écran */
    float hw = dw / 2, hh = dh / 2;
    float ex = (cs < 0 ? -cs : cs) * hw + (sn < 0 ? -sn : sn) * hh, ey = (sn < 0 ? -sn : sn) * hw + (cs < 0 ? -cs : cs) * hh;
    struct rect c = gfx_get_clip();
    int x0 = (int)(cx - ex) - 1, x1 = (int)(cx + ex) + 2, y0 = (int)(cy - ey) - 1, y1 = (int)(cy + ey) + 2;
    if (x0 < c.x) x0 = c.x;
    if (y0 < c.y) y0 = c.y;
    if (x1 > c.x + c.w) x1 = c.x + c.w;
    if (y1 > c.y + c.h) y1 = c.y + c.h;
    if (x0 >= x1 || y0 >= y1) return;
    /* pour chaque pixel de l'écran : point de l'image (en 16.16) */
    float kx = sl / dw, ky = sh / dh;
    int mh = flags & JEU_MIROIR_H, mv = flags & JEU_MIROIR_V, lisse = flags & JEU_LISSE;
    for (int y = y0; y < y1; y++) {
        float ry = y + 0.5f - cy;
        u32 *row = bb + y * scr_w;
        for (int x = x0; x < x1; x++) {
            float rx = x + 0.5f - cx;
            float u = (rx * cs + ry * sn + hw) * kx, v = (-rx * sn + ry * cs + hh) * ky;     /* rotation inverse */
            if (u < 0 || v < 0 || u >= sl || v >= sh) continue;
            if (mh) u = sl - u;
            if (mv) v = sh - v;
            u32 s;
            if (lisse) {
                float fu = u - 0.5f, fv = v - 0.5f;
                int iu = (int)(fu + 1) - 1, iv = (int)(fv + 1) - 1;
                int tu = (int)((fu - iu) * 256), tv = (int)((fv - iv) * 256);
                int u0 = CLAMP(iu, 0, sl - 1), u1 = CLAMP(iu + 1, 0, sl - 1), v0 = CLAMP(iv, 0, sh - 1), v1 = CLAMP(iv + 1, 0, sh - 1);
                u32 p00 = px_at(px, iw, sx + u0, sy + v0), p10 = px_at(px, iw, sx + u1, sy + v0);
                u32 p01 = px_at(px, iw, sx + u0, sy + v1), p11 = px_at(px, iw, sx + u1, sy + v1);
                u32 r = 0;
                for (int sh8 = 0; sh8 < 32; sh8 += 8) {
                    int a = (p00 >> sh8 & 255) * (256 - tu) + (p10 >> sh8 & 255) * tu;
                    int b = (p01 >> sh8 & 255) * (256 - tu) + (p11 >> sh8 & 255) * tu;
                    r |= (u32)(((a * (256 - tv) + b * tv) >> 16) & 255) << sh8;
                }
                s = r;
            } else {
                int iu = (int)u, iv = (int)v;
                if (iu >= sl) iu = sl - 1;
                if (iv >= sh) iv = sh - 1;
                s = px_at(px, iw, sx + iu, sy + iv);
            }
            u32 a = (s >> 24) * (u32)opacity / 255;
            if (!a) continue;
            row[x] = a >= 255 ? (s & 0xFFFFFF) : blend(row[x], s, a);
        }
    }
}

/* ======================================================================
 * Dessiner dans une image
 * ====================================================================== */
static struct { int on; u32 *sbb; int sw, sh; struct rect sc; u32 *px, *old; int w, h; } TC;
int jeu_cible(u32 *px, int w, int h) {
    if (TC.on || !px || w <= 0 || h <= 0) return 0;
    TC.old = kalloc_try((u32)w * h * 4);
    if (!TC.old) return 0;
    memcpy(TC.old, px, (u32)w * h * 4);
    TC.sbb = bb; TC.sw = scr_w; TC.sh = scr_h; TC.sc = gfx_get_clip();
    TC.px = px; TC.w = w; TC.h = h; TC.on = 1;
    bb = px; scr_w = w; scr_h = h;
    gfx_noclip();
    return 1;
}
/* les primitives écrivent des pixels sans opacité : un pixel modifié devient opaque, les autres
 * gardent leur opacité (une image transparente le reste là où l'on n'a pas dessiné) */
void jeu_cible_fin(void) {
    if (!TC.on) return;
    for (u32 i = 0, n = (u32)TC.w * TC.h; i < n; i++)
        TC.px[i] = TC.px[i] == TC.old[i] ? TC.old[i] : (TC.px[i] | 0xFF000000u);
    kfree(TC.old); TC.old = NULL;
    bb = TC.sbb; scr_w = TC.sw; scr_h = TC.sh;
    gfx_clip_rect(TC.sc);
    TC.on = 0;
}
int jeu_cible_active(void) { return TC.on; }

/* ======================================================================
 * Grand texte : polices TrueType (Liberation, celles du Lecteur PDF)
 * ====================================================================== */
void *pdf_sub_font(int k);                          /* mod_pdffont.c : 0 sans, 1 sans gras, 2 serif, 3 serif gras, 4 mono */
unsigned char *tt_bitmap(void *f, int gid, float scale, int *w, int *h, int *xo, int *yo);
float tt_scale(void *f, float px);
void tt_vmetrics(void *f, int *asc, int *desc);
int pdf_tt_index(void *f, int cp);
int pdf_tt_advance(void *f, int gid);

#define NGC 1024
struct gly { int used; u16 size; u8 font; u32 cp; int w, h, xo, yo; float adv; u8 *bm; u32 age; };
static struct gly gc[NGC];
static u32 gage;
static int font_of(int style) {
    int f = style & 3;                              /* JEU_SANS 0, JEU_SERIF 1, JEU_MONO 2 */
    if (f == 2) return 4;
    return f * 2 + ((style & JEU_GRAS) ? 1 : 0);
}
static struct gly *glyph(int font, int size, u32 cp) {
    u32 h = (cp * 2654435761u ^ size * 40503u ^ font * 977u) % NGC;
    for (int k = 0; k < 8; k++) {
        struct gly *g = &gc[(h + k) % NGC];
        if (g->used && g->cp == cp && g->size == size && g->font == font) { g->age = ++gage; return g; }
    }
    void *f = pdf_sub_font(font);
    if (!f) return NULL;
    struct gly *g = NULL;                           /* place libre, sinon la plus ancienne des 8 */
    for (int k = 0; k < 8; k++) {
        struct gly *c = &gc[(h + k) % NGC];
        if (!c->used) { g = c; break; }
        if (!g || c->age < g->age) g = c;
    }
    if (g->used) { kfree(g->bm); }
    memset(g, 0, sizeof *g);
    float sc = tt_scale(f, size);
    int gid = pdf_tt_index(f, cp);
    if (!gid && cp != ' ') gid = pdf_tt_index(f, '?');
    g->bm = tt_bitmap(f, gid, sc, &g->w, &g->h, &g->xo, &g->yo);
    g->adv = pdf_tt_advance(f, gid) * sc;
    g->used = 1; g->size = size; g->font = font; g->cp = cp; g->age = ++gage;
    return g;
}
static u32 u8_next(const u8 **s) {
    const u8 *p = *s;
    u32 c = *p++;
    if (c >= 0xC0 && (*p & 0xC0) == 0x80) {
        if (c < 0xE0) c = (c & 0x1F) << 6 | (*p++ & 0x3F);
        else if (c < 0xF0 && (p[1] & 0xC0) == 0x80) { c = (c & 0x0F) << 12 | (p[0] & 0x3F) << 6 | (p[1] & 0x3F); p += 2; }
        else { while ((*p & 0xC0) == 0x80) p++; c = '?'; }
    }
    *s = p;
    return c;
}
/* dessine (draw = 1) ou mesure le texte ; y : haut du texte ; renvoie x après le texte */
static int ttf_run(int x, int y, u32 col, const char *s, int size, int style, int draw) {
    if (!s) return x;
    size = CLAMP(size, 6, 200);
    int font = font_of(style);
    void *f = pdf_sub_font(font);
    if (!f) return x;
    int asc, desc; tt_vmetrics(f, &asc, &desc);
    float sc = tt_scale(f, size), base = y + asc * sc, pen = x;
    struct rect c = gfx_get_clip();
    u32 ca = col >> 24;
    const u8 *p = (const u8 *)s;
    while (*p) {
        u32 cp = u8_next(&p);
        if (cp == '\n' || cp == '\r') continue;
        struct gly *g = glyph(font, size, cp);
        if (!g) continue;
        if (draw && g->bm && ca) {
            int gx = (int)(pen + 0.5f) + g->xo, gy = (int)(base + 0.5f) + g->yo;
            for (int j = 0; j < g->h; j++) {
                int yy = gy + j;
                if (yy < c.y || yy >= c.y + c.h) continue;
                u32 *row = bb + yy * scr_w;
                const u8 *m = g->bm + j * g->w;
                for (int i = 0; i < g->w; i++) {
                    int xx = gx + i;
                    if (!m[i] || xx < c.x || xx >= c.x + c.w) continue;
                    u32 a = m[i] * ca / 255;
                    row[xx] = a >= 255 ? (col & 0xFFFFFF) : blend(row[xx], col, a);
                }
            }
        }
        pen += g->adv;
    }
    return (int)(pen + 0.5f);
}
int jeu_texte(int x, int y, u32 col, const char *s, int size, int style) { return ttf_run(x, y, col, s, size, style, 1); }
int jeu_texte_largeur(const char *s, int size, int style) { return ttf_run(0, 0, 0, s, size, style, 0); }
int jeu_texte_hauteur(int size, int style) {
    void *f = pdf_sub_font(font_of(style));
    if (!f) return size;
    int asc, desc; tt_vmetrics(f, &asc, &desc);
    return (int)((asc - desc) * tt_scale(f, CLAMP(size, 6, 200)) + 0.5f);
}

/* ======================================================================
 * Fin d'une application : ses sons s'arrêtent et sont libérés
 * ====================================================================== */
void jeu_fin_appli(int owner) {
    jeu_son_arreter(owner, 0);
    jeu_musique_arreter(owner);
    for (int k = 1; k < NSND; k++) if (sons[k].used && sons[k].owner == owner) { u32 g = sons[k].gen; kfree(sons[k].pcm); memset(&sons[k], 0, sizeof sons[k]); sons[k].gen = g; }
    if (TC.on) jeu_cible_fin();
}
