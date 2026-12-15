/* hda.c - son : contrôleur Intel High Definition Audio (PC depuis 2006 environ)
 *
 * Commandes aux codecs par les anneaux CORB/RIRB ; chaque prise de sortie (haut-parleurs, casque,
 * sortie ligne) est reliée à un convertisseur numérique-analogique en suivant les connexions du codec.
 * Un seul flux de sortie : 48 kHz, 16 bits, stéréo, dans un anneau de 64 Ko rempli par audio_write().
 * Pas d'interruption : audio_poll() (boucle du bureau) maintient un peu de silence d'avance. */
#include "ui.h"
#include "usb.h"
void time_calibrate(void);

#define RING     65536
#define NBDL     4
#define SAFE     4096                   /* octets jamais remplis : l'anneau ne paraît jamais plein */
#define MIN_AHEAD 9600                  /* 50 ms de silence d'avance quand rien ne joue */

static volatile u8 *mm;
static u32 *corb, *rirb;
static int corb_n, rirb_n, rirb_rp;
static volatile u8 *sd;                 /* descripteur du flux de sortie */
static u8 *ring;
static u32 wr;                          /* position d'écriture dans l'anneau */
static int present;
static u8 *custom_wav;
static const u8 *custom_pcm;
static u32 custom_bytes, custom_frames, custom_pos, custom_rate;
static int custom_bits, custom_chans;
static u32 wav_u32(const u8 *p);
static u16 wav_u16(const u8 *p);
int audio_volume = 80;                  /* 0 à 100 */
int audio_mute;
char audio_name[64] = "Aucune carte son prise en charge";
static char log_buf[1024];
static int log_len;

static void hlog(const char *fmt, ...) {
    char l[256];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsprintf(l, fmt, ap);
    __builtin_va_end(ap);
    if (log_len + n + 2 < (int)sizeof log_buf) { memcpy(log_buf + log_len, l, n); log_len += n; log_buf[log_len++] = '\n'; log_buf[log_len] = 0; }
}
const char *audio_log(void) { return log_buf; }

static u32 r32(int o) { return *(volatile u32 *)(mm + o); }
static u16 r16(int o) { return *(volatile u16 *)(mm + o); }
static u8 r8(int o) { return mm[o]; }
static void w32(int o, u32 v) { *(volatile u32 *)(mm + o) = v; }
static void w16(int o, u16 v) { *(volatile u16 *)(mm + o) = v; }
static void w8(int o, u8 v) { mm[o] = v; }
static int wait16(int o, u16 mask, u16 val, u32 ms) {
    u64 dl = usb_deadline(ms);
    while ((r16(o) & mask) != val) { if (usb_expired(dl)) return 0; udelay(10); }
    return 1;
}

/* ---------- commandes aux codecs ---------- */
static int cmd_ok;
static u32 verb(int cad, int nid, u32 v) {
    int wp = (r16(0x48) + 1) % corb_n;
    corb[wp] = (u32)cad << 28 | (u32)nid << 20 | (v & 0xFFFFF);
    w16(0x48, wp);
    u64 dl = usb_deadline(50);
    while ((r16(0x58) & 0xFF) == rirb_rp) {
        if (usb_expired(dl)) { cmd_ok = 0; return 0xFFFFFFFF; }
        udelay(5);
    }
    rirb_rp = (rirb_rp + 1) % rirb_n;
    w8(0x5D, 5);                            /* acquitte (QEMU s'arrête sinon après RINTCNT réponses) */
    cmd_ok = 1;
    return rirb[rirb_rp * 2];
}
static u32 param(int cad, int nid, int p) { return verb(cad, nid, 0xF0000 | p); }
static void set_amp(int cad, int nid, int out, int idx, int gain) {   /* gauche et droite, non muet */
    verb(cad, nid, 0x30000 | (out ? 0x8000 : 0x4000) | 0x3000 | (idx << 8) | (gain & 0x7F));
}

/* ---------- graphe du codec ---------- */
#define MAXN 96
static struct { u32 caps, pincaps, cfg; u8 type, nconn, conn[16]; } nd[MAXN];
static int nstart, ncount;

