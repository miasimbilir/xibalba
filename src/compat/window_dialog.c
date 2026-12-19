/* Pitfall recomp - dialog box engine, property sheet (PropertySheetA) and menu bar.
 *
 * Dialogs are built from the DLGTEMPLATE resources in PITFALL.EXE; controls are real window objects
 * (GetDlgItem, SendDlgItemMessageA and subclassing with SetWindowLongA all work). The DialogProc is driven through guest_call.
 * Drawing: an ARGB layer in the 640x480 "screen" space (Windows 95 classic look), overlaid on the game frame.
 * Text: embedded bitmap fonts (window_font*.c).
 */
#include "window.h"
#include "game_menu.h"
#include <stdlib.h>

/* ---------- Windows constants ---------- */
#define WS_CHILD_     0x40000000u
#define WS_VISIBLE_   0x10000000u
#define WS_DISABLED_  0x08000000u
#define WS_CAPTION_   0x00C00000u
#define WS_BORDER_    0x00800000u
#define WS_DLGFRAME_  0x00400000u
#define WS_GROUP_     0x00020000u
#define WS_TABSTOP_   0x00010000u
#define DS_SETFONT_   0x40u
#define DS_MODALFRAME_ 0x80u
enum { WM_PAINT_ = 0xf, WM_CLOSE_ = 0x10, WM_SETTEXT_ = 0xc, WM_GETTEXT_ = 0xd, WM_GETTEXTLENGTH_ = 0xe, WM_ERASEBKGND_ = 0x14,
       WM_NOTIFY_ = 0x4e, WM_KEYDOWN_ = 0x100, WM_KEYUP_ = 0x101, WM_CHAR_ = 0x102, WM_SYSKEYDOWN_ = 0x104, WM_SYSKEYUP_ = 0x105,
       WM_INITDIALOG_ = 0x110, WM_COMMAND_ = 0x111, WM_VSCROLL_ = 0x115, WM_HSCROLL_ = 0x114,
       BM_GETCHECK_ = 0xf0, BM_SETCHECK_ = 0xf1, BM_GETSTATE_ = 0xf2, BM_SETSTATE_ = 0xf3, BM_SETSTYLE_ = 0xf4, BM_CLICK_ = 0xf5,
       CB_ADDSTRING_ = 0x143, CB_DELETESTRING_ = 0x144, CB_GETCOUNT_ = 0x146, CB_GETCURSEL_ = 0x147, CB_GETLBTEXT_ = 0x148,
       CB_GETLBTEXTLEN_ = 0x149, CB_INSERTSTRING_ = 0x14a, CB_RESETCONTENT_ = 0x14b, CB_FINDSTRING_ = 0x14c, CB_SELECTSTRING_ = 0x14d,
       CB_SETCURSEL_ = 0x14e, CB_GETITEMDATA_ = 0x150, CB_SETITEMDATA_ = 0x151, CB_FINDSTRINGEXACT_ = 0x158,
       TBM_GETPOS_ = 0x400, TBM_GETRANGEMIN_ = 0x401, TBM_GETRANGEMAX_ = 0x402, TBM_SETPOS_ = 0x405, TBM_SETRANGE_ = 0x406,
       TBM_SETRANGEMIN_ = 0x407, TBM_SETRANGEMAX_ = 0x408 };
#define PSN_SETACTIVE_  (uint32_t)-200
#define PSN_KILLACTIVE_ (uint32_t)-201
#define PSN_APPLY_      (uint32_t)-202
#define PSN_RESET_      (uint32_t)-203

/* ---------- colors (Windows 95) ---------- */
#define C_FACE    0xFFC0C0C0u
#define C_LIGHT   0xFFDFDFDFu
#define C_WHITE  0xFFFFFFFFu
#define C_SHADOW  0xFF808080u
#define C_BLACK  0xFF000000u
#define C_TITLE 0xFF000080u
#define C_SELECT  0xFF000080u

/* ---------- layer and drawing helpers ---------- */
static uint32_t layer[SCREEN_W * SCREEN_H];
static bool dirty = true;
static int clip_x0, clip_y0, clip_x1, clip_y1;          /* clipping */
void dlg_changed(void) { dirty = true; }
static void clip_set(int x, int y, int w, int h) { clip_x0 = SDL_max(x, 0); clip_y0 = SDL_max(y, 0); clip_x1 = SDL_min(x + w, SCREEN_W); clip_y1 = SDL_min(y + h, SCREEN_H); }
static void clip_none(void) { clip_set(0, 0, SCREEN_W, SCREEN_H); }
static inline void put_px(int x, int y, uint32_t c) { if (x >= clip_x0 && y >= clip_y0 && x < clip_x1 && y < clip_y1) layer[y * SCREEN_W + x] = c; }
static void fill_rect(int x, int y, int w, int h, uint32_t c) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) put_px(i, j, c); }
static void hline(int x, int y, int w, uint32_t c) { for (int i = 0; i < w; i++) put_px(x + i, y, c); }
static void vline(int x, int y, int h, uint32_t c) { for (int i = 0; i < h; i++) put_px(x, y + i, c); }
/* two-tone edge: left/top a, right/bottom b */
static void edge(int x, int y, int w, int h, uint32_t a, uint32_t b) {
    hline(x, y, w - 1, a); vline(x, y, h - 1, a); hline(x, y + h - 1, w, b); vline(x + w - 1, y, h, b);
}
static void raised(int x, int y, int w, int h) { edge(x, y, w, h, C_WHITE, C_BLACK); edge(x + 1, y + 1, w - 2, h - 2, C_LIGHT, C_SHADOW); }
static void sunken(int x, int y, int w, int h) { edge(x, y, w, h, C_SHADOW, C_WHITE); edge(x + 1, y + 1, w - 2, h - 2, C_BLACK, C_LIGHT); }
static void etched(int x, int y, int w, int h) {   /* grouping frame (etched) */
    edge(x, y, w - 1, h - 1, C_SHADOW, C_SHADOW); edge(x + 1, y + 1, w - 1, h - 1, C_WHITE, C_WHITE);
    hline(x + 1, y + 1, w - 3, C_WHITE); vline(x + 1, y + 1, h - 3, C_WHITE);
    hline(x, y, w - 1, C_SHADOW); vline(x, y, h - 1, C_SHADOW);
}
static void focus_rect(int x, int y, int w, int h) {
    for (int i = 0; i < w; i += 2) { put_px(x + i, y, C_BLACK); put_px(x + i, y + h - 1, C_BLACK); }
    for (int i = 0; i < h; i += 2) { put_px(x, y + i, C_BLACK); put_px(x + w - 1, y + i, C_BLACK); }
}
typedef struct { uint32_t color; } TextCtx;
static void text_px(void *c, int x, int y) { put_px(x, y, ((TextCtx *)c)->color); }
static void draw_text(const BitmapFont *f, const char *s, int x, int y, int w, int h, int flags, uint32_t color) {
    TextCtx c = { color };
    text_box(f, s, x, y, w, h, flags, text_px, &c);
}
static void draw_text_disabled(const BitmapFont *f, const char *s, int x, int y, int w, int h, int flags) {
    draw_text(f, s, x + 1, y + 1, w, h, flags, C_WHITE); draw_text(f, s, x, y, w, h, flags, C_SHADOW);
}

/* ---------- string conversions ---------- */
static void utf16_to_cp(uint32_t a, char *o, int n, uint32_t *end_pos) {
    int k = 0;
    for (;; a += 2) {
        uint16_t c = R16(a);
        if (!c) { a += 2; break; }
        if (k < n - 1) o[k++] = (char)(c < 256 ? c : c == 0x11E ? 0xD0 : c == 0x11F ? 0xF0 : c == 0x130 ? 0xDD : c == 0x131 ? 0xFD : c == 0x15E ? 0xDE : c == 0x15F ? 0xFE : '?');
    }
    o[k] = 0; if (end_pos) *end_pos = a;
}
static uint32_t sz_or_ord(uint32_t a, uint32_t *ord, char *name, int n) {   /* DLGTEMPLATE "sz_Or_Ord" */
    uint16_t c = R16(a);
    *ord = 0; if (name) name[0] = 0;
    if (c == 0) return a + 2;
    if (c == 0xffff) { *ord = R16(a + 2); return a + 4; }
    uint32_t end_pos; char b[256]; utf16_to_cp(a, b, sizeof b, &end_pos);
    if (name) snprintf(name, (size_t)n, "%s", b);
    return end_pos;
}

/* ---------- icons (RT_GROUP_ICON -> RT_ICON, 32x32) ---------- */
static uint32_t *icon_load(uint32_t res_id, int *w, int *h) {
    uint32_t size, g = resource_find(RT_GROUP_ICON_, res_id, &size);
    if (!g) return NULL;
    int n = R16(g + 4), sel = 0;
    for (int i = 0; i < n; i++) if (R8(g + 6 + 14 * i) == 32) { sel = i; break; }
    uint32_t id = R16(g + 6 + 14 * sel + 12);
    uint32_t a = resource_find(RT_ICON_, id, &size);
    if (!a) return NULL;
    int bw = (int)R32(a + 4), bh = (int)R32(a + 8) / 2, bpp = R16(a + 14);
    uint32_t ncolors = R32(a + 32); if (!ncolors && bpp <= 8) ncolors = 1u << bpp;
    uint32_t pal = a + R32(a), xor_ = pal + ncolors * 4;
    int xor_stride = ((bw * bpp + 31) / 32) * 4, and_stride = ((bw + 31) / 32) * 4;
    uint32_t and_ = xor_ + (uint32_t)(xor_stride * bh);
    uint32_t *px = calloc((size_t)bw * bh, 4);
    for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
        uint32_t row = xor_ + (uint32_t)((bh - 1 - y) * xor_stride), v;
        if (bpp == 4) v = (R8(row + x / 2) >> (x & 1 ? 0 : 4)) & 15;
        else if (bpp == 8) v = R8(row + x);
        else if (bpp == 1) v = (R8(row + x / 8) >> (7 - (x & 7))) & 1;
        else v = 0;
        bool transparent = (R8(and_ + (uint32_t)((bh - 1 - y) * and_stride) + x / 8) >> (7 - (x & 7))) & 1;
        uint32_t q = pal + v * 4;
        px[y * bw + x] = transparent ? 0 : 0xFF000000u | (uint32_t)R8(q + 2) << 16 | (uint32_t)R8(q + 1) << 8 | R8(q);
    }
    *w = bw; *h = bh;
    return px;
}

