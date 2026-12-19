/* GDI32 compatibility layer: DCs, 8 bpp DIBSections, palettes, BitBlt/StretchBlt -> present_frame.
 * The device behaves like an 8 bpp palettized display (RC_PALETTE, 20 fixed system colors): that was the
 * original game's primary target and AnimatePalette fades only look right this way. */
#include "window.h"
#include "window_font.h"
#include <stdlib.h>

/* ---------- objects ---------- */
typedef struct {
    int width, height;               /* height: absolute value */
    bool bottom_up;            /* biHeight > 0 */
    int bpp, stride;
    uint32_t bits;            /* guest address */
    bool bits_owned;             /* allocated by us via g_alloc -> free it in DeleteObject */
    uint8_t color[1024];         /* RGBQUAD (b,g,r,0) */
} Bitmap;
typedef struct { int n; uint8_t g[256][4]; } PalObj;   /* PALETTEENTRY: r,g,b,flags */
typedef struct {
    bool is_window; uint32_t hwnd;
    uint32_t bitmap, palette, font, brush, pen;
    uint32_t text_color, bk_color, bk_mode, stretch_mode;
} DC;

#define STOCK_COUNT 20
static uint32_t stock[STOCK_COUNT];
static uint32_t default_bitmap;
static uint32_t syspal_use = 1;   /* SYSPAL_STATIC */
static uint32_t realized_palette;              /* palette realized on the window DC */

