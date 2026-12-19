/* Xibalba - texts drawn inside the game image, in the player's language (lang.c: xb_lang()).
 *
 * The original game draws only English in its image, with three drawers:
 *  - shell font sub_442960(x, y, text): 8x8 frames, upper case (title, demo, intro/ending scripts, credits names);
 *  - letter font sub_434a44 (text in [0x4601a0]): one sprite object per letter, small capitals ('ltr_sm') for lower
 *    case, stone tiles ('ltr_lg') for upper case (death messages, Simon room, dialogue, "continues N");
 *  - big bracket font sub_431bfb(y, text) / sub_431ad5 (text in ESI): stone tiles (level cards, [GAME OVER],
 *    credits headings).
 * Translations come from lang/<code>.txt through tools/make_lang.py (lang_strings.c), keyed by the address of the
 * English string. At each drawer's entry the string pointer is swapped for a guest-memory copy of the translation,
 * encoded for that drawer (case rules, private byte codes for the glyphs derived in text_glyphs.c); the pointer the
 * game advances is put back at the end, as if the English string had been drawn. The shell drawer is small enough to
 * be reimplemented here (still through the game's blitter sub_4387c0). English (LANG_EN) never takes these paths.
 */
#include "text_internal.h"
#include "../compat/common.h"
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>


/* ---------------- translation tables ---------------- */
static const char *lookup(int lang, uint32_t addr) {
    int lo = 0, hi = LANG_STRINGS_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2; const LangString *e = &LANG_STRINGS[mid];
        if (e->lang == lang && e->addr == addr) return e->text;
        if (e->lang < lang || (e->lang == lang && e->addr < addr)) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* Windows-side texts (keys other than g.<addr>), for game_menu.c / user32.c: UTF-8 with escapes decoded, or NULL */
const char *lang_text(int lang, const char *key) {
    if (!key) return NULL;
    int lo = 0, hi = LANG_TEXTS_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2; const LangText *e = &LANG_TEXTS[mid];
        int c = e->lang != lang ? (e->lang < lang ? -1 : 1) : strcmp(e->key, key);
        if (!c) return e->text;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* ---------------- text -> code points, case rules ---------------- */
#define MAXCP 160
static int utf8_decode(const char *s, uint32_t *out, int max) {
    const unsigned char *p = (const unsigned char *)s; int n = 0;
    while (*p && n < max) {
        uint32_t c = *p++;
        if (c >= 0xC0 && c < 0xE0 && (p[0] & 0xC0) == 0x80) { c = (c & 0x1F) << 6 | (p[0] & 0x3F); p += 1; }
        else if (c >= 0xE0 && c < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) { c = (c & 0x0F) << 12 | (uint32_t)(p[0] & 0x3F) << 6 | (p[1] & 0x3F); p += 2; }
        else if (c >= 0x80) c = '?';
        /* typographic forms the fonts cannot have */
        const char *rep = NULL;
        switch (c) {
        case 0x2018: case 0x2019: case 0x00B4: case 0x0060: c = '\''; break;
        case 0x201C: case 0x201D: case 0x00AB: case 0x00BB: c = '"'; break;
        case 0x2013: case 0x2014: c = '-'; break;
        case 0x00A0: c = ' '; break;
        case 0x2026: rep = "..."; break;
        case 0x0152: rep = "OE"; break;
        case 0x0153: rep = "oe"; break;
        case 0x00C6: rep = "AE"; break;
        case 0x00E6: rep = "ae"; break;
        }
        if (rep) { while (*rep && n < max) out[n++] = (uint32_t)*rep++; }
        else out[n++] = c;
    }
    return n;
}
static uint32_t to_upper(uint32_t c, bool tr) {
    if (c == 'i') return tr ? 0x130 : 'I';
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c == 0x131) return 'I';
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c == 0x11F || c == 0x15F) return c - 1;
    return c;
}
static uint32_t to_lower(uint32_t c, bool tr) {
    if (c == 'I') return tr ? 0x131 : 'i';
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c == 0x130) return 'i';
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if (c == 0x11E || c == 0x15E) return c + 1;
    return c;
}
static bool is_lower(uint32_t c) { return to_upper(c, false) != c || c == 0x131; }

/* ---------------- per-drawer encodings, cached in guest memory ---------------- */
enum { KIND_SHELL, KIND_LETTER, KIND_BIG };
typedef struct {
    int lang, kind; uint32_t key; const char *text;   /* text: the table entry it was made from */
    uint32_t guest;                                   /* encoded bytes + 0 (letter, big) */
    int n; uint32_t cp[MAXCP];                        /* shell: upper-case code points */
} Encoded;
#define CACHE 512
static Encoded cache[CACHE];