/* ---------- top-level dialogs (z-order) ---------- */
#define TOP_MAX 32
static uint32_t tops[TOP_MAX]; static int top_n;
static void top_add(uint32_t h) { if (top_n < TOP_MAX) tops[top_n++] = h; }
static void top_prune(void) {
    int k = 0;
    for (int i = 0; i < top_n; i++) if (win_get(tops[i])) tops[k++] = tops[i];
    top_n = k;
}
static bool effectively_visible(Window *p) {
    for (int d = 0; p && d < 8; d++) {
        if (!p->visible) return false;
        if (!(p->style & WS_CHILD_)) return true;
        p = win_get(p->parent);
    }
    return p != NULL;
}
static Window *active_dialog(void) {            /* topmost visible dialog */
    top_prune();
    for (int i = top_n - 1; i >= 0; i--) { Window *p = win_get(tops[i]); if (p && p->visible) return p; }
    return NULL;
}

/* ---------- building dialogs ---------- */
static Window *add_child(Window *parent, int kind, uint32_t stil, uint32_t id, int x, int y, int w, int h, const char *label) {
    uint32_t hc; Window *c = win_new(&hc);
    c->is_dialog = true; c->parent = parent->h; c->style = stil | WS_CHILD_; c->id = id; c->kind = kind;
    c->x = x; c->y = y; c->w = w; c->h_ = h; c->visible = (stil & WS_VISIBLE_) != 0; c->disabled = (stil & WS_DISABLED_) != 0;
    c->proc = BUILTIN_PROC + (uint32_t)kind; c->font = parent->font;
    snprintf(c->text, sizeof c->text, "%s", label ? label : "");
    if (kind == CTL_TRACKBAR) { c->tb_min = 0; c->tb_max = 100; }
    if (kind == CTL_COMBO) c->state = 0xffffffffu;
    if (parent->child_n < 96) parent->children[parent->child_n++] = hc;
    return c;
}
static int button_type(Window *c) { return (int)(c->style & 0xf); }

/* Dialog from a DLGTEMPLATE (built hidden, WM_INITDIALOG is sent) */
uint32_t dlg_from_template(uint32_t res_id, uint32_t parent, uint32_t proc, uint32_t param, bool is_child) {
    uint32_t size, a = resource_find(RT_DIALOG_, res_id, &size);
    if (!a) { log_msg("dialog: template %x not found", res_id); return 0; }
    if (R16(a) == 1 && R16(a + 2) == 0xffff) { log_msg("dialog: DLGTEMPLATEEX is not supported (%x)", res_id); return 0; }
    uint32_t stil = R32(a), ncontrols = R16(a + 8);
    int dx = (int16_t)R16(a + 10), dy = (int16_t)R16(a + 12), dw = (int16_t)R16(a + 14), dh = (int16_t)R16(a + 16);
    uint32_t o, ord; char title[128], font_name[64] = "";
    a = sz_or_ord(a + 18, &ord, NULL, 0);          /* menu */
    a = sz_or_ord(a, &ord, NULL, 0);               /* class */
    utf16_to_cp(a, title, sizeof title, &a);              /* title */
    if (stil & DS_SETFONT_) { a = sz_or_ord(a + 2, &ord, font_name, sizeof font_name); }
    bool is_system = !SDL_strcasecmp(font_name, "System");
    int bx = is_system ? 8 : 6, by = is_system ? 16 : 13;
#define DLU_X(v) ((v) * bx / 4)
#define DLU_Y(v) ((v) * by / 8)
    uint32_t h; Window *p = win_new(&h);
    p->is_dialog = true; p->kind = CTL_DIALOG; p->dlgproc = proc; p->proc = BUILTIN_PROC + CTL_DIALOG;
    p->font = is_system ? &FONT_DIALOG13_BOLD : &FONT_DIALOG11;
    snprintf(p->text, sizeof p->text, "%s", title); snprintf(p->wclass, sizeof p->wclass, "#32770");
    p->parent = parent;
    int cw = DLU_X(dw), ch = DLU_Y(dh);
    if (is_child) {
        p->style = (stil & ~(WS_CAPTION_ | 0x80000000u | WS_VISIBLE_ | DS_MODALFRAME_)) | WS_CHILD_;
        p->ix = p->iy = 0; p->w = cw; p->h_ = ch; p->x = p->y = 0; p->page_box = true;
    } else {
        p->style = stil & ~WS_VISIBLE_;
        int border = ((stil & WS_CAPTION_) || (stil & DS_MODALFRAME_) || (stil & WS_DLGFRAME_)) ? 3 : (stil & WS_BORDER_) ? 1 : 0;
        int caption_h = (stil & WS_CAPTION_) == WS_CAPTION_ ? 18 : 0;
        p->ix = border; p->iy = border + caption_h; p->w = cw + 2 * border; p->h_ = ch + 2 * border + caption_h;
        p->x = (SCREEN_W - p->w) / 2 + 0 * dx; p->y = (SCREEN_H - p->h_) / 2 + 0 * dy;
        top_add(h);
    }
    p->paint = calloc((size_t)cw * ch, 4);
    log_msg("dialog %x: template %x \"%s\" %dx%d DLU (%dx%d px) %u controls, proc %08x", h, res_id, title, dw, dh, cw, ch, ncontrols, proc);
    for (uint32_t i = 0; i < ncontrols; i++) {
        a = (a + 3) & ~3u;
        uint32_t cs = R32(a); int x = (int16_t)R16(a + 8), y = (int16_t)R16(a + 10), w = (int16_t)R16(a + 12), hh = (int16_t)R16(a + 14);
        uint32_t id = R16(a + 16), class_ord; char class_name[64], label[512];
        a = sz_or_ord(a + 18, &class_ord, class_name, sizeof class_name);
        uint32_t label_ord; a = sz_or_ord(a, &label_ord, label, sizeof label);
        uint16_t extra_len = R16(a); a += 2 + extra_len;
        int kind = class_ord == 0x80 ? CTL_BUTTON : class_ord == 0x81 ? CTL_EDIT : class_ord == 0x82 ? CTL_STATIC : class_ord == 0x85 ? CTL_COMBO :
                  !SDL_strcasecmp(class_name, "msctls_trackbar32") ? CTL_TRACKBAR : CTL_NONE;
        if (kind == CTL_NONE) log_msg("dialog: unknown control class \"%s\" #%x (id %u)", class_name, class_ord, id);
        Window *c = add_child(p, kind == CTL_NONE ? CTL_STATIC : kind, cs, id, DLU_X(x), DLU_Y(y), DLU_X(w), DLU_Y(hh), label);
        if (kind == CTL_NONE) c->visible = false;
        if (kind == CTL_STATIC && (cs & 0x1f) == 3) {           /* SS_ICON */
            uint32_t n = label_ord ? label_ord : g_strdup(label);
            c->image = icon_load(n, &c->rw, &c->rh);
        }
        if (kind == CTL_COMBO) c->h_ = SDL_min(c->h_, 21), c->tb_max = DLU_Y(hh);   /* tb_max: height of the dropped-down list */
    }
#undef DLU_X
#undef DLU_Y
    /* WM_INITDIALOG: wParam = first tab stop */
    uint32_t first = 0;
    for (int i = 0; i < p->child_n && !first; i++) { Window *c = win_get(p->children[i]); if (c && (c->style & WS_TABSTOP_) && c->visible && !c->disabled) first = c->h; }
    uint32_t r = win_call(h, WM_INITDIALOG_, first, param);
    if (r && first && !win_get(h)->focus) win_get(h)->focus = first;
    p = win_get(h);
    if (p && !p->focus) {   /* focus the default button or the first tab stop */
        for (int i = 0; i < p->child_n; i++) { Window *c = win_get(p->children[i]); if (c && c->kind == CTL_BUTTON && button_type(c) == 1) { p->focus = c->h; break; } }
        if (!p->focus) p->focus = first;
    }
    if (p && !is_child && (stil & WS_VISIBLE_)) p->visible = true;
    p && (p->invalid = true);
    dlg_changed();
    return h;
}

