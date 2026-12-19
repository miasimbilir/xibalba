/* Pitfall recomp - internal interface of the window group (USER32 + GDI32 + presentation + dialog boxes).
 *
 * Display model (the original game assumes an 8 bpp palettized display; GetDeviceCaps reports RC_PALETTE):
 *  - The game draws into a 448x256 8 bpp DIBSection (the bits live in guest memory).
 *  - BitBlt/StretchBlt to the window DC = "present frame": the source rectangle (320x224 in the original, x=scroll&7, y=9)
 *    + the WHOLE source are copied to the last frame, converted to RGB with the screen palette and drawn through SDL.
 *  - Screen palette = physical (system) palette: changed by RealizePalette / AnimatePalette / the VGA 3c8-3c9 ports.
 *  - Dialog boxes and the menu bar: a separate ARGB layer in the 640x480 "screen" (UI) space (window_dialog.c),
 *    overlaid on the game frame in the 4:3 area. The game's main window is taken to sit at (160,128) in this screen.
 */
#ifndef PIT_WINDOW_H
#define PIT_WINDOW_H
#include "common.h"
#include "window_font.h"
#include <SDL3/SDL.h>

#define SCREEN_W 640
#define SCREEN_H 480
#define VK_COUNT 256

/* ---- window object (owned by user32.c; used by window_dialog.c for controls) ---- */
enum { CTL_NONE, CTL_DIALOG, CTL_BUTTON, CTL_STATIC, CTL_EDIT, CTL_COMBO, CTL_TRACKBAR, CTL_TAB };
#define BUILTIN_PROC 0xFFE00000u          /* built-in control procedure (a GWL_WNDPROC value) */
typedef struct Window {
    uint32_t h, proc, style, exstyle, parent, menu, id;
    int x, y, w, h_;               /* top level: screen coordinates; child: relative to the parent's client area */
    bool visible, invalid, is_dialog, destroyed, disabled;
    char wclass[64];
    int32_t longs[16];              /* GWL_USERDATA (6) and DWL_/extra slots (7 + i/4) */
    /* control / dialog */
    int kind;
    char text[512];
    uint32_t state;                /* BM check state, CB selection, TB position */
    int tb_min, tb_max;
    char (*list)[96]; int list_n; uint32_t *list_data;
    bool pressed, open;
    uint32_t children[96]; int child_n;
    int ix, iy;                    /* where the client area sits inside the window (frame + caption) */
    const BitmapFont *font;
    uint32_t *paint;                /* layer the game draws during WM_PAINT (ARGB, client size; alpha 0 = empty) */
    uint32_t *image; int rw, rh;   /* SS_ICON */
    int result; bool done, modal, page_box;
    uint32_t focus, dlgproc;
    void *extra;                      /* property sheet state */
} Window;
Window *win_get(uint32_t h);
Window *win_new(uint32_t *h);
uint32_t win_call(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l);
void win_destroy(uint32_t hwnd);
void win_screen_pos(Window *p, int *x, int *y);    /* top-left of the window rectangle in screen coordinates */

/* ---- presentation (window_present.c) ---- */
extern uint8_t screen_palette[256][3];          /* r, g, b */
bool present_ready(void);
void present_init(const char *title);
void present_show(bool show);
void present_toggle_fullscreen(void);
SDL_Window *present_window(void);
void present_frame(const uint8_t *src, int width, int height, int stride, bool bottom_up, int x, int y, int w, int h,
              const uint8_t *dib_colors);
void present_redraw(void);                         /* present the last frame (and the overlay) again */
void present_redraw_captured(void);                 /* same, but also captured by PIT_CAPTURE (modal dialog loop) */
void screen_palette_set(int first, int n, const uint8_t *rgb, int entry_size);
void present_map_mouse(float px, float py, int *x, int *y);   /* -> game client (320x224) */
/* widescreen (setting "widescreen"): view width in game pixels (320 = 4:3, 424 = 16:9, 384 = 16:10) */
int  present_view_width(void);
void present_set_extent(int left, int right);   /* extra columns drawn left/right of the 320x224 game frame */
/* re-read the Xibalba settings "fullscreen" and "widescreen" and apply them now (both work at run time;
 * a widescreen change takes effect from the next game frame) */
void present_apply_display_settings(void);
void present_map_screen(float px, float py, int *x, int *y);  /* -> UI screen (640x480) */
bool test_auto(void);

/* ---- dialog boxes / menu (window_dialog.c) ---- */
bool dlg_layer(const uint32_t **px);          /* 640x480 ARGB if a visible overlay exists */
bool dlg_input_active(void);                    /* is the keyboard going to a dialog/menu? */
bool dlg_key(uint32_t msg, uint32_t vk, uint32_t l);
void dlg_alt_cancel(void);                       /* Alt was used in another shortcut (Alt+Enter) */        /* WM_KEYDOWN/UP/SYS...; returns true if handled */
bool dlg_mouse(int kind, int x, int y, int button);            /* 0 move, 1 press, 2 release; UI coordinates */
uint32_t dlg_from_template(uint32_t template_id, uint32_t parent, uint32_t proc, uint32_t param, bool children);
uint32_t dlg_run_modal(uint32_t hdlg);              /* modal loop, returns the EndDialog result */
uint32_t dlg_builtin_proc(Window *p, uint32_t msg, uint32_t w, uint32_t l);
uint32_t dlg_property_sheet(uint32_t psh);     /* PropertySheetA */
void dlg_text(uint32_t hwnd, const BitmapFont *f, const char *s, int n, int x, int y, uint32_t colorref);
void dlg_pixel(uint32_t hwnd, int x, int y, uint32_t rgb);  /* draw onto a dialog DC (client coordinates) */
void dlg_changed(void);                         /* mark the overlay for redrawing */
void dlg_refresh_present(bool record);
uint32_t dlg_pending_paint(void);                   /* visible dialog waiting for WM_PAINT (with a game procedure) */             /* pending WM_PAINTs + presentation */
/* menu */
uint32_t menu_load(uint32_t res_id);
int menu_flags(uint32_t hmenu, uint32_t id, bool by_position, int mask, int new_value);
void menu_free(uint32_t hmenu);

/* ---- GDI bridges (gdi32.c) ---- */
uint32_t gdi_window_dc(uint32_t hwnd);
void     gdi_window_dc_release(uint32_t hwnd);
uint32_t gdi_bitmap_from_dib(uint32_t bmi);

/* ---- USER32 bridges (user32.c) ---- */
void post_message(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l);
bool pump_one_message(void);                       /* take one message from the queue and dispatch it (modal loops) */
bool quit_pending(void);
bool key_is_down(uint32_t vk);                 /* key state table (including synthetic input) */                       /* has WM_QUIT been posted? */
uint32_t main_window(void);
void window_size(uint32_t hwnd, int *w, int *h);
#endif
