/* Xibalba - extra glyphs for the translated in-game texts, derived at runtime from the game's own font frames.
 *
 * None of the game's fonts has accented letters (and the shell font lacks ' ? : -). Nothing of the game is stored
 * in Xibalba: every extra glyph is built when first needed from the player's copy, as the base letter's own frame
 * plus a mark (accent, dot, cedilla...) drawn in that font's own colours and style:
 *  - shell font ([0x450fa4], 8x8 raw frames, white with a dark outline) and 'ltr_sm' (small capitals with an
 *    outline): the mark is a small core shape in the font's fill colour, ringed with the font's outline colour.
 *    Both colours are measured on the game's letters (most common interior / border colour).
 *  - 'ltr_lg' (letters carved in stone tiles): the tile is made taller with rows of stone texture taken from the
 *    game's blank tile, and the mark is carved in the letters' ink colour with their edge colour on its right.
 * Extended sets are guest-memory copies: an RLE set ('ltr_*') gets a longer offset table whose first entries point
 * back at the original frames, followed by the new frames at EXT_FRAME + glyph index. The shell font gets a separate
 * "tall" raw set (EXT_SHELL_PAD rows above and below each frame) holding only the new glyphs.
 */
#include "text_internal.h"
#include <stdio.h>
#include <string.h>

#define MAXW 48
#define MAXH 48
typedef struct { int w, h, xo, yo; uint8_t px[MAXH][MAXW]; } Glyph;

enum { MK_NONE, MK_ACUTE, MK_GRAVE, MK_CIRC, MK_DIAER, MK_TILDE, MK_BREVE, MK_DOT, MK_CEDIL,
       MK_FLIP, MK_QUESTION, MK_COLON, MK_HYPHEN, MK_APOS, MK_QUOTE, MK_COUNT };
typedef struct { uint32_t cp; char base; uint8_t mark; } GlyphDef;

/* The private glyphs, as upper-case shapes (the small-capital letter font uses the same shapes for lower case).
 * The order defines the private codes, which only live in our guest copies of strings. At most 56 entries. */
static const GlyphDef GLYPHS[] = {
    { 0x00C7, 'C', MK_CEDIL }, { 0x011E, 'G', MK_BREVE }, { 0x0130, 'I', MK_DOT },   { 0x00D6, 'O', MK_DIAER },
    { 0x015E, 'S', MK_CEDIL }, { 0x00DC, 'U', MK_DIAER }, { 0x00C0, 'A', MK_GRAVE }, { 0x00C2, 'A', MK_CIRC },
    { 0x00C9, 'E', MK_ACUTE }, { 0x00C8, 'E', MK_GRAVE }, { 0x00CA, 'E', MK_CIRC },  { 0x00CB, 'E', MK_DIAER },
    { 0x00CE, 'I', MK_CIRC },  { 0x00CF, 'I', MK_DIAER }, { 0x00D4, 'O', MK_CIRC },  { 0x00D9, 'U', MK_GRAVE },
    { 0x00DB, 'U', MK_CIRC },  { 0x0178, 'Y', MK_DIAER }, { 0x00CC, 'I', MK_GRAVE }, { 0x00CD, 'I', MK_ACUTE },
    { 0x00D2, 'O', MK_GRAVE }, { 0x00D3, 'O', MK_ACUTE }, { 0x00DA, 'U', MK_ACUTE }, { 0x00C1, 'A', MK_ACUTE },
    { 0x00D1, 'N', MK_TILDE }, { 0x00C4, 'A', MK_DIAER }, { 0x00BF, '?', MK_FLIP },  { 0x00A1, '!', MK_FLIP },
    { '?', 0, MK_QUESTION },   { ':', 0, MK_COLON },      { '-', 0, MK_HYPHEN },     { '\'', 0, MK_APOS },
    { '"', 0, MK_QUOTE },
};
#define NGLYPH ((int)(sizeof GLYPHS / sizeof GLYPHS[0]))

int glyph_count(void) { return NGLYPH; }
uint32_t glyph_codepoint(int i) { return i >= 0 && i < NGLYPH ? GLYPHS[i].cp : 0; }
int glyph_index(uint32_t cp) { for (int i = 0; i < NGLYPH; i++) if (GLYPHS[i].cp == cp) return i; return -1; }