/* ---------- control behavior ---------- */
static Window *parent_of(Window *c) { return win_get(c->parent); }
static void notify(Window *c, uint32_t code) {
    Window *u = parent_of(c); if (!u) return;
    win_call(u->h, WM_COMMAND_, (c->id & 0xffff) | code << 16, c->h);
}
/* radio group: from one WS_GROUP to the next */
static void group_bounds(Window *u, int i, int *lo, int *hi) {
    int b = i; while (b > 0) { Window *c = win_get(u->children[b]); if (c && (c->style & WS_GROUP_)) break; b--; }
    int s = i + 1; while (s < u->child_n) { Window *c = win_get(u->children[s]); if (c && (c->style & WS_GROUP_)) break; s++; }
    *lo = b; *hi = s;
}
static int child_index(Window *u, uint32_t h) { for (int i = 0; i < u->child_n; i++) if (u->children[i] == h) return i; return -1; }
static void click(Window *c) {
    if (!c || c->disabled) return;
    if (c->kind == CTL_BUTTON) {
        int t = button_type(c);
        if (t == 3) c->state ^= 1;
        else if (t == 6) c->state = (c->state + 1) % 3;
        else if (t == 9) {
            Window *u = parent_of(c); int i = u ? child_index(u, c->h) : -1;
            if (i >= 0) { int b, s; group_bounds(u, i, &b, &s); for (int k = b; k < s; k++) { Window *o = win_get(u->children[k]); if (o && o->kind == CTL_BUTTON && (button_type(o) == 9 || button_type(o) == 4)) o->state = 0; } }
            c->state = 1;
        }
        dlg_changed();
        notify(c, 0);   /* BN_CLICKED */
    }
}
static void track_set(Window *c, int pos, int code) {
    if (pos < c->tb_min) pos = c->tb_min;
    if (pos > c->tb_max) pos = c->tb_max;
    c->state = (uint32_t)pos; dlg_changed();
    Window *u = parent_of(c); if (!u) return;
    win_call(u->h, (c->style & 2) ? WM_VSCROLL_ : WM_HSCROLL_, (uint32_t)code | (uint32_t)(pos & 0xffff) << 16, c->h);
    if (code != 8) win_call(u->h, (c->style & 2) ? WM_VSCROLL_ : WM_HSCROLL_, 8, c->h);   /* TB_ENDTRACK */
}
static void list_insert(Window *c, int pos, const char *s, uint32_t data) {
    if (c->list_n % 16 == 0) { c->list = realloc(c->list, (size_t)(c->list_n + 16) * 96); c->list_data = realloc(c->list_data, (size_t)(c->list_n + 16) * 4); }
    if (pos < 0 || pos > c->list_n) pos = c->list_n;
    memmove(c->list[pos + 1], c->list[pos], (size_t)(c->list_n - pos) * 96);
    memmove(&c->list_data[pos + 1], &c->list_data[pos], (size_t)(c->list_n - pos) * 4);
    snprintf(c->list[pos], 96, "%s", s); c->list_data[pos] = data; c->list_n++;
}

/* ---------- property sheet state ---------- */
typedef struct {
    int n, active; uint32_t page_hwnd[16], psp[16], template_id[16], proc[16]; char title[16][64];
    int px, py, pw, ph;              /* page area (page client coordinates) */
    uint32_t tab_hwnd;
} Pages;
static uint32_t send_notify(Window *page, uint32_t sheet, uint32_t code) {
    uint32_t nm = g_alloc(16); W32(nm, sheet); W32(nm + 4, 0); W32(nm + 8, code); W32(nm + 12, 0);
    page->longs[7] = 0;
    uint32_t r = win_call(page->h, WM_NOTIFY_, 0, nm);
    g_free(nm);
    return r;
}
static void page_select(Window *sh, int i);

/* Built-in window procedures (GWL_WNDPROC = BUILTIN_PROC + kind) */
uint32_t dlg_builtin_proc(Window *p, uint32_t msg, uint32_t w, uint32_t l) {
    if (msg == WM_SETTEXT_) { snprintf(p->text, sizeof p->text, "%s", l ? GS(l) : ""); dlg_changed(); return 1; }
    if (msg == WM_GETTEXT_) { if (!w) return 0; snprintf((char *)G(l), w, "%s", p->text); return (uint32_t)SDL_strlen((char *)G(l)); }
    if (msg == WM_GETTEXTLENGTH_) return (uint32_t)SDL_strlen(p->text);
    switch (p->kind) {
    case CTL_DIALOG: {
        if (p->extra && msg == WM_COMMAND_) {          /* property sheet buttons */
            Pages *s = p->extra; uint32_t id = w & 0xffff;
            if (id == 1) {
                Window *g = s->active >= 0 ? win_get(s->page_hwnd[s->active]) : NULL;
                if (g && send_notify(g, p->h, PSN_KILLACTIVE_)) return 0;
                for (int i = 0; i < s->n; i++) { Window *q = win_get(s->page_hwnd[i]); if (q) send_notify(q, p->h, PSN_APPLY_); }
                p->result = 1; p->done = true;
            } else if (id == 2) {
                for (int i = 0; i < s->n; i++) { Window *q = win_get(s->page_hwnd[i]); if (q) send_notify(q, p->h, PSN_RESET_); }
                p->result = 0; p->done = true;
            }
            return 0;
        }
        if (p->extra) return 0;
        uint32_t r = 0;
        if (p->dlgproc) { uint32_t a[4] = { p->h, msg, w, l }; r = guest_call(p->dlgproc, 4, a); }
        if (!win_get(p->h)) return r;
        if (msg == WM_INITDIALOG_ || (msg >= 0x132 && msg <= 0x138)) return r;
        if (r) return (uint32_t)p->longs[7];
        if (msg == WM_CLOSE_) win_call(p->h, WM_COMMAND_, 2, 0);
        if (msg == WM_PAINT_) p->invalid = false;
        if (msg == WM_ERASEBKGND_) return 1;
        return 0;
    }
    case CTL_BUTTON:
        switch (msg) {
        case BM_GETCHECK_: return p->state;
        case BM_SETCHECK_: p->state = w; dlg_changed(); return 0;
        case BM_GETSTATE_: return p->state | (p->pressed ? 4 : 0);
        case BM_SETSTATE_: p->pressed = w != 0; dlg_changed(); return 0;
        case BM_SETSTYLE_: p->style = (p->style & ~0xffffu) | (w & 0xffff); dlg_changed(); return 0;
        case BM_CLICK_: click(p); return 0;
        }
        return 0;
    case CTL_EDIT:
        if (msg == WM_CHAR_ && w >= 32 && w < 256) { size_t n = SDL_strlen(p->text); if (n + 1 < sizeof p->text) { p->text[n] = (char)w; p->text[n + 1] = 0; } dlg_changed(); }
        if (msg == WM_KEYDOWN_ && w == 8) { size_t n = SDL_strlen(p->text); if (n) p->text[n - 1] = 0; dlg_changed(); }
        return 0;
    case CTL_COMBO:
        switch (msg) {
        case CB_ADDSTRING_: list_insert(p, -1, GS(l), 0); dlg_changed(); return (uint32_t)(p->list_n - 1);
        case CB_INSERTSTRING_: list_insert(p, (int)w, GS(l), 0); dlg_changed(); return w;
        case CB_DELETESTRING_: if (w < (uint32_t)p->list_n) { memmove(p->list[w], p->list[w + 1], (size_t)(p->list_n - w - 1) * 96); p->list_n--; } dlg_changed(); return (uint32_t)p->list_n;
        case CB_RESETCONTENT_: p->list_n = 0; p->state = 0xffffffffu; dlg_changed(); return 0;
        case CB_GETCOUNT_: return (uint32_t)p->list_n;
        case CB_GETCURSEL_: return p->state;
        case CB_SETCURSEL_: p->state = w < (uint32_t)p->list_n ? w : 0xffffffffu; dlg_changed(); return p->state;
        case CB_GETLBTEXT_: if (w >= (uint32_t)p->list_n) return 0xffffffffu; strcpy((char *)G(l), p->list[w]); return (uint32_t)SDL_strlen(p->list[w]);
        case CB_GETLBTEXTLEN_: return w < (uint32_t)p->list_n ? (uint32_t)SDL_strlen(p->list[w]) : 0xffffffffu;
        case CB_GETITEMDATA_: return w < (uint32_t)p->list_n ? p->list_data[w] : 0xffffffffu;
        case CB_SETITEMDATA_: if (w < (uint32_t)p->list_n) p->list_data[w] = l; return 0;
        case CB_FINDSTRING_: case CB_FINDSTRINGEXACT_: case CB_SELECTSTRING_:
            for (int i = (int)w + 1; i < p->list_n; i++) if (!SDL_strncasecmp(p->list[i], GS(l), msg == CB_FINDSTRINGEXACT_ ? 96 : SDL_strlen(GS(l)))) { if (msg == CB_SELECTSTRING_) { p->state = (uint32_t)i; dlg_changed(); } return (uint32_t)i; }
            for (int i = 0; i <= (int)w && i < p->list_n && (int)w >= 0; i++) if (!SDL_strncasecmp(p->list[i], GS(l), SDL_strlen(GS(l)))) { if (msg == CB_SELECTSTRING_) { p->state = (uint32_t)i; dlg_changed(); } return (uint32_t)i; }
            return 0xffffffffu;
        }
        return 0;
    case CTL_TRACKBAR:
        switch (msg) {
        case TBM_GETPOS_: return p->state;
        case TBM_GETRANGEMIN_: return (uint32_t)p->tb_min;
        case TBM_GETRANGEMAX_: return (uint32_t)p->tb_max;
        case TBM_SETPOS_: p->state = (uint32_t)SDL_clamp((int)l, p->tb_min, p->tb_max); dlg_changed(); return 0;
        case TBM_SETRANGE_: p->tb_min = (int16_t)(l & 0xffff); p->tb_max = (int16_t)(l >> 16); p->state = (uint32_t)SDL_clamp((int)p->state, p->tb_min, p->tb_max); dlg_changed(); return 0;
        case TBM_SETRANGEMIN_: p->tb_min = (int)l; dlg_changed(); return 0;
        case TBM_SETRANGEMAX_: p->tb_max = (int)l; dlg_changed(); return 0;
        }
        return 0;
    case CTL_TAB: return 0;
    default: return 0;
    }
}