static bool lg_native(uint32_t c) {               /* characters sub_431b73 maps itself */
    return (c >= 'A' && c <= 'Z') || c == ' ' || (c && strchr("23569\\.,:?!-[]", (int)c));
}
static bool sm_native(uint32_t c) {               /* characters sub_434d2d maps to real glyphs */
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr(" .,@!'", (int)c));
}

static uint32_t guest_string(const uint8_t *b, int n) {
    uint32_t g = g_alloc((uint32_t)n + 1u);
    if (!g) return 0;
    for (int i = 0; i < n; i++) W8(g + (uint32_t)i, b[i]);
    W8(g + (uint32_t)n, 0);
    return g;
}

/* English string at addr has no upper-case letter -> the translation goes to lower case (small capitals) */
static bool english_lower(uint32_t addr) {
    for (uint32_t a = addr; R8(a); a++) if (R8(a) >= 'A' && R8(a) <= 'Z') return false;
    return true;
}

static void encode_into(Encoded *e, uint32_t english, const char *text, const char *suffix) {
    bool tr = e->lang == LANG_TR;
    static uint32_t cp[MAXCP + 8];
    static uint8_t b[MAXCP + 8];
    int n = utf8_decode(text, cp, MAXCP), m = 0;
    if (suffix) n += utf8_decode(suffix, cp + n, MAXCP - n);
    if (e->kind == KIND_SHELL) {
        for (int i = 0; i < n; i++) e->cp[i] = to_upper(cp[i], tr);
        e->n = n; e->guest = 0;
        return;
    }
    if (e->kind == KIND_BIG) {
        for (int i = 0; i < n; i++) {
            uint32_t c = to_upper(cp[i], tr); int gi;
            if (lg_native(c) || (c >= '0' && c <= '9')) b[m++] = (uint8_t)c;
            else if ((gi = glyph_index(c)) >= 0 && ext_has_glyph(SET_LG, gi)) b[m++] = (uint8_t)(PRIV_SMALL + (uint32_t)gi);
            else b[m++] = ' ';
        }
    } else {
        bool lower = english_lower(english);
        for (int i = 0; i < n; i++) {
            uint32_t c = lower ? to_lower(cp[i], tr) : cp[i]; int gi;
            if (c == '|') { b[m++] = 0xf0; continue; }
            if (c == 0x131) c = 'i';                                /* dotless i = the small capital I */
            else if (c == 'i' && tr) c = 0x130 | 0x80000000u;       /* Turkish i = small capital with a dot */
            if (c < 0x80 && sm_native(c)) { b[m++] = (uint8_t)c; continue; }
            bool small = (c & 0x80000000u) || is_lower(c) || c < 0x80;  /* ASCII punctuation: small-capital style */
            uint32_t shape = (c & 0x80000000u) ? (c & 0xffffu) : to_upper(c, false);
            if ((gi = glyph_index(shape)) >= 0 && ext_has_glyph(small ? SET_SM : SET_LG, gi))
                b[m++] = (uint8_t)((small ? PRIV_SMALL : PRIV_LARGE) + (uint32_t)gi);
            else b[m++] = ' ';
        }
    }
    e->guest = guest_string(b, m);
}

static Encoded *encoded(int lang, int kind, uint32_t key, uint32_t english, const char *text, const char *suffix) {
    if (!text_sets_ready()) return NULL;
    unsigned h = (key * 2654435761u ^ (unsigned)(lang * 7 + kind)) % CACHE;
    for (int probe = 0; probe < CACHE; probe++) {
        Encoded *e = &cache[(h + (unsigned)probe) % CACHE];
        if (e->text && e->lang == lang && e->kind == kind && e->key == key && !suffix) return e;
        if (!e->text || suffix) {
            if (suffix) { static Encoded tmp; e = &tmp; if (e->guest) g_free(e->guest); memset(e, 0, sizeof *e); }
            e->lang = lang; e->kind = kind; e->key = key; e->text = text;
            encode_into(e, english, text, suffix);
            if (kind != KIND_SHELL && !e->guest) { e->text = NULL; return NULL; }
            return e;
        }
    }
    return NULL;
}

static uint32_t guest_strlen(uint32_t a) { uint32_t n = 0; while (R8(a + n)) n++; return n; }

