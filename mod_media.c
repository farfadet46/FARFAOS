/* mod_media.c - Lecteur multimédia : sons MP3 et WAV, vidéos MPEG-1 (.mpg)
 *
 * MP3 : minimp3 (ext_mp3.c). Vidéo MPEG-1 et son MP2 : pl_mpeg (ext_mpeg.c). WAV : lu directement.
 * Le son est converti en 48 kHz stéréo et envoyé à la carte son (hda.c) ; sans carte son,
 * la lecture avance quand même, en silence, à l'horloge.
 * Le fichier est chargé entièrement en mémoire. Fait partie du module complémentaire (ext.c). */
#include <stddef.h>
#include "version.h"
#include <stdint.h>
#include "ui.h"
#include "lib/minimp3.h"
#define PLM_NO_STDIO
#include "lib/pl_mpeg.h"
void pit_set(int fast);

#define CTRL_H 92
#define BG HEX(0x141414)
#define PANEL HEX(0x202020)
#define TXT HEX(0xF0F0F0)
#define TXT2 HEX(0xA8A8A8)
#define ACC HEX(0xFF8A3D)
#define MAXLIST 512
enum { KD_NONE, KD_WAV, KD_MP3, KD_MPG };

static struct {
    struct window *win;
    int kind, entry, playing, ended;
    u8 *data; int len;
    char name[FS_NAME * 7], title[96], artist[96], err[160];
    int rate, chans;                            /* source */
    u32 total_ms;
    /* position de la source, en échantillons (par canal) */
    u32 src_pos;
    /* WAV */
    u8 *pcm; int bits; u32 frames;
    /* MP3 */
    mp3dec_t dec; u32 *idx; u32 nidx, spf; u32 mpos; s16 fbuf[MINIMP3_MAX_SAMPLES_PER_FRAME]; int fn, fi;
    /* MPEG */
    plm_t *plm; u32 *vid; int vw, vh; u32 vframes;
    s16 *fifo; u32 fr, fw;                      /* son décodé en attente (stéréo, fréquence source) */
    /* conversion de fréquence */
    u32 step, frac; s16 cur[2], nxt[2]; int primed;
    u32 clock_last; double play_t;              /* position à l'horloge (sans carte son, et vidéo) */
    /* liste du dossier */
    u16 list[MAXLIST]; int nlist, lcur;
    int hover, press, drag_seek, drag_vol;
} M;
#define FIFO 65536                              /* échantillons stéréo */

/* ---------- WAV ---------- */
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static int open_wav(void) {
    if (M.len < 44 || memcmp(M.data, "RIFF", 4) || memcmp(M.data + 8, "WAVE", 4)) return 0;
    int fmt_ok = 0;
    for (u32 p = 12; p + 8 <= (u32)M.len; ) {
        u32 sz = rd32(M.data + p + 4);
        if (!memcmp(M.data + p, "fmt ", 4) && sz >= 16) {
            int tag = rd16(M.data + p + 8);
            M.chans = rd16(M.data + p + 10); M.rate = rd32(M.data + p + 12); M.bits = rd16(M.data + p + 22);
            if (tag == 0xFFFE && sz >= 40) tag = rd16(M.data + p + 32);
            if (tag != 1 || (M.bits != 8 && M.bits != 16) || M.chans < 1 || M.chans > 2 || M.rate < 4000 || M.rate > 192000) {
                strcpy(M.err, "Ce WAV n'est pas en PCM 8 ou 16 bits (mono ou st\xc3\xa9r\xc3\xa9o).");
                return -1;
            }
            fmt_ok = 1;
        } else if (!memcmp(M.data + p, "data", 4) && fmt_ok) {
            M.pcm = M.data + p + 8;
            if (sz > (u32)M.len - p - 8) sz = M.len - p - 8;
            M.frames = sz / (M.bits / 8 * M.chans);
            M.total_ms = (u32)((u64)M.frames * 1000 / M.rate);
            return 1;
        }
        p += 8 + sz + (sz & 1);
    }
    return 0;
}
static int wav_read(s16 *out, int max) {
    int n = 0;
    while (n < max && M.src_pos < M.frames) {
        const u8 *p = M.pcm + M.src_pos * (M.bits / 8) * M.chans;
        int l, r;
        if (M.bits == 16) { l = (s16)rd16(p); r = M.chans == 2 ? (s16)rd16(p + 2) : l; }
        else { l = (p[0] - 128) << 8; r = M.chans == 2 ? (p[1] - 128) << 8 : l; }
        out[n * 2] = l; out[n * 2 + 1] = r;
        n++; M.src_pos++;
    }
    return n;
}