/* ---------- drawing ---------- */
static Window *open_combo; static int open_combo_x, open_combo_y;
static void draw_control(Window *c, int x, int y, bool focused) {
    const BitmapFont *f = c->font ? c->font : &FONT_DIALOG11;
    int w = c->w, h = c->h_;
    switch (c->kind) {
    case CTL_BUTTON: {
        int t = button_type(c);
        if (t == 7) {                                   /* group box */
            int ty = y + f->height / 2;
            etched(x, ty, w, h - (ty - y));
            int tw = text_width(f, c->text, -1, TF_PREFIX);
            if (tw) { fill_rect(x + 7, y, tw + 4, f->height, C_FACE); draw_text(f, c->text, x + 9, y, tw, f->height, TF_PREFIX, c->disabled ? C_SHADOW : C_BLACK); }
            break;
        }
        if (t == 2 || t == 3 || t == 5 || t == 6 || t == 4 || t == 9) {   /* checkbox / radio button */
            bool radio = t == 4 || t == 9;
            int by = y + (h - 13) / 2;
            if (!radio) {
                sunken(x, by, 13, 13); fill_rect(x + 2, by + 2, 9, 9, c->disabled ? C_FACE : C_WHITE);
                if (c->state) {                          /* check mark */
                    uint32_t k = c->state == 2 ? C_SHADOW : C_BLACK;
                    for (int i = 0; i < 7; i++) { int yy = i < 3 ? by + 5 + i : by + 7 + 2 - (i - 2); for (int d = 0; d < 3; d++) put_px(x + 3 + i, yy + d, k); }
                }
            } else {
                static const char *ring[12] = { "    GGGG    ","  GGSSSSWW  "," GSSBBBBLW  "," GSBBBBBBLW ","GSBBBBBBBLW ","GSBBBBBBBLW ",
                                                "GSBBBBBBBLW ","GSBBBBBBBLW "," GSBBBBBBLW "," GLLBBBBLLW ","  WWLLLLWW  ","    WWWW    " };
                for (int j = 0; j < 12; j++) for (int i = 0; i < 12; i++) {
                    char k = ring[j][i]; uint32_t r = k == 'G' ? C_SHADOW : k == 'S' ? C_BLACK : k == 'W' ? C_WHITE : k == 'L' ? C_LIGHT : k == 'B' ? (c->disabled ? C_FACE : C_WHITE) : 0;
                    if (r) put_px(x + i, by + j, r);
                }
                if (c->state) { fill_rect(x + 4, by + 5, 4, 2, C_BLACK); fill_rect(x + 5, by + 4, 2, 4, C_BLACK); }
            }
            int tx = x + 13 + 4, tw = text_width(f, c->text, -1, TF_PREFIX);
            int ty = y + (h - f->height) / 2;
            if (c->disabled) draw_text_disabled(f, c->text, tx, ty, w - 17, f->height, TF_PREFIX | TF_SINGLE_LINE);
            else draw_text(f, c->text, tx, ty, w - 17, f->height, TF_PREFIX | TF_SINGLE_LINE, C_BLACK);
            if (focused) focus_rect(tx - 1, ty - 1, SDL_min(tw, w - 17) + 3, f->height + 2);
            break;
        }
        /* push button */
        bool is_default = t == 1;
        int ox = x, oy = y, ow = w, oh = h;
        fill_rect(x, y, w, h, C_FACE);
        if (is_default || focused) { edge(x, y, w, h, C_BLACK, C_BLACK); ox++; oy++; ow -= 2; oh -= 2; }
        if (c->pressed) edge(ox, oy, ow, oh, C_SHADOW, C_SHADOW); else raised(ox, oy, ow, oh);
        int off = c->pressed ? 1 : 0;
        if (c->disabled) draw_text_disabled(f, c->text, x + off, y + off, w, h, TF_CENTER | TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE);
        else draw_text(f, c->text, x + off, y + off, w, h, TF_CENTER | TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, C_BLACK);
        if (focused) focus_rect(x + 4, y + 4, w - 8, h - 8);
        break;
    }
    case CTL_STATIC: {
        int t = (int)(c->style & 0x1f);
        if (t == 3) { if (c->image) for (int j = 0; j < c->rh; j++) for (int i = 0; i < c->rw; i++) { uint32_t v = c->image[j * c->rw + i]; if (v) put_px(x + i, y + j, v); } }
        else if (t == 4) fill_rect(x, y, w, h, C_BLACK);
        else if (t == 5) fill_rect(x, y, w, h, C_SHADOW);
        else if (t == 6) fill_rect(x, y, w, h, C_WHITE);
        else if (t == 7) edge(x, y, w, h, C_BLACK, C_BLACK);
        else if (t == 8) edge(x, y, w, h, C_SHADOW, C_SHADOW);
        else if (t == 9) edge(x, y, w, h, C_WHITE, C_WHITE);
        else if (t <= 2 || t == 0xb || t == 0xc) {
            int b = (t == 1 ? TF_CENTER : t == 2 ? TF_RIGHT : 0) | ((c->style & 0x80) ? 0 : TF_PREFIX) | (t == 0xb || t == 0xc ? TF_SINGLE_LINE : TF_WRAP);
            clip_set(SDL_max(x, clip_x0), SDL_max(y, clip_y0), w, h);
            if (c->disabled) draw_text_disabled(f, c->text, x, y, w, h, b); else draw_text(f, c->text, x, y, w, h, b, C_BLACK);
        }
        break;
    }
    case CTL_EDIT:
        sunken(x, y, w, h); fill_rect(x + 2, y + 2, w - 4, h - 4, c->disabled ? C_FACE : C_WHITE);
        draw_text(f, c->text, x + 3, y + (h - f->height) / 2, w - 6, f->height, TF_SINGLE_LINE, c->disabled ? C_SHADOW : C_BLACK);
        if (focused) { int tw = text_width(f, c->text, -1, 0); vline(x + 3 + tw + 1, y + 3, h - 6, C_BLACK); }
        break;
    case CTL_COMBO: {
        sunken(x, y, w, h); fill_rect(x + 2, y + 2, w - 4, h - 4, c->disabled ? C_FACE : C_WHITE);
        int bw = 16; fill_rect(x + w - 2 - bw, y + 2, bw, h - 4, C_FACE); raised(x + w - 2 - bw, y + 2, bw, h - 4);
        int ax = x + w - 2 - bw + 4, ay = y + h / 2 - 2;
        for (int i = 0; i < 4; i++) hline(ax + i, ay + i, 7 - 2 * i, C_BLACK);
        if (c->state < (uint32_t)c->list_n) {
            if (focused && !c->open) { fill_rect(x + 3, y + 3, w - bw - 7, h - 6, C_SELECT); draw_text(f, c->list[c->state], x + 5, y + (h - f->height) / 2, w - bw - 10, f->height, TF_SINGLE_LINE, C_WHITE); }
            else draw_text(f, c->list[c->state], x + 5, y + (h - f->height) / 2, w - bw - 10, f->height, TF_SINGLE_LINE, C_BLACK);
        }
        if (c->open) { open_combo = c; open_combo_x = x; open_combo_y = y + h; }
        break;
    }
    case CTL_TRACKBAR: {
        bool vertical = (c->style & 2) != 0;
        int range = c->tb_max > c->tb_min ? c->tb_max - c->tb_min : 1, rel = (int)c->state - c->tb_min;
        if (vertical) {
            int cx = x + w / 2, y0 = y + 8, len = h - 16;
            sunken(cx - 2, y0 - 2, 4, len + 4);
            int ty = y0 + rel * len / range;
            fill_rect(x + 2, ty - 4, w - 4, 9, C_FACE); raised(x + 2, ty - 4, w - 4, 9);
        } else {
            int cy = y + h / 2, x0 = x + 8, len = w - 16;
            sunken(x0 - 2, cy - 2, len + 4, 4);
            int tx = x0 + rel * len / range;
            fill_rect(tx - 4, y + 2, 9, h - 4, C_FACE); raised(tx - 4, y + 2, 9, h - 4);
        }
        if (focused) focus_rect(x, y, w, h);
        break;
    }
    case CTL_TAB: {
        Window *sh = parent_of(c); Pages *s = sh ? sh->extra : NULL; if (!s) break;
        int tx = x;
        for (int i = 0; i < s->n; i++) {
            int tw = text_width(f, s->title[i], -1, TF_PREFIX) + 12, sel = i == s->active;
            int yy = sel ? y : y + 2, hh = sel ? h + 1 : h - 2, xx = sel ? tx - 2 : tx, ww = sel ? tw + 4 : tw;
            fill_rect(xx, yy, ww, hh, C_FACE);
            vline(xx, yy + 2, hh - 2, C_WHITE); put_px(xx + 1, yy + 1, C_WHITE); hline(xx + 2, yy, ww - 4, C_WHITE);
            put_px(xx + ww - 2, yy + 1, C_BLACK); vline(xx + ww - 1, yy + 2, hh - 2, C_BLACK); vline(xx + ww - 2, yy + 2, hh - 2, C_SHADOW);
            draw_text(f, s->title[i], xx, yy, ww, sel ? h - 1 : h - 3, TF_CENTER | TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, C_BLACK);
            if (sel && focused) focus_rect(xx + 3, yy + 3, ww - 6, hh - 6);
            tx += tw;
        }
        break;
    }
    case CTL_NONE:
        if (c->id == 0xffff) { edge(x, y, w, h, C_WHITE, C_BLACK); edge(x + 1, y + 1, w - 2, h - 2, C_LIGHT, C_SHADOW); }
        break;
    default: break;
    }
}