static const uint8_t SYSTEM_COLORS[20][3] = {
    {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},{192,220,192},{166,202,240},
    {255,251,240},{160,160,164},{128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
static void system_color(int i, uint8_t *rgb) {
    if (i < 10) memcpy(rgb, SYSTEM_COLORS[i], 3);
    else if (i >= 246) memcpy(rgb, SYSTEM_COLORS[i - 236], 3);
    else memcpy(rgb, screen_palette[i], 3);
}

static uint32_t stock_get(int i) {
    if (i < 0 || i >= STOCK_COUNT) return 0;
    if (!stock[i]) {
        if (i == 15) {                                   /* DEFAULT_PALETTE: the 20 system colors */
            PalObj *p = calloc(1, sizeof *p); p->n = 20;
            for (int k = 0; k < 20; k++) memcpy(p->g[k], SYSTEM_COLORS[k], 3);
            stock[i] = handle_new(H_PALETTE, p);
        } else if (i >= 10 && i <= 17) stock[i] = handle_new(H_FONT, calloc(1, 64));
        else if (i >= 6 && i <= 8) stock[i] = handle_new(H_PEN, NULL);
        else stock[i] = handle_new(H_BRUSH, NULL);
    }
    return stock[i];
}
static bool is_stock(uint32_t h) { for (int i = 0; i < STOCK_COUNT; i++) if (stock[i] && stock[i] == h) return true; return h && h == default_bitmap; }

static uint32_t bitmap_new(int width, int height, bool bottom_up, int bpp, uint32_t bits) {
    Bitmap *b = calloc(1, sizeof *b);
    b->width = width; b->height = height; b->bottom_up = bottom_up; b->bpp = bpp;
    b->stride = ((width * bpp + 31) / 32) * 4;
    if (!bits) {
        bits = g_alloc((uint32_t)b->stride * (uint32_t)(height ? height : 1));
        if (!bits) fatal("no guest memory for bitmap (%dx%d)", width, height);
        b->bits_owned = true;
    }
    b->bits = bits;
    for (int i = 0; i < 20; i++) { int k = i < 10 ? i : i + 236; b->color[k * 4] = SYSTEM_COLORS[i][2]; b->color[k * 4 + 1] = SYSTEM_COLORS[i][1]; b->color[k * 4 + 2] = SYSTEM_COLORS[i][0]; }
    return handle_new(H_BITMAP, b);
}
/* Copy the color table from a BITMAPINFO (guest address) into the bitmap */
static void load_color_table(Bitmap *b, uint32_t bmi) {
    uint32_t hdr_size = R32(bmi), count = R32(bmi + 32);
    if (b->bpp > 8) return;
    if (!count) count = 1u << b->bpp;
    if (count > 256) count = 256;
    memcpy(b->color, G(bmi + hdr_size), count * 4);
}

static DC *dc_get(uint32_t h) { return handle_data(h, H_DC); }
static DC *dc_new(uint32_t *h) {
    DC *d = calloc(1, sizeof *d);
    if (!default_bitmap) default_bitmap = bitmap_new(1, 1, false, 1, 0);
    d->bitmap = default_bitmap; d->palette = stock_get(15); d->font = stock_get(13);
    d->brush = stock_get(0); d->pen = stock_get(7);
    d->text_color = 0; d->bk_color = 0xffffff; d->bk_mode = 2; d->stretch_mode = 1;
    *h = handle_new(H_DC, d);
    return d;
}

/* CS_OWNDC: one DC per window (USER32 GetDC/BeginPaint take it from here) */
#define PDC_MAX 64
static struct { uint32_t hwnd, dc; } pdc[PDC_MAX];
uint32_t gdi_window_dc(uint32_t hwnd) {
    for (int i = 0; i < PDC_MAX; i++) if (pdc[i].hwnd == hwnd && pdc[i].dc) return pdc[i].dc;
    for (int i = 0; i < PDC_MAX; i++) if (!pdc[i].dc) {
        DC *d = dc_new(&pdc[i].dc); d->is_window = true; d->hwnd = hwnd; pdc[i].hwnd = hwnd;
        return pdc[i].dc;
    }
    fatal("window DC table full");
    return 0;
}

void gdi_window_dc_release(uint32_t hwnd) {
    for (int i = 0; i < PDC_MAX; i++) if (pdc[i].dc && pdc[i].hwnd == hwnd) {
        free(dc_get(pdc[i].dc)); handle_free(pdc[i].dc); pdc[i].dc = 0; pdc[i].hwnd = 0;
    }
}
/* RGB value of a bitmap pixel (1/4/8/24/32 bpp) */
static uint32_t bitmap_rgb(Bitmap *b, int x, int y) {
    int row = b->bottom_up ? b->height - 1 - y : y;
    uint32_t a = b->bits + (uint32_t)row * b->stride, i;
    switch (b->bpp) {
    case 1: i = (M[a + x / 8] >> (7 - (x & 7))) & 1; break;
    case 4: i = (M[a + x / 2] >> (x & 1 ? 0 : 4)) & 15; break;
    case 8: i = M[a + x]; break;
    case 24: return (uint32_t)M[a + 3 * x + 2] << 16 | (uint32_t)M[a + 3 * x + 1] << 8 | M[a + 3 * x];
    case 32: return R32(a + 4 * x) & 0xffffff;
    default: return 0;
    }
    return (uint32_t)b->color[i * 4 + 2] << 16 | (uint32_t)b->color[i * 4 + 1] << 8 | b->color[i * 4];
}

/* Bitmap from a packed DIB (LoadBitmapA resource) */
uint32_t gdi_bitmap_from_dib(uint32_t bmi) {
    int32_t w = (int32_t)R32(bmi + 4), h = (int32_t)R32(bmi + 8);
    int bpp = R16(bmi + 14);
    uint32_t count = R32(bmi + 32);
    if (!count && bpp <= 8) count = 1u << bpp;
    uint32_t hb = bitmap_new(w, h < 0 ? -h : h, h > 0, bpp, 0);
    Bitmap *b = handle_data(hb, H_BITMAP);
    load_color_table(b, bmi);
    memcpy(G(b->bits), G(bmi + R32(bmi) + count * 4), (size_t)b->stride * b->height);
    return hb;
}

/* ---------- DC ---------- */
/* CreateCompatibleDC(hdc): empty memory DC */
static uint32_t g_CreateCompatibleDC(void) { uint32_t h; dc_new(&h); return h; }
/* DeleteDC(hdc) */
static uint32_t g_DeleteDC(void) {
    DC *d = dc_get(ARG(0)); if (!d || d->is_window) return d != NULL;
    free(d); handle_free(ARG(0)); return 1;
}
/* SelectObject(hdc, h): selects by object type, returns the previous object */
static uint32_t g_SelectObject(void) {
    DC *d = dc_get(ARG(0)); uint32_t h = ARG(1), o;
    if (!d) return 0;
    switch (handle_type(h)) {
    case H_BITMAP: o = d->bitmap; d->bitmap = h; return o;
    case H_FONT:   o = d->font;   d->font = h;   return o;
    case H_BRUSH:  o = d->brush;  d->brush = h;  return o;
    case H_PEN:  o = d->pen;  d->pen = h;  return o;
    default: log_msg("SelectObject: unknown object %x", h); return 0;
    }
}
/* GetStockObject(i) */
static uint32_t g_GetStockObject(void) { return stock_get((int)ARG(0)); }
/* DeleteObject(h): leaves stock objects alone */
static uint32_t g_DeleteObject(void) {
    uint32_t h = ARG(0);
    if (is_stock(h)) return 1;
    int t = handle_type(h);
    if (t == H_BITMAP) { Bitmap *b = handle_data(h, H_BITMAP); if (b->bits_owned) g_free(b->bits); free(b); }
    else if (t == H_PALETTE) { if (h == realized_palette) realized_palette = 0; free(handle_data(h, H_PALETTE)); }
    else if (t == H_FONT || t == H_BRUSH || t == H_PEN) free(handle_data(h, t));
    else return 0;
    handle_free(h);
    return 1;
}
/* GetObjectA(h, size, buffer): BITMAP (24 bytes) or the palette entry count */
static uint32_t g_GetObjectA(void) {
    uint32_t h = ARG(0), n = ARG(1), p = ARG(2);
    if (handle_type(h) == H_BITMAP) {
        Bitmap *b = handle_data(h, H_BITMAP);
        if (!p) return 24;
        uint8_t t[24] = {0};
        uint32_t v[4] = { 0, (uint32_t)b->width, (uint32_t)b->height, (uint32_t)b->stride };
        memcpy(t, v, 16); t[16] = 1; t[18] = (uint8_t)b->bpp; memcpy(t + 20, &b->bits, 4);
        memcpy(G(p), t, n < 24 ? n : 24);
        return n < 24 ? n : 24;
    }
    if (handle_type(h) == H_PALETTE) { if (p && n >= 2) W16(p, ((PalObj *)handle_data(h, H_PALETTE))->n); return 2; }
    return 0;
}

/* ---------- bitmaps ---------- */
/* CreateDIBSection(hdc, bmi, usage, &bits, section, offset): the bits live in guest memory */
static uint32_t g_CreateDIBSection(void) {
    uint32_t bmi = ARG(1), pp = ARG(3);
    int32_t w = (int32_t)R32(bmi + 4), h = (int32_t)R32(bmi + 8);
    int bpp = R16(bmi + 14);
    if (ARG(4)) log_msg("CreateDIBSection: file mappings are not supported");
    if (ARG(2) != 0) log_msg("CreateDIBSection: DIB_PAL_COLORS (%u) color table treated as RGB", ARG(2));
    uint32_t hb = bitmap_new(w, h < 0 ? -h : h, h > 0, bpp, 0);
    Bitmap *b = handle_data(hb, H_BITMAP);
    load_color_table(b, bmi);
    if (pp) W32(pp, b->bits);
    log_msg("CreateDIBSection %dx%d %d bpp -> %x, bits %08x", w, h, bpp, hb, b->bits);
    return hb;
}
/* CreateCompatibleBitmap(hdc, w, h): 8 bpp (the screen depth) */
static uint32_t g_CreateCompatibleBitmap(void) { return bitmap_new((int)ARG(1), (int)ARG(2), false, 8, 0); }
/* SetDIBits(hdc, hbm, firstLine, lines, bits, bmi, usage): plain copy, same bit depth only */
static uint32_t g_SetDIBits(void) {
    Bitmap *b = handle_data(ARG(1), H_BITMAP);
    uint32_t first = ARG(2), n = ARG(3), src = ARG(4), bmi = ARG(5);
    if (!b) return 0;
    int32_t sh = (int32_t)R32(bmi + 8); int sbpp = R16(bmi + 14); int32_t sw = (int32_t)R32(bmi + 4);
    if (sbpp != b->bpp) { log_msg("SetDIBits: no %d bpp -> %d bpp conversion", sbpp, b->bpp); return n; }
    load_color_table(b, bmi);
    if (R32(bmi + 16) == 1 && sbpp == 8) {             /* BI_RLE8: rows run bottom to top */
        uint32_t p = src; int x = 0, y = 0;
        #define RLE_PUT(v) do { int ys = (int)first + y; if (x < b->width && ys < b->height) { int top = b->height - 1 - ys; int hb = b->bottom_up ? b->height - 1 - top : top; M[b->bits + (uint32_t)hb * b->stride + (uint32_t)x] = (uint8_t)(v); } x++; } while (0)
        for (int guard = 0; guard < 4000000 && y < (int)n; guard++) {
            uint8_t a0 = M[p], a1 = M[p + 1]; p += 2;
            if (a0) { for (int i = 0; i < a0; i++) RLE_PUT(a1); continue; }
            if (a1 == 0) { x = 0; y++; }
            else if (a1 == 1) break;
            else if (a1 == 2) { x += M[p]; y += M[p + 1]; p += 2; }
            else { for (int i = 0; i < a1; i++) RLE_PUT(M[p + i]); p += (a1 + 1u) & ~1u; }
        }
        #undef RLE_PUT
        return n;
    }
    if (R32(bmi + 16) != 0) { log_msg("SetDIBits: compression %u is not supported", R32(bmi + 16)); return n; }
    int src_stride = ((sw * sbpp + 31) / 32) * 4, copy_len = SDL_min(src_stride, b->stride);
    bool src_bottom_up = sh > 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t row = first + i;                          /* DIB row (counted from the bottom when the source is bottom-up) */
        if (row >= (uint32_t)b->height) break;
        int dst_top_row = src_bottom_up ? b->height - 1 - (int)row : (int)row;     /* row counted from the top */
        int hb = b->bottom_up ? b->height - 1 - dst_top_row : dst_top_row;
        memcpy(G(b->bits + (uint32_t)hb * b->stride), G(src + i * (uint32_t)src_stride), (size_t)copy_len);
    }
    return n;
}
/* SetDIBColorTable(hdc, first, n, RGBQUAD*) */
static uint32_t g_SetDIBColorTable(void) {
    DC *d = dc_get(ARG(0)); if (!d) return 0;
    Bitmap *b = handle_data(d->bitmap, H_BITMAP); if (!b || b->bpp > 8) return 0;
    uint32_t first = ARG(1), n = ARG(2);
    if (first >= 256) return 0;
    if (first + n > 256) n = 256 - first;
    memcpy(b->color + first * 4, G(ARG(3)), n * 4);
    return n;
}

/* ---------- blit: a window DC destination presents a frame ---------- */
static uint32_t blit(uint32_t hdst, int xd, int yd, int wd, int hd, uint32_t hsrc, int xs, int ys, int ws, int hdr_size, uint32_t rop) {
    DC *dd = dc_get(hdst), *sd = dc_get(hsrc);
    if (!dd) return 0;
    Bitmap *sb = sd ? handle_data(sd->bitmap, H_BITMAP) : NULL;
    if (dd->is_window) {
        if (dd->hwnd != main_window()) {                    /* dialog DC: draw into the dialog's paint layer */
            if (!sb || !ws || !hdr_size) return 1;
            for (int y = 0; y < hd; y++) for (int x = 0; x < wd; x++) {
                int sx = xs + x * ws / wd, sy = ys + y * hdr_size / hd;
                if (sx < 0 || sy < 0 || sx >= sb->width || sy >= sb->height) continue;
                dlg_pixel(dd->hwnd, xd + x, yd + y, bitmap_rgb(sb, sx, sy));
            }
            return 1;
        }
        if (!sb || sb->bpp != 8 || rop != 0xcc0020u) { static int n; if (n++ < 5) log_msg("blit: unsupported source/rop %x for a window", rop); return 1; }
        if (wd != ws || hd != hdr_size) { static int n; if (n++ < 3) log_msg("StretchBlt %dx%d -> %dx%d (SDL scales)", ws, hdr_size, wd, hd); }
        (void)xd; (void)yd;
        present_frame(G(sb->bits), sb->width, sb->height, sb->stride, sb->bottom_up, xs, ys, ws, hdr_size, sb->color);
        return 1;
    }
    /* memory -> memory: plain 8 bpp copy (no scaling) */
    Bitmap *db = handle_data(dd->bitmap, H_BITMAP);
    if (sb && db && sb->bpp == 8 && db->bpp == 8 && rop == 0xcc0020u && wd == ws && hd == hdr_size) {
        for (int y = 0; y < hd; y++) {
            int sy = ys + y, dy = yd + y;
            if (sy < 0 || dy < 0 || sy >= sb->height || dy >= db->height) continue;
            int src_row = sb->bottom_up ? sb->height - 1 - sy : sy, dst_row = db->bottom_up ? db->height - 1 - dy : dy;
            for (int x = 0; x < wd; x++) {
                int sx = xs + x, dx = xd + x;
                if (sx < 0 || dx < 0 || sx >= sb->width || dx >= db->width) continue;
                M[db->bits + (uint32_t)dst_row * db->stride + (uint32_t)dx] = M[sb->bits + (uint32_t)src_row * sb->stride + (uint32_t)sx];
            }
        }
        return 1;
    }
    { static int n; if (n++ < 5) log_msg("blit: unsupported copy to a memory DC (rop %x)", rop); }
    return 1;
}
/* BitBlt(hdc, x, y, w, h, hdcSrc, xSrc, ySrc, rop) */
static uint32_t g_BitBlt(void) {
    return blit(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), ARG(5), (int)ARG(6), (int)ARG(7), (int)ARG(3), (int)ARG(4), ARG(8));
}
/* StretchBlt(hdc, x, y, w, h, hdcSrc, xSrc, ySrc, wSrc, hSrc, rop) */
static uint32_t g_StretchBlt(void) {
    return blit(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), ARG(5), (int)ARG(6), (int)ARG(7), (int)ARG(8), (int)ARG(9), ARG(10));
}
/* GdiFlush() */
static uint32_t g_GdiFlush(void) { return 1; }
/* SetStretchBltMode(hdc, mode) -> previous */
static uint32_t g_SetStretchBltMode(void) { DC *d = dc_get(ARG(0)); if (!d) return 0; uint32_t o = d->stretch_mode; d->stretch_mode = ARG(1); return o; }