bool text_sets_ready(void) {
    uint32_t s = R32(FONT_SHELL);
    if (s < 0x1000u || s >= 0xF0000000u) return false;
    for (uint32_t p = FONT_LG; p <= FONT_SM; p += 4) {
        uint32_t a = R32(p);
        if (a < 0x1000u || a >= 0xF0000000u || R32(a) != 0x34561234u) return false;
    }
    return true;
}

/* ---------------- frame decoding / encoding ---------------- */

/* RLE sprite set (sub_438140): +0 magic 0x34561234, +4 name, +0xa frame count (u16), +0xc + 4*frame offset of the
 * frame from the set start. Frame: +0 width, +4 height, +8 x offset, +0xc y offset, +0x10 data: byte >= 0x80 copies
 * (b - 0x7f) pixels, < 0x7e skips b pixels, 0x7e ends the sprite, 0x7f ends the line. */
static bool rle_decode(uint32_t set, int frame, Glyph *g) {
    memset(g, 0, sizeof *g);
    if (frame < 0 || frame >= (int)R16(set + 0xa)) return false;
    uint32_t f = set + R32(set + 0xc + 4u * (uint32_t)frame);
    g->w = (int)R32(f); g->h = (int)R32(f + 4); g->xo = (int)R32(f + 8); g->yo = (int)R32(f + 0xc);
    if (g->w <= 0 || g->h <= 0 || g->w > MAXW || g->h > MAXH) { g->w = g->h = 0; return false; }
    uint32_t p = f + 0x10; int x = 0, y = 0;
    for (int guard = 0; guard < 8192; guard++) {
        uint8_t c = R8(p++);
        if (c & 0x80) { for (int i = 0; i < c - 0x7f; i++, x++) { uint8_t v = R8(p++); if (x < MAXW && y < MAXH) g->px[y][x] = v; } }
        else if (c < 0x7e) x += c;
        else if (c == 0x7e) return true;
        else { x = 0; if (++y >= g->h) return true; }
    }
    return true;
}

/* encoder; with f == 0 it only measures. Returns the frame size (header included). */
static uint32_t rle_encode(const Glyph *g, uint32_t f) {
    uint32_t p = f + 0x10, n = 0x10;
    if (f) { W32(f, (uint32_t)g->w); W32(f + 4, (uint32_t)g->h); W32(f + 8, (uint32_t)g->xo); W32(f + 0xc, (uint32_t)g->yo); }
#define PUT(v) do { if (f) W8(p, (v)); p++; n++; } while (0)
    for (int y = 0; y < g->h; y++) {
        int x = 0;
        while (x < g->w) {
            int r = 0;
            if (!g->px[y][x]) {
                while (x < g->w && !g->px[y][x] && r < 0x7d) { x++; r++; }
                if (x >= g->w) break;          /* trailing transparency: the line end is enough */
                PUT((uint8_t)r);
            } else {
                int s = x;
                while (x < g->w && g->px[y][x] && r < 0x80) { x++; r++; }
                PUT((uint8_t)(0x7f + r));
                for (int i = s; i < x; i++) PUT(g->px[y][i]);
            }
        }
        PUT(0x7f);
    }
    PUT(0x7e);
#undef PUT
    return n;
}

static bool shell_decode(int frame, Glyph *g) {
    memset(g, 0, sizeof *g);
    uint32_t s = R32(FONT_SHELL);
    g->w = R8(s + 0xc); g->h = R8(s + 0xe);
    uint32_t size = R16(s + 0xa), a = s + 0x10 + size * (uint32_t)frame;
    if (g->w > MAXW || g->h > MAXH) { g->w = g->h = 0; return false; }
    for (int y = 0; y < g->h; y++) for (int x = 0; x < g->w; x++) g->px[y][x] = R8(a + (uint32_t)(y * g->w + x));
    return true;
}

