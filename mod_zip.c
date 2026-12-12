/* mod_zip.c - archives ZIP : extraction (méthodes « stockée » et « deflate ») et création (deflate)
 * Fait partie du module complémentaire : la décompression utilise celle de stb_image (ext_stb.c).
 * La compression est un « deflate » simple : recherche des répétitions (fenêtre de 32 Ko, chaînes
 * de hachage) et codes de Huffman fixes. Les noms sont en UTF-8 (ou CP437 pour les anciennes
 * archives) ; les chemins dangereux (« .. », chemins absolus) sont refusés. */
#include "ui.h"

int stbi_zlib_decode_noheader_buffer(char *obuffer, int olen, const char *ibuffer, int ilen);

#define ZIP_MAX (96u * 1024 * 1024)     /* archive lue ou écrite en mémoire */

/* ---------- CRC-32 ---------- */
static u32 crct[256];
static u32 crc32(const u8 *p, u32 n) {
    if (!crct[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1; crct[i] = c; }
    u32 c = 0xFFFFFFFF;
    for (u32 i = 0; i < n; i++) c = crct[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void wr16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static const u16 cp437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4,
    0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5,
    0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC,
    0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
    0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569,
    0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518,
    0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6,
    0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0 };

/* ---------- compression deflate (codes fixes) ---------- */
struct bw { u8 *o; u32 n, cap; u32 acc; int bits; };
static void putbits(struct bw *b, u32 v, int n) {
    b->acc |= v << b->bits; b->bits += n;
    while (b->bits >= 8) { if (b->n < b->cap) b->o[b->n] = b->acc; b->n++; b->acc >>= 8; b->bits -= 8; }
}
static void puthuff(struct bw *b, u32 code, int len) {             /* codes de Huffman : bit de poids fort d'abord */
    u32 r = 0; for (int i = 0; i < len; i++) r = r << 1 | ((code >> i) & 1);
    putbits(b, r, len);
}
static void lit(struct bw *b, int c) {
    if (c < 144) puthuff(b, 0x30 + c, 8);
    else if (c < 256) puthuff(b, 0x190 + c - 144, 9);
    else if (c < 280) puthuff(b, c - 256, 7);
    else puthuff(b, 0xC0 + c - 280, 8);
}
static const u16 lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const u8 lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const u16 dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const u8 dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static void match(struct bw *b, int len, int dist) {
    int i = 28; while (lbase[i] > len) i--;
    lit(b, 257 + i); putbits(b, len - lbase[i], lext[i]);
    int j = 29; while (dbase[j] > dist) j--;
    puthuff(b, j, 5); putbits(b, dist - dbase[j], dext[j]);
}
#define HBITS 15
static int *hhead, *hprev;
/* renvoie la taille compressée, ou 0 si la compression ne gagne rien */
static u32 deflate(const u8 *in, u32 n, u8 *out, u32 cap) {
    if (!hhead) { hhead = kalloc_try((1 << HBITS) * 4); hprev = kalloc_try(32768 * 4); }
    if (!hhead || !hprev) return 0;
    for (int i = 0; i < (1 << HBITS); i++) hhead[i] = -1;
    struct bw b = { out, 0, cap, 0, 0 };
    putbits(&b, 1, 1); putbits(&b, 1, 2);            /* dernier bloc, codes fixes */
    u32 i = 0;
    while (i < n) {
        int best = 0, bd = 0;
        if (i + 3 <= n) {
            u32 h = ((in[i] << 10) ^ (in[i + 1] << 5) ^ in[i + 2]) & ((1 << HBITS) - 1);
            int c = hhead[h], tries = 48;
            while (c >= 0 && i - c <= 32768 && tries--) {
                if (in[c] == in[i] && in[c + best] == in[i + best]) {
                    int l = 0, mx = MIN(258, (int)(n - i));
                    while (l < mx && in[c + l] == in[i + l]) l++;
                    if (l > best) { best = l; bd = i - c; if (l == mx) break; }
                }
                c = hprev[c & 32767];
            }
            hprev[i & 32767] = hhead[h]; hhead[h] = i;
        }
        if (best >= 3) {
            match(&b, best, bd);
            for (int k = 1; k < best; k++) {             /* insère les positions sautées */
                u32 p = i + k;
                if (p + 3 <= n) { u32 h = ((in[p] << 10) ^ (in[p + 1] << 5) ^ in[p + 2]) & ((1 << HBITS) - 1); hprev[p & 32767] = hhead[h]; hhead[h] = p; }
            }
            i += best;
        } else lit(&b, in[i++]);
        if (b.n >= cap || b.n >= n) return 0;
    }
    lit(&b, 256);
    if (b.bits) putbits(&b, 0, 8 - b.bits);
    return b.n < cap && b.n < n ? b.n : 0;
}

/* ---------- image PNG (captures d'écran) ---------- */
static void be32w(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static u32 png_chunk(u8 *o, const char *type, const u8 *d, u32 n) {
    be32w(o, n); memcpy(o + 4, type, 4);
    if (n && d != o + 8) memmove(o + 8, d, n);
    be32w(o + 8 + n, crc32(o + 4, n + 4));
    return n + 12;
}
int png_save(int dir, const char *name, const u32 *px, int w, int h) {   /* image 0xAARRGGBB -> PNG 24 bits */
    u32 raw = (u32)h * (1 + w * 3);
    u8 *r = kalloc_try(raw), *f = kalloc_try(raw + raw / 64 + 4096);
    if (!r || !f) { kfree(r); kfree(f); fs_err = E_NOMEM; return -1; }
    u32 o = 0;
    for (int y = 0; y < h; y++) {                   /* filtre « Sub » : les aplats deviennent des zéros */
        const u32 *p = px + y * w;
        r[o++] = 1;
        u32 prev = 0;
        for (int x = 0; x < w; x++) {
            u32 c = p[x];
            r[o++] = ((c >> 16) - (prev >> 16)) & 255; r[o++] = ((c >> 8) - (prev >> 8)) & 255; r[o++] = (c - prev) & 255;
            prev = c;
        }
    }
    static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    memcpy(f, sig, 8);
    u8 ih[13]; be32w(ih, w); be32w(ih + 4, h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
    u32 n = 8 + png_chunk(f + 8, "IHDR", ih, 13);
    u8 *z = f + n + 8;                               /* données IDAT : en-tête zlib, deflate, Adler-32 */
    u32 cap = raw + raw / 64 + 4096 - n - 40, zl;
    z[0] = 0x78; z[1] = 0x01;
    u32 dl = deflate(r, raw, z + 2, cap - 8);
    if (dl) zl = 2 + dl;
    else {                                           /* rien à gagner : blocs non compressés */
        zl = 2;
        for (u32 i = 0; i < raw; i += 65535) {
            u32 k = MIN(65535, raw - i);
            z[zl++] = i + k >= raw; z[zl++] = k; z[zl++] = k >> 8; z[zl++] = ~k; z[zl++] = ~k >> 8;
            memcpy(z + zl, r + i, k); zl += k;
        }
    }
    u32 a = 1, b = 0;
    for (u32 i = 0; i < raw; i++) { a += r[i]; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521; }
    be32w(z + zl, b << 16 | a); zl += 4;
    n += png_chunk(f + n, "IDAT", z, zl);
    n += png_chunk(f + n, "IEND", NULL, 0);
    kfree(r);
    int e = fs_write(dir, name, f, n);
    kfree(f);
    return e;
}

/* ---------- extraction ---------- */
static int safe_name(char *path) {                 /* chemin relatif sans « .. » */
    if (path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':')) return 0;
    for (char *p = path; *p; p++) if (*p == '\\') *p = '/';
    const char *s = path;
    while (*s) {
        const char *e = s; while (*e && *e != '/') e++;
        if ((e - s == 2 && s[0] == '.' && s[1] == '.') || (e - s == 1 && s[0] == '.')) return 0;
        s = *e ? e + 1 : e;
    }
    return 1;
}
static void fit_name(char *n) {                    /* au plus 39 octets, extension gardée, UTF-8 entier */
    int l = strlen(n);
    if (l < FS_NAME) return;
    char ext[12] = ""; int el = 0;
    for (int i = l - 1; i > 0 && l - i <= 10; i--) if (n[i] == '.') { strlcpy(ext, n + i, sizeof ext); el = l - i; break; }
    int keep = FS_NAME - 1 - el;
    n[keep] = 0; strlcat(n, ext, FS_NAME);
}
static int mkdirs(int dir, char *path, int last_is_dir, const char **leaf, char *err) {   /* crée les dossiers du chemin */
    char *s = path;
    for (;;) {
        char *e = s; while (*e && *e != '/') e++;
        int end = !*e || (!e[1] && last_is_dir);
        if (!*e && !last_is_dir) { *leaf = s; return dir; }
        char c = *e; *e = 0;
        if (*s) {
            char nm[FS_NAME + 16]; strlcpy(nm, s, sizeof nm); fit_name(nm);
            int d = fs_find(dir, nm);
            if (d < 0) d = fs_mkdir(dir, nm);
            if (d < 0 || !fs_is_dir(d)) { sprintf(err, "Impossible de cr\xc3\xa9""er le dossier \xc2\xab %s \xc2\xbb (%s).", nm, fs_errmsg(fs_err)); return -1; }
            dir = d;
        }
        *e = c;
        if (end) { *leaf = ""; return dir; }
        s = e + 1;
    }
}
/* extrait l'archive dans un nouveau dossier (nom de l'archive) placé dans parent ; renvoie ce dossier */
int zip_extract(int zip, int parent, char *err) {
    int n;
    err[0] = 0;
    u8 *z = fs_load(zip, ZIP_MAX, &n);
    if (!z) { strlcpy(err, fs_err == E_BIG ? "Archive trop grande (96 Mo au plus)." : fs_errmsg(fs_err), 160); return -1; }
    int eo = -1;
    for (int i = n - 22; i >= 0 && i >= n - 22 - 65535; i--) if (rd32(z + i) == 0x06054b50) { eo = i; break; }
    if (eo < 0) { kfree(z); strcpy(err, "Ce fichier n'est pas une archive ZIP valide."); return -1; }
    u32 cnt = rd16(z + eo + 10), cdoff = rd32(z + eo + 16);
    if (cdoff == 0xFFFFFFFF || cnt == 0xFFFF) { kfree(z); strcpy(err, "Archive ZIP64 (tr\xc3\xa8s grande) non prise en charge."); return -1; }
    /* dossier de destination : nom de l'archive sans « .zip » */
    char base[FS_NAME + 8], nm[FS_NAME + 16];
    strlcpy(base, FE(zip)->name, sizeof base);
    int bl = strlen(base); if (bl > 4 && (base[bl - 4] == '.')) base[bl - 4] = 0;
    strlcpy(nm, base, sizeof nm);
    for (int k = 2; fs_find(parent, nm) >= 0 && k < 100; k++) sprintf(nm, "%s (%d)", base, k);
    fit_name(nm);
    int root = fs_mkdir(parent, nm);
    if (root < 0) { kfree(z); sprintf(err, "Impossible de cr\xc3\xa9""er le dossier (%s).", fs_errmsg(fs_err)); return -1; }
    u32 p = cdoff; int done = 0, bad = 0;
    for (u32 k = 0; k < cnt; k++) {
        if (p + 46 > (u32)n || rd32(z + p) != 0x02014b50) { strcpy(err, "Archive endommag\xc3\xa9""e."); break; }
        u16 flags = rd16(z + p + 8), meth = rd16(z + p + 10);
        u32 crc = rd32(z + p + 16), csz = rd32(z + p + 20), usz = rd32(z + p + 24);
        u16 nl = rd16(z + p + 28), xl = rd16(z + p + 30), cl = rd16(z + p + 32);
        u32 lho = rd32(z + p + 42);
        char path[520]; int o = 0;
        for (int i = 0; i < nl && o < 510; ) {           /* nom (UTF-8 ou CP437) -> code interne des noms (Latin-1, 0x80 = €) */
            u8 c = z[p + 46 + i]; u32 u = c; int adv = 1;
            if (c >= 0x80 && (flags & 0x800)) {
                const u8 *q = z + p + 46 + i;
                if ((c & 0xE0) == 0xC0 && i + 1 < nl) { u = ((c & 0x1F) << 6) | (q[1] & 0x3F); adv = 2; }
                else if ((c & 0xF0) == 0xE0 && i + 2 < nl) { u = ((c & 0x0F) << 12) | ((q[1] & 0x3F) << 6) | (q[2] & 0x3F); adv = 3; }
                else if ((c & 0xF8) == 0xF0 && i + 3 < nl) { u = '_'; adv = 4; }
            } else if (c >= 0x80) u = cp437[c - 128];
            i += adv;
            path[o++] = u == 0x20AC ? 0x80 : (u < 0x20 || (u >= 0x80 && u < 0xA0) || u > 0xFF) ? '_' : u;
        }
        path[o] = 0;
        p += 46 + nl + xl + cl;
        if (!safe_name(path)) { bad++; continue; }
        if (!strncmp(path, "__MACOSX/", 9)) continue;    /* fichiers techniques des Mac */
        int isdir = o > 0 && path[o - 1] == '/';
        const char *leaf;
        int d = mkdirs(root, path, isdir, &leaf, err);
        if (d < 0) break;
        if (isdir || !leaf[0]) continue;
        if (flags & 1) { strcpy(err, "Cette archive est prot\xc3\xa9g\xc3\xa9""e par un mot de passe : non prise en charge."); break; }
        if (lho + 30 > (u32)n || rd32(z + lho) != 0x04034b50) { strcpy(err, "Archive endommag\xc3\xa9""e."); break; }
        u32 data = lho + 30 + rd16(z + lho + 26) + rd16(z + lho + 28);
        if (data + csz > (u32)n || usz > ZIP_MAX) { strcpy(err, "Archive endommag\xc3\xa9""e."); break; }
        u8 *out = kalloc_try(usz + 1);
        if (!out) { strcpy(err, fs_errmsg(E_NOMEM)); break; }
        int ok;
        if (meth == 0) { ok = csz == usz; if (ok) memcpy(out, z + data, usz); }
        else if (meth == 8) ok = stbi_zlib_decode_noheader_buffer((char *)out, usz + 1, (const char *)z + data, csz) == (int)usz;
        else { kfree(out); sprintf(err, "M\xc3\xa9thode de compression %u non prise en charge.", meth); break; }
        if (!ok || crc32(out, usz) != crc) { kfree(out); sprintf(err, "Le fichier \xc2\xab %.60s \xc2\xbb est endommag\xc3\xa9 dans l'archive.", leaf); break; }
        char fn[FS_NAME + 16]; strlcpy(fn, leaf, sizeof fn); fit_name(fn);
        int r = fs_write(d, fn, out, usz);
        kfree(out);
        if (r < 0) { sprintf(err, "\xc2\xab %s \xc2\xbb : %s", fn, fs_errmsg(fs_err)); break; }
        done++;
        if ((done & 15) == 0) { static char m[64]; sprintf(m, "Extraction... %d fichiers", done); show_toast(m); wm_flush(); }
    }
    kfree(z);
    if (!err[0] && bad) sprintf(err, "%d \xc3\xa9l\xc3\xa9ment%s ignor\xc3\xa9%s (chemin dangereux).", bad, bad > 1 ? "s" : "", bad > 1 ? "s" : "");
    return root;
}

/* ---------- création ---------- */
struct zw { u8 *buf; u32 n, cap; u8 *cd; u32 cdn, cdcap; u32 count; char *err; };
static int zw_need(u8 **b, u32 *cap, u32 n, u32 more) {
    if (n + more <= *cap) return 1;
    u32 nc = MAX(*cap * 2, n + more + 65536);
    if (nc > ZIP_MAX + (1 << 20)) return 0;
    u8 *t = kalloc_try(nc); if (!t) return 0;
    if (*b) { memcpy(t, *b, n); kfree(*b); }
    *b = t; *cap = nc;
    return 1;
}
static void dos_time(u16 *t, u16 *d) {
    struct datetime x; rtc_read(&x);
    *t = x.hour << 11 | x.min << 5 | x.sec / 2;
    *d = (x.year - 1980) << 9 | x.month << 5 | x.day;
}
static int zw_add(struct zw *z, const char *lpath, const u8 *data, u32 len, int isdir) {
    char path[1040]; u32 pl = 0;                     /* noms en Latin-1 dans FarfaOS, en UTF-8 dans l'archive */
    for (const u8 *q = (const u8 *)lpath; *q && pl < 1030; q++) {
        if (*q < 0x80) path[pl++] = *q;
        else if (*q == 0x80) { path[pl++] = 0xE2; path[pl++] = 0x82; path[pl++] = 0xAC; }
        else { path[pl++] = 0xC0 | (*q >> 6); path[pl++] = 0x80 | (*q & 0x3F); }
    }
    path[pl] = 0;
    u32 crc = isdir ? 0 : crc32(data, len), csz = len; int meth = 0;
    u8 *cmp = NULL;
    if (!isdir && len > 64) {
        cmp = kalloc_try(len + 64);
        if (cmp) { u32 c = deflate(data, len, cmp, len); if (c) { csz = c; meth = 8; } }
    }
    if (!zw_need(&z->buf, &z->cap, z->n, 30 + pl + csz) || !zw_need(&z->cd, &z->cdcap, z->cdn, 46 + pl)) {
        kfree(cmp); strcpy(z->err, "Archive trop grande ou m\xc3\xa9moire insuffisante."); return 0;
    }
    u16 t, d; dos_time(&t, &d);
    u8 *h = z->buf + z->n;
    wr32(h, 0x04034b50); wr16(h + 4, 20); wr16(h + 6, 0x800); wr16(h + 8, meth); wr16(h + 10, t); wr16(h + 12, d);
    wr32(h + 14, crc); wr32(h + 18, csz); wr32(h + 22, len); wr16(h + 26, pl); wr16(h + 28, 0);
    memcpy(h + 30, path, pl);
    if (!isdir) memcpy(h + 30 + pl, meth ? cmp : data, csz);
    u8 *c = z->cd + z->cdn;
    wr32(c, 0x02014b50); wr16(c + 4, 0x0314); wr16(c + 6, 20); wr16(c + 8, 0x800); wr16(c + 10, meth); wr16(c + 12, t); wr16(c + 14, d);
    wr32(c + 16, crc); wr32(c + 20, csz); wr32(c + 24, len); wr16(c + 28, pl); wr16(c + 30, 0); wr16(c + 32, 0);
    wr16(c + 34, 0); wr16(c + 36, 0); wr32(c + 38, isdir ? (0x41ED << 16) | 0x10 : (0x81A4u << 16)); wr32(c + 42, z->n);
    memcpy(c + 46, path, pl);
    z->n += 30 + pl + csz; z->cdn += 46 + pl; z->count++;
    kfree(cmp);
    return 1;
}
static int zw_tree(struct zw *z, int e, const char *prefix, int depth) {
    char path[520];
    strlcpy(path, prefix, sizeof path); strlcat(path, fs_name(e), sizeof path);
    if (fs_is_dir(e)) {
        strlcat(path, "/", sizeof path);
        if (!zw_add(z, path, NULL, 0, 1)) return 0;
        if (depth > 16) return 1;
        u16 *it = kalloc_try(FS_LISTMAX * 2); if (!it) { strcpy(z->err, fs_errmsg(E_NOMEM)); return 0; }
        int n = fs_list(e, it, FS_LISTMAX);
        for (int i = 0; i < n; i++) if (!zw_tree(z, it[i], path, depth + 1)) { kfree(it); return 0; }
        kfree(it);
        return 1;
    }
    int len;
    u8 *d = fs_load(e, ZIP_MAX, &len);
    if (!d) { sprintf(z->err, "\xc2\xab %s \xc2\xbb : %s", fs_name(e), fs_errmsg(fs_err)); return 0; }
    int r = zw_add(z, path, d, len, 0);
    kfree(d);
    if ((z->count & 7) == 0) { static char m[64]; sprintf(m, "Compression... %u \xc3\xa9l\xc3\xa9ments", z->count); show_toast(m); wm_flush(); }
    return r;
}
/* crée « nom.zip » à côté de l'élément ; renvoie l'archive */
int zip_create(int e, int dir, char *err) {
    struct zw z; memset(&z, 0, sizeof z); z.err = err; err[0] = 0;
    if (!zw_tree(&z, e, "", 0)) { kfree(z.buf); kfree(z.cd); return -1; }
    if (!zw_need(&z.buf, &z.cap, z.n, z.cdn + 22)) { kfree(z.buf); kfree(z.cd); strcpy(err, fs_errmsg(E_NOMEM)); return -1; }
    memcpy(z.buf + z.n, z.cd, z.cdn);
    u8 *eo = z.buf + z.n + z.cdn;
    wr32(eo, 0x06054b50); wr16(eo + 4, 0); wr16(eo + 6, 0); wr16(eo + 8, z.count); wr16(eo + 10, z.count);
    wr32(eo + 12, z.cdn); wr32(eo + 16, z.n); wr16(eo + 20, 0);
    u32 total = z.n + z.cdn + 22;
    char base[FS_NAME + 8], nm[FS_NAME + 16];
    strlcpy(base, FE(e)->name, sizeof base);
    if (!fs_is_dir(e)) { int l = strlen(base); for (int i = l - 1; i > 0; i--) if (base[i] == '.') { base[i] = 0; break; } }
    base[FS_NAME - 10] = 0;
    sprintf(nm, "%s.zip", base);
    for (int k = 2; fs_find(dir, nm) >= 0 && k < 100; k++) sprintf(nm, "%s (%d).zip", base, k);
    int r = fs_write(dir, nm, z.buf, total);
    kfree(z.buf); kfree(z.cd);
    if (r < 0) { strcpy(err, fs_errmsg(fs_err)); return -1; }
    return r;
}