/* ---------- MP3 (avec ses étiquettes ID3 : titre et artiste) ---------- */
static void id3_text(const u8 *p, u32 sz, char *out, int max) {
    if (!sz) return;
    int enc = p[0], k = 0;
    p++; sz--;
    if (enc == 1 || enc == 2) {                 /* UTF-16 : seulement le Latin-1 */
        int be = enc == 2, i = 0;
        if (sz >= 2 && p[0] == 0xFE && p[1] == 0xFF) { be = 1; i = 2; }
        else if (sz >= 2 && p[0] == 0xFF && p[1] == 0xFE) { be = 0; i = 2; }
        for (; i + 1 < (int)sz && k < max - 3; i += 2) {
            u32 c = be ? p[i] << 8 | p[i + 1] : p[i + 1] << 8 | p[i];
            if (!c) break;
            if (c < 0x80) out[k++] = c;
            else if (c < 0x800) { out[k++] = 0xC0 | c >> 6; out[k++] = 0x80 | (c & 63); }
            else out[k++] = '?';
        }
    } else if (enc == 3) {                      /* UTF-8 */
        for (u32 i = 0; i < sz && p[i] && k < max - 1; i++) out[k++] = p[i];
    } else {                                    /* Latin-1 -> UTF-8 */
        for (u32 i = 0; i < sz && p[i] && k < max - 3; i++) {
            if (p[i] < 0x80) out[k++] = p[i];
            else { out[k++] = 0xC0 | p[i] >> 6; out[k++] = 0x80 | (p[i] & 63); }
        }
    }
    out[k] = 0;
}
static u32 skip_id3(void) {
    if (M.len < 10 || memcmp(M.data, "ID3", 3)) return 0;
    int ver = M.data[3];
    u32 size = (M.data[6] & 127) << 21 | (M.data[7] & 127) << 14 | (M.data[8] & 127) << 7 | (M.data[9] & 127);
    u32 end = 10 + size;
    if (end > (u32)M.len) end = M.len;
    for (u32 p = 10; ver >= 3 && p + 10 < end; ) {
        u32 fs = ver == 4 ? (M.data[p + 4] & 127) << 21 | (M.data[p + 5] & 127) << 14 | (M.data[p + 6] & 127) << 7 | (M.data[p + 7] & 127)
                          : (u32)M.data[p + 4] << 24 | M.data[p + 5] << 16 | M.data[p + 6] << 8 | M.data[p + 7];
        if (!M.data[p] || fs > end - p - 10) break;
        if (!memcmp(M.data + p, "TIT2", 4)) id3_text(M.data + p + 10, fs, M.title, sizeof M.title);
        if (!memcmp(M.data + p, "TPE1", 4)) id3_text(M.data + p + 10, fs, M.artist, sizeof M.artist);
        p += 10 + fs;
    }
    return end;
}
static int open_mp3(void) {
    u32 start = skip_id3();
    mp3dec_init(&M.dec);
    /* index des trames : durée et déplacement dans le morceau */
    u32 cap = 4096, n = 0, p = start;
    M.idx = kalloc_try(cap * 4);
    if (!M.idx) return -1;
    mp3dec_frame_info_t fi;
    M.spf = 1152;
    while (p < (u32)M.len) {
        int s = mp3dec_decode_frame(&M.dec, M.data + p, M.len - p > 16384 ? 16384 : M.len - p, NULL, &fi);
        if (!fi.frame_bytes) break;
        if (s) {
            if (!n) { M.rate = fi.hz; M.chans = fi.channels; M.spf = s; }
            if (n == cap) { u32 *ni = kalloc_try(cap * 8); if (!ni) break; memcpy(ni, M.idx, cap * 4); kfree(M.idx); M.idx = ni; cap *= 2; }
            M.idx[n++] = p + fi.frame_offset;
        }
        p += fi.frame_bytes;
    }
    if (!n || !M.rate) { strcpy(M.err, "Ce fichier MP3 ne contient aucune trame lisible."); return -1; }
    M.nidx = n;
    M.total_ms = (u32)((u64)n * M.spf * 1000 / M.rate);
    mp3dec_init(&M.dec);
    M.mpos = 0; M.fn = M.fi = 0;
    return 1;
}
static int mp3_read(s16 *out, int max) {
    int n = 0;
    while (n < max) {
        if (M.fi >= M.fn) {                     /* trame suivante */
            if (M.mpos >= M.nidx) break;
            u32 p = M.idx[M.mpos++];
            mp3dec_frame_info_t fi;
            int s = mp3dec_decode_frame(&M.dec, M.data + p, M.len - p > 16384 ? 16384 : M.len - p, M.fbuf, &fi);
            M.fn = s; M.fi = 0;
            if (fi.channels == 1) for (int i = s - 1; i >= 0; i--) { M.fbuf[i * 2] = M.fbuf[i]; M.fbuf[i * 2 + 1] = M.fbuf[i]; }
            continue;
        }
        out[n * 2] = M.fbuf[M.fi * 2]; out[n * 2 + 1] = M.fbuf[M.fi * 2 + 1];
        M.fi++; n++; M.src_pos++;
    }
    return n;
}