/* ---------- palettes ---------- */
/* CreatePalette(LOGPALETTE*) */
static uint32_t g_CreatePalette(void) {
    uint32_t lp = ARG(0);
    PalObj *p = calloc(1, sizeof *p);
    p->n = R16(lp + 2); if (p->n > 256) p->n = 256;
    memcpy(p->g, G(lp + 4), (size_t)p->n * 4);
    return handle_new(H_PALETTE, p);
}
/* SelectPalette(hdc, hpal, background) -> previous palette */
static uint32_t g_SelectPalette(void) {
    DC *d = dc_get(ARG(0)); if (!d || handle_type(ARG(1)) != H_PALETTE) return 0;
    uint32_t o = d->palette; d->palette = ARG(1); return o;
}
/* Apply a palette to the physical palette (with SYSPAL_STATIC, entries 0-9 and 246-255 stay with the system) */
static void palette_realize(PalObj *p, int first, int n) {
    uint8_t rgb[256][3];
    int lo = syspal_use == 1 ? 10 : 0, hi = syspal_use == 1 ? 246 : 256;
    for (int i = 0; i < 256; i++) system_color(i, rgb[i]);
    for (int i = first; i < first + n && i < p->n; i++) if (i >= lo && i < hi) memcpy(rgb[i], p->g[i], 3);
    screen_palette_set(0, 256, &rgb[0][0], 3);
}
/* RealizePalette(hdc): changes the physical palette when called on a window DC */
static uint32_t g_RealizePalette(void) {
    DC *d = dc_get(ARG(0)); if (!d) return 0;
    PalObj *p = handle_data(d->palette, H_PALETTE); if (!p) return 0;
    if (!d->is_window) return 0;
    if (d->hwnd != main_window()) return (uint32_t)p->n;   /* dialog DC: leaves the game's screen palette alone (bitmap colors come from their own table) */
    if (d->palette == stock[15]) { realized_palette = 0; return 0; }
    realized_palette = d->palette;
    palette_realize(p, 0, p->n);
    return (uint32_t)p->n;
}
/* AnimatePalette(hpal, first, n, entries): visible on screen immediately if the palette is realized */
static uint32_t g_AnimatePalette(void) {
    PalObj *p = handle_data(ARG(0), H_PALETTE); if (!p) return 0;
    uint32_t first = ARG(1), n = ARG(2);
    if (first >= (uint32_t)p->n) return 0;
    if (first + n > (uint32_t)p->n) n = (uint32_t)p->n - first;
    memcpy(p->g[first], G(ARG(3)), n * 4);
    if (ARG(0) == realized_palette) palette_realize(p, (int)first, (int)n);
    return 1;
}
/* GetSystemPaletteEntries(hdc, first, n, PALETTEENTRY*) */
static uint32_t g_GetSystemPaletteEntries(void) {
    uint32_t first = ARG(1), n = ARG(2), p = ARG(3);
    if (!p) return 256;
    for (uint32_t i = 0; i < n && first + i < 256; i++) { uint8_t e[4] = {0}; system_color((int)(first + i), e); memcpy(G(p + 4 * i), e, 4); }
    return n;
}
/* SetSystemPaletteUse(hdc, usage) -> previous */
static uint32_t g_SetSystemPaletteUse(void) { uint32_t o = syspal_use; syspal_use = ARG(1); return o; }
/* GetSystemPaletteUse(hdc) */
static uint32_t g_GetSystemPaletteUse(void) { return syspal_use; }
/* GetDeviceCaps(hdc, i): 640x480 8 bpp palettized display */
static uint32_t g_GetDeviceCaps(void) {
    switch (ARG(1)) {
    case 8: return 640;          /* HORZRES */
    case 10: return 480;         /* VERTRES */
    case 12: return 8;           /* BITSPIXEL */
    case 14: return 1;           /* PLANES */
    case 24: return 20;          /* NUMCOLORS: the fixed system colors */
    case 38: return 0x0100 | 0x0001 | 0x0008 | 0x0800 | 0x0200;   /* RASTERCAPS: PALETTE|BITBLT|BITMAP64|STRETCHBLT|DI_BITMAP */
    case 88: case 90: return 96; /* LOGPIXELSX/Y */
    case 104: return 256;        /* SIZEPALETTE */
    case 106: return 20;         /* NUMRESERVED */
    case 108: return 18;         /* COLORRES */
    default: log_msg("GetDeviceCaps(%u) unknown", ARG(1)); return 0;
    }
}

