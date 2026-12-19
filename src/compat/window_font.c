/* Pitfall recomp - text measuring/drawing with the embedded bitmap fonts (cp1252 strings, '&' prefix underline). */
#include "window_font.h"
#include <string.h>

static const uint16_t CP1252_80[32] = {
    0x20AC,0,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,0x02C6,0x2030,0x0160,0x2039,0x0152,0,0x017D,0,
    0,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x02DC,0x2122,0x0161,0x203A,0x0153,0,0x017E,0x0178 };
uint32_t cp1252_to_unicode(uint8_t b) { return b >= 0x80 && b < 0xA0 ? CP1252_80[b - 0x80] : b; }

static const Glyph *glyph_find(const BitmapFont *f, uint32_t code) {
    int a = 0, b = f->n - 1;
    while (a <= b) {
        int m = (a + b) / 2;
        if (f->g[m].code == code) return &f->g[m];
        if (f->g[m].code < code) a = m + 1; else b = m - 1;
    }
    return code == '?' ? NULL : glyph_find(f, '?');
}

int text_width(const BitmapFont *f, const char *s, int n, int flags) {
    int w = 0;
    if (n < 0) n = (int)strlen(s);
    for (int i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if ((flags & TF_PREFIX) && c == '&') { if (i + 1 < n && s[i + 1] == '&') i++; else continue; }
        if (c == '\t') c = ' ';
        const Glyph *g = glyph_find(f, cp1252_to_unicode(c));
        if (g) w += g->advance;
    }
    return w;
}

static void glyph_draw(const BitmapFont *f, const Glyph *g, int x, int y, pixel_fn plot, void *ctx) {
    const uint8_t *p = f->bit + g->ofs;
    int row_bytes = (g->w + 7) / 8;
    for (int r = 0; r < g->h; r++)
        for (int c = 0; c < g->w; c++)
            if (p[r * row_bytes + c / 8] & (1 << (c & 7))) plot(ctx, x + g->x + c, y + g->y + r);
}

void text_draw(const BitmapFont *f, const char *s, int n, int x, int y, int flags, pixel_fn plot, void *ctx) {
    if (n < 0) n = (int)strlen(s);
    int underline = 0;
    for (int i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if ((flags & TF_PREFIX) && c == '&') { if (i + 1 < n && s[i + 1] == '&') i++; else { underline = 1; continue; } }
        if (c == '\t') c = ' ';
        const Glyph *g = glyph_find(f, cp1252_to_unicode(c));
        if (!g) continue;
        glyph_draw(f, g, x, y, plot, ctx);
        if (underline) { for (int k = 0; k < g->advance; k++) plot(ctx, x + k, y + f->asc + 1); underline = 0; }
        x += g->advance;
    }
}

/* Split into lines (TF_WRAP: word wrap) and draw */
int text_box(const BitmapFont *f, const char *s, int x, int y, int w, int h, int flags, pixel_fn plot, void *ctx) {
    int line_start[64], line_len[64], nlines = 0;
    int n = (int)strlen(s), i = 0;
    while (i <= n && nlines < 64) {
        int start = i, stop = i, last_space = -1;
        while (stop < n && s[stop] != '\n' && s[stop] != '\r') {
            if (s[stop] == ' ') last_space = stop;
            if ((flags & TF_WRAP) && !(flags & TF_SINGLE_LINE) && text_width(f, s + start, stop - start + 1, flags) > w && stop > start) {
                if (last_space > start) stop = last_space;
                break;
            }
            stop++;
        }
        line_start[nlines] = start; line_len[nlines] = stop - start; nlines++;
        if (stop >= n) break;
        if (s[stop] == '\r' && stop + 1 < n && s[stop + 1] == '\n') stop++;
        i = stop + 1;
        if (s[stop] == ' ') while (i < n && s[i] == ' ') i++;
        if (flags & TF_SINGLE_LINE) break;
    }
    int total_h = nlines * f->height;
    int yy = (flags & TF_VCENTER) ? y + (h - total_h) / 2 : y;
    for (int k = 0; k < nlines; k++) {
        int line_w = text_width(f, s + line_start[k], line_len[k], flags);
        int xx = (flags & TF_CENTER) ? x + (w - line_w) / 2 : (flags & TF_RIGHT) ? x + w - line_w : x;
        text_draw(f, s + line_start[k], line_len[k], xx, yy, flags, plot, ctx);
        yy += f->height;
    }
    return nlines;
}