/* ---------- MPEG-1 ---------- */
static void on_video(plm_t *p, plm_frame_t *f, void *u) {
    (void)p; (void)u;
    if (!M.vid) return;
    plm_frame_to_bgra(f, (uint8_t *)M.vid, M.vw * 4);
    M.vframes++;
    if (M.win) win_invalidate(M.win);
}
static void on_audio(plm_t *p, plm_samples_t *s, void *u) {
    (void)p; (void)u;
    for (unsigned i = 0; i < s->count; i++) {
        if (M.fw - M.fr >= FIFO) break;         /* plein : on perd (ne devrait pas arriver) */
        for (int c = 0; c < 2; c++) {
            float v = s->interleaved[i * 2 + c] * 32767.0f;
            M.fifo[(M.fw % FIFO) * 2 + c] = v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
        }
        M.fw++;
    }
}
static int open_mpg(void) {
    M.plm = plm_create_with_memory(M.data, M.len, 0);
    if (!M.plm || !plm_probe(M.plm, 5000 * 1024)) { strcpy(M.err, "Cette vid\xc3\xa9o n'est pas au format MPEG-1 (.mpg)."); return -1; }
    M.vw = plm_get_width(M.plm); M.vh = plm_get_height(M.plm);
    if (M.vw <= 0 || M.vh <= 0 || M.vw > 1920 || M.vh > 1088) { strcpy(M.err, "Taille de vid\xc3\xa9o non prise en charge."); return -1; }
    M.vid = kalloc_try(M.vw * M.vh * 4);
    M.fifo = kalloc_try(FIFO * 4);
    if (!M.vid || !M.fifo) { strcpy(M.err, "M\xc3\xa9moire insuffisante pour cette vid\xc3\xa9o."); return -1; }
    plm_set_video_decode_callback(M.plm, on_video, NULL);
    if (plm_get_num_audio_streams(M.plm) > 0) {
        plm_set_audio_decode_callback(M.plm, on_audio, NULL);
        plm_set_audio_enabled(M.plm, 1);
        M.rate = plm_get_samplerate(M.plm);
        plm_set_audio_lead_time(M.plm, 0.25);
    } else plm_set_audio_enabled(M.plm, 0);
    M.chans = 2;
    M.total_ms = (u32)(plm_get_duration(M.plm) * 1000);
    plm_decode(M.plm, 0.001);                   /* première image */
    return 1;
}
static int mpg_read(s16 *out, int max) {
    int n = 0;
    while (n < max && M.fr < M.fw) {
        out[n * 2] = M.fifo[(M.fr % FIFO) * 2]; out[n * 2 + 1] = M.fifo[(M.fr % FIFO) * 2 + 1];
        M.fr++; n++; M.src_pos++;
    }
    return n;
}

/* ---------- conversion vers 48 kHz ---------- */
static int src_read(s16 *out, int max) {
    return M.kind == KD_WAV ? wav_read(out, max) : M.kind == KD_MP3 ? mp3_read(out, max) : mpg_read(out, max);
}
static int resample(s16 *out, int frames) {     /* interpolation linéaire */
    int n = 0;
    while (n < frames) {
        if (!M.primed) { if (src_read(M.cur, 1) < 1 || src_read(M.nxt, 1) < 1) break; M.primed = 1; M.frac = 0; }
        while (M.frac >= 65536) {
            M.cur[0] = M.nxt[0]; M.cur[1] = M.nxt[1];
            if (src_read(M.nxt, 1) < 1) { M.primed = 0; return n; }
            M.frac -= 65536;
        }
        int f = M.frac;
        out[n * 2] = M.cur[0] + ((M.nxt[0] - M.cur[0]) * f >> 16);
        out[n * 2 + 1] = M.cur[1] + ((M.nxt[1] - M.cur[1]) * f >> 16);
        M.frac += M.step; n++;
    }
    return n;
}