/* ---------- text ---------- */
/* CreateFontIndirectA(LOGFONT*) */
static uint32_t g_CreateFontIndirectA(void) { void *f = malloc(60); memcpy(f, G(ARG(0)), 60); return handle_new(H_FONT, f); }
/* SetTextColor(hdc, color) -> previous */
static uint32_t g_SetTextColor(void) { DC *d = dc_get(ARG(0)); if (!d) return 0xffffffffu; uint32_t o = d->text_color; d->text_color = ARG(1); return o; }
/* SetBkMode(hdc, mode) -> previous */
static uint32_t g_SetBkMode(void) { DC *d = dc_get(ARG(0)); if (!d) return 0; uint32_t o = d->bk_mode; d->bk_mode = ARG(1); return o; }
/* Embedded font closest to the DC's font (LOGFONT: lfHeight +0, lfWeight +0x10, lfPitchAndFamily +0x1b) */
static const BitmapFont *dc_font(DC *d) {
    const uint8_t *lf = handle_data(d->font, H_FONT);
    if (!lf) return &FONT_DIALOG11;
    int32_t h; memcpy(&h, lf, 4); if (h < 0) h = -h;
    int32_t weight; memcpy(&weight, lf + 0x10, 4);
    if ((lf[0x1b] & 0xf0) == 0x10 && h >= 14) return &FONT_SERIF18;     /* FF_ROMAN */
    if (h >= 14) return &FONT_SANS16;
    return weight >= 600 ? &FONT_DIALOG11_BOLD : &FONT_DIALOG11;
}
/* Color table entry closest to a COLORREF */
static int nearest_color(const uint8_t *rgbquad, uint32_t cr) {
    int r = cr & 255, g = (cr >> 8) & 255, b = (cr >> 16) & 255, best = 0; long best_dist = 1L << 30;
    for (int i = 0; i < 256; i++) {
        long dr = rgbquad[i * 4 + 2] - r, dg = rgbquad[i * 4 + 1] - g, db = rgbquad[i * 4] - b, f = dr * dr + dg * dg + db * db;
        if (f < best_dist) { best_dist = f; best = i; }
    }
    return best;
}
typedef struct { Bitmap *b; uint8_t color; } DibPixel;
static void dib_pixel(void *ctx, int x, int y) {
    DibPixel *n = ctx; Bitmap *b = n->b;
    if (x < 0 || y < 0 || x >= b->width || y >= b->height) return;
    int row = b->bottom_up ? b->height - 1 - y : y;
    M[b->bits + (uint32_t)row * b->stride + (uint32_t)x] = n->color;
}
/* TextOutA(hdc, x, y, text, n): draws into an 8 bpp memory DC with an embedded font (TA_TOP|TA_LEFT, transparent background) */
static uint32_t g_TextOutA(void) {
    DC *d = dc_get(ARG(0)); if (!d) return 0;
    const char *s = GS(ARG(3)); int n = (int)ARG(4), x = (int)ARG(1), y = (int)ARG(2);
    const BitmapFont *f = dc_font(d);
    if (d->is_window) {
        if (d->hwnd != main_window()) { dlg_text(d->hwnd, f, s, n, x, y, d->text_color); return 1; }
        static int k; if (k++ < 3) log_msg("TextOutA: no text drawn to the main window DC");
        return 1;
    }
    Bitmap *b = handle_data(d->bitmap, H_BITMAP);
    if (!b || b->bpp != 8) return 1;
    /* the game's "PAUSED" (0x444318: x 130, y 96) is centred on the game picture, which stays centred in wide modes */
    if (x == 0x82 && y == 0x60 && n == 6 && !SDL_strncmp(s, "PAUSED", 6)) x = 164 - text_width(f, s, n, 0) / 2;
    DibPixel dn = { b, (uint8_t)nearest_color(b->color, d->text_color) };
    if (d->bk_mode == 2) {          /* OPAQUE: fill a box with the background color */
        DibPixel z = { b, (uint8_t)nearest_color(b->color, d->bk_color) };
        int w = text_width(f, s, n, 0);
        for (int yy = 0; yy < f->height; yy++) for (int xx = 0; xx < w; xx++) dib_pixel(&z, x + xx, y + yy);
    }
    text_draw(f, s, n, x, y, 0, dib_pixel, &dn);
    return 1;
}