static int conn_list(int cad, int nid, u8 *out) {
    u32 l = param(cad, nid, 0x0E);
    int n = l & 0x7F, lng = l & 0x80, k = 0;
    for (int i = 0; i < n && k < 16; i += lng ? 2 : 4) {
        u32 e = verb(cad, nid, 0xF0200 | i);
        for (int j = 0; j < (lng ? 2 : 4) && i + j < n && k < 16; j++)
            out[k++] = lng ? (e >> (16 * j)) & 0xFF : (e >> (8 * j)) & 0xFF;   /* (formes longues : numéros < 256) */
    }
    return k;
}
static int idx_ok(int nid) { return nid >= nstart && nid < nstart + ncount && nid - nstart < MAXN; }
#define N(nid) nd[(nid) - nstart]

/* cherche un chemin de nid vers un convertisseur de sortie ; path[0] = nid */
static int find_path(int nid, int *path, int depth) {
    path[depth] = nid;
    if (!idx_ok(nid)) return 0;
    if (N(nid).type == 0) return depth + 1;              /* convertisseur numérique-analogique */
    if (depth >= 5) return 0;
    for (int i = 0; i < N(nid).nconn; i++) {
        int c = N(nid).conn[i];
        if (!idx_ok(c) || c == nid) continue;
        int t = N(c).type;
        if (t != 0 && t != 2 && t != 3) continue;       /* sortie, mélangeur, sélecteur */
        int r = find_path(c, path, depth + 1);
        if (r) return r;
    }
    return 0;
}

static int setup_codec(int cad, int tag) {
    u32 sub = param(cad, 0, 4);
    if (!cmd_ok) return 0;
    int afg = -1;
    for (int i = 0; i < (int)(sub & 0xFF); i++) {
        int n = ((sub >> 16) & 0xFF) + i;
        if ((param(cad, n, 5) & 0xFF) == 1) { afg = n; break; }
    }
    if (afg < 0) return 0;
    u32 vid = param(cad, 0, 0);
    hlog("codec %d : %04x:%04x, groupe audio %d", cad, vid >> 16, vid & 0xFFFF, afg);
    verb(cad, afg, 0x70500);                            /* alimentation D0 */
    mdelay(10);
    u32 w = param(cad, afg, 4);
    nstart = (w >> 16) & 0xFF; ncount = w & 0xFF;
    if (ncount > MAXN) ncount = MAXN;
    for (int i = 0; i < ncount; i++) {
        int n = nstart + i;
        N(n).caps = param(cad, n, 9);
        N(n).type = (N(n).caps >> 20) & 0xF;
        N(n).nconn = (N(n).caps & (1 << 8)) ? conn_list(cad, n, N(n).conn) : 0;
        if (N(n).type == 4) { N(n).pincaps = param(cad, n, 0x0C); N(n).cfg = verb(cad, n, 0xF1C00); }
    }
    int used = 0;
    for (int i = 0; i < ncount; i++) {
        int n = nstart + i;
        if (N(n).type != 4 || !(N(n).pincaps & (1 << 4))) continue;     /* prise capable de sortie */
        u32 c = N(n).cfg;
        int conn = c >> 30, dev = (c >> 20) & 0xF;
        if (conn == 1 || dev > 2) continue;             /* non câblée, ou pas une sortie son */
        int path[8], len = find_path(n, path, 0);
        if (!len) continue;
        static const char *dn[] = { "sortie ligne", "haut-parleurs", "casque" };
        hlog("  prise %d (%s) -> convertisseur %d en %d etape(s)", n, dn[dev], path[len - 1], len - 1);
        for (int k = 0; k < len; k++) {
            int x = path[k];
            verb(cad, x, 0x70500);
            if (k + 1 < len && N(x).nconn > 1 && N(x).type != 2) {   /* choisit l'entrée qui mène au convertisseur */
                for (int j = 0; j < N(x).nconn; j++) if (N(x).conn[j] == path[k + 1]) verb(cad, x, 0x70100 | j);
            }
            u32 oc = param(cad, x, 0x12);                /* amplificateur de sortie : 0 dB */
            if (N(x).caps & (1 << 2)) set_amp(cad, x, 1, 0, (N(x).caps & (1 << 3)) ? oc & 0x7F : 0);
            if (N(x).type == 2 && k + 1 < len) {         /* mélangeur : entrée du chemin ouverte */
                u32 ic = param(cad, x, 0x0D);
                for (int j = 0; j < N(x).nconn; j++) if (N(x).conn[j] == path[k + 1]) set_amp(cad, x, 0, j, ic & 0x7F);
            }
        }
        verb(cad, n, 0x70700 | 0x40 | (dev == 2 ? 0x80 : 0));         /* prise : sortie active */
        if (N(n).pincaps & (1 << 16)) verb(cad, n, 0x70C02);           /* amplificateur externe (EAPD) */
        int dac = path[len - 1];
        verb(cad, dac, 0x20000 | 0x0011);                /* 48 kHz, 16 bits, stéréo */
        verb(cad, dac, 0x70600 | tag << 4);
        used++;
    }
    return used;
}