/* ---------------- credits stream: Xibalba's lines, and the copy's strings mapped back to the original ---------------- */
/* Stream (sub_4014e5): string, 0, delay byte, string, 0, delay ... delay 0xff ends it. Headings start with '[' (big
 * font), other lines are names (shell font). The title starts at 0x4699b2 ([PITFALL]) and writes 0xff at 0x46a844
 * (stop before [TO BE CONTINUED]); the ending starts at 0x4699a4 ([THE END]) and writes 0 there. We start a copy with
 * our lines inserted before the last " " line (delay 0xfa at 0x46a841), in every language. */
#define CREDITS_END_START   0x4699a4u
#define CREDITS_TITLE_START 0x4699b2u
#define CREDITS_INSERT      0x46a841u
#define CREDITS_DELAY_GROUP 0x64u      /* the game's delay before a new heading */
#define CREDITS_DELAY_NAME  0x23u      /* ... between a heading and its first name */
static struct { uint32_t copy, cap, total, ins_at, ins_len; int lang; } cred;
static struct { uint32_t addr; char text[96]; } cred_extra[4];
static int cred_nextra;

static const char *resolve(int lang, uint32_t addr) {
    if (cred.copy && addr >= cred.copy && addr < cred.copy + cred.total) {
        uint32_t off = addr - cred.copy;
        if (off < cred.ins_at) return lookup(lang, CREDITS_END_START + off);
        if (off >= cred.ins_at + cred.ins_len) return lookup(lang, CREDITS_END_START + off - cred.ins_len);
        for (int i = 0; i < cred_nextra; i++) if (cred_extra[i].addr == addr) return cred_extra[i].text;
        return NULL;
    }
    return lookup(lang, addr);
}

static uint32_t credits_copy(uint32_t start) {
    int lang = xb_lang();
    if (R8(CREDITS_INSERT) != 0xfau || R8(CREDITS_INSERT + 1) != ' ') return 0;
    uint32_t end = CREDITS_END_START;                        /* past the 0xff delay */
    for (int guard = 0; guard < 2000; guard++) { while (R8(end)) end++; end++; if (R8(end++) == 0xffu) break; }
    const char *keys[4] = { "x.credits.recomp", "x.credits.name", "x.credits.translation", "x.credits.name" };
    static uint8_t ins[512];
    uint32_t n = 0;
    cred_nextra = 0;
    for (int k = 0; k < 4; k++) {
        const char *t = lang_text(lang, keys[k]);
        if (!t) t = lang_text(LANG_EN, keys[k]);
        if (!t || !*t) continue;
        ins[n++] = (uint8_t)((k & 1) ? CREDITS_DELAY_NAME : CREDITS_DELAY_GROUP);
        uint32_t at = n;
        bool ascii = true;
        static uint32_t cp[MAXCP];
        int m = utf8_decode(t, cp, 80);
        for (int i = 0; i < m && n < sizeof ins - 2; i++) { ins[n++] = cp[i] < 0x80 ? (uint8_t)cp[i] : ' '; if (cp[i] >= 0x80) ascii = false; }
        ins[n++] = 0;
        /* translated headings go through the drawers' lookup; plain ASCII names are drawn as they are */
        if (lang != LANG_EN && (!(k & 1) || !ascii) && cred_nextra < 4) {
            cred_extra[cred_nextra].addr = at;                   /* offset for now, address below */
            SDL_strlcpy(cred_extra[cred_nextra].text, t, sizeof cred_extra[0].text);
            cred_nextra++;
        }
    }
    uint32_t ins_at = CREDITS_INSERT - CREDITS_END_START, total = end - CREDITS_END_START + n;
    if (!cred.copy || cred.cap < total) { cred.cap = total + 256u; cred.copy = g_alloc(cred.cap); }
    if (!cred.copy) return 0;
    for (uint32_t i = 0; i < ins_at; i++) W8(cred.copy + i, R8(CREDITS_END_START + i));
    for (uint32_t i = 0; i < n; i++) W8(cred.copy + ins_at + i, ins[i]);
    for (uint32_t i = ins_at; i < end - CREDITS_END_START; i++) W8(cred.copy + n + i, R8(CREDITS_END_START + i));
    for (int i = 0; i < cred_nextra; i++) cred_extra[i].addr += cred.copy + ins_at;
    cred.total = total; cred.ins_at = ins_at; cred.ins_len = n; cred.lang = lang;
    const char *tail = getenv("PIT_CREDITS_TAIL");        /* developer: start N lines before our lines */
    if (tail && atoi(tail) > 0) {
        uint32_t recs[2000]; int nr = 0;
        for (uint32_t a = cred.copy; a < cred.copy + ins_at && nr < 2000; ) { recs[nr++] = a; while (R8(a)) a++; a += 2; }
        int back = atoi(tail);
        if (nr > back) return recs[nr - back];
    }
    return cred.copy + (start - CREDITS_END_START);
}
/* 0x40109c (title) / 0x401240 (ending): `mov [0x45604a], stream` -> our copy */
uint32_t text_credits_start(uint32_t eip) {
    uint32_t start = eip == 0x40109cu ? CREDITS_TITLE_START : CREDITS_END_START;
    uint32_t c = credits_copy(start);
    if (!c) return HOOK_CONTINUE;
    W32(0x45604au, c);
    return HOOK_SKIP;
}