/* ---------------- mark shapes ('#' = core pixel) ---------------- */
typedef struct { int w, h; const char *rows[6]; } Mask;
enum { CLASS_SMALL, CLASS_SHELL, CLASS_BIG };
static const Mask SMALL_MARKS[MK_COUNT] = {
    [MK_ACUTE] = { 2, 2, { ".#", "#." } },          [MK_GRAVE] = { 2, 2, { "#.", ".#" } },
    [MK_CIRC]  = { 3, 2, { ".#.", "#.#" } },        [MK_DIAER] = { 3, 1, { "#.#" } },
    [MK_TILDE] = { 4, 2, { ".#.#", "#.#." } },      [MK_BREVE] = { 4, 2, { "#..#", ".##." } },
    [MK_DOT]   = { 1, 1, { "#" } },                 [MK_CEDIL] = { 2, 3, { "#.", ".#", "#." } },
    [MK_QUESTION] = { 3, 5, { "##.", "..#", ".#.", "...", ".#." } },
    [MK_COLON] = { 1, 4, { "#", ".", ".", "#" } },  [MK_HYPHEN] = { 3, 1, { "###" } },
    [MK_APOS]  = { 1, 2, { "#", "#" } },            [MK_QUOTE] = { 3, 2, { "#.#", "#.#" } },
};
static const Mask SHELL_MARKS[MK_COUNT] = {
    [MK_ACUTE] = { 4, 2, { "..##", "##.." } },      [MK_GRAVE] = { 4, 2, { "##..", "..##" } },
    [MK_CIRC]  = { 6, 2, { "..##..", "##..##" } },  [MK_DIAER] = { 6, 1, { "##..##" } },
    [MK_TILDE] = { 6, 2, { ".###.#", "#.###." } },  [MK_BREVE] = { 6, 2, { "##..##", ".####." } },
    [MK_DOT]   = { 2, 1, { "##" } },                [MK_CEDIL] = { 3, 3, { ".#.", "..#", "##." } },
    [MK_QUESTION] = { 5, 6, { ".###.", "##.##", "...##", "..##.", ".....", "..##." } },
    [MK_COLON] = { 2, 4, { "##", "..", "..", "##" } }, [MK_HYPHEN] = { 4, 1, { "####" } },
    [MK_APOS]  = { 2, 2, { "##", "#." } },          [MK_QUOTE] = { 5, 2, { "##.##", "##.##" } },
};
static const Mask BIG_MARKS[MK_COUNT] = {
    [MK_ACUTE] = { 5, 3, { "...##", "..##.", ".##.." } },     [MK_GRAVE] = { 5, 3, { "##...", ".##..", "..##." } },
    [MK_CIRC]  = { 6, 3, { "..##..", ".####.", "##..##" } },  [MK_DIAER] = { 6, 2, { "##..##", "##..##" } },
    [MK_TILDE] = { 7, 2, { ".###..#", "#..###." } },          [MK_BREVE] = { 6, 3, { "#....#", "##..##", ".####." } },
    [MK_DOT]   = { 2, 2, { "##", "##" } },                    [MK_CEDIL] = { 5, 3, { "..##.", "...##", ".###." } },
    [MK_APOS]  = { 3, 4, { ".##", ".##", ".##", "##." } },
    [MK_QUOTE] = { 6, 4, { "##.##.", "##.##.", "##.##.", "#..#.." } },
};
static const Mask *mark_mask(int cls, int mark) {
    const Mask *t = cls == CLASS_SMALL ? SMALL_MARKS : cls == CLASS_SHELL ? SHELL_MARKS : BIG_MARKS;
    return mark > 0 && mark < MK_COUNT && t[mark].w ? &t[mark] : NULL;
}
static bool is_above(int mark) { return mark >= MK_ACUTE && mark <= MK_DOT; }

/* ---------------- outlined fonts (shell, ltr_sm) ---------------- */
typedef struct { uint8_t fill, outline; } Outline;
static Outline measure_outline(const Glyph *letters, int n) {
    static int interior[256], border[256];
    memset(interior, 0, sizeof interior); memset(border, 0, sizeof border);
    for (int k = 0; k < n; k++) {
        const Glyph *g = &letters[k];
        for (int y = 0; y < g->h; y++) for (int x = 0; x < g->w; x++) {
            uint8_t v = g->px[y][x]; if (!v) continue;
            bool edge = x == 0 || y == 0 || x == g->w - 1 || y == g->h - 1 ||
                        !g->px[y][x - 1] || !g->px[y][x + 1] || !g->px[y - 1][x] || !g->px[y + 1][x];
            (edge ? border : interior)[v]++;
        }
    }
    Outline o = { 1, 1 }; int bi = -1, bb = -1;
    for (int c = 1; c < 256; c++) if (interior[c] > bi) { bi = interior[c]; o.fill = (uint8_t)c; }
    for (int c = 1; c < 256; c++) if (c != o.fill && border[c] > bb) { bb = border[c]; o.outline = (uint8_t)c; }
    return o;
}

