/* Pitfall recomp - embedded bitmap fonts (window_font_data.c is generated; see tools/make_font.py). */
#ifndef PIT_WINDOW_FONT_H
#define PIT_WINDOW_FONT_H
#include <stdint.h>
typedef struct { uint16_t code; int8_t advance, x, y; uint8_t w, h; uint32_t ofs; } Glyph;   /* x,y: relative to the top of the line */
typedef struct { int size, asc, height, n; const Glyph *g; const uint8_t *bit; } BitmapFont;
extern const BitmapFont FONT_DIALOG11, FONT_DIALOG11_BOLD, FONT_DIALOG13_BOLD, FONT_SANS16, FONT_SERIF18;

/* text format flags */
enum { TF_LEFT = 0, TF_CENTER = 1, TF_RIGHT = 2, TF_VCENTER = 4, TF_SINGLE_LINE = 8, TF_WRAP = 16, TF_PREFIX = 32 };
typedef void (*pixel_fn)(void *ctx, int x, int y);

uint32_t cp1252_to_unicode(uint8_t b);                       /* byte -> Unicode */
int  text_width(const BitmapFont *f, const char *s, int n, int flags);   /* n<0: up to the terminating NUL */
void text_draw(const BitmapFont *f, const char *s, int n, int x, int y, int flags, pixel_fn plot, void *ctx);
/* draw into a rectangle (wrapping/aligning); returns the number of lines drawn */
int  text_box(const BitmapFont *f, const char *s, int x, int y, int w, int h, int flags, pixel_fn plot, void *ctx);
#endif