/* ---------------- letter font: sub_434a44 ---------------- */
#define CONTINUES_BUF 0x4661b8u      /* sub_41e250 copies "continues " (0x45bfd2) here and appends the digit */
#define CONTINUES_EN  0x45bfd2u
static struct { bool on; uint32_t end; int pending; } letter;

uint32_t text_letter_begin(uint32_t eip) {
    (void)eip;
    static int dumped;
    if (!dumped && text_sets_ready()) { dumped = 1; const char *d = getenv("PIT_TEXT_DUMP"); if (d && *d) text_dump_fonts(d); }
    letter.on = false; letter.pending = 0;
    int lang = xb_lang();
    if (lang == LANG_EN) return HOOK_CONTINUE;
    uint32_t src = R32(0x4601a0u);
    const char *t = lookup(lang, src);
    Encoded *e = NULL;
    if (t) e = encoded(lang, KIND_LETTER, src, src, t, NULL);
    else if (src == CONTINUES_BUF && (t = lookup(lang, CONTINUES_EN)) != NULL) {
        uint32_t n = (uint32_t)strlen("continues ");
        bool same = true;
        for (uint32_t i = 0; i < n; i++) if (R8(src + i) != (uint8_t)"continues "[i]) same = false;
        if (same) {
            char digits[16]; int k = 0;
            for (uint32_t a = src + n; R8(a) && k < 15; a++) digits[k++] = (char)R8(a);
            digits[k] = 0;
            e = encoded(lang, KIND_LETTER, src, CONTINUES_EN, t, digits);
        }
    }
    if (!e || !e->guest || !ext_width_table()) return HOOK_CONTINUE;
    letter.on = true; letter.end = src + guest_strlen(src) + 1u;
    W32(0x4601a0u, e->guest);
    return HOOK_CONTINUE;
}
/* 0x434a55, right after `mov [0x4601a4], 0x46b0d8`: the width table with our frames */
uint32_t text_letter_widths(uint32_t eip) {
    (void)eip;
    if (letter.on) W32(0x4601a4u, ext_width_table());
    return HOOK_CONTINUE;
}
/* sub_434d2d (char [0x460180] -> frame, set [0x46018c], case flag [0x466787]): our private codes */
uint32_t text_letter_map(uint32_t eip) {
    (void)eip;
    uint32_t c = R8(0x460180u);
    letter.pending = 0;
    if (!letter.on || c < PRIV_SMALL || c >= PRIV_END) return HOOK_CONTINUE;
    bool small = c < PRIV_LARGE;
    uint32_t i = c - (small ? PRIV_SMALL : PRIV_LARGE);
    W32(0x460180u, EXT_FRAME + i);
    W32(0x46018cu, R32(small ? FONT_SM : FONT_LG));    /* the original set: the drawer compares against it */
    W8(0x466787u, small ? 0xffu : 0u);
    letter.pending = small ? SET_SM : SET_LG;
    return POP();
}
/* 0x434cfd: the letter's sprite object [0x4601b4] is set up; it must draw from our extended set */
uint32_t text_letter_object(uint32_t eip) {
    (void)eip;
    if (letter.pending) { W32(R32(0x4601b4u) + 0xeu, ext_set(letter.pending)); letter.pending = 0; }
    return HOOK_CONTINUE;
}
/* 0x434d2c (ret): [0x4601a0] ends past the English string, as the game expects */
uint32_t text_letter_end(uint32_t eip) {
    (void)eip;
    if (letter.on) { W32(0x4601a0u, letter.end); letter.on = false; }
    return HOOK_CONTINUE;
}