/* ---------- contrôleur ---------- */
static int probe(int b, int d, int f, u32 id, u32 cls, void *ctx) {
    (void)ctx;
    if ((cls >> 8) != 0x0403) return 0;
    u32 bar = pci_bar_mmio(b, d, f, 0x10);
    if (!bar) { hlog("son : registres inaccessibles"); return 0; }
    pci_write16(b, d, f, 4, pci_read16(b, d, f, 4) | 6);     /* mémoire et maître du bus */
    mm = (volatile u8 *)bar;
    hlog("son : HD Audio %04x:%04x en %08x", id & 0xFFFF, id >> 16, bar);
    return 1;
}

void audio_init(void) {
    pci_scan(probe, NULL);
    if (!mm) return;
    time_calibrate();
    /* remise à zéro */
    w8(0x4C, 0); w8(0x5C, 0);
    w32(0x08, r32(0x08) & ~1u);
    u64 dl = usb_deadline(100);
    while ((r32(0x08) & 1) && !usb_expired(dl)) udelay(10);
    udelay(100);
    w32(0x08, r32(0x08) | 1);
    dl = usb_deadline(100);
    while (!(r32(0x08) & 1) && !usb_expired(dl)) udelay(10);
    if (!(r32(0x08) & 1)) { hlog("son : le contrôleur ne sort pas de la remise à zéro"); mm = 0; return; }
    mdelay(10);                                         /* les codecs s'annoncent */
    u16 codecs = r16(0x0E);
    u16 gcap = r16(0x00);
    w16(0x0E, 0xFFFF);
    w32(0x20, 0);                                       /* pas d'interruption */
    /* anneaux de commandes et de réponses */
    u8 cs = r8(0x4E), rs = r8(0x5E);
    corb_n = (cs & 0x40) ? 256 : (cs & 0x20) ? 16 : 2;
    rirb_n = (rs & 0x40) ? 256 : (rs & 0x20) ? 16 : 2;
    w8(0x4E, (cs & ~3) | (corb_n == 256 ? 2 : corb_n == 16 ? 1 : 0));
    w8(0x5E, (rs & ~3) | (rirb_n == 256 ? 2 : rirb_n == 16 ? 1 : 0));
    u8 *mem = kalloc_try(4096 + 128);
    if (!mem) { mm = 0; return; }
    mem = (u8 *)(((u32)mem + 127) & ~127u);
    corb = (u32 *)mem; rirb = (u32 *)(mem + 1024);
    w32(0x40, (u32)corb); w32(0x44, 0);
    w16(0x4A, 0x8000);                                  /* pointeur de lecture à zéro */
    wait16(0x4A, 0x8000, 0x8000, 10);
    w16(0x4A, 0);
    wait16(0x4A, 0x8000, 0, 10);
    w16(0x48, 0);
    w32(0x50, (u32)rirb); w32(0x54, 0);
    w16(0x58, 0x8000);
    w16(0x5A, 0xFF);
    rirb_rp = 0;
    w8(0x4C, 2); w8(0x5C, 2);                           /* lancement */
    mdelay(1);
    /* flux de sortie n° 1 */
    int iss = (gcap >> 8) & 15, oss = (gcap >> 12) & 15;
    if (!oss) { hlog("son : aucun flux de sortie"); mm = 0; return; }
    sd = mm + 0x80 + iss * 0x20;
    int tag = 1, outs = 0;
    hlog("son : codecs %04x, anneaux %d/%d, flux %d entree(s) %d sortie(s)", codecs, corb_n, rirb_n, iss, oss);
    for (int c = 0; c < 15; c++) if (codecs & (1 << c)) { outs += setup_codec(c, tag); if (!cmd_ok) hlog("son : le codec %d ne repond pas", c); }
    if (!outs) { hlog("son : aucune sortie trouvée"); mm = 0; return; }
    u8 *rb = kalloc_try(RING + 128), *bdlm = kalloc_try(NBDL * 16 + 128);
    if (!rb || !bdlm) { mm = 0; return; }
    ring = (u8 *)(((u32)rb + 127) & ~127u);
    u32 *bdl = (u32 *)(((u32)bdlm + 127) & ~127u);
    for (int i = 0; i < NBDL; i++) {
        bdl[i * 4] = (u32)ring + i * (RING / NBDL); bdl[i * 4 + 1] = 0;
        bdl[i * 4 + 2] = RING / NBDL; bdl[i * 4 + 3] = 0;
    }
    sd[0] = 1;                                          /* remise à zéro du flux */
    dl = usb_deadline(20);
    while (!(sd[0] & 1) && !usb_expired(dl)) udelay(10);
    sd[0] = 0;
    dl = usb_deadline(20);
    while ((sd[0] & 1) && !usb_expired(dl)) udelay(10);
    *(volatile u32 *)(sd + 0x08) = RING;
    *(volatile u16 *)(sd + 0x0C) = NBDL - 1;
    *(volatile u16 *)(sd + 0x12) = 0x0011;
    *(volatile u32 *)(sd + 0x18) = (u32)bdl;
    *(volatile u32 *)(sd + 0x1C) = 0;
    sd[2] = tag << 4;
    sd[3] = 0x1C;                                       /* efface les états */
    wr = MIN_AHEAD;                                     /* l'anneau commence par du silence */
    sd[0] = 2;                                          /* marche */
    present = 1;
    strcpy(audio_name, "HD Audio");
    hlog("son : %d sortie(s) prete(s)", outs);
}