/* bounding box of the non-zero pixels (ink == 0) or of the pixels equal to ink */
static void ink_box(const Glyph *g, uint8_t ink, int *x0, int *x1, int *y0, int *y1) {
    *x0 = g->w; *x1 = -1; *y0 = g->h; *y1 = -1;
    for (int y = 0; y < g->h; y++) for (int x = 0; x < g->w; x++) {
        uint8_t v = g->px[y][x];
        if (ink ? v == ink : v != 0) { if (x < *x0) *x0 = x; if (x > *x1) *x1 = x; if (y < *y0) *y0 = y; if (y > *y1) *y1 = y; }
    }
    if (*x1 < 0) { *x0 = 0; *x1 = g->w - 1; *y0 = 0; *y1 = g->h - 1; }
}

/* add `top` rows above and `bottom` rows below (the y offset follows, so the letter stays in place) */
static void grow(Glyph *g, int top, int bottom) {
    static Glyph o;
    o = *g;
    memset(g->px, 0, sizeof g->px);
    g->h = o.h + top + bottom;
    if (g->h > MAXH) g->h = MAXH;
    for (int y = 0; y < o.h; y++) if (y + top < MAXH) memcpy(g->px[y + top], o.px[y], MAXW);
    g->yo -= top;
}

/* core shape at (mx, my) in the fill colour, ringed (8-neighbours) with the outline colour on transparent pixels */
static void stamp_outlined(Glyph *g, const Mask *m, int mx, int my, Outline st) {
    for (int j = 0; j < m->h; j++) for (int i = 0; i < m->w; i++) {
        if (m->rows[j][i] != '#') continue;
        int x = mx + i, y = my + j;
        if (x >= 0 && y >= 0 && x < g->w && y < g->h) g->px[y][x] = st.fill;
    }
    for (int j = 0; j < m->h; j++) for (int i = 0; i < m->w; i++) {
        if (m->rows[j][i] != '#') continue;
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            int ax = mx + i + dx, ay = my + j + dy;
            if (ax >= 0 && ay >= 0 && ax < g->w && ay < g->h && !g->px[ay][ax]) g->px[ay][ax] = st.outline;
        }
    }
}

static void rotate180(Glyph *g) {
    static Glyph o;
    o = *g;
    for (int y = 0; y < g->h; y++) for (int x = 0; x < g->w; x++) g->px[y][x] = o.px[g->h - 1 - y][g->w - 1 - x];
}

/* a glyph of an outlined font; base_of(c) decodes the font's own frame of ASCII c; letter_h = plain letter height */
static bool build_outlined(int cls, const GlyphDef *d, bool (*base_of)(char, Glyph *), Outline st, int letter_h, Glyph *g) {
    const Mask *m;
    if (d->mark == MK_FLIP) {                          /* inverted ! and ?: the font's own (or our) glyph turned over */
        if (base_of(d->base, g)) { rotate180(g); return true; }
        GlyphDef q = { '?', 0, MK_QUESTION };
        if (!build_outlined(cls, &q, base_of, st, letter_h, g)) return false;
        rotate180(g); return true;
    }
    if (!(m = mark_mask(cls, d->mark))) return false;
    if (!d->base) {                                    /* punctuation without a base letter */
        Glyph ref;
        memset(g, 0, sizeof *g);
        if (base_of('I', &ref)) { g->xo = ref.xo; g->yo = ref.yo; }
        g->w = cls == CLASS_SHELL ? 8 : m->w + 2; g->h = letter_h;
        int mx = cls == CLASS_SHELL ? (7 - m->w) / 2 + 1 : 1, y0;
        switch (d->mark) {
        case MK_HYPHEN: y0 = (letter_h - 1) / 2; break;
        case MK_APOS: case MK_QUOTE: y0 = 1; break;
        case MK_QUESTION: y0 = cls == CLASS_SHELL ? 1 : (letter_h - m->h) / 2; break;
        default: y0 = (letter_h - m->h) / 2; break;
        }
        stamp_outlined(g, m, mx, y0, st);
        return true;
    }
    if (!base_of(d->base, g)) return false;
    int x0, x1, y0, y1;
    ink_box(g, 0, &x0, &x1, &y0, &y1);
    int mx = x0 + (x1 - x0 + 1 - m->w + 1) / 2;
    if (is_above(d->mark)) {
        int need = m->h + 2 - y0;                       /* core, then a 2-row gap (its outline + the letter's) */
        if (need > 0) grow(g, need, 0);
        ink_box(g, 0, &x0, &x1, &y0, &y1);
        stamp_outlined(g, m, mx, y0 - 1 - m->h, st);
    } else {                                           /* cedilla: right below the letter's bottom outline */
        int need = y1 + 1 + m->h + 1 - g->h;
        if (need > 0) grow(g, 0, need);
        stamp_outlined(g, m, mx, y1, st);
    }
    return true;
}