static uint32_t dialog_focus_hwnd(void);
static void draw_window(Window *p, int sx, int sy) {
    int cx = sx + p->ix, cy = sy + p->iy, cw = p->w - 2 * p->ix, ch = p->h_ - p->iy - p->ix;
    if (!(p->style & WS_CHILD_)) {
        clip_none();
        fill_rect(sx, sy, p->w, p->h_, C_FACE);
        if (p->ix >= 3) { edge(sx, sy, p->w, p->h_, C_LIGHT, C_BLACK); edge(sx + 1, sy + 1, p->w - 2, p->h_ - 2, C_WHITE, C_SHADOW); }
        else if (p->ix == 1) edge(sx, sy, p->w, p->h_, C_BLACK, C_BLACK);
        if (p->iy > p->ix) {
            int bx = sx + p->ix, by = sy + p->ix, bw = p->w - 2 * p->ix, bh = p->iy - p->ix - 1;
            fill_rect(bx, by, bw, bh, C_TITLE);
            clip_set(bx, by, bw - 20, bh);
            draw_text(&FONT_DIALOG11_BOLD, p->text, bx + 3, by, bw - 24, bh, TF_VCENTER | TF_SINGLE_LINE, C_WHITE);
            clip_none();
            int close_x = bx + bw - 18, close_y = by + 2;                 /* close button */
            fill_rect(close_x, close_y, 16, 14, C_FACE); raised(close_x, close_y, 16, 14);
            for (int i = 0; i < 6; i++) { put_px(close_x + 4 + i, close_y + 3 + i, C_BLACK); put_px(close_x + 5 + i, close_y + 3 + i, C_BLACK); put_px(close_x + 9 - i, close_y + 3 + i, C_BLACK); put_px(close_x + 10 - i, close_y + 3 + i, C_BLACK); }
        }
    }
    clip_set(cx, cy, cw, ch);
    if (p->kind == CTL_DIALOG && p->paint)
        for (int j = 0; j < ch; j++) for (int i = 0; i < cw; i++) { uint32_t v = p->paint[j * cw + i]; if (v >> 24) put_px(cx + i, cy + j, v); }
    uint32_t focus = dialog_focus_hwnd();
    for (int pass_no = 0; pass_no < 2; pass_no++)               /* group boxes first, then everything else */
        for (int i = 0; i < p->child_n; i++) {
            Window *c = win_get(p->children[i]);
            if (!c || !c->visible) continue;
            bool is_group = c->kind == CTL_BUTTON && button_type(c) == 7;
            if ((pass_no == 0) != is_group) continue;
            clip_set(cx, cy, cw, ch);
            if (c->kind == CTL_DIALOG) draw_window(c, cx + c->x, cy + c->y);
            else draw_control(c, cx + c->x, cy + c->y, c->h == focus);
        }
    clip_none();
}

/* ---------- menu ---------- */
typedef struct { uint16_t id, flags; int parent; char text[64]; } MenuItem;
typedef struct { uint32_t res_id; int n; MenuItem o[160]; } Menu;
static int menu_parse(Menu *m, uint32_t a, int parent, uint32_t *end_pos) {
    for (;;) {
        uint16_t fl = R16(a); a += 2;
        if (m->n >= 160) break;
        MenuItem *o = &m->o[m->n]; int self_i = m->n++;
        o->parent = parent; o->flags = fl & 0x0b;
        if (fl & 0x10) { o->id = 0xffff; utf16_to_cp(a, o->text, sizeof o->text, &a); o->flags |= 0x10; menu_parse(m, a, self_i, &a); }
        else { o->id = R16(a); utf16_to_cp(a + 2, o->text, sizeof o->text, &a); if (!o->text[0] && !o->id) o->flags |= 0x800; }
        if (fl & 0x80) break;
    }
    *end_pos = a; return 0;
}
uint32_t menu_load(uint32_t res_id) {
    Menu *m = calloc(1, sizeof *m); m->res_id = res_id;
    uint32_t size, a = resource_find(RT_MENU_, res_id, &size);
    if (a) { uint32_t end_pos; menu_parse(m, a + 4 + R16(a + 2), -1, &end_pos); }
    else log_msg("menu: resource %x not found", res_id);
    return handle_new(H_MENU, m);
}
/* Change a menu item's flags (MF_GRAYED 1, MF_DISABLED 2, MF_CHECKED 8) under a mask; returns the previous value or -1 */
int menu_flags(uint32_t h, uint32_t id, bool pos, int mask, int new_state) {
    Menu *m = handle_data(h, H_MENU); if (!m) return -1;
    MenuItem *o = NULL;
    if (pos) { int k = 0; for (int i = 0; i < m->n && !o; i++) if (m->o[i].parent < 0 && k++ == (int)id) o = &m->o[i]; }
    else for (int i = 0; i < m->n && !o; i++) if (m->o[i].id == id && !(m->o[i].flags & 0x10)) o = &m->o[i];
    if (!o) return -1;
    int prev = o->flags & mask;
    o->flags = (uint16_t)((o->flags & ~mask) | (new_state & mask));
    dlg_changed();
    return prev;
}
void menu_free(uint32_t h) { free(handle_data(h, H_MENU)); handle_free(h); }

static bool menu_active, menu_open, alt_only, menu_mouse;
static int menu_top = 0, menu_sel = -1;
#define MENU_H 19
static Menu *main_menu(void) { Window *a = win_get(main_window()); return a ? handle_data(a->menu, H_MENU) : NULL; }
static int top_items(Menu *m, int *idx) { int k = 0; for (int i = 0; i < m->n && k < 16; i++) if (m->o[i].parent < 0) idx[k++] = i; return k; }
static int top_x(Menu *m, int *idx, int k, int i) { int x = 4; for (int j = 0; j < i && j < k; j++) x += text_width(&FONT_DIALOG11, m->o[idx[j]].text, -1, TF_PREFIX) + 14; return x; }
static void popup_size(Menu *m, int parent, int *w, int *h) {
    int mw = 60, mh = 4;
    for (int i = 0; i < m->n; i++) if (m->o[i].parent == parent) { mw = SDL_max(mw, text_width(&FONT_DIALOG11, m->o[i].text, -1, TF_PREFIX) + 44); mh += (m->o[i].flags & 0x800) ? 8 : 17; }
    *w = mw; *h = mh;
}
static bool item_enabled(MenuItem *o) { return !(o->flags & 0x803); }
static void draw_menu(void) {
    Menu *m = main_menu(); if (!m) return;
    int idx[16], k = top_items(m, idx);
    clip_none();
    fill_rect(0, 0, SCREEN_W, MENU_H, C_FACE); hline(0, MENU_H, SCREEN_W, C_SHADOW);
    for (int i = 0; i < k; i++) {
        MenuItem *o = &m->o[idx[i]];
        int x = top_x(m, idx, k, i), w = text_width(&FONT_DIALOG11, o->text, -1, TF_PREFIX) + 14;
        bool sel = menu_active && i == menu_top;
        if (sel && menu_open) { fill_rect(x, 1, w, MENU_H - 2, C_SELECT); draw_text(&FONT_DIALOG11, o->text, x, 1, w, MENU_H - 2, TF_CENTER | TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, C_WHITE); }
        else { if (sel) edge(x, 1, w, MENU_H - 2, C_WHITE, C_SHADOW); draw_text(&FONT_DIALOG11, o->text, x, 1, w, MENU_H - 2, TF_CENTER | TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, C_BLACK); }
    }
    if (!menu_open || menu_top >= k) return;
    int px = top_x(m, idx, k, menu_top), py = MENU_H, pw, ph;
    popup_size(m, idx[menu_top], &pw, &ph);
    if (px + pw > SCREEN_W) px = SCREEN_W - pw;
    fill_rect(px, py, pw, ph, C_FACE); raised(px, py, pw, ph);
    int y = py + 2, seq = 0;
    for (int i = 0; i < m->n; i++) {
        MenuItem *o = &m->o[i]; if (o->parent != idx[menu_top]) continue;
        if (o->flags & 0x800) { hline(px + 2, y + 3, pw - 4, C_SHADOW); hline(px + 2, y + 4, pw - 4, C_WHITE); y += 8; seq++; continue; }
        bool sel = seq == menu_sel;
        if (sel) fill_rect(px + 3, y, pw - 6, 17, C_SELECT);
        uint32_t r = sel ? C_WHITE : C_BLACK;
        if (o->flags & 3) { if (sel) draw_text(&FONT_DIALOG11, o->text, px + 20, y, pw - 30, 17, TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, C_SHADOW); else draw_text_disabled(&FONT_DIALOG11, o->text, px + 20, y, pw - 30, 17, TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE); }
        else draw_text(&FONT_DIALOG11, o->text, px + 20, y, pw - 30, 17, TF_VCENTER | TF_PREFIX | TF_SINGLE_LINE, r);
        if (o->flags & 8) for (int t = 0; t < 7; t++) { int yy = t < 3 ? y + 7 + t : y + 9 + 2 - (t - 2); put_px(px + 7 + t, yy, r); put_px(px + 7 + t, yy + 1, r); put_px(px + 7 + t, yy + 2, r); }
        y += 17; seq++;
    }
}
static MenuItem *popup_item(Menu *m, int seq) {
    int idx[16], k = top_items(m, idx), s = 0; if (menu_top >= k) return NULL;
    for (int i = 0; i < m->n; i++) if (m->o[i].parent == idx[menu_top]) { if (s == seq) return &m->o[i]; s++; }
    return NULL;
}
static int popup_count(Menu *m) { int idx[16], k = top_items(m, idx), s = 0; if (menu_top >= k) return 0; for (int i = 0; i < m->n; i++) if (m->o[i].parent == idx[menu_top]) s++; return s; }
static void menu_close(void) { if (menu_active || menu_open || menu_mouse) dlg_changed(); menu_active = menu_open = menu_mouse = false; menu_sel = -1; }
void dlg_alt_cancel(void) { alt_only = false; }
static void menu_run_item(MenuItem *o) {
    if (!o || !item_enabled(o)) return;
    uint32_t id = o->id;
    menu_close();
    log_msg("menu: WM_COMMAND %u (%s)", id, o->text);
    if (main_window()) post_message(main_window(), WM_COMMAND_, id, 0);
}
static void menu_move_sel(Menu *m, int dir) {
    int n = popup_count(m); if (!n) return;
    for (int t = 0; t < n; t++) {
        menu_sel = (menu_sel + dir + n) % n;
        MenuItem *o = popup_item(m, menu_sel);
        if (o && !(o->flags & 0x800)) break;
    }
    dlg_changed();
}
static int mnemonic(const char *s) { const char *p = SDL_strchr(s, '&'); return p && p[1] ? SDL_toupper((unsigned char)p[1]) : 0; }
static bool menu_key(uint32_t vk) {
    Menu *m = main_menu(); if (!m) { menu_close(); return false; }
    int idx[16], k = top_items(m, idx);
    switch (vk) {
    case 0x1B: if (menu_open) { menu_open = false; menu_sel = -1; } else menu_close(); dlg_changed(); return true;
    case 0x25: case 0x27: menu_top = (menu_top + (vk == 0x27 ? 1 : k - 1)) % k; if (menu_open) { menu_sel = -1; menu_move_sel(m, 1); } dlg_changed(); return true;
    case 0x28: case 0x26:
        if (!menu_open) { menu_open = true; menu_sel = -1; menu_move_sel(m, 1); return true; }
        menu_move_sel(m, vk == 0x28 ? 1 : -1); return true;
    case 0x0D:
        if (!menu_open) { menu_open = true; menu_sel = -1; menu_move_sel(m, 1); return true; }
        menu_run_item(popup_item(m, menu_sel)); return true;
    default:
        if (vk >= 'A' && vk <= 'Z' || vk >= '0' && vk <= '9') {
            if (!menu_open) { for (int i = 0; i < k; i++) if (mnemonic(m->o[idx[i]].text) == (int)vk) { menu_top = i; menu_open = true; menu_sel = -1; menu_move_sel(m, 1); return true; } return true; }
            int n = popup_count(m);
            for (int i = 0; i < n; i++) { MenuItem *o = popup_item(m, i); if (o && mnemonic(o->text) == (int)vk) { menu_run_item(o); return true; } }
        }
        return true;
    }
}