const ApiEntry API_GDI32[] = {
    { "GDI32", "AnimatePalette", 16, g_AnimatePalette },
    { "GDI32", "BitBlt", 36, g_BitBlt },
    { "GDI32", "CreateCompatibleBitmap", 12, g_CreateCompatibleBitmap },
    { "GDI32", "CreateCompatibleDC", 4, g_CreateCompatibleDC },
    { "GDI32", "CreateDIBSection", 24, g_CreateDIBSection },
    { "GDI32", "CreateFontIndirectA", 4, g_CreateFontIndirectA },
    { "GDI32", "CreatePalette", 4, g_CreatePalette },
    { "GDI32", "DeleteDC", 4, g_DeleteDC },
    { "GDI32", "DeleteObject", 4, g_DeleteObject },
    { "GDI32", "GdiFlush", 0, g_GdiFlush },
    { "GDI32", "GetDeviceCaps", 8, g_GetDeviceCaps },
    { "GDI32", "GetObjectA", 12, g_GetObjectA },
    { "GDI32", "GetStockObject", 4, g_GetStockObject },
    { "GDI32", "GetSystemPaletteEntries", 16, g_GetSystemPaletteEntries },
    { "GDI32", "GetSystemPaletteUse", 4, g_GetSystemPaletteUse },
    { "GDI32", "RealizePalette", 4, g_RealizePalette },
    { "GDI32", "SelectObject", 8, g_SelectObject },
    { "GDI32", "SelectPalette", 12, g_SelectPalette },
    { "GDI32", "SetBkMode", 8, g_SetBkMode },
    { "GDI32", "SetDIBColorTable", 16, g_SetDIBColorTable },
    { "GDI32", "SetDIBits", 28, g_SetDIBits },
    { "GDI32", "SetStretchBltMode", 8, g_SetStretchBltMode },
    { "GDI32", "SetSystemPaletteUse", 8, g_SetSystemPaletteUse },
    { "GDI32", "SetTextColor", 8, g_SetTextColor },
    { "GDI32", "StretchBlt", 44, g_StretchBlt },
    { "GDI32", "TextOutA", 20, g_TextOutA },
    {0}
};