/* ---------------- shell font ---------------- */
static int shell_frame_of(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '0' && c <= '9') return c - '0' + 26;
    return c == ',' ? 36 : c == '!' ? 37 : c == '.' ? 38 : -1;
}
static bool shell_base(char c, Glyph *g) { int f = shell_frame_of(c); return f >= 0 && shell_decode(f, g); }

static uint32_t tall_set, tall_src;
static int tall_frame[64];
uint32_t ext_shell_tall(void) {
    uint32_t src = R32(FONT_SHELL);
    if (tall_set && tall_src == src) return tall_set;
    if (!text_sets_ready()) return 0;
    static Glyph letters[26], g;
    for (int i = 0; i < 26; i++) shell_decode(i, &letters[i]);
    Outline st = measure_outline(letters, 26);
    int w = R8(src + 0xc), h = R8(src + 0xe), th = h + 2 * EXT_SHELL_PAD, size = w * th;
    uint32_t set = g_alloc(0x10u + (uint32_t)(size * NGLYPH));
    if (!set) return 0;
    for (uint32_t i = 0; i < 0x10; i++) W8(set + i, R8(src + i));
    W16(set + 0xa, (uint32_t)size); W8(set + 0xe, (uint32_t)th);
    for (int i = 0; i < NGLYPH; i++) {
        tall_frame[i] = -1;
        if (!build_outlined(CLASS_SHELL, &GLYPHS[i], shell_base, st, h, &g)) continue;
        int top = EXT_SHELL_PAD + g.yo;                 /* the raw frames have yo 0; grow() made it negative */
        uint32_t a = set + 0x10u + (uint32_t)(i * size);
        for (int y = 0; y < g.h; y++) for (int x = 0; x < w && x < g.w; x++) {
            int ty = top + y;
            if (ty >= 0 && ty < th && g.px[y][x]) W8(a + (uint32_t)(ty * w + x), g.px[y][x]);
        }
        tall_frame[i] = i;
    }
    tall_src = src; tall_set = set;
    return set;
}
int ext_shell_frame(uint32_t cp) {
    int i = glyph_index(cp);
    if (i < 0 || !ext_shell_tall()) return -1;
    return tall_frame[i];
}

/* ---------------- 'ltr_*' RLE sets ---------------- */
static uint32_t cur_set;              /* the set the base_of callbacks decode from */
static int sm_frame_of(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '0' && c <= '9') return c - '0' + 26;
    return c == '.' ? 36 : c == ',' ? 37 : c == '@' ? 38 : c == '!' ? 39 : c == '\'' ? 40 : -1;
}
static bool sm_base(char c, Glyph *g) { int f = sm_frame_of(c); return f >= 0 && rle_decode(cur_set, f, g); }

static int lg_frame_of(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    switch (c) { case '2': return 0x1a; case '3': return 0x1b; case '5': return 0x1c; case '6': return 0x1d; case '9': return 0x1e;
                 case '.': return 0x25; case ',': return 0x26; case ':': return 0x27; case '?': return 0x28; case '!': return 0x29;
                 case '-': return 0x2a; case ' ': return 0x2c; }
    return -1;
}
static bool lg_base(char c, Glyph *g) { int f = lg_frame_of(c); return f >= 0 && rle_decode(cur_set, f, g); }