/* ---------- focus, tab order ---------- */
static uint32_t dialog_focus_hwnd(void) { Window *k = active_dialog(); return k ? k->focus : 0; }
static int tab_stops(Window *p, uint32_t *d, int n) {
    int seq[96], m = 0;
    for (int i = 0; i < p->child_n; i++) { Window *c = win_get(p->children[i]); if (p->extra && c && (c->kind == CTL_DIALOG || c->kind == CTL_TAB)) seq[m++] = i; }
    for (int i = 0; i < p->child_n; i++) { Window *c = win_get(p->children[i]); if (!(p->extra && c && (c->kind == CTL_DIALOG || c->kind == CTL_TAB))) seq[m++] = i; }
    for (int ii = 0; ii < m; ii++) {
        int i = seq[ii];
        Window *c = win_get(p->children[i]);
        if (!c || !c->visible || c->disabled) continue;
        if (c->kind == CTL_DIALOG) { n = tab_stops(c, d, n); continue; }
        if (!(c->style & WS_TABSTOP_) && c->kind != CTL_TAB) continue;
        if (c->kind == CTL_BUTTON && (button_type(c) == 4 || button_type(c) == 9) && !c->state) {   /* only the checked radio button of a group */
            Window *u = parent_of(c); int b, s, j = child_index(u, c->h); group_bounds(u, j, &b, &s); bool var = false;
            for (int q = b; q < s; q++) { Window *o = win_get(u->children[q]); if (o && o->state && o->kind == CTL_BUTTON) var = true; }
            if (var) continue;
        }
        if (n < 128) d[n++] = c->h;
    }
    return n;
}
static void set_focus(Window *k, uint32_t h) { if (k->focus != h) { k->focus = h; dlg_changed(); } }
static Window *default_button(Window *p) {
    for (int i = 0; i < p->child_n; i++) {
        Window *c = win_get(p->children[i]); if (!c || !c->visible) continue;
        if (c->kind == CTL_DIALOG) { Window *v = default_button(c); if (v) return v; }
        if (c->kind == CTL_BUTTON && button_type(c) == 1) return c;
    }
    return NULL;
}
static Window *command_target(Window *k) { return k; }

/* ---------- input ---------- */
bool dlg_input_active(void) { return active_dialog() || menu_active; }

bool dlg_key(uint32_t msg, uint32_t vk, uint32_t l) {
    if (game_menu_key(msg, vk, l)) return true;
    bool down = msg == WM_KEYDOWN_ || msg == WM_SYSKEYDOWN_;
    Window *k = active_dialog();
    bool bar = !game_menu_enabled();                    /* game-style menus replace the menu bar */
    /* Alt on its own: menu */
    if (!k && vk == 0x12 && bar) {
        if (down && !(l & (1u << 30))) alt_only = true;
        else if (!down && alt_only) { alt_only = false; if (menu_active) menu_close(); else if (main_menu()) { menu_active = true; menu_top = 0; menu_open = false; dlg_changed(); } }
        return menu_active;
    }
    if (down) alt_only = false;
    if (!k && bar && !menu_active && msg == WM_SYSKEYDOWN_ && vk >= 'A' && vk <= 'Z' && main_menu()) {   /* Alt+letter */
        Menu *m = main_menu(); int idx[16], n = top_items(m, idx);
        for (int i = 0; i < n; i++) if (mnemonic(m->o[idx[i]].text) == (int)vk) { menu_active = true; menu_top = i; menu_open = true; menu_sel = -1; menu_move_sel(m, 1); return true; }
    }
    if (!k && menu_active) { if (down) menu_key(vk); return true; }
    if (!k) return false;
    /* dialog keyboard handling */
    Window *o = win_get(k->focus);
    if (open_combo && down) {
        Window *c = open_combo;
        if (vk == 0x1B || vk == 0x0D) { c->open = false; open_combo = NULL; dlg_changed(); if (vk == 0x0D) notify(c, 1); return true; }
    }
    if (!down) { if (o && o->kind == CTL_EDIT) win_call(o->h, msg, vk, l); if (o && o->pressed && vk == 0x20) { o->pressed = false; click(o); } return true; }
    if (vk == 0x09) {                                     /* Tab / Shift+Tab */
        uint32_t d[128]; int n = tab_stops(k, d, 0), i;
        if (!n) return true;
        for (i = 0; i < n && d[i] != k->focus; i++) {}
        bool back = key_is_down(0x10);
        if (k->extra && key_is_down(0x11)) { Pages *s = k->extra; page_select(k, (s->active + (back ? s->n - 1 : 1)) % s->n); return true; }
        i = i >= n ? 0 : (i + (back ? n - 1 : 1)) % n;
        set_focus(k, d[i]); return true;
    }
    if (o && o->kind == CTL_EDIT && vk != 0x0D && vk != 0x1B) {   /* subclassed key-capture boxes */
        win_call(o->h, msg, vk, l);
        if (msg == WM_KEYDOWN_ && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == ' ')) {
            uint32_t ch = vk >= 'A' && vk <= 'Z' && !key_is_down(0x10) ? vk + 32 : vk;
            if (win_get(o->h)) win_call(o->h, WM_CHAR_, ch, l);
        }
        return true;
    }
    if (vk == 0x1B) { if (k->extra) win_call(k->h, WM_COMMAND_, 2, 0); else win_call(k->h, WM_COMMAND_, 2, 0); return true; }
    if (vk == 0x0D) {
        if (o && o->kind == CTL_BUTTON && button_type(o) <= 1) { click(o); return true; }
        Window *v = default_button(k);
        if (v) { if (v->id == 1 && v->parent == k->h) win_call(k->h, WM_COMMAND_, 1, v->h); else click(v); }
        else win_call(k->h, WM_COMMAND_, 1, 0);
        return true;
    }
    if (!o) return true;
    if (vk == 0x20 && o->kind == CTL_BUTTON) { o->pressed = true; dlg_changed(); return true; }
    if (vk >= 0x25 && vk <= 0x28) {
        int dir = (vk == 0x25 || vk == 0x26) ? -1 : 1;
        if (o->kind == CTL_BUTTON && (button_type(o) == 4 || button_type(o) == 9)) {
            Window *u = parent_of(o); int j = child_index(u, o->h), b, s; group_bounds(u, j, &b, &s);
            for (int t = 1; t < s - b; t++) {
                int q = b + ((j - b + dir * t) % (s - b) + (s - b)) % (s - b);
                Window *r = win_get(u->children[q]);
                if (r && r->kind == CTL_BUTTON && r->visible && !r->disabled) { set_focus(k, r->h); click(r); break; }
            }
        } else if (o->kind == CTL_TRACKBAR) track_set(o, (int)o->state + dir, dir < 0 ? 0 : 1);
        else if (o->kind == CTL_COMBO && o->list_n) {
            int y = (int)o->state == -1 ? 0 : SDL_clamp((int)o->state + dir, 0, o->list_n - 1);
            if ((uint32_t)y != o->state) { o->state = (uint32_t)y; dlg_changed(); notify(o, 1); }
        } else if (o->kind == CTL_TAB && k->extra) { Pages *s = k->extra; page_select(k, (s->active + dir + s->n) % s->n); }
        return true;
    }
    return true;
}

