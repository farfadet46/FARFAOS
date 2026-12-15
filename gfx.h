/* gfx.h - moteur graphique 32 bits de FarfaOS */
#ifndef GFX_H
#define GFX_H
#include "kernel.h"

typedef u32 color;                      /* 0xAARRGGBB */
#define RGB(r, g, b)     (0xFF000000u | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))
#define RGBA(r, g, b, a) (((u32)(a) << 24) | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))
#define HEX(h)           (0xFF000000u | (u32)(h))
#define ALPHA(c, a)      (((c) & 0xFFFFFF) | ((u32)(a) << 24))

struct glyph { u8 w, h; s8 x, y; u8 adv; u32 off; };
struct font { int asc, desc, height; const struct glyph *g; const u8 *px; };
extern struct font font_ui, font_uib, font_sm, font_title, font_big, font_huge, font_mono;

/* écran */
extern int scr_w, scr_h, scr_bpp;
extern int screen_w, screen_h;              /* taille réelle de l'écran, à utiliser dans le dessin des fenêtres */
extern u32 *bb;                         /* image en mémoire (32 bits) */
struct vmode { u16 w, h, bpp, mode; };
extern struct vmode vmodes[32];
extern int nvmodes, cur_vmode;
int video_init(int want_w, int want_h);
int video_set(int idx);
void video_present(int x, int y, int w, int h);
void video_put_front(int x, int y, color c); /* un pixel directement à l'écran */

/* découpage */
struct rect { int x, y, w, h; };
void gfx_clip(int x, int y, int w, int h);
void gfx_clip_rect(struct rect r);
void gfx_noclip(void);
struct rect gfx_get_clip(void);
int rect_intersect(struct rect *a, struct rect b);
struct rect rect_union(struct rect a, struct rect b);
int pt_in(int px, int py, int x, int y, int w, int h);

/* dessin */
static inline u32 blend(u32 d, u32 s, u32 a) {
    a += a >> 7;
    u32 rb = (((s & 0xFF00FF) * a + (d & 0xFF00FF) * (256 - a)) >> 8) & 0xFF00FF;
    u32 g = (((s & 0x00FF00) * a + (d & 0x00FF00) * (256 - a)) >> 8) & 0x00FF00;
    return rb | g;
}
color mix(color a, color b, int t);    /* t de 0 (a) à 255 (b) */
void gfx_fill(int x, int y, int w, int h, color c);
void gfx_round(int x, int y, int w, int h, int r, color c);
void gfx_round_border(int x, int y, int w, int h, int r, color c);
void gfx_round_ex(int x, int y, int w, int h, int r, color c, int corners); /* 1 HG, 2 HD, 4 BG, 8 BD */
void gfx_shadow(int x, int y, int w, int h, int r, int size, int alpha);
void gfx_circle(int cx, int cy, int r, color c);
void gfx_ring(int cx, int cy, int r, int th, color c);
void gfx_line(float x0, float y0, float x1, float y1, float width, color c);
void gfx_blit(const u32 *img, int w, int h, int x, int y, int alpha);
void gfx_blur(int x, int y, int w, int h, int radius);
void gfx_copy_from(const u32 *src, int x, int y, int w, int h);    /* src : plein écran */

/* texte (s en UTF-8 ; _l1 : Latin-1) */
int text_w(const struct font *f, const char *s);
int text_w_l1(const struct font *f, const char *s, int n);
int gfx_text(const struct font *f, int x, int y, color c, const char *s);
int gfx_text_l1(const struct font *f, int x, int y, color c, const char *s, int n);
int gfx_glyph(const struct font *f, int x, int y, color c, int ch);
int gfx_text_ul(const struct font *f, int x, int y, color c, const char *s, int max_w); /* tronqué avec … */
int utf8_next(const char **s);

/* icônes (icons.c) */
enum { IC_FILES, IC_NOTEPAD, IC_TERMINAL, IC_CALC, IC_SETTINGS, IC_CLOCK, IC_INFO,
       IC_FOLDER, IC_DOC, IC_START, IC_POWER, IC_RESTART, IC_USER, IC_SEARCH, IC_PAINT, IC_TASKMGR,
       IC_CALENDAR, IC_TRASH, IC_TRASH_FULL, IC_IMAGE, IC_USB, IC_DRIVE, IC_INSTALL, IC_WEB,
       IC_PHOTOS, IC_MEDIA, IC_MINES, IC_2048, IC_SNAKE, IC_AUDIO, IC_VIDEO, IC_MAIL,
       IC_F_DESK, IC_F_DOCS, IC_F_PICS, IC_F_MUSIC, IC_F_VIDEOS, IC_F_DL, IC_APPS, IC_LUA, IC_PDF, IC_COUNT };
#define IC_EXT 1000                     /* icônes des applications installables (IC_EXT + i) */
const u32 *xapp_icon(int i, int size);
const u32 *icon(int id, int size);      /* size : 16, 24 ou 32 */
extern u32 *cursor_img[3];              /* pointeur aux 3 tailles (32x48, pas de 32) */
void icons_init(void);
void fonts_init(void);
extern const int cursor_w[3], cursor_h[3];

#endif