/* stone tile font: ink = carving colour (frequent in letters, rare in the blank tile), edge = colour right of ink */
typedef struct { uint8_t ink, edge; Glyph blank; } Stone;
static void measure_stone(Stone *s) {
    static int letters[256], blank[256], right[256];
    static Glyph g;
    memset(letters, 0, sizeof letters); memset(blank, 0, sizeof blank); memset(right, 0, sizeof right);
    int nl = 0, nb = 0;
    lg_base(' ', &s->blank);
    for (int y = 0; y < s->blank.h; y++) for (int x = 0; x < s->blank.w; x++) { blank[s->blank.px[y][x]]++; nb++; }
    for (char c = 'A'; c <= 'Z'; c++) if (lg_base(c, &g))
        for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) { letters[g.px[y][x]]++; nl++; }
    double best = -1;
    for (int c = 1; c < 256; c++) {
        double d = (nl ? (double)letters[c] / nl : 0) - (nb ? (double)blank[c] / nb : 0);
        if (d > best) { best = d; s->ink = (uint8_t)c; }
    }
    for (char c = 'A'; c <= 'Z'; c++) if (lg_base(c, &g))
        for (int y = 0; y < g.h; y++) for (int x = 0; x + 1 < g.w; x++)
            if (g.px[y][x] == s->ink && g.px[y][x + 1] != s->ink) right[g.px[y][x + 1]]++;
    int bc = -1;
    for (int c = 1; c < 256; c++) if (right[c] > bc) { bc = right[c]; s->edge = (uint8_t)c; }
}
/* one row of stone `w` wide from row `row` of the blank tile (its edge columns kept, the middle repeated) */
static void stone_row(const Stone *s, int row, int w, uint8_t *out) {
    const Glyph *b = &s->blank; int bw = b->w;
    if (row < 0) row = 0;
    if (row >= b->h) row = b->h - 1;
    for (int x = 0; x < w; x++) {
        int sx = x == 0 ? 0 : x == w - 1 ? bw - 1 : 1 + (x - 1) % (bw > 2 ? bw - 2 : 1);
        out[x] = b->px[row][sx];
    }
}
static void carve(Glyph *g, const Mask *m, int mx, int my, const Stone *s) {
    for (int j = 0; j < m->h; j++) for (int i = 0; i < m->w; i++) {
        int x = mx + i, y = my + j;
        if (m->rows[j][i] == '#' && x >= 1 && y >= 0 && x < g->w - 1 && y < g->h) g->px[y][x] = s->ink;
    }
    for (int j = 0; j < m->h; j++) for (int i = 0; i < m->w; i++) {
        int x = mx + i + 1, y = my + j;
        if (m->rows[j][i] == '#' && x >= 1 && y >= 0 && x < g->w - 1 && y < g->h && g->px[y][x] != s->ink) g->px[y][x] = s->edge;
    }
}
#define STONE_ROWS 5
static bool build_stone(const GlyphDef *d, const Stone *s, Glyph *g) {
    static Glyph b;
    const Mask *m;
    if (d->mark == MK_FLIP) {                          /* the carving turned over, on clean stone */
        if (!lg_base(d->base, &b)) return false;
        *g = b;
        for (int y = 0; y < b.h; y++) stone_row(s, y, b.w, g->px[y]);
        for (int y = 2; y < b.h - 2; y++) for (int x = 1; x < b.w - 1; x++)
            if (b.px[b.h - 1 - y][b.w - 1 - x] == s->ink) g->px[y][x] = s->ink;
        for (int y = 2; y < b.h - 2; y++) for (int x = b.w - 2; x >= 2; x--)
            if (g->px[y][x - 1] == s->ink && g->px[y][x] != s->ink) g->px[y][x] = s->edge;
        return true;
    }
    if (!(m = mark_mask(CLASS_BIG, d->mark))) return false;
    if (!d->base) {                                    /* apostrophe, quote: carved on a blank tile */
        memset(g, 0, sizeof *g);
        g->w = m->w + 4; g->h = s->blank.h; g->xo = s->blank.xo; g->yo = s->blank.yo;
        for (int y = 0; y < g->h; y++) stone_row(s, y, g->w, g->px[y]);
        carve(g, m, 2, 3, s);
        return true;
    }
    if (!lg_base(d->base, &b)) return false;
    int x0, x1, y0, y1;
    ink_box(&b, s->ink, &x0, &x1, &y0, &y1);
    int mx = x0 + (x1 - x0 + 1 - m->w) / 2;
    if (mx + m->w > b.w - 1) mx = b.w - 1 - m->w;
    if (mx < 1) mx = 1;
    *g = b;
    if (is_above(d->mark)) {                           /* STONE_ROWS more rows of stone under the top border */
        g->h = b.h + STONE_ROWS; g->yo = b.yo - STONE_ROWS;
        for (int y = 0; y < STONE_ROWS; y++) stone_row(s, 2 + y, b.w, g->px[2 + y]);
        for (int y = 2; y < b.h; y++) memcpy(g->px[y + STONE_ROWS], b.px[y], MAXW);
        carve(g, m, mx, 2 + STONE_ROWS - 1 - m->h, s);
    } else {                                           /* cedilla: rows of stone above the bottom border */
        int cut = b.h - 3, add = m->h + 1;
        g->h = b.h + add;
        for (int y = 0; y < add; y++) stone_row(s, cut - add + y, b.w, g->px[cut + y]);
        for (int y = cut; y < b.h; y++) memcpy(g->px[y + add], b.px[y], MAXW);
        carve(g, m, mx, y1 + 1, s);
    }
    return true;
}