/* Deepest visible control at a screen (UI) point */
static Window *hit_test(Window *p, int sx, int sy, int x, int y, int *ox, int *oy) {
    int cx = sx + p->ix, cy = sy + p->iy;
    for (int i = p->child_n - 1; i >= 0; i--) {
        Window *c = win_get(p->children[i]);
        if (!c || !c->visible) continue;
        int dx = cx + c->x, dy = cy + c->y;
        if (x < dx || y < dy || x >= dx + c->w || y >= dy + c->h_) continue;
        if (c->kind == CTL_DIALOG) { Window *d = hit_test(c, dx, dy, x, y, ox, oy); if (d) return d; continue; }
        if (c->kind == CTL_BUTTON && button_type(c) == 7) continue;
        if (c->kind == CTL_STATIC || c->kind == CTL_NONE) continue;
        *ox = dx; *oy = dy; return c;
    }
    return NULL;
}
static Window *pressed_ctl; static int pressed_ox, pressed_oy;
bool dlg_mouse(int kind, int x, int y, int button) {
    if (game_menu_mouse(kind, x, y, button)) return true;
    Window *k = active_dialog();
    /* open combo list */
    if (open_combo && kind == 1) {
        Window *c = open_combo; int lh = SDL_min(c->list_n * 13 + 2, SDL_max(c->tb_max - c->h_, 15));
        if (x >= open_combo_x && x < open_combo_x + c->w && y >= open_combo_y && y < open_combo_y + lh) {
            int i = (y - open_combo_y - 1) / 13;
            if (i >= 0 && i < c->list_n) { c->state = (uint32_t)i; notify(c, 1); }
        }
        c->open = false; open_combo = NULL; dlg_changed();
        return true;
    }
    if (!k) {                                             /* menu bar */
        Menu *m = main_menu(); if (!m || game_menu_enabled()) return false;
        int idx[16], n = top_items(m, idx);
        bool on_bar = y < MENU_H + 2;
        if (kind == 0) {
            bool prev = menu_mouse;
            menu_mouse = on_bar || menu_open;
            if (menu_mouse != prev) dlg_changed();
            if (menu_open) {
                int px = top_x(m, idx, n, menu_top), pw, ph; popup_size(m, idx[menu_top], &pw, &ph);
                if (x >= px && x < px + pw && y >= MENU_H && y < MENU_H + ph) {
                    int yy = MENU_H + 2, s = 0, sel = -1;
                    for (int i = 0; i < m->n; i++) if (m->o[i].parent == idx[menu_top]) { int hh = (m->o[i].flags & 0x800) ? 8 : 17; if (y >= yy && y < yy + hh && !(m->o[i].flags & 0x800)) sel = s; yy += hh; s++; }
                    if (sel != menu_sel) { menu_sel = sel; dlg_changed(); }
                } else if (on_bar) {
                    for (int i = 0; i < n; i++) { int ix = top_x(m, idx, n, i), iw = text_width(&FONT_DIALOG11, m->o[idx[i]].text, -1, TF_PREFIX) + 14; if (x >= ix && x < ix + iw && i != menu_top) { menu_top = i; menu_sel = -1; dlg_changed(); } }
                }
            }
            return menu_open;
        }
        if (kind == 1) {
            if (menu_open) {
                int px = top_x(m, idx, n, menu_top), pw, ph; popup_size(m, idx[menu_top], &pw, &ph);
                if (x >= px && x < px + pw && y >= MENU_H && y < MENU_H + ph) { if (menu_sel >= 0) menu_run_item(popup_item(m, menu_sel)); return true; }
            }
            if (on_bar) {
                for (int i = 0; i < n; i++) {
                    int ix = top_x(m, idx, n, i), iw = text_width(&FONT_DIALOG11, m->o[idx[i]].text, -1, TF_PREFIX) + 14;
                    if (x >= ix && x < ix + iw) { if (menu_open && menu_top == i) menu_close(); else { menu_active = menu_open = true; menu_top = i; menu_sel = -1; dlg_changed(); } return true; }
                }
                menu_close(); return true;
            }
            if (menu_open || menu_active) { menu_close(); return true; }
        }
        return false;
    }
    /* dialog */
    int ox = 0, oy = 0;
    if (kind == 1) {
        /* close button in the title bar */
        if (k->iy > k->ix) { int bx = k->x + k->w - k->ix - 18, by = k->y + k->ix + 2; if (x >= bx && x < bx + 16 && y >= by && y < by + 14) { win_call(k->h, WM_COMMAND_, 2, 0); return true; } }
        Window *c = hit_test(k, k->x, k->y, x, y, &ox, &oy);
        if (!c || c->disabled) return true;
        if (c->style & WS_TABSTOP_ || c->kind == CTL_EDIT || c->kind == CTL_COMBO || c->kind == CTL_TRACKBAR) set_focus(k, c->h);
        pressed_ctl = c; pressed_ox = ox; pressed_oy = oy;
        if (c->kind == CTL_BUTTON) { c->pressed = true; dlg_changed(); }
        else if (c->kind == CTL_COMBO) { c->open = !c->open; dlg_changed(); }
        else if (c->kind == CTL_TRACKBAR) { int range = c->tb_max - c->tb_min; int pos = (c->style & 2) ? (y - oy - 8) : (x - ox - 8); int len = ((c->style & 2) ? c->h_ : c->w) - 16; track_set(c, c->tb_min + (len > 0 ? (pos * range + len / 2) / len : 0), 5); }
        else if (c->kind == CTL_TAB && k->extra) {
            Pages *s = k->extra; int tx = ox;
            for (int i = 0; i < s->n; i++) { int tw = text_width(c->font, s->title[i], -1, TF_PREFIX) + 12; if (x >= tx && x < tx + tw) { page_select(k, i); break; } tx += tw; }
        }
        return true;
    }
    if (kind == 0 && pressed_ctl && win_get(pressed_ctl->h)) {
        Window *c = pressed_ctl;
        if (c->kind == CTL_TRACKBAR) { int range = c->tb_max - c->tb_min; int pos = (c->style & 2) ? (y - pressed_oy - 8) : (x - pressed_ox - 8); int len = ((c->style & 2) ? c->h_ : c->w) - 16; int v = c->tb_min + (len > 0 ? (pos * range + len / 2) / len : 0); if (v != (int)c->state) track_set(c, v, 5); }
        if (c->kind == CTL_BUTTON) { bool inside = x >= pressed_ox && y >= pressed_oy && x < pressed_ox + c->w && y < pressed_oy + c->h_; if (inside != c->pressed) { c->pressed = inside; dlg_changed(); } }
        return true;
    }
    if (kind == 2) {
        Window *c = pressed_ctl; pressed_ctl = NULL;
        if (c && win_get(c->h) && c->kind == CTL_BUTTON && c->pressed) {
            c->pressed = false; dlg_changed();
            if (c->id <= 2 && c->parent == k->h && button_type(c) <= 1) win_call(k->h, WM_COMMAND_, c->id, c->h);
            else click(c);
        }
        return true;
    }
    (void)button;
    return true;
}

/* ---------- layer ---------- */
/* loading box ("Loading..." with an icon, modeless): drawn game-style when the game menus are on */
static const char *loading_box_text(Window *p) {
    if (p->modal || p->child_n != 2) return NULL;
    const char *t = NULL; bool icon = false;
    for (int i = 0; i < 2; i++) { Window *c = win_get(p->children[i]); if (!c || c->kind != CTL_STATIC) return NULL; if ((c->style & 0x1f) == 3) icon = true; else t = c->text; }
    return icon && t && *t ? t : NULL;
}
bool dlg_layer(const uint32_t **px) {
    top_prune();
    if (game_menu_enabled() || game_menu_active()) {
        const char *loading = NULL;
        for (int i = 0; i < top_n; i++) { Window *p = win_get(tops[i]); if (p && p->visible && !loading) loading = loading_box_text(p); }
        bool others = false;
        for (int i = 0; i < top_n; i++) { Window *p = win_get(tops[i]); if (p && p->visible && !loading_box_text(p)) others = true; }
        if (game_menu_active() || (loading && !others)) {
            memset(layer, 0, sizeof layer);
            game_menu_render(layer, loading);
            dirty = true; *px = layer; return true;
        }
    }
    bool var = false;
    for (int i = 0; i < top_n; i++) { Window *p = win_get(tops[i]); if (p && p->visible) var = true; }
    bool menu = main_menu() && (menu_active || menu_mouse) && !active_dialog() && !game_menu_enabled();
    if (!var && !menu) return false;
    if (dirty) {
        memset(layer, 0, sizeof layer);
        open_combo = NULL;
        for (int i = 0; i < top_n; i++) { Window *p = win_get(tops[i]); if (p && p->visible) draw_window(p, p->x, p->y); }
        if (open_combo) {                                  /* the open list goes on top */
            Window *c = open_combo; const BitmapFont *f = c->font;
            int lh = SDL_min(c->list_n * 13 + 2, SDL_max(c->tb_max - c->h_, 15));
            clip_none(); fill_rect(open_combo_x, open_combo_y, c->w, lh, C_WHITE); edge(open_combo_x, open_combo_y, c->w, lh, C_BLACK, C_BLACK);
            for (int i = 0; i < c->list_n && 1 + i * 13 < lh; i++) {
                bool s = (uint32_t)i == c->state;
                if (s) fill_rect(open_combo_x + 1, open_combo_y + 1 + i * 13, c->w - 2, 13, C_SELECT);
                draw_text(f, c->list[i], open_combo_x + 3, open_combo_y + 1 + i * 13, c->w - 6, 13, TF_SINGLE_LINE, s ? C_WHITE : C_BLACK);
            }
        }
        if (menu) draw_menu();
        dirty = false;
    }
    *px = layer;
    return true;
}

/* ---------- game drawing onto a dialog DC ---------- */
void dlg_pixel(uint32_t hwnd, int x, int y, uint32_t rgb) {
    Window *p = win_get(hwnd); if (!p || !p->paint) return;
    int cw = p->w - 2 * p->ix, ch = p->h_ - p->iy - p->ix;
    if (x < 0 || y < 0 || x >= cw || y >= ch) return;
    p->paint[y * cw + x] = 0xFF000000u | rgb; dirty = true;
}
typedef struct { uint32_t h, color; } PxCtx;
static void px_cb(void *c, int x, int y) { PxCtx *k = c; dlg_pixel(k->h, x, y, k->color); }
void dlg_text(uint32_t hwnd, const BitmapFont *f, const char *s, int n, int x, int y, uint32_t cr) {
    PxCtx k = { hwnd, (cr & 255) << 16 | (cr & 0xff00) | ((cr >> 16) & 255) };
    text_draw(f, s, n, x, y, 0, px_cb, &k);
}