int audio_present(void) { return present; }
static u32 hw_pos(void) { u32 p = *(volatile u32 *)(sd + 0x04); return p >= RING ? 0 : p; }
static u32 queued(void) { return (wr - hw_pos() + RING) % RING; }
u32 audio_queued_ms(void) { return present ? queued() / 192 : 0; }     /* 192 octets par ms */
int audio_space(void) {                                 /* en échantillons stéréo */
    if (!present) return 0;
    int q = queued();
    int f = RING - SAFE - q;
    return f > 0 ? f / 4 : 0;
}
void audio_write(const s16 *lr, int frames) {
    if (!present) return;
    int vol = audio_mute ? 0 : audio_volume * audio_volume;   /* courbe plus naturelle */
    for (int i = 0; i < frames * 2; i++) {
        int v = lr[i] * vol / 10000;
        *(s16 *)(ring + wr) = v;
        wr = (wr + 2) % RING;
    }
}
static void syn_poll(void);
void (*audio_mix_hook)(void);            /* posé par le module (mod_jeu.c) */
void audio_poll(void) {                                 /* garde un peu de silence d'avance */
    if (!present) return;
    syn_poll();
    if (custom_wav) {
        s16 out[512 * 2];
        u32 total_out = (u32)(((u64)custom_frames * 48000 + custom_rate - 1) / custom_rate);
        int space = audio_space();
        while (space > 0 && custom_pos < total_out) {
            int n = MIN(space, 512);
            n = MIN(n, (int)(total_out - custom_pos));
            for (int i = 0; i < n; i++) {
                u32 src = (u32)((u64)(custom_pos + i) * custom_rate / 48000);
                if (src >= custom_frames) src = custom_frames - 1;
                const u8 *p = custom_pcm + src * (custom_chans * custom_bits / 8);
                int left, right;
                if (custom_bits == 16) { left = (s16)wav_u16(p); right = custom_chans == 2 ? (s16)wav_u16(p + 2) : left; }
                else { left = ((int)p[0] - 128) << 8; right = custom_chans == 2 ? ((int)p[1] - 128) << 8 : left; }
                /* Les effets d'interface restent nettement sous le niveau des médias. */
                out[2*i] = left / 4; out[2*i+1] = right / 4;
            }
            audio_write(out, n); custom_pos += n; space -= n;
        }
        if (custom_pos >= total_out) { kfree(custom_wav); custom_wav = NULL; }
    }
    if (audio_mix_hook) audio_mix_hook();            /* sons des jeux (mélangeur du module) */
    u32 q = queued();
    while (q < MIN_AHEAD) { *(u32 *)(ring + wr) = 0; wr = (wr + 4) % RING; q += 4; }
}
/* Ouvre un WAV configuré. Formats PCM mono/stéréo 8/16 bits, conversion au fil de l'eau. */
void kfree(void *p);
static u32 wav_u32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 wav_u16(const u8 *p) { return p[0] | (u16)p[1] << 8; }
static int custom_start(int event) {
    const char *path = cfg.ui_sound_wav[event];
    if (!path[0]) return 0;
    char tmp[64]; strcpy(tmp, path);
    int l = strlen(tmp), cut = -1;
    for (int i = 0; i < l; i++) if (tmp[i] == '/') cut = i;
    int dir = FS_ROOT;
    char name[FS_NAME];
    if (cut >= 0) {
        if (cut == 0) tmp[1] = 0; else tmp[cut] = 0;
        dir = fs_resolve(FS_ROOT, tmp);
        if (strlen(path + cut + 1) >= sizeof name) return 0;
        strcpy(name, path + cut + 1);
    } else { if (strlen(tmp) >= sizeof name) return 0; strcpy(name, tmp); }
    if (dir < 0) return 0;
    int ent = fs_find(dir, name), len = 0;
    if (ent < 0 || fs_is_dir(ent)) return 0;
    u8 *buf = fs_load(ent, 256 * 1024, &len);
    if (!buf || len < 44 || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) { if (buf) kfree(buf); return 0; }
    int fmt = 0, bits = 0, chans = 0; u32 rate = 0; const u8 *pcm = NULL; u32 bytes = 0;
    for (u32 p = 12; p + 8 <= (u32)len;) {
        u32 n = wav_u32(buf + p + 4), end = p + 8 + n;
        if (end > (u32)len) break;
        if (!memcmp(buf + p, "fmt ", 4) && n >= 16) {
            fmt = wav_u16(buf + p + 8); chans = wav_u16(buf + p + 10); rate = wav_u32(buf + p + 12); bits = wav_u16(buf + p + 22);
        } else if (!memcmp(buf + p, "data", 4)) { pcm = buf + p + 8; bytes = n; }
        p = end + (n & 1);
    }
    if (fmt != 1 || (bits != 8 && bits != 16) || chans < 1 || chans > 2 || rate < 4000 || rate > 96000 || !pcm) { kfree(buf); return 0; }
    if (custom_wav) kfree(custom_wav);
    custom_wav = buf; custom_pcm = pcm; custom_bytes = bytes; custom_bits = bits; custom_chans = chans; custom_rate = rate;
    custom_frames = bytes / (chans * bits / 8); custom_pos = 0;
    return custom_frames != 0;
}