typedef struct { uint32_t src, ext; int adv[64]; bool have[64]; } ExtSet;
static ExtSet ext[SET_COUNT];

static void build_rle_ext(int set) {
    ExtSet *e = &ext[set];
    uint32_t src = R32(FONT_LG + 4u * (uint32_t)(set - SET_LG));
    cur_set = src;
    int n = (int)R16(src + 0xa), count = (int)EXT_FRAME + NGLYPH;
    static Glyph gl[64], letters[26];
    static Stone stone;
    Outline st = { 0, 0 };
    if (set == SET_SM) {
        for (int i = 0; i < 26; i++) rle_decode(src, i, &letters[i]);
        st = measure_outline(letters, 26);
    } else measure_stone(&stone);
    uint32_t total = 0xcu + 4u * (uint32_t)count;
    for (int i = 0; i < NGLYPH; i++) {
        bool ok = set == SET_SM ? build_outlined(CLASS_SMALL, &GLYPHS[i], sm_base, st, 7, &gl[i])
                : set == SET_LG ? build_stone(&GLYPHS[i], &stone, &gl[i]) : false;
        e->have[i] = ok && gl[i].w > 0 && gl[i].h > 0;
        if (e->have[i]) total += (rle_encode(&gl[i], 0) + 3u) & ~3u;
    }
    uint32_t a = g_alloc(total);
    if (!a) return;
    for (uint32_t i = 0; i < 0xc; i++) W8(a + i, R8(src + i));
    W16(a + 0xa, (uint32_t)count);
    uint32_t first = src + R32(src + 0xc);
    for (int f = 0; f < count; f++) {
        uint32_t target = f < n ? src + R32(src + 0xc + 4u * (uint32_t)f) : first;
        W32(a + 0xc + 4u * (uint32_t)f, target - a);        /* the blitter adds offsets modulo 2^32 */
    }
    uint32_t p = a + 0xcu + 4u * (uint32_t)count;
    for (int i = 0; i < NGLYPH; i++) {
        if (!e->have[i]) continue;
        uint32_t sz = rle_encode(&gl[i], p);
        W32(a + 0xc + 4u * (EXT_FRAME + (uint32_t)i), p - a);
        p += (sz + 3u) & ~3u;
        /* advance: the base character's own advance from the game's table (0x46b0d8) plus the extra width */
        int bf = GLYPHS[i].base ? (set == SET_SM ? sm_frame_of(GLYPHS[i].base) : lg_frame_of(GLYPHS[i].base)) : -1;
        if (bf >= 0 && GLYPHS[i].mark != MK_FLIP) {
            static Glyph b;
            rle_decode(src, bf, &b);
            e->adv[i] = (int)R8(0x46b0d8u + 3u * (uint32_t)bf + (set == SET_SM ? 2u : 0u)) + gl[i].w - b.w;
        } else e->adv[i] = gl[i].w + (set == SET_SM ? 1 : 0);
    }
    e->src = src; e->ext = a;
}