/* ---------- dialog waiting for WM_PAINT ---------- */
static uint32_t find_pending_paint(Window *p) {
    if (!p || !p->visible || p->kind != CTL_DIALOG) return 0;
    if (p->invalid && p->dlgproc) return p->h;
    if (!p->invalid || !p->dlgproc) p->invalid = false;
    for (int i = 0; i < p->child_n; i++) { uint32_t h = find_pending_paint(win_get(p->children[i])); if (h) return h; }
    return 0;
}
uint32_t dlg_pending_paint(void) {
    top_prune();
    for (int i = 0; i < top_n; i++) { uint32_t h = find_pending_paint(win_get(tops[i])); if (h) return h; }
    return 0;
}

/* ---------- modal loop ---------- */
void dlg_refresh_present(bool record) {
    if (record) present_redraw_captured(); else present_redraw();
}
uint32_t dlg_run_modal(uint32_t h) {
    Window *p = win_get(h); if (!p) return 0xffffffffu;
    p->modal = true; p->visible = true; p->invalid = true; dlg_changed();
    menu_close();
    uint64_t last_t = 0;
    while ((p = win_get(h)) && !p->done) {
        if (quit_pending()) { p->result = 2; break; }
        timers_pump();
        events_pump();
        int count = 0;
        while ((p = win_get(h)) && !p->done && count++ < 32 && pump_one_message()) {}
        if (!(p = win_get(h)) || p->done) break;
        uint64_t t = SDL_GetTicks();
        if (t - last_t >= 15) { last_t = t; dlg_refresh_present(true); }
        SDL_Delay(test_auto() ? 2 : 1);
    }
    uint32_t r = p ? (uint32_t)p->result : 2;
    if (p) win_destroy(h);
    dlg_changed();
    dlg_refresh_present(false);
    return r;
}

/* ---------- property sheet (PropertySheetA) ---------- */
static void page_select(Window *sh, int i) {
    Pages *s = sh->extra;
    if (i == s->active || i < 0 || i >= s->n) return;
    Window *g = s->active >= 0 ? win_get(s->page_hwnd[s->active]) : NULL;
    if (g) { if (send_notify(g, sh->h, PSN_KILLACTIVE_)) return; g->visible = false; }
    if (!s->page_hwnd[i]) {
        uint32_t ph = dlg_from_template(s->template_id[i], sh->h, s->proc[i], s->psp[i], true);
        Window *q = win_get(ph);
        if (q) { q->x = s->px; q->y = s->py; if (sh->child_n < 96) sh->children[sh->child_n++] = ph; }
        s->page_hwnd[i] = ph;
    }
    s->active = i;
    Window *q = win_get(s->page_hwnd[i]);
    if (q) {
        q->visible = true; q->invalid = true;
        send_notify(q, sh->h, PSN_SETACTIVE_);
        uint32_t d[128]; int n = tab_stops(q, d, 0);
        sh->focus = n ? d[0] : s->tab_hwnd;
    }
    log_msg("property sheet: page %d \"%s\"", i, s->title[i]);
    dlg_changed();
}
uint32_t dlg_property_sheet(uint32_t psh) {
    uint32_t flags = R32(psh + 4), n = R32(psh + 0x18), start_page = R32(psh + 0x1c), psp_arr = R32(psh + 0x20);
    if (!(flags & 8)) { log_msg("PropertySheetA: HPROPSHEETPAGE arrays are not supported"); return 0xffffffffu; }
    if (n > 16) n = 16;
    uint32_t hs; Window *sh = win_new(&hs);
    Pages *s = calloc(1, sizeof *s); sh->extra = s; s->active = -1; s->n = (int)n;
    sh->is_dialog = true; sh->kind = CTL_DIALOG; sh->proc = BUILTIN_PROC + CTL_DIALOG; sh->font = &FONT_DIALOG11; sh->style = 0x90c800c0u & ~WS_VISIBLE_;
    uint32_t ttl = R32(psh + 0x14);
    if (ttl >= 0x10000u) snprintf(sh->text, sizeof sh->text, "%s", GS(ttl)); else snprintf(sh->text, sizeof sh->text, "Properties");
    snprintf(sh->wclass, sizeof sh->wclass, "#32770");
    int pw = 0, ph = 0;
    for (uint32_t i = 0, a = psp_arr; i < n; i++) {
        uint32_t size = R32(a), fl = R32(a + 4);
        s->psp[i] = a; s->template_id[i] = R32(a + 0xc); s->proc[i] = R32(a + 0x18);
        uint32_t t = R32(a + 0x14);
        if ((fl & 8) && t >= 0x10000u) snprintf(s->title[i], 64, "%s", GS(t)); else snprintf(s->title[i], 64, "%u", i + 1);
        uint32_t res_size, tmpl_res = resource_find(RT_DIALOG_, s->template_id[i], &res_size);
        if (tmpl_res) { pw = SDL_max(pw, (int16_t)R16(tmpl_res + 14) * 6 / 4); ph = SDL_max(ph, (int16_t)R16(tmpl_res + 16) * 13 / 8); }
        a += size ? size : 0x28;
    }
    int m = 7, tab_h = 20, bw = 75, bh = 23;
    s->px = m + 4; s->py = m + tab_h + 4; s->pw = pw; s->ph = ph;
    int cw = SDL_max(pw + 8 + 2 * m, 2 * bw + 3 * m), chh = m + tab_h + ph + 8 + m + bh + m;
    sh->ix = 3; sh->iy = 3 + 18; sh->w = cw + 6; sh->h_ = chh + 3 + 21;
    sh->x = (SCREEN_W - sh->w) / 2; sh->y = (SCREEN_H - sh->h_) / 2;
    Window *tab = add_child(sh, CTL_TAB, WS_VISIBLE_ | WS_TABSTOP_, 0x3020, m, m, cw - 2 * m, tab_h, "");
    s->tab_hwnd = tab->h;
    Window *border = add_child(sh, CTL_STATIC, WS_VISIBLE_, 0xffff, m, m + tab_h - 1, pw + 8, ph + 8, "");
    border->kind = CTL_NONE;   /* page frame: drawn by hand */
    add_child(sh, CTL_BUTTON, WS_VISIBLE_ | WS_TABSTOP_ | 1, 1, cw - m - 2 * bw - 6, chh - m - bh, bw, bh, "OK");
    add_child(sh, CTL_BUTTON, WS_VISIBLE_ | WS_TABSTOP_, 2, cw - m - bw, chh - m - bh, bw, bh, "Cancel");
    if (game_menu_enabled()) {
        /* game-style options: the sheet stays hidden; every page is created (WM_INITDIALOG + PSN_SETACTIVE as if the
           player visited each tab) and the options screen drives their controls; OK applies them (PSN_APPLY) */
        log_msg("PropertySheetA: \"%s\" %u pages (game-style options)", sh->text, n);
        for (int i = (int)n - 1; i >= 0; i--) page_select(win_get(hs), i);
        menu_close();
        uint32_t r = game_menu_property_sheet(hs);
        Window *g = win_get(hs);
        if (g && !quit_pending()) {
            /* the pages copy their controls into the game's working values on PSN_KILLACTIVE (leaving the tab),
               and the game commits those after PropertySheetA returns 1: leave every page, then press OK */
            for (int i = 0; i < s->n; i++) { Window *q = win_get(s->page_hwnd[i]); if (q && i != s->active) send_notify(q, hs, PSN_KILLACTIVE_); }
            win_call(hs, WM_COMMAND_, r ? 1 : 2, 0);
            if ((g = win_get(hs)) && !g->done) { g->result = (int)r; g->done = true; }   /* a page refused KILLACTIVE */
            r = g ? (uint32_t)g->result : r;
        }
        log_msg("PropertySheetA -> %u (game-style options)", r);
        if (win_get(hs)) win_destroy(hs);
        dlg_changed();
        dlg_refresh_present(false);
        return r;
    }
    top_add(hs);
    log_msg("PropertySheetA: \"%s\" %u pages, %dx%d px", sh->text, n, sh->w, sh->h_);
    page_select(sh, (int)(start_page < n ? start_page : 0));
    return dlg_run_modal(hs);
}


/* ---------- helpers for the game-style menus (game_menu.c) ---------- */
int dlg_sheet_pages(uint32_t sheet, uint32_t *pages, int max) {
    Window *sh = win_get(sheet); if (!sh || !sh->extra) return 0;
    Pages *s = sh->extra; int k = 0;
    for (int i = 0; i < s->n && k < max; i++) if (s->page_hwnd[i]) pages[k++] = s->page_hwnd[i];
    return k;
}
void dlg_click(uint32_t ctl) { Window *c = win_get(ctl); if (c) click(c); }
void dlg_track_set(uint32_t ctl, int pos) { Window *c = win_get(ctl); if (c && c->kind == CTL_TRACKBAR) track_set(c, pos, 4); }
void dlg_set_focus(uint32_t dlg, uint32_t ctl) {
    for (Window *p = win_get(dlg); p; p = win_get(p->parent)) { p->focus = ctl; if (!(p->style & WS_CHILD_)) break; }
    dlg_changed();
}
uint32_t dlg_menu_res_id(void) { Menu *m = main_menu(); return m ? m->res_id : 0; }
int dlg_menu_items(int popup, uint16_t *ids, uint16_t *flags, char (*text)[64], int max) {
    Menu *m = main_menu(); if (!m) return 0;
    int idx[16], k = top_items(m, idx), n = 0;
    if (popup < 0 || popup >= k) return 0;
    for (int i = 0; i < m->n && n < max; i++) {
        MenuItem *o = &m->o[i];
        if (o->parent != idx[popup] || (o->flags & 0x810)) continue;
        ids[n] = o->id; flags[n] = o->flags; snprintf(text[n], 64, "%s", o->text); n++;
    }
    return n;
}
