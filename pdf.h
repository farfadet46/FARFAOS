/* pdf.h - Lecteur PDF : objets, document, polices et rendu (mod_pdf*.c, ext_stbtt.c)
 * Les fichiers PDF viennent de n'importe où : tout ce qui est lu est vérifié (bornes, profondeur,
 * tailles) ; un fichier abîmé donne une page incomplète ou un message, jamais un plantage. */
#ifndef PDF_H
#define PDF_H
#include "ui.h"

/* ---------- objets ---------- */
enum { PO_NULL, PO_BOOL, PO_INT, PO_REAL, PO_NAME, PO_STR, PO_ARR, PO_DICT, PO_REF, PO_STREAM, PO_OP, PO_ERR };
typedef struct pobj pobj;
struct pkv { const char *k; pobj *v; };
struct pobj {
    unsigned char t;
    int n;                                          /* longueur : chaîne, nom, tableau, dictionnaire */
    union {
        int i;
        float r;
        char *s;                                    /* nom, chaîne (n octets + 0 final), opérateur */
        pobj **a;
        struct pkv *d;
        struct { int num, gen; } ref;
        struct { pobj *dict; const u8 *data; int len, num, gen; } st;
    } u;
};

/* mémoire par blocs, libérée d'un coup */
struct ablock;
struct arena { struct ablock *blocks; u8 *cur; u32 left; u32 total, limit; };
void *ar_alloc(struct arena *a, u32 n);
void ar_free(struct arena *a);

struct xent { u8 type; int off, gen; };            /* 1 : à la position off ; 2 : dans le flux d'objets off, rang gen */
struct objstm { int num; u8 *data; int len, n, first; int *offs; };
struct ppage { pobj *dict, *res; float box[4]; int rot; };
struct pfont;
struct pdoc {
    u8 *buf; int len;
    struct xent *x; int nx;
    pobj **cache; u8 *busy;
    struct arena ar;
    pobj *trailer, *root;
    struct ppage *pages; int npages;
    struct objstm ostm[8]; int nostm;
    int crypt, aes, keylen; u8 key[32];             /* chiffrement « Standard » avec mot de passe vide */
    pobj *crypt_dict;
    struct pfont *fonts;
    char title[160];
    int depth;
};

/* mod_pdfdoc.c */
struct pdoc *pdf_open(u8 *buf, int len, char *err);    /* prend buf en charge */
void pdf_close(struct pdoc *d);
pobj *pdf_resolve(struct pdoc *d, pobj *o);
pobj *pdf_get(struct pdoc *d, pobj *dict, const char *key);   /* résolu ; NULL si absent */
pobj *pdf_dict_of(struct pdoc *d, pobj *o);         /* dictionnaire, ou celui d'un flux */
int pdf_num(pobj *o, float *v);
float pdf_fnum(struct pdoc *d, pobj *dict, const char *key, float def);
int pdf_int(struct pdoc *d, pobj *dict, const char *key, int def);
int pdf_is_name(pobj *o, const char *n);
u8 *pdf_stream(struct pdoc *d, pobj *st, int *len, int *dct);   /* décodé (kfree) ; dct : données JPEG */
/* analyse lexicale (flux de contenu, CMap, fontes Type 1) */
struct plex { const u8 *p, *end; struct pdoc *d; struct arena *ar; int refs; };
pobj *pdf_parse(struct plex *l, int depth);         /* NULL en fin de flux */
void pdf_skip_ws(struct plex *l);
extern pobj pdf_null;

/* ---------- polices ---------- */
struct pvtx { float x, y; u8 op; };                 /* 0 début de contour, 1 ligne, 2 courbe (2 points de contrôle à suivre : op 3) */
struct pglyph { int code; int n; struct pvtx *v; struct pglyph *next; };
struct pfont {
    struct pfont *next;
    pobj *ref;                                      /* dictionnaire de la police (clé du cache) */
    int kind;                                       /* PF_TT, PF_CFF, PF_T1, PF_T3, PF_SUB */
    int cid, wmode, two;                            /* police composite ; codes sur 2 octets (Identity) */
    void *tt;                                       /* stb_truetype (TrueType, CFF) */
    u8 *ttdata;
    int symbolic, cmap30, cmap10;
    float fm[6];                                    /* matrice de la police (unités du glyphe -> 1) */
    float widths[256]; int fc, lc; float dw;        /* /Widths ou largeur par défaut */
    struct { int c0, c1; float w; } *cw; int ncw;   /* /W des polices CID */
    unsigned short code2gid[256];                   /* polices simples */
    unsigned short code2uni[256];
    unsigned short *cid2gid; int ncid2gid;
    struct { u32 lo, hi, uni; } *tu; int ntu;       /* /ToUnicode */
    struct { u32 lo, hi; int cid; } *cmap; int ncmap; int cmap_bytes[4];   /* CMap embarquée */
    void *t1;                                       /* fonte Type 1 */
    pobj *procs, *res3;                             /* Type 3 */
    float oblique; int bold;
    struct pglyph *gc[256];                          /* glyphes déjà décodés */
    int ngc;
};
enum { PF_TT, PF_CFF, PF_T1, PF_T3, PF_SUB };
struct pfont *pdf_font(struct pdoc *d, pobj *fontref);
int pdf_font_next(struct pfont *f, const u8 *s, int n, int *code);     /* octets d'un code ; *code */
float pdf_font_width(struct pfont *f, int code);    /* en millièmes de corps (1000 = corps) */
struct pglyph *pdf_font_glyph(struct pdoc *d, struct pfont *f, int code);
int pdf_font_unicode(struct pfont *f, int code);
void pdf_fonts_free(struct pdoc *d);

/* ext_stbtt.c (stb_truetype) */
void *pdf_tt_open(const u8 *data, int len);
int pdf_tt_index(void *f, int cp);
int pdf_tt_shape(void *f, int gid, struct pvtx **out);   /* points en unités du glyphe ; kfree */
int pdf_tt_upem(void *f);
int pdf_tt_advance(void *f, int gid);
void pdf_tt_close(void *f);

/* tables (mod_pdftab.c) */
extern const char *const pdf_enc_standard[256], *const pdf_enc_winansi[256], *const pdf_enc_macroman[256];
extern const int pdf_agl_n, pdf_cff_nstd;
extern const char *const pdf_agl_name[];
extern const unsigned short pdf_agl_uv[];
extern const char *const pdf_cff_std[];
int pdf_name_uni(const char *n);                    /* nom de glyphe -> Unicode (0 si inconnu) */

/* ---------- rendu (mod_pdfrender.c) ---------- */
struct prender {
    u32 *px; int w, h;                              /* image de la page (0xFFRRGGBB) */
    char *text; int tlen, tcap;                     /* texte de la page (Latin-1), si demandé */
};
int pdf_render(struct pdoc *d, int page, float zoom, int rot, struct prender *r, int want_text, int want_pixels);
void pdf_page_size(struct pdoc *d, int page, int rot, float *w, float *h);     /* en points */
/* mathématiques (ext_lua.c) */
double lc_sqrt(double), lc_floor(double), lc_ceil(double), lc_sin(double), lc_cos(double), lc_atan2(double, double);
double lc_pow(double, double), lc_fabs(double), lc_fmod(double, double), lc_exp(double), lc_log(double);
#endif