/* ---------- sons d'interface : petit synthétiseur ----------
 * Notes de type marimba / clochette (sinusoïde, quelques harmoniques, attaque douce, extinction
 * exponentielle), calculées dans un tampon puis jouées par audio_poll(). */
#define SYN_MAX 60000                                   /* 1,25 s à 48 kHz, mono */
static s16 syn_buf[SYN_MAX];
static float syn_acc[SYN_MAX];
static float sintab[1025];
static int syn_len, syn_pos, syn_gain = 10000;      /* sons d'interface discrets, sous le niveau des médias */
static float syn_pitch = 1;                         /* style « Chaleureux » : une quarte plus grave */
static void syn_init(void) {
    if (sintab[256] > 0.5f) return;
    double c = 0.99998117528260111, sn = 0.0061358846491544753, x = 1, y = 0;   /* rotation de 2 pi / 1024 */
    for (int i = 0; i <= 1024; i++) { sintab[i] = (float)y; double nx = x * c - y * sn; y = x * sn + y * c; x = nx; }
}
static float sinc_(double ph) {                         /* sinus d'une phase en tours */
    ph -= (long long)ph;
    if (ph < 0) ph += 1;
    float f = (float)(ph * 1024); int i = (int)f;
    return sintab[i] + (sintab[i + 1] - sintab[i]) * (f - i);
}
/* note : début (s), fréquence, durée, amplitude, extinction (par seconde), timbre (0 doux, 1 vif) */
static void syn_note(float t0, float f, float dur, float amp, float decay, int bright) {
    f *= syn_pitch; decay *= syn_pitch;                 /* plus grave : s'éteint plus lentement */
    int a = (int)(t0 * 48000), n = (int)(dur * 48000);
    if (a < 0 || a >= SYN_MAX) return;
    if (a + n > SYN_MAX) n = SYN_MAX - a;
    float env = 1, k = 1 - decay / 48000, k2 = 1 - decay * 3 / 48000, env2 = 1;
    for (int i = 0; i < n; i++) {
        double t = i / 48000.0;
        float att = i < 192 ? i / 192.0f : 1;            /* 4 ms d'attaque : pas de clic */
        float rel = n - i < 480 ? (n - i) / 480.0f : 1;
        float v = sinc_(f * t) + 0.18f * sinc_(2 * f * t) * env2;
        if (bright) v += 0.22f * sinc_(3 * f * t) * env2 + 0.10f * sinc_(4.02 * f * t) * env2;
        else v += 0.06f * sinc_(3.98 * f * t) * env2;     /* touche de marimba */
        syn_acc[a + i] += v * amp * env * att * rel;
        env *= k; env2 *= k2;
    }
    if (a + n > syn_len) syn_len = a + n;
}
static void syn_play(void) {
    for (int i = 0; i < syn_len; i++) {
        float v = syn_acc[i];
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        v = v * (1.5f - 0.5f * v * v);                  /* légère saturation douce */
        syn_buf[i] = (s16)(v * syn_gain);
        syn_acc[i] = 0;
    }
    syn_pos = 0;
}
static void syn_reset(void) { for (int i = 0; i < syn_len; i++) syn_acc[i] = 0; syn_len = 0; syn_pos = syn_len; }
static void syn_poll(void) {
    if (syn_pos >= syn_len) return;
    s16 out[512 * 2];
    int space = audio_space();
    while (space > 0 && syn_pos < syn_len) {
        int n = MIN(MIN(space, 512), syn_len - syn_pos);
        for (int i = 0; i < n; i++) out[2 * i] = out[2 * i + 1] = syn_buf[syn_pos + i];
        audio_write(out, n); syn_pos += n; space -= n;
    }
}