/* ---------------- big bracket font: sub_431bfb(y, text), sub_431ad5 (ESI) ---------------- */
static struct { bool on; uint32_t esi_end; } big;
static uint32_t big_swap(uint32_t src) {
    int lang = xb_lang();
    if (lang == LANG_EN) return 0;
    const char *t = resolve(lang, src);
    Encoded *e = t ? encoded(lang, KIND_BIG, src, src, t, NULL) : NULL;
    return e && ext_set(SET_LG) ? e->guest : 0;
}
uint32_t text_big_draw(uint32_t eip) {
    (void)eip;
    uint32_t g = big_swap(R32(R.esp + 8));
    if (g) W32(R.esp + 8, g);
    return HOOK_CONTINUE;
}
uint32_t text_big_card(uint32_t eip) {
    (void)eip;
    big.on = false;
    uint32_t g = big_swap(R.esi);
    if (g) { big.on = true; big.esi_end = R.esi + guest_strlen(R.esi); R.esi = g; }
    return HOOK_CONTINUE;
}
uint32_t text_big_card_end(uint32_t eip) {      /* 0x431b21 (ret): ESI ends on the English string's 0 */
    (void)eip;
    if (big.on) { R.esi = big.esi_end; big.on = false; }
    return HOOK_CONTINUE;
}
/* sub_431b73 (AL = char -> EAX = frame, EBX = width): our private codes */
uint32_t text_big_map(uint32_t eip) {
    (void)eip;
    uint32_t c = R.eax & 0xffu;
    if (c < PRIV_SMALL || c >= PRIV_LARGE || !ext_set(SET_LG)) return HOOK_CONTINUE;
    int i = (int)(c - PRIV_SMALL);
    R.eax = EXT_FRAME + (uint32_t)i;
    R.ebx = (uint32_t)ext_glyph_width(SET_LG, i);
    return POP();
}
/* sub_431c5d, 0x431c8b: the blit descriptor 0x46aa71 {x, y, set, frame} is filled */
uint32_t text_big_blit(uint32_t eip) {
    (void)eip;
    if (R32(0x46aa7du) >= EXT_FRAME && R32(0x46aa7du) < EXT_FRAME + 64u) W32(0x46aa79u, ext_set(SET_LG));
    return HOOK_CONTINUE;
}
/* sub_431b22, 0x431b46: a level card letter object got the set; [esp] = its frame */
uint32_t text_big_object(uint32_t eip) {
    (void)eip;
    uint32_t f = R32(R.esp);
    if (f >= EXT_FRAME && f < EXT_FRAME + 64u) W32(R32(0x4601b4u) + 0xeu, ext_set(SET_LG));
    return HOOK_CONTINUE;
}

/* ---------------- shell font: sub_442960(x, y, text), reimplemented for translations ---------------- */
static int shell_frame(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= '0' && c <= '9') return (int)(c - '0') + 26;
    return c == ',' ? 36 : c == '!' ? 37 : c == '.' ? 38 : -1;
}
/* called by title_no_text (title.c) after ws_hud_text: returns 0 to let the original draw, else the return address */
uint32_t text_shell_draw(uint32_t eip) {
    (void)eip;
    int lang = xb_lang();
    if (lang == LANG_EN) return HOOK_CONTINUE;
    uint32_t x = R32(R.esp + 4), y = R32(R.esp + 8), s = R32(R.esp + 12);
    const char *t = resolve(lang, s);
    Encoded *e = t ? encoded(lang, KIND_SHELL, s, s, t, NULL) : NULL;
    if (!e) return HOOK_CONTINUE;
    /* the callers centre the English text (8 px a character): keep the translation centred */
    x += (uint32_t)(4 * ((int)guest_strlen(s) - e->n));
    uint32_t set = R32(FONT_SHELL), tall = ext_shell_tall();
    for (int i = 0; i < e->n; i++, x += 8) {
        uint32_t c = e->cp[i]; int f;
        if ((f = shell_frame(c)) >= 0) { uint32_t a[4] = { x, y, set, (uint32_t)f }; guest_call(0x4387c0u, 4, a); }
        else if (tall && (f = ext_shell_frame(c)) >= 0) {
            uint32_t a[4] = { x, y - EXT_SHELL_PAD, tall, (uint32_t)f }; guest_call(0x4387c0u, 4, a);
        }
    }
    return POP();
}