/* ---------- position ---------- */
static u32 pos_ms(void) {
    if (M.kind == KD_MPG) return M.plm ? (u32)(plm_get_time(M.plm) * 1000) : 0;
    if (!M.rate) return 0;
    u32 p = (u32)((u64)M.src_pos * 1000 / M.rate);
    u32 q = audio_present() && M.playing ? audio_queued_ms() : 0;
    return p > q ? p - q : 0;
}
static void seek_ms(u32 t) {
    if (t > M.total_ms) t = M.total_ms;
    audio_flush();
    M.primed = 0; M.ended = 0;
    if (M.kind == KD_WAV) M.src_pos = (u32)((u64)t * M.rate / 1000);
    else if (M.kind == KD_MP3) {
        u32 f = (u32)((u64)t * M.rate / 1000 / M.spf);
        if (f > M.nidx) f = M.nidx;
        mp3dec_init(&M.dec);
        M.mpos = f > 2 ? f - 2 : 0;             /* deux trames d'avance pour la réserve du décodeur */
        M.fn = M.fi = 0;
        s16 junk[2304];
        while (M.mpos < f) mp3_read(junk, 1152);
        M.fn = M.fi = 0;
        M.src_pos = f * M.spf;
    } else if (M.kind == KD_MPG) {
        M.fr = M.fw = 0;
        plm_seek(M.plm, t / 1000.0, 0);
        M.src_pos = 0;
    }
    if (M.win) win_invalidate(M.win);
}

/* ---------- ouverture ---------- */
static void unload(void) {
    if (M.plm) { plm_destroy(M.plm); M.plm = NULL; }
    kfree(M.vid); M.vid = NULL; kfree(M.fifo); M.fifo = NULL;
    kfree(M.idx); M.idx = NULL;
    kfree(M.data); M.data = NULL;
    M.kind = KD_NONE; M.playing = 0; M.total_ms = 0; M.src_pos = 0; M.primed = 0;
    M.title[0] = M.artist[0] = M.err[0] = 0;
    audio_flush();
}
static void update_title(void) {
    char t[96];
    if (M.kind) sprintf(t, "%s - Lecteur multim\xc3\xa9""dia", M.name); else strcpy(t, "Lecteur multim\xc3\xa9""dia");
    win_set_title(M.win, t);
}
static void load(int e) {
    unload();
    M.entry = e; M.ended = 0;
    strlcpy(M.name, fs_name(e), sizeof M.name);
    show_toast("Chargement...");
    wm_flush();
    M.data = fs_load(e, 256u * 1024 * 1024, &M.len);
    if (!M.data) { sprintf(M.err, "Impossible d'ouvrir ce fichier : %s", fs_errmsg(fs_err)); return; }
    int r = 0;
    if (name_has_ext(M.name, "wav")) { M.kind = KD_WAV; r = open_wav(); if (!r) strcpy(M.err, "Ce fichier WAV est illisible."); }
    else if (name_has_ext(M.name, "mp3")) { M.kind = KD_MP3; r = open_mp3(); }
    else { M.kind = KD_MPG; r = open_mpg(); }
    if (r <= 0) { int k = M.kind; char err[160]; strcpy(err, M.err); unload(); strcpy(M.err, err); (void)k; return; }
    M.step = M.rate ? (u32)((u64)M.rate * 65536 / 48000) : 65536;
    M.playing = 1;
    M.clock_last = clock_ms();
    pit_set(1);                                 /* horloge rapide : lecture régulière */
}
static void scan_folder(int e) {
    M.nlist = 0; M.lcur = 0;
    u16 *items = kalloc_try(FS_LISTMAX * 2);
    if (!items) return;
    int n = fs_list(FE(e)->parent, items, FS_LISTMAX);
    for (int i = 0; i < n && M.nlist < MAXLIST; i++) {
        if (FE(items[i])->flags & FS_F_DIR || !is_media_name(FE(items[i])->name)) continue;
        if (items[i] == e) M.lcur = M.nlist;
        M.list[M.nlist++] = items[i];
    }
    kfree(items);
}
static void go(int d) {
    if (M.nlist < 1) return;
    if (d && M.nlist > 1) M.lcur = (M.lcur + d + M.nlist) % M.nlist;
    load(M.list[M.lcur]);
    update_title();
    win_invalidate(M.win);
}