/* Sons courts d'interface : ne se superposent pas à la musique ni aux autres événements.
 * 0 : ouverture de fenêtre, 1 : notification, 2 : erreur ou question, 3 : ouverture de session */
void audio_ui_event(int event) {
    if (!present || !cfg.ui_sounds || event < 0 || event > 3 || audio_queued_ms() > 80) return;
    if (custom_wav) { kfree(custom_wav); custom_wav = NULL; }
    if (event < 3 && custom_start(event)) return;
    syn_init(); syn_reset();
    /* style 0 « Clair » : clochette ; style 1 « Chaleureux » : une quarte plus bas, timbre rond, extinction plus lente */
    int warm = cfg.ui_sound_style != 0, v = 0;           /* v : harmoniques brillantes (non utilisées ici) */
    syn_pitch = warm ? 0.75f : 1;
    switch (event) {
    case 0:                                             /* fenêtre : « pop » discret */
        syn_note(0, 1046.5f, 0.12f, 0.10f, 30, v);
        syn_note(0.025f, 1568.0f, 0.10f, 0.05f, 36, v);
        break;
    case 1:                                             /* notification : deux notes qui montent (do, mi) */
        syn_note(0, 1046.5f, 0.55f, 0.22f, 6, v);
        syn_note(0.10f, 1318.5f, 0.65f, 0.20f, 5, v);
        break;
    case 2:                                             /* erreur : deux notes qui descendent, plus graves */
        syn_note(0, 659.3f, 0.35f, 0.22f, 9, v);
        syn_note(0, 329.6f, 0.35f, 0.10f, 9, 0);
        syn_note(0.12f, 523.3f, 0.5f, 0.22f, 7, v);
        syn_note(0.12f, 261.6f, 0.5f, 0.10f, 7, 0);
        break;
    case 3: {                                           /* session : accord arpégé do-mi-sol-do */
        static const float f[4] = { 523.3f, 659.3f, 784.0f, 1046.5f };
        for (int k = 0; k < 4; k++) syn_note(k * 0.085f, f[k], 1.0f - k * 0.085f, 0.13f, 3.2f, v);
        syn_note(0, 130.8f, 1.1f, 0.10f, 2.5f, 0);
        break;
    }
    }
    syn_play();
    syn_poll();
}
/* bip des applications (son.bip, farfa->son_bip) : note douce au lieu d'un signal carré */
void audio_tone(int hz, int ms) {
    if (!present || hz < 20 || hz > 20000) return;
    if (ms < 10) ms = 10;
    if (ms > 1200) ms = 1200;
    syn_init(); syn_reset(); syn_pitch = 1;
    syn_note(0, (float)hz, ms / 1000.0f, 0.25f, 2000.0f / ms, 0);
    syn_play();
    syn_poll();
}

void audio_flush(void) {                                /* oublie ce qui était prévu (pause, saut) */
    if (!present) return;
    u32 p = hw_pos();
    wr = (p + 1920) % RING;                             /* 10 ms plus loin, puis du silence */
    for (u32 i = 0; i < RING; i += 4) *(u32 *)(ring + i) = 0;
}