/* ---------- VGA ports (direct writes left over from the DISPDIB full-screen path) ---------- */
static uint32_t vga_dac_index, vga_component; static uint8_t vga_rgb[3];
void port_out_compat(uint32_t port, uint32_t v, int sz) {
    switch (port) {
    case 0x3c8: vga_dac_index = v & 0xff; vga_component = 0; break;
    case 0x3c9:
        vga_rgb[vga_component++] = (uint8_t)(((v & 0x3f) << 2) | ((v & 0x3f) >> 4));   /* 6 bit -> 8 bit */
        if (vga_component == 3) { screen_palette_set((int)vga_dac_index, 1, vga_rgb, 3); vga_component = 0; vga_dac_index = (vga_dac_index + 1) & 0xff; }
        break;
    case 0x3c6: break;                               /* pixel mask: always 0xff */
    default: { static int n; if (n++ < 10) log_msg("port out %x <- %x (%d bytes) ignored", port, v, sz); }
    }
}
/* 3da: the vertical retrace bit (bit 3) toggles on every read, so "wait for retrace" loops never hang */
uint32_t port_in_compat(uint32_t port, int sz) {
    static uint32_t t; (void)sz;
    if (port == 0x3da) return (t ^= 9);
    { static int n; if (n++ < 10) log_msg("port in %x ignored", port); }
    return 0;
}