uint32_t ext_set(int set) {
    if (set != SET_SM && set != SET_LG) return 0;
    if (!text_sets_ready()) return 0;
    uint32_t src = R32(FONT_LG + 4u * (uint32_t)(set - SET_LG));
    if (ext[set].ext && ext[set].src == src) return ext[set].ext;
    build_rle_ext(set);
    return ext[set].ext;
}
bool ext_has_glyph(int set, int index) {
    if (index < 0 || index >= NGLYPH) return false;
    if (set == SET_SHELL) return ext_shell_tall() && tall_frame[index] >= 0;
    return ext_set(set) && ext[set].have[index];
}
int ext_glyph_width(int set, int index) {                   /* lg: frame width (= the big font's advance) */
    return ext_has_glyph(set, index) ? ext[set].adv[index] : 0;
}

/* the letter font's width table (0x46b0d8: 3 bytes per frame = ltr_lg, ltr_md, ltr_sm advance) plus our frames */
static uint32_t width_table, width_src[2];
uint32_t ext_width_table(void) {
    uint32_t lg = ext_set(SET_LG), sm = ext_set(SET_SM);
    if (!lg || !sm) return 0;
    if (width_table && width_src[0] == lg && width_src[1] == sm) return width_table;
    uint32_t t = width_table ? width_table : g_alloc(3u * (EXT_FRAME + (uint32_t)NGLYPH));
    if (!t) return 0;
    for (uint32_t i = 0; i < 3u * EXT_FRAME; i++) W8(t + i, R8(0x46b0d8u + i));
    for (int i = 0; i < NGLYPH; i++) {
        uint32_t o = t + 3u * (EXT_FRAME + (uint32_t)i);
        W8(o + 0, (uint32_t)(ext[SET_LG].have[i] ? ext[SET_LG].adv[i] : 0));
        W8(o + 1, 0);
        W8(o + 2, (uint32_t)(ext[SET_SM].have[i] ? ext[SET_SM].adv[i] : 0));
    }
    width_table = t; width_src[0] = lg; width_src[1] = sm;
    return t;
}

/* ---------------- developer dump (PIT_TEXT_DUMP=dir) ---------------- */
static void dump_glyph(FILE *f, int frame, const Glyph *g) {
    fprintf(f, "frame %d %d %d %d %d\n", frame, g->w, g->h, g->xo, g->yo);
    for (int y = 0; y < g->h; y++) { for (int x = 0; x < g->w; x++) fprintf(f, "%02x", g->px[y][x]); fputc('\n', f); }
}
void text_dump_fonts(const char *dir) {
    static const char *const names[SET_COUNT] = { "shell", "lg", "md", "sm" };
    static Glyph g;
    char path[1024];
    for (int s = 0; s < SET_COUNT; s++) {
        snprintf(path, sizeof path, "%s/%s.txt", dir, names[s]);
        FILE *f = fopen(path, "w"); if (!f) continue;
        if (s == SET_SHELL) {
            for (int i = 0; i < 39; i++) if (shell_decode(i, &g)) dump_glyph(f, i, &g);
            uint32_t t = ext_shell_tall();
            if (t) {
                int w = R8(t + 0xc), h = R8(t + 0xe), size = R16(t + 0xa);
                for (int i = 0; i < NGLYPH; i++) {
                    if (tall_frame[i] < 0) continue;
                    memset(&g, 0, sizeof g); g.w = w; g.h = h; g.yo = -EXT_SHELL_PAD;
                    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) g.px[y][x] = R8(t + 0x10u + (uint32_t)(i * size + y * w + x));
                    dump_glyph(f, (int)EXT_FRAME + i, &g);
                }
            }
        } else {
            uint32_t set = s == SET_MD ? R32(FONT_MD) : ext_set(s);
            if (!set) set = R32(FONT_LG + 4u * (uint32_t)(s - 1));
            int n = (int)R16(set + 0xa);
            fprintf(f, "count %d\n", n);
            for (int i = 0; i < n; i++) if (rle_decode(set, i, &g)) dump_glyph(f, i, &g);
        }
        fclose(f);
    }
}