/* ---------- lecture (à chaque tour de la boucle du bureau) ---------- */
static void poll(struct window *w) {
    u32 now = clock_ms(), dt = now - M.clock_last;
    M.clock_last = now;
    if (!M.kind || !M.playing) return;
    if (dt > 200) dt = 200;
    static u32 last_draw;
    if (M.kind == KD_MPG) {
        /* la vidéo avance à l'horloge ; le son décodé attend dans la file */
        plm_decode(M.plm, dt / 1000.0);
        if (plm_has_ended(M.plm)) M.ended = 1;
    }
    if (audio_present()) {
        s16 buf[2048];
        int space = audio_space();
        while (space > 0) {
            int n = resample(buf, space > 1024 ? 1024 : space);
            if (n <= 0) break;
            audio_write(buf, n);
            space -= n;
        }
        if (M.kind != KD_MPG && M.primed == 0 && audio_queued_ms() < 60) {
            u32 total = M.kind == KD_WAV ? M.frames : M.nidx * M.spf;
            if (M.src_pos >= total) M.ended = 1;
        }
    } else if (M.kind != KD_MPG) {                /* pas de carte son : on avance en silence */
        s16 junk[2048];
        u32 need = (u32)((u64)dt * M.rate / 1000);
        while (need) { int n = src_read(junk, need > 1024 ? 1024 : need); if (n <= 0) { M.ended = 1; break; } need -= n; }
    } else M.fr = M.fw;                          /* vidéo sans carte son : son jeté */
    if (M.ended) {
        M.playing = 0;
        if (M.nlist > 1 && M.lcur + 1 < M.nlist) { go(1); return; }   /* morceau suivant du dossier */
        seek_ms(0); M.playing = 0;
    }
    if (now - last_draw >= 250) { last_draw = now; win_invalidate(w); }   /* temps écoulé */
}

/* ---------- dessin ---------- */
static void fmt_time(u32 ms, char *o) {
    u32 s = ms / 1000;
    if (s >= 3600) sprintf(o, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    else sprintf(o, "%u:%02u", s / 60, s % 60);
}
static int bar_y(struct window *w) { return CH(w) - CTRL_H + 18; }
static int btn_cx(struct window *w, int k) { return CW(w) / 2 + (k - 1) * 56; }   /* 0 précédent, 1 lecture, 2 suivant */
static int vol_x(struct window *w) { return CW(w) - 150; }

static void play_glyph(int cx, int cy, int playing, color c) {
    if (playing) { gfx_round(cx - 7, cy - 9, 5, 18, 1, c); gfx_round(cx + 2, cy - 9, 5, 18, 1, c); }
    else for (int j = -9; j <= 9; j++) { int l = (9 - ABS(j)) * 14 / 9; gfx_fill(cx - 5, cy + j, l + 1, 1, c); }
}
static void skip_glyph(int cx, int cy, int dir, color c) {
    for (int j = -6; j <= 6; j++) {
        int l = (6 - ABS(j)) * 9 / 6;
        if (dir > 0) gfx_fill(cx - 5, cy + j, l + 1, 1, c); else gfx_fill(cx + 4 - l, cy + j, l + 1, 1, c);
    }
    gfx_fill(dir > 0 ? cx + 5 : cx - 7, cy - 6, 2, 13, c);
}
static void draw(struct window *w) {
    int x = CX(w), y = CY(w), W = CW(w), H = CH(w), ah = H - CTRL_H;
    gfx_fill(x, y, W, ah, BG);
    if (M.kind == KD_MPG && M.vid) {             /* image ajustée, proportions gardées */
        int dw = W, dh = W * M.vh / M.vw;
        if (dh > ah) { dh = ah; dw = ah * M.vw / M.vh; }
        int ox = x + (W - dw) / 2, oy = y + (ah - dh) / 2;
        struct rect r = { ox, oy, dw, dh }, c = gfx_get_clip();
        if (rect_intersect(&r, c))
            for (int j = r.y; j < r.y + r.h; j++) {
                const u32 *src = M.vid + ((j - oy) * M.vh / dh) * M.vw;
                u32 *d = bb + j * scr_w;
                for (int i = r.x; i < r.x + r.w; i++) d[i] = src[(i - ox) * M.vw / dw] & 0xFFFFFF;
            }
    } else {                                     /* son : pochette dessinée, titre, artiste */
        int s = ah - 120 < 220 ? ah - 120 : 220;
        if (s > 60) {
            int cx = x + W / 2 - s / 2, cy = y + (ah - s) / 2 - 30;
            gfx_round(cx, cy, s, s, 16, HEX(0x2A2A2E));
            gfx_round(cx + 8, cy + 8, s - 16, s - 16, 12, M.kind ? HEX(0x3B2A22) : HEX(0x2E2E33));
            int k = s / 4;
            gfx_circle(cx + s / 2 - k / 3, cy + s / 2 + k, k / 2, ACC);
            gfx_round(cx + s / 2 - k / 3 + k / 2 - 6, cy + s / 2 - k, 8, k * 2, 2, ACC);
            gfx_round(cx + s / 2 - k / 3 + k / 2 - 6, cy + s / 2 - k, k, 10, 3, ACC);
            const char *t = M.title[0] ? M.title : M.kind ? M.name : "Aucun morceau";
            gfx_text_ul(&font_title, x + W / 2 - MIN(text_w(&font_title, t), W - 40) / 2, cy + s + 18, TXT, t, W - 40);
            const char *a = M.artist[0] ? M.artist : M.kind ? "" : "Ouvrez un fichier MP3, WAV ou MPG depuis l'Explorateur";
            gfx_text_ul(&font_ui, x + W / 2 - MIN(text_w(&font_ui, a), W - 40) / 2, cy + s + 50, TXT2, a, W - 40);
        }
    }
    if (M.err[0]) {
        int tw = text_w(&font_ui, M.err);
        gfx_round(x + (W - tw) / 2 - 14, y + 16, tw + 28, 34, 6, HEX(0x5A2020));
        gfx_text(&font_ui, x + (W - tw) / 2, y + 25, TXT, M.err);
    } else if (M.kind && !audio_present()) {
        const char *m = "Pas de son : aucune carte son prise en charge sur cet ordinateur.";
        int tw = text_w(&font_sm, m);
        gfx_round(x + (W - tw) / 2 - 10, y + 12, tw + 20, 24, 6, HEX(0x303030));
        gfx_text(&font_sm, x + (W - tw) / 2, y + 16, TXT2, m);
    }
    /* commandes */
    int py = y + ah;
    gfx_fill(x, py, W, CTRL_H, PANEL);
    int by = y + bar_y(w), bw = W - 48;
    u32 pos = pos_ms(), tot = M.total_ms;
    int fill = tot ? (int)((u64)bw * (pos > tot ? tot : pos) / tot) : 0;
    gfx_round(x + 24, by - 2, bw, 4, 2, HEX(0x4A4A4A));
    if (fill > 0) gfx_round(x + 24, by - 2, fill, 4, 2, ACC);
    if (M.kind) gfx_circle(x + 24 + fill, by, M.hover == 10 || M.drag_seek ? 8 : 6, HEX(0xFFFFFF));
    char a[16], b[16];
    fmt_time(pos, a); fmt_time(tot, b);
    gfx_text(&font_sm, x + 24, by + 10, TXT2, a);
    gfx_text(&font_sm, x + W - 24 - text_w(&font_sm, b), by + 10, TXT2, b);
    int cy = py + 60;
    for (int k = 0; k < 3; k++) {
        int cx = x + btn_cx(w, k);
        if (k == 1) gfx_circle(cx, cy, 22, M.hover == 1 ? HEX(0xFFA060) : ACC);
        else if (M.hover == k) gfx_circle(cx, cy, 18, HEX(0x363636));
        color c = k == 1 ? HEX(0x141414) : (M.nlist > 1 ? TXT : HEX(0x606060));
        if (k == 1) play_glyph(cx + (M.playing ? 0 : 2), cy, M.playing, c); else skip_glyph(cx, cy, k == 2 ? 1 : -1, c);
    }
    /* volume */
    int vx = x + vol_x(w), vy = cy;
    gfx_fill(vx - 34, vy - 4, 6, 8, TXT2);
    for (int j = -8; j <= 8; j++) { int l = (8 - ABS(j)) * 6 / 8; gfx_fill(vx - 28, vy + j, 6 - l, 1, TXT2); }
    gfx_round(vx, vy - 2, 110, 4, 2, HEX(0x4A4A4A));
    gfx_round(vx, vy - 2, audio_volume * 110 / 100, 4, 2, TXT);
    gfx_circle(vx + audio_volume * 110 / 100, vy, M.hover == 11 || M.drag_vol ? 7 : 5, HEX(0xFFFFFF));
    /* ouvrir */
    ui_button(x + 24, cy - 16, 96, 32, "Ouvrir...", M.hover == 12 ? UI_HOVER : 0);
}

/* ---------- souris et clavier ---------- */
static void open_cb(int ok, int dir, const char *name, void *ctx) {
    (void)ctx;
    if (!ok || !M.win) return;
    int e = fs_find(dir, name);
    if (e >= 0) { scan_folder(e); load(e); update_title(); win_invalidate(M.win); }
}
static void toggle(void) {
    if (!M.kind) return;
    if (M.playing) { M.playing = 0; audio_flush(); M.primed = 0; seek_ms(pos_ms()); }
    else { M.playing = 1; M.clock_last = clock_ms(); }
}
static int hit(struct window *w, int mx, int my) {
    int ah = CH(w) - CTRL_H, by = bar_y(w), cy = ah + 60;
    if (my >= by - 10 && my <= by + 8 && mx >= 16 && mx <= CW(w) - 16) return 10;
    for (int k = 0; k < 3; k++) if (ABS(mx - btn_cx(w, k)) <= 22 && ABS(my - cy) <= 22) return k;
    if (mx >= vol_x(w) - 8 && mx <= vol_x(w) + 118 && ABS(my - cy) <= 12) return 11;
    if (ui_hit(mx, my, 24, cy - 16, 96, 32)) return 12;
    return -1;
}
static void set_seek(struct window *w, int mx) {
    int bw = CW(w) - 48;
    int v = CLAMP(mx - 24, 0, bw);
    seek_ms((u32)((u64)v * M.total_ms / bw));
}
static void set_vol(struct window *w, int mx) { audio_volume = CLAMP((mx - vol_x(w)) * 100 / 110, 0, 100); }
static int mouse(struct window *w, int ev, int mx, int my, int arg) {
    int h = ev == EV_LEAVE ? -1 : hit(w, mx, my);
    if (ev == EV_DOWN) {
        if (h == 10 && M.kind) { M.drag_seek = 1; set_seek(w, mx); return 1; }
        if (h == 11) { M.drag_vol = 1; set_vol(w, mx); return 1; }
        if (h < 0 && my < CH(w) - CTRL_H && arg == 2) { win_maximize_toggle(w); return 1; }
        if (h < 0 && my < CH(w) - CTRL_H) { toggle(); return 1; }
        M.press = h; return 1;
    }
    if (ev == EV_MOVE && (arg & 1)) {
        if (M.drag_seek) { set_seek(w, mx); return 1; }
        if (M.drag_vol) { set_vol(w, mx); return 1; }
    }
    if (ev == EV_UP) {
        M.drag_seek = M.drag_vol = 0;
        int p = M.press; M.press = -1;
        if (p >= 0 && p == h) {
            if (p == 1) toggle();
            if (p == 0) { if (pos_ms() > 3000 || M.nlist < 2) seek_ms(0); else go(-1); }
            if (p == 2) go(1);
            if (p == 12) filedlg(w, 0, M.kind ? FE(M.entry)->parent : user_dir(UD_MUSIC), "", open_cb, NULL);
        }
        return 1;
    }
    if (ev == EV_WHEEL) { audio_volume = CLAMP(audio_volume - arg * 2, 0, 100); return 1; }
    if (h != M.hover) { M.hover = h; return 1; }
    return 0;
}
static void key(struct window *w, struct key_event *k) {
    switch (k->code) {
    case K_LEFT: seek_ms(pos_ms() > 5000 ? pos_ms() - 5000 : 0); break;
    case K_RIGHT: seek_ms(pos_ms() + 5000); break;
    case K_UP: audio_volume = MIN(100, audio_volume + 5); break;
    case K_DOWN: audio_volume = MAX(0, audio_volume - 5); break;
    case K_ESC: win_close(w); return;
    default:
        if (CTRL_ONLY(k) && k->ch == 'o') { filedlg(w, 0, M.kind ? FE(M.entry)->parent : user_dir(UD_MUSIC), "", open_cb, NULL); return; }
        if (k->mods & (MOD_CTRL | MOD_ALT)) return;
        if (k->ch == ' ') toggle();
        else if (k->ch == 'n' || k->ch == 'N') go(1);
        else if (k->ch == 'p' || k->ch == 'P') go(-1);
        else return;
    }
    win_invalidate(w);
}
static int close(struct window *w) {
    (void)w;
    unload();
    M.win = NULL;
    return 1;
}
static const struct winops ops = { draw, mouse, key, close, NULL, poll };

/* ---------- menus ---------- */
enum { DM_OPEN = 1, DM_CLOSE, DM_PLAY, DM_STOP, DM_BACK, DM_FWD, DM_PREV, DM_NEXT, DM_VUP, DM_VDN, DM_FULL, DM_ABOUT };
static struct menu_item dm_file[] = { { "Ouvrir...\tCtrl+O", DM_OPEN, 0 }, { "", 0, MI_SEP }, { "Fermer\t\xc3\x89""chap", DM_CLOSE, 0 } };
static struct menu_item dm_play[] = { { "Lecture\tEspace", DM_PLAY, 0 }, { "Arr\xc3\xaat", DM_STOP, 0 }, { "", 0, MI_SEP },
    { "Reculer de 5 s\tGauche", DM_BACK, 0 }, { "Avancer de 5 s\tDroite", DM_FWD, 0 }, { "", 0, MI_SEP },
    { "Fichier pr\xc3\xa9""c\xc3\xa9""dent\tP", DM_PREV, 0 }, { "Fichier suivant\tN", DM_NEXT, 0 } };
static struct menu_item dm_view[] = { { "Volume +\tHaut", DM_VUP, 0 }, { "Volume -\tBas", DM_VDN, 0 }, { "", 0, MI_SEP }, { "Agrandir la fen\xc3\xaatre", DM_FULL, 0 } };
static struct menu_item dm_help[] = { { "\xc3\x80 propos du Lecteur", DM_ABOUT, 0 } };
static const struct mbar_menu dm_bar[] = { { "Fichier", dm_file, 3 }, { "Lecture", dm_play, 8 }, { "Affichage", dm_view, 4 }, { "Aide", dm_help, 1 } };
static struct menubar dm_mb;
static void dm_prepare(void *ctx) {
    (void)ctx;
    dm_play[0].label = M.playing ? "Pause\tEspace" : "Lecture\tEspace";
    for (int i = 0; i < 8; i++) if (!(dm_play[i].flags & MI_SEP)) dm_play[i].flags = M.kind ? 0 : MI_OFF;
    dm_play[6].flags = dm_play[7].flags = M.nlist > 1 ? 0 : MI_OFF;
    dm_view[3].flags = M.win->max ? MI_CHECK : 0;
}
static void dm_cb(int id, void *ctx) {
    (void)ctx;
    struct window *w = M.win;
    if (!w) return;
    switch (id) {
    case DM_OPEN: filedlg(w, 0, M.kind ? FE(M.entry)->parent : user_dir(UD_MUSIC), "", open_cb, NULL); return;
    case DM_CLOSE: win_close(w); return;
    case DM_PLAY: toggle(); break;
    case DM_STOP: if (M.playing) toggle(); seek_ms(0); break;
    case DM_BACK: seek_ms(pos_ms() > 5000 ? pos_ms() - 5000 : 0); break;
    case DM_FWD: seek_ms(pos_ms() + 5000); break;
    case DM_PREV: go(-1); return;
    case DM_NEXT: go(1); return;
    case DM_VUP: audio_volume = MIN(100, audio_volume + 5); break;
    case DM_VDN: audio_volume = MAX(0, audio_volume - 5); break;
    case DM_FULL: win_maximize_toggle(w); break;
    case DM_ABOUT: msgbox(w, "Lecteur multim\xc3\xa9""dia", "Lecteur de " OS_REF "\nSon : MP3 et WAV. Vid\xc3\xa9o : MPEG-1 (.mpg).\nDouble-clic sur l'image : agrandir.", MB_OK, NULL, NULL); return;
    }
    win_invalidate(w);
}

void media_open(int e) {
    if (!M.win) {
        M.hover = M.press = -1;
        M.win = win_create(APP_MEDIA, "Lecteur multim\xc3\xa9""dia", IC_MEDIA, 800, 560 + MBAR_H, &ops, NULL);
        if (!M.win) return;
        M.win->minw = 480; M.win->minh = 320 + MBAR_H;
        dm_mb = (struct menubar){ dm_bar, 4, dm_cb, dm_prepare, NULL, -1, -1 };
        M.win->mbar = &dm_mb;
    } else win_focus(M.win);
    if (e >= 0) { scan_folder(e); load(e); }
    update_title();
    win_invalidate(M.win);
}
