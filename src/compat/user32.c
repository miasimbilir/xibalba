/* USER32 compatibility layer: windows, message queue, keyboard/mouse (SDL3), timers, menu/dialog emulation.
 *
 * Single threaded: PeekMessageA runs timers_pump() (WINMM) and events_pump() on entry.
 * Window geometry: borders/caption are ignored (window rectangle = client rectangle) and the game's
 * logical client area stays 320x224; SDL does the upscaling. The game therefore always takes the 1:1 BitBlt path.
 *
 * Testing: PIT_DURATION=ms (WM_CLOSE when the time is up, forced exit after +5 s, watchdog _exit after +8 s),
 * PIT_INPUT="ms:KEY;ms:-KEY;ms:CLICKx,y" (KEY: SDL key name e.g. Return, Space, Left, F1, or #hex VK; '-' releases;
 * CLICKx,y: left click in 640x480 screen space on a dialog/menu; "TIK" is accepted as an alias; pad.BUTTON: virtual
 * controller of PIT_TEST_PAD, e.g. pad.a, pad.start, pad.dpdown, pad.stickleft, pad.attach).
 * Presentation variables live in window_present.c.
 */
#include "window.h"
#include "game_menu.h"
#include <stdlib.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

/* ---------- Windows constants ---------- */
enum { WM_CREATE_ = 1, WM_DESTROY_ = 2, WM_MOVE_ = 3, WM_SIZE_ = 5, WM_ACTIVATE_ = 6, WM_SETFOCUS_ = 7, WM_KILLFOCUS_ = 8,
       WM_PAINT_ = 0xf, WM_CLOSE_ = 0x10, WM_QUIT_ = 0x12, WM_ERASEBKGND_ = 0x14, WM_ACTIVATEAPP_ = 0x1c,
       WM_NCHITTEST_ = 0x84, WM_KEYDOWN_ = 0x100, WM_KEYUP_ = 0x101, WM_SYSKEYDOWN_ = 0x104, WM_SYSKEYUP_ = 0x105,
       WM_SYSCOMMAND_ = 0x112, WM_TIMER_ = 0x113, WM_MOUSEMOVE_ = 0x200 };
#define SC_CLOSE_ 0xF060u

/* ---------- windows (Window: window.h) ---------- */
typedef struct { char name[64]; uint32_t proc, style, menu_name; } WndClass;
#define CLASS_MAX 16
static WndClass classes[CLASS_MAX]; static int class_count;
static uint32_t main_hwnd, focus_hwnd;

Window *win_get(uint32_t h) { Window *p = handle_data(h, H_WINDOW); return p && !p->destroyed ? p : NULL; }
uint32_t main_window(void) { return main_hwnd; }
void window_size(uint32_t hwnd, int *w, int *h) { Window *p = win_get(hwnd); *w = p ? p->w : 0; *h = p ? p->h_ : 0; }

static uint32_t def_proc(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l);

/* ---------- message queue ---------- */
typedef struct { uint32_t hwnd, msg, w, l, tick; } QMsg;
#define QUEUE_MAX 512
static QMsg queue[QUEUE_MAX]; static int q_head, q_count;
static bool quit_requested; static uint32_t quit_code;

void post_message(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l) {
    if (q_count >= QUEUE_MAX) { log_msg("message queue full, dropped %x", msg); return; }
    QMsg *i = &queue[(q_head + q_count++) % QUEUE_MAX];
    i->hwnd = hwnd; i->msg = msg; i->w = w; i->l = l; i->tick = ms_now();
}

/* ---------- timers (SetTimer -> winmm timer_register; WM_TIMER is low priority and coalesced) ---------- */
typedef struct { uint32_t hwnd, id, proc; int zid; bool active, pending; } TimerSlot;
#define TIMER_MAX 32
static TimerSlot timers[TIMER_MAX];
static void timer_fired(void *ctx) { ((TimerSlot *)ctx)->pending = true; }
static void timer_stop(TimerSlot *z) { if (z->zid) timer_remove(z->zid); z->zid = 0; z->active = z->pending = false; }

/* ---------- keyboard ---------- */
static uint8_t key_down_state[VK_COUNT], key_was_pressed[VK_COUNT];
typedef struct { SDL_Scancode sc; uint8_t vk, set1, ext; const char *name; } KeyDef;   /* ext: extended key (E0 prefix) */
static const KeyDef KEYTABLE[] = {
    {SDL_SCANCODE_A,'A',0x1E,0,"A"},{SDL_SCANCODE_B,'B',0x30,0,"B"},{SDL_SCANCODE_C,'C',0x2E,0,"C"},{SDL_SCANCODE_D,'D',0x20,0,"D"},
    {SDL_SCANCODE_E,'E',0x12,0,"E"},{SDL_SCANCODE_F,'F',0x21,0,"F"},{SDL_SCANCODE_G,'G',0x22,0,"G"},{SDL_SCANCODE_H,'H',0x23,0,"H"},
    {SDL_SCANCODE_I,'I',0x17,0,"I"},{SDL_SCANCODE_J,'J',0x24,0,"J"},{SDL_SCANCODE_K,'K',0x25,0,"K"},{SDL_SCANCODE_L,'L',0x26,0,"L"},
    {SDL_SCANCODE_M,'M',0x32,0,"M"},{SDL_SCANCODE_N,'N',0x31,0,"N"},{SDL_SCANCODE_O,'O',0x18,0,"O"},{SDL_SCANCODE_P,'P',0x19,0,"P"},
    {SDL_SCANCODE_Q,'Q',0x10,0,"Q"},{SDL_SCANCODE_R,'R',0x13,0,"R"},{SDL_SCANCODE_S,'S',0x1F,0,"S"},{SDL_SCANCODE_T,'T',0x14,0,"T"},
    {SDL_SCANCODE_U,'U',0x16,0,"U"},{SDL_SCANCODE_V,'V',0x2F,0,"V"},{SDL_SCANCODE_W,'W',0x11,0,"W"},{SDL_SCANCODE_X,'X',0x2D,0,"X"},
    {SDL_SCANCODE_Y,'Y',0x15,0,"Y"},{SDL_SCANCODE_Z,'Z',0x2C,0,"Z"},
    {SDL_SCANCODE_1,'1',0x02,0,"1"},{SDL_SCANCODE_2,'2',0x03,0,"2"},{SDL_SCANCODE_3,'3',0x04,0,"3"},{SDL_SCANCODE_4,'4',0x05,0,"4"},
    {SDL_SCANCODE_5,'5',0x06,0,"5"},{SDL_SCANCODE_6,'6',0x07,0,"6"},{SDL_SCANCODE_7,'7',0x08,0,"7"},{SDL_SCANCODE_8,'8',0x09,0,"8"},
    {SDL_SCANCODE_9,'9',0x0A,0,"9"},{SDL_SCANCODE_0,'0',0x0B,0,"0"},
    {SDL_SCANCODE_RETURN,0x0D,0x1C,0,"Enter"},{SDL_SCANCODE_ESCAPE,0x1B,0x01,0,"Esc"},{SDL_SCANCODE_BACKSPACE,0x08,0x0E,0,"Backspace"},
    {SDL_SCANCODE_TAB,0x09,0x0F,0,"Tab"},{SDL_SCANCODE_SPACE,0x20,0x39,0,"Space"},{SDL_SCANCODE_MINUS,0xBD,0x0C,0,"-"},
    {SDL_SCANCODE_EQUALS,0xBB,0x0D,0,"="},{SDL_SCANCODE_LEFTBRACKET,0xDB,0x1A,0,"["},{SDL_SCANCODE_RIGHTBRACKET,0xDD,0x1B,0,"]"},
    {SDL_SCANCODE_BACKSLASH,0xDC,0x2B,0,"\\"},{SDL_SCANCODE_SEMICOLON,0xBA,0x27,0,";"},{SDL_SCANCODE_APOSTROPHE,0xDE,0x28,0,"'"},
    {SDL_SCANCODE_GRAVE,0xC0,0x29,0,"`"},{SDL_SCANCODE_COMMA,0xBC,0x33,0,","},{SDL_SCANCODE_PERIOD,0xBE,0x34,0,"."},
    {SDL_SCANCODE_SLASH,0xBF,0x35,0,"/"},{SDL_SCANCODE_CAPSLOCK,0x14,0x3A,0,"Caps Lock"},
    {SDL_SCANCODE_F1,0x70,0x3B,0,"F1"},{SDL_SCANCODE_F2,0x71,0x3C,0,"F2"},{SDL_SCANCODE_F3,0x72,0x3D,0,"F3"},{SDL_SCANCODE_F4,0x73,0x3E,0,"F4"},
    {SDL_SCANCODE_F5,0x74,0x3F,0,"F5"},{SDL_SCANCODE_F6,0x75,0x40,0,"F6"},{SDL_SCANCODE_F7,0x76,0x41,0,"F7"},{SDL_SCANCODE_F8,0x77,0x42,0,"F8"},
    {SDL_SCANCODE_F9,0x78,0x43,0,"F9"},{SDL_SCANCODE_F10,0x79,0x44,0,"F10"},{SDL_SCANCODE_F11,0x7A,0x57,0,"F11"},{SDL_SCANCODE_F12,0x7B,0x58,0,"F12"},
    {SDL_SCANCODE_SCROLLLOCK,0x91,0x46,0,"Scroll Lock"},{SDL_SCANCODE_PAUSE,0x13,0x45,0,"Pause"},
    {SDL_SCANCODE_INSERT,0x2D,0x52,1,"Insert"},{SDL_SCANCODE_HOME,0x24,0x47,1,"Home"},{SDL_SCANCODE_PAGEUP,0x21,0x49,1,"Page Up"},
    {SDL_SCANCODE_DELETE,0x2E,0x53,1,"Delete"},{SDL_SCANCODE_END,0x23,0x4F,1,"End"},{SDL_SCANCODE_PAGEDOWN,0x22,0x51,1,"Page Down"},
    {SDL_SCANCODE_RIGHT,0x27,0x4D,1,"Right"},{SDL_SCANCODE_LEFT,0x25,0x4B,1,"Left"},{SDL_SCANCODE_DOWN,0x28,0x50,1,"Down"},{SDL_SCANCODE_UP,0x26,0x48,1,"Up"},
    {SDL_SCANCODE_NUMLOCKCLEAR,0x90,0x45,1,"Num Lock"},{SDL_SCANCODE_KP_DIVIDE,0x6F,0x35,1,"Num /"},{SDL_SCANCODE_KP_MULTIPLY,0x6A,0x37,0,"Num *"},
    {SDL_SCANCODE_KP_MINUS,0x6D,0x4A,0,"Num -"},{SDL_SCANCODE_KP_PLUS,0x6B,0x4E,0,"Num +"},{SDL_SCANCODE_KP_ENTER,0x0D,0x1C,1,"Num Enter"},
    {SDL_SCANCODE_KP_1,0x61,0x4F,0,"Num 1"},{SDL_SCANCODE_KP_2,0x62,0x50,0,"Num 2"},{SDL_SCANCODE_KP_3,0x63,0x51,0,"Num 3"},
    {SDL_SCANCODE_KP_4,0x64,0x4B,0,"Num 4"},{SDL_SCANCODE_KP_5,0x65,0x4C,0,"Num 5"},{SDL_SCANCODE_KP_6,0x66,0x4D,0,"Num 6"},
    {SDL_SCANCODE_KP_7,0x67,0x47,0,"Num 7"},{SDL_SCANCODE_KP_8,0x68,0x48,0,"Num 8"},{SDL_SCANCODE_KP_9,0x69,0x49,0,"Num 9"},
    {SDL_SCANCODE_KP_0,0x60,0x52,0,"Num 0"},{SDL_SCANCODE_KP_PERIOD,0x6E,0x53,0,"Num Del"},{SDL_SCANCODE_NONUSBACKSLASH,0xE2,0x56,0,"<"},
    {SDL_SCANCODE_LCTRL,0xA2,0x1D,0,"Ctrl"},{SDL_SCANCODE_LSHIFT,0xA0,0x2A,0,"Shift"},{SDL_SCANCODE_LALT,0xA4,0x38,0,"Alt"},
    {SDL_SCANCODE_RCTRL,0xA3,0x1D,1,"Right Ctrl"},{SDL_SCANCODE_RSHIFT,0xA1,0x36,0,"Right Shift"},{SDL_SCANCODE_RALT,0xA5,0x38,1,"Right Alt"},
};
#define KEYTABLE_LEN (sizeof KEYTABLE / sizeof *KEYTABLE)
static const KeyDef *key_by_scancode(SDL_Scancode sc) { for (size_t i = 0; i < KEYTABLE_LEN; i++) if (KEYTABLE[i].sc == sc) return &KEYTABLE[i]; return NULL; }
static const KeyDef *key_by_vk(uint32_t vk) { for (size_t i = 0; i < KEYTABLE_LEN; i++) if (KEYTABLE[i].vk == vk) return &KEYTABLE[i]; return NULL; }
static const KeyDef *key_by_name(const char *name) {
    for (size_t i = 0; i < KEYTABLE_LEN; i++) if (!SDL_strcasecmp(KEYTABLE[i].name, name)) return &KEYTABLE[i];
    return key_by_scancode(SDL_GetScancodeFromName(name));
}
/* generic VK of the left/right modifier keys (the WM_KEYDOWN wParam) */
static uint32_t generic_vk(uint32_t vk) { return vk == 0xA0 || vk == 0xA1 ? 0x10 : vk == 0xA2 || vk == 0xA3 ? 0x11 : vk == 0xA4 || vk == 0xA5 ? 0x12 : vk; }

/* Record a key event and forward it to the focused window */
static void key_event(const KeyDef *t, bool down, bool repeat) {
    uint32_t vk = t->vk, g = generic_vk(vk);
    bool was_down = key_down_state[vk] != 0;
    key_down_state[vk] = down;
    if (down) key_was_pressed[vk] = key_was_pressed[g] = 1;
    if (g == 0x10) key_down_state[g] = key_down_state[0xA0] || key_down_state[0xA1];
    if (g == 0x11) key_down_state[g] = key_down_state[0xA2] || key_down_state[0xA3];
    if (g == 0x12) key_down_state[g] = key_down_state[0xA4] || key_down_state[0xA5];
    bool alt = key_down_state[0x12] != 0;
    uint32_t l = 1u | (uint32_t)t->set1 << 16 | (uint32_t)t->ext << 24 | (alt ? 1u << 29 : 0) | ((was_down || repeat) ? 1u << 30 : 0) | (down ? 0 : 1u << 31);
    uint32_t msg = (alt || g == 0x12 || g == 0x79) ? (down ? WM_SYSKEYDOWN_ : WM_SYSKEYUP_) : (down ? WM_KEYDOWN_ : WM_KEYUP_);
    if (dlg_key(msg, g, l)) return;
    uint32_t target = focus_hwnd ? focus_hwnd : main_hwnd;
    if (target) post_message(target, msg, g, l);
}

/* ---------- testing: duration limit and synthetic input ---------- */
static const char *input_p; static bool input_done, duration_closed;
static Uint32 SDLCALL watchdog(void *ud, SDL_TimerID id, Uint32 interval) {
    (void)ud; (void)id; (void)interval;
    fprintf(stderr, "PIT_DURATION: game did not return to the message loop, forcing exit\n");
    fflush(NULL);
    _exit(4);
}
static void test_hooks(void) {
    static int duration = -2;
    uint64_t t = SDL_GetTicks();
    if (duration == -2) {
        const char *s = SDL_getenv("PIT_DURATION");
        duration = s ? SDL_atoi(s) : -1;
        if (duration >= 0) SDL_AddTimer((Uint32)duration + 8000, watchdog, NULL);
    }
    if (duration >= 0 && t >= (uint64_t)duration) {
        if (!duration_closed) {
            duration_closed = true; log_msg("PIT_DURATION: %d ms elapsed, WM_CLOSE", duration);
            if (main_hwnd) post_message(main_hwnd, WM_CLOSE_, 0, 0); else exit(0);
        } else if (t >= (uint64_t)duration + 5000) { log_msg("PIT_DURATION: game did not close, forcing exit"); exit(0); }
    }
    if (input_done) return;
    if (!input_p) { input_p = SDL_getenv("PIT_INPUT"); if (!input_p) { input_done = true; return; } }
    while (*input_p) {
        char *endp; long ms = SDL_strtol(input_p, &endp, 10);
        if (*endp != ':') { log_msg("PIT_INPUT malformed: %s", input_p); input_done = true; return; }
        if (t < (uint64_t)ms) return;
        const char *o = endp + 1; bool release = false;
        if (*o == '-') { release = true; o++; }
        const char *sep = SDL_strchr(o, ';');
        char name[64]; size_t n = sep ? (size_t)(sep - o) : SDL_strlen(o); if (n > 63) n = 63;
        memcpy(name, o, n); name[n] = 0;
        if (!SDL_strncasecmp(name, "pad.", 4)) {          /* pad.BUTTON: PIT_TEST_PAD virtual controller (game_menu_pad.c) */
            log_msg("PIT_INPUT %llu ms: %s %s", (unsigned long long)t, name, release ? "release" : "press");
            gpad_test_input(name + 4, !release);
            input_p = sep ? sep + 1 : o + n;
            continue;
        }
        if (!SDL_strncasecmp(name, "CLICK", 5) || !SDL_strncasecmp(name, "TIK", 3)) {   /* CLICKx,y: left click at a point of the 640x480 screen ("TIK" = legacy alias) */
            int x = 0, y = 0; SDL_sscanf(name + (name[0] == 'T' || name[0] == 't' ? 3 : 5), "%d,%d", &x, &y);
            log_msg("PIT_INPUT %llu ms: click %d,%d", (unsigned long long)t, x, y);
            dlg_mouse(0, x, y, 0); dlg_mouse(1, x, y, 1); dlg_mouse(2, x, y, 1);
            input_p = sep ? sep + 1 : o + n;
            continue;
        }
        const KeyDef *kd = name[0] == '#' ? key_by_vk((uint32_t)SDL_strtol(name + 1, NULL, 16)) : key_by_name(name);
        if (kd) { log_msg("PIT_INPUT %llu ms: %s %s", (unsigned long long)t, name, release ? "release" : "press"); key_event(kd, !release, false); }
        else log_msg("PIT_INPUT: unknown key '%s'", name);
        input_p = sep ? sep + 1 : o + n;
    }
    input_done = true;
}

/* ---------- SDL events -> Windows messages ---------- */
static void app_activate(bool active) {
    if (!main_hwnd) return;
    win_call(main_hwnd, WM_ACTIVATEAPP_, active, 0);
    win_call(main_hwnd, WM_ACTIVATE_, active ? 1 : 0, 0);
    if (active) { focus_hwnd = main_hwnd; win_call(main_hwnd, WM_SETFOCUS_, 0, 0); }
    else { focus_hwnd = 0; win_call(main_hwnd, WM_KILLFOCUS_, 0, 0); }
}
void events_pump(void) {
    test_hooks();
    game_menu_tick();
    if (!present_ready()) return;
    if (main_hwnd && game_menu_pad_start()) {           /* gamepad Start = Esc (the game opens its quit dialog = pause menu) */
        const KeyDef *k = key_by_vk(0x1B);
        if (k) { key_event(k, true, false); key_event(k, false, false); }
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (main_hwnd) post_message(main_hwnd, WM_CLOSE_, 0, 0);
            break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
            bool down = e.type == SDL_EVENT_KEY_DOWN;
            if (down && e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)) { dlg_alt_cancel(); if (!e.key.repeat) present_toggle_fullscreen(); break; }
            const KeyDef *t = key_by_scancode(e.key.scancode);
            if (t) key_event(t, down, e.key.repeat);
            break;
        }
        case SDL_EVENT_WINDOW_FOCUS_GAINED: if (!test_auto()) app_activate(true); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (!test_auto()) { memset(key_down_state, 0, sizeof key_down_state); app_activate(false); }
            break;
        case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            present_redraw();
            break;
        case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (!main_hwnd) break;
            int x, y;
            bool motion = e.type == SDL_EVENT_MOUSE_MOTION;
            {
                int ux, uy;
                present_map_screen(motion ? e.motion.x : e.button.x, motion ? e.motion.y : e.button.y, &ux, &uy);
                if (dlg_mouse(motion ? 0 : e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? 1 : 2, ux, uy, motion ? 0 : e.button.button)) break;
            }
            if (test_auto()) break;
            present_map_mouse(motion ? e.motion.x : e.button.x, motion ? e.motion.y : e.button.y, &x, &y);
            uint32_t l = (uint32_t)(x & 0xffff) | (uint32_t)(y & 0xffff) << 16;
            if (motion) { post_message(main_hwnd, WM_MOUSEMOVE_, 0, l); break; }
            int b = e.button.button; bool down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            uint32_t vk = b == SDL_BUTTON_LEFT ? 1 : b == SDL_BUTTON_RIGHT ? 2 : b == SDL_BUTTON_MIDDLE ? 4 : 0;
            if (!vk) break;
            key_down_state[vk] = down; if (down) key_was_pressed[vk] = 1;
            uint32_t base = vk == 1 ? 0x201 : vk == 2 ? 0x204 : 0x207;
            post_message(main_hwnd, down ? base : base + 1, 0, l);
            break;
        }
        default: break;
        }
    }
}

/* ---------- window operations ---------- */
/* Call the window procedure: game code, a built-in control, or DefWindowProc */
uint32_t win_call(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l) {
    Window *p = win_get(hwnd);
    if (!p) return 0;
    if (p->proc >= BUILTIN_PROC) return dlg_builtin_proc(p, msg, w, l);
    if (!p->proc) return def_proc(hwnd, msg, w, l);
    uint32_t a[4] = { hwnd, msg, w, l };
    return guest_call(p->proc, 4, a);
}
/* Screen position of the window (its rectangle) */
void win_screen_pos(Window *p, int *x, int *y) {
    int ox = 0, oy = 0;
    for (int d = 0; p && d < 8; d++) {
        ox += p->x; oy += p->y;
        if (!(p->style & 0x40000000u)) break;
        Window *u = win_get(p->parent); if (!u) break;
        ox += u->ix; oy += u->iy; p = u;
    }
    *x = ox; *y = oy;
}
static int client_w(Window *p) { return p->w - 2 * p->ix; }
static int client_h(Window *p) { return p->h_ - p->iy - p->ix; }

void win_destroy(uint32_t hwnd) {
    Window *p = win_get(hwnd); if (!p) return;
    if (!p->is_dialog) log_msg("DestroyWindow %x", hwnd);
    win_call(hwnd, WM_DESTROY_, 0, 0);
    if (!(p = win_get(hwnd))) return;
    p->destroyed = true;
    for (int i = 0; i < p->child_n; i++) win_destroy(p->children[i]);
    for (int i = 0; i < TIMER_MAX; i++) if (timers[i].active && timers[i].hwnd == hwnd) timer_stop(&timers[i]);
    gdi_window_dc_release(hwnd);
    free(p->paint); p->paint = NULL; free(p->image); p->image = NULL; free(p->list); p->list = NULL; free(p->list_data); p->list_data = NULL;
    free(p->extra); p->extra = NULL;
    if (p->is_dialog) dlg_changed();
    if (hwnd == main_hwnd) { present_show(false); main_hwnd = 0; }
    if (hwnd == focus_hwnd) focus_hwnd = 0;
}
static void move_resize(Window *p, int x, int y, int w, int h, bool do_move, bool do_size) {
    bool size_chg = do_size && (w != p->w || h != p->h_), pos_chg = do_move && (x != p->x || y != p->y);
    if (p->page_box) return;                        /* page inside a property sheet: its position is set by the page box */
    if (p->h == main_hwnd) { do_move = false; pos_chg = false; }   /* the main window stays fixed at the center of the screen */
    if (do_move) { p->x = x; p->y = y; }
    if (do_size) { p->w = w; p->h_ = h; }
    if (p->h == main_hwnd && size_chg) { p->x = (SCREEN_W - w) / 2; p->y = (SCREEN_H - h) / 2; }
    if (p->is_dialog) dlg_changed();
    if (size_chg) { win_call(p->h, WM_SIZE_, 0, (uint32_t)(p->w & 0xffff) | (uint32_t)(p->h_ & 0xffff) << 16); p->invalid = true; }
    if (pos_chg) win_call(p->h, WM_MOVE_, 0, (uint32_t)(p->x & 0xffff) | (uint32_t)(p->y & 0xffff) << 16);
}

/* DefWindowProcA(hwnd, msg, wParam, lParam) */
static uint32_t def_proc(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l) {
    Window *p = win_get(hwnd);
    switch (msg) {
    case WM_CLOSE_: win_destroy(hwnd); return 0;
    case WM_PAINT_: if (p) p->invalid = false; return 0;
    case WM_ERASEBKGND_: return 1;
    case WM_NCHITTEST_: return 1;              /* HTCLIENT */
    case WM_SYSKEYDOWN_:
        if (w == 0x73 && (l & (1u << 29))) win_call(hwnd, WM_SYSCOMMAND_, SC_CLOSE_, 0);   /* Alt+F4 */
        return 0;
    case WM_SYSCOMMAND_:
        if ((w & 0xfff0) == SC_CLOSE_) win_call(hwnd, WM_CLOSE_, 0, 0);
        return 0;
    default: return 0;
    }
}
static uint32_t u_DefWindowProcA(void) { return def_proc(ARG(0), ARG(1), ARG(2), ARG(3)); }
/* CallWindowProcA(proc, hwnd, msg, wParam, lParam) */
static uint32_t u_CallWindowProcA(void) {
    uint32_t a[4] = { ARG(1), ARG(2), ARG(3), ARG(4) };
    if (ARG(0) >= BUILTIN_PROC) { Window *p = win_get(a[0]); return p ? dlg_builtin_proc(p, a[1], a[2], a[3]) : 0; }
    if (ARG(0) >= 0x400000u && ARG(0) < THUNK_BASE) return guest_call(ARG(0), 4, a);
    return def_proc(a[0], a[1], a[2], a[3]);
}

/* RegisterClassA(WNDCLASSA*) -> ATOM */
static uint32_t u_RegisterClassA(void) {
    uint32_t wc = ARG(0);
    if (class_count >= CLASS_MAX) return 0;
    WndClass *s = &classes[class_count++];
    uint32_t name = R32(wc + 0x24);
    if (name < 0x10000u) snprintf(s->name, sizeof s->name, "#%u", name); else snprintf(s->name, sizeof s->name, "%s", GS(name));
    s->style = R32(wc); s->proc = R32(wc + 4); s->menu_name = R32(wc + 0x20);
    log_msg("RegisterClassA \"%s\" proc %08x style %x", s->name, s->proc, s->style);
    return 0xC000u + (uint32_t)class_count;
}
static WndClass *class_find(uint32_t name) {
    char b[64];
    if (name < 0x10000u) { if (name >= 0xC001u && name <= 0xC000u + (uint32_t)class_count) return &classes[name - 0xC001u]; snprintf(b, sizeof b, "#%u", name); }
    else snprintf(b, sizeof b, "%s", GS(name));
    for (int i = 0; i < class_count; i++) if (!SDL_strcasecmp(classes[i].name, b)) return &classes[i];
    return NULL;
}
Window *win_new(uint32_t *h) { Window *p = calloc(1, sizeof *p); *h = handle_new(H_WINDOW, p); p->h = *h; return p; }
static int dim_default(uint32_t v, int dflt) { return v == 0x80000000u ? dflt : (int)(int32_t)v; }

/* CreateWindowExA(exStyle, class, name, style, x, y, w, h, parent, menu, instance, param)
 * Returns 0 for unregistered classes (DISPDIB's "DisplayDibWindow", common controls): the game then falls back to windowed mode without DISPDIB. */
static uint32_t u_CreateWindowExA(void) {
    uint32_t class_arg = ARG(1), style = ARG(3);
    WndClass *s = class_find(class_arg);
    const char *title = ARG(2) ? GS(ARG(2)) : "";
    if (!s) {
        log_msg("CreateWindowExA: unregistered class \"%s\" (\"%s\") -> 0", class_arg < 0x10000u ? "#atom" : GS(class_arg), title);
        return 0;
    }
    uint32_t h; Window *p = win_new(&h);
    snprintf(p->wclass, sizeof p->wclass, "%s", s->name);
    p->proc = s->proc; p->style = style; p->exstyle = ARG(0); p->parent = ARG(8);
    p->x = dim_default(ARG(4), 0); p->y = dim_default(ARG(5), 0);
    p->w = dim_default(ARG(6), 320); p->h_ = dim_default(ARG(7), 224);
    if (!(style & 0x40000000u) && !main_hwnd) { p->x = (SCREEN_W - p->w) / 2; p->y = (SCREEN_H - p->h_) / 2; }
    bool is_child = (style & 0x40000000u) != 0;
    if (is_child) p->id = ARG(9); else p->menu = ARG(9) ? ARG(9) : (s->menu_name ? menu_load(s->menu_name) : 0);
    log_msg("CreateWindowExA \"%s\" \"%s\" style %x %d,%d %dx%d -> %x", p->wclass, title, style, p->x, p->y, p->w, p->h_, h);
    if (!is_child && !main_hwnd) { main_hwnd = h; present_init(title); }
    /* WM_CREATE (CREATESTRUCTA lives in guest memory), then WM_SIZE / WM_MOVE */
    uint32_t cs = g_alloc(48);
    W32(cs, ARG(11)); W32(cs + 4, ARG(10)); W32(cs + 8, ARG(9)); W32(cs + 12, ARG(8));
    W32(cs + 16, (uint32_t)p->h_); W32(cs + 20, (uint32_t)p->w); W32(cs + 24, (uint32_t)p->y); W32(cs + 28, (uint32_t)p->x);
    W32(cs + 32, style); W32(cs + 36, ARG(2)); W32(cs + 40, class_arg); W32(cs + 44, ARG(0));
    uint32_t r = win_call(h, WM_CREATE_, 0, cs);
    g_free(cs);
    if (r == 0xffffffffu) { log_msg("WM_CREATE returned -1, window destroyed"); win_destroy(h); return 0; }
    win_call(h, WM_SIZE_, 0, (uint32_t)(p->w & 0xffff) | (uint32_t)(p->h_ & 0xffff) << 16);
    win_call(h, WM_MOVE_, 0, (uint32_t)(p->x & 0xffff) | (uint32_t)(p->y & 0xffff) << 16);
    if (style & 0x10000000u) { p->visible = true; p->invalid = true; if (h == main_hwnd) present_show(true); }
    return h;
}
/* DestroyWindow(hwnd) */
static uint32_t u_DestroyWindow(void) { if (!win_get(ARG(0))) return 0; win_destroy(ARG(0)); return 1; }
/* ShowWindow(hwnd, cmdShow) -> previous visibility; the main window activates when first shown */
static uint32_t u_ShowWindow(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    bool prev = p->visible, show = ARG(1) != 0;   /* SW_HIDE = 0 */
    p->visible = show;
    if (p->is_dialog) { if (show) p->invalid = true; dlg_changed(); dlg_refresh_present(false); }
    if (p->h == main_hwnd) {
        present_show(show);
        if (show && !prev) { p->invalid = true; app_activate(true); }
    }
    return prev;
}
/* UpdateWindow(hwnd): sends WM_PAINT immediately if the window is invalid */
static uint32_t u_UpdateWindow(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    if (p->invalid && p->visible) win_call(p->h, WM_PAINT_, 0, 0);
    return 1;
}
/* SetWindowPos(hwnd, insertAfter, x, y, w, h, flags) */
static uint32_t u_SetWindowPos(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    uint32_t f = ARG(6);
    move_resize(p, (int)ARG(2), (int)ARG(3), (int)ARG(4), (int)ARG(5), !(f & 2), !(f & 1));
    if (f & 0x40) { p->visible = true; if (p->h == main_hwnd) present_show(true); }
    if (f & 0x80) { p->visible = false; if (p->h == main_hwnd) present_show(false); }
    return 1;
}
/* MoveWindow(hwnd, x, y, w, h, repaint) */
static uint32_t u_MoveWindow(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    move_resize(p, (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), true, true);
    return 1;
}
static void rect_write(uint32_t a, int l, int t, int r, int b) { W32(a, (uint32_t)l); W32(a + 4, (uint32_t)t); W32(a + 8, (uint32_t)r); W32(a + 12, (uint32_t)b); }
/* GetWindowRect(hwnd, RECT*) */
static uint32_t u_GetWindowRect(void) {
    Window *p = win_get(ARG(0)); if (!p) { rect_write(ARG(1), 0, 0, 0, 0); return 0; }
    int x, y; win_screen_pos(p, &x, &y);
    rect_write(ARG(1), x, y, x + p->w, y + p->h_); return 1;
}
/* GetClientRect(hwnd, RECT*) */
static uint32_t u_GetClientRect(void) {
    Window *p = win_get(ARG(0)); if (!p) { rect_write(ARG(1), 0, 0, 0, 0); return 0; }
    rect_write(ARG(1), 0, 0, client_w(p), client_h(p)); return 1;
}
/* ClientToScreen(hwnd, POINT*) */
static uint32_t u_ClientToScreen(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    int x, y; win_screen_pos(p, &x, &y); x += p->ix; y += p->iy;
    W32(ARG(1), R32(ARG(1)) + (uint32_t)x); W32(ARG(1) + 4, R32(ARG(1) + 4) + (uint32_t)y); return 1;
}
/* ScreenToClient(hwnd, POINT*) */
static uint32_t u_ScreenToClient(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    int x, y; win_screen_pos(p, &x, &y); x += p->ix; y += p->iy;
    W32(ARG(1), R32(ARG(1)) - (uint32_t)x); W32(ARG(1) + 4, R32(ARG(1) + 4) - (uint32_t)y); return 1;
}
/* AdjustWindowRect(RECT*, style, menu): the rectangle is unchanged in the borderless model */
static uint32_t u_AdjustWindowRect(void) { return 1; }
/* PtInRect(RECT*, POINT) - POINT is passed by value: 2 dwords */
static uint32_t u_PtInRect(void) {
    uint32_t r = ARG(0); int32_t x = (int32_t)ARG(1), y = (int32_t)ARG(2);
    return x >= (int32_t)R32(r) && x < (int32_t)R32(r + 8) && y >= (int32_t)R32(r + 4) && y < (int32_t)R32(r + 12);
}
/* CopyRect(dst, src) */
static uint32_t u_CopyRect(void) { if (!ARG(0) || !ARG(1)) return 0; memmove(G(ARG(0)), G(ARG(1)), 16); return 1; }
/* GWL_/DWL_ index -> internal slot */
static int long_slot(int32_t i) { return i == -4 ? 0 : i == -6 ? 1 : i == -8 ? 2 : i == -12 ? 3 : i == -16 ? 4 : i == -20 ? 5 : i == -21 ? 6 : (i >= 0 && i < 36) ? 7 + i / 4 : -1; }
/* GetWindowLongA(hwnd, i) */
static uint32_t u_GetWindowLongA(void) {
    Window *p = win_get(ARG(0)); int i = long_slot((int32_t)ARG(1)); if (!p || i < 0) return 0;
    if (i == 8 && p->kind == CTL_DIALOG) return p->dlgproc;          /* DWL_DLGPROC */
    switch (i) { case 0: return p->proc; case 1: return 0x400000u; case 2: return p->parent; case 3: return p->id; case 4: return p->style; case 5: return p->exstyle; default: return (uint32_t)p->longs[i]; }
}
/* SetWindowLongA(hwnd, i, value) -> previous value */
static uint32_t u_SetWindowLongA(void) {
    Window *p = win_get(ARG(0)); int i = long_slot((int32_t)ARG(1)); if (!p || i < 0) return 0;
    uint32_t o, v = ARG(2);
    if (i == 8 && p->kind == CTL_DIALOG) { o = p->dlgproc; p->dlgproc = v; return o; }
    switch (i) {
    case 0: o = p->proc; p->proc = v; return o;
    case 4: o = p->style; p->style = v; return o;
    case 5: o = p->exstyle; p->exstyle = v; return o;
    case 1: case 2: case 3: return 0;
    default: o = (uint32_t)p->longs[i]; p->longs[i] = (int32_t)v; return o;
    }
}
/* FindWindowA(class, name): no other instance is running */
static uint32_t u_FindWindowA(void) { return 0; }
/* SetForegroundWindow(hwnd) */
static uint32_t u_SetForegroundWindow(void) { return 1; }
/* GetFocus() */
static uint32_t u_GetFocus(void) { uint32_t f = game_menu_focus(); return f ? f : focus_hwnd; }   /* focus inside dialogs is tracked by the engine; the game menu reports its key box */
/* EnableWindow(hwnd, enable) -> previous "disabled" state */
static uint32_t u_EnableWindow(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    bool prev = p->disabled; p->disabled = ARG(1) == 0;
    if (p->is_dialog) dlg_changed();
    return prev;
}
/* SetCapture(hwnd) -> previous */
static uint32_t u_SetCapture(void) { static uint32_t o; uint32_t r = o; o = ARG(0); return r; }
/* ReleaseCapture() */
static uint32_t u_ReleaseCapture(void) { return 1; }
/* SetCursor(h) -> previous; 0 hides the cursor */
static uint32_t u_SetCursor(void) {
    static uint32_t o; uint32_t r = o; o = ARG(0);
    if (present_ready() && !test_auto()) { if (o) SDL_ShowCursor(); else SDL_HideCursor(); }
    return r;
}
/* LoadCursorA(instance, name) / LoadIconA(instance, name): no content needed, a handle is enough */
static uint32_t u_LoadCursorA(void) { return handle_new(H_CURSOR, NULL); }
static uint32_t u_LoadIconA(void) { return handle_new(H_ICON, NULL); }
/* GetSystemMetrics(i): 640x480 desktop */
static uint32_t u_GetSystemMetrics(void) {
    switch (ARG(0)) {
    case 0: return 640; case 1: return 480;      /* SM_CXSCREEN / SM_CYSCREEN */
    case 4: return 19; case 15: return 19;       /* SM_CYCAPTION, SM_CYMENU */
    case 5: case 6: return 1; case 7: case 8: return 3;
    case 11: case 12: return 32;
    case 32: case 33: return 4;
    default: return 0;
    }
}
/* SystemParametersInfoA(action, param, pv, ini): screen saver queries */
static uint32_t u_SystemParametersInfoA(void) { if (ARG(0) == 0x10 && ARG(2)) W32(ARG(2), 0); return 1; }
/* MessageBeep(type) */
static uint32_t u_MessageBeep(void) { return 1; }
/* WinHelpA(hwnd, file, command, data) */
static uint32_t u_WinHelpA(void) { log_msg("WinHelpA(%s, %x) ignored", ARG(1) ? GS(ARG(1)) : "", ARG(2)); return 1; }

/* ---------- messages ---------- */
static void msg_write(uint32_t a, uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l, uint32_t tick) {
    W32(a, hwnd); W32(a + 4, msg); W32(a + 8, w); W32(a + 12, l); W32(a + 16, tick); W32(a + 20, 0); W32(a + 24, 0);
}
static bool msg_filter(uint32_t hwnd, uint32_t msg, uint32_t flt_hwnd, uint32_t min_msg, uint32_t max_msg) {
    if (flt_hwnd && hwnd != flt_hwnd) return false;
    if ((min_msg || max_msg) && (msg < min_msg || msg > max_msg)) return false;
    return true;
}
/* Next message (posted, WM_QUIT, WM_PAINT, WM_TIMER, in that order) */
static bool msg_get(QMsg *m, uint32_t flt_hwnd, uint32_t min_msg, uint32_t max_msg, bool do_remove) {
    for (int i = 0; i < q_count; i++) {
        QMsg *qm = &queue[(q_head + i) % QUEUE_MAX];
        if (!msg_filter(qm->hwnd, qm->msg, flt_hwnd, min_msg, max_msg)) continue;
        *m = *qm;
        if (do_remove) {
            for (int j = i; j > 0; j--) queue[(q_head + j) % QUEUE_MAX] = queue[(q_head + j - 1) % QUEUE_MAX];
            q_head = (q_head + 1) % QUEUE_MAX; q_count--;
        }
        return true;
    }
    if (quit_requested && msg_filter(0, WM_QUIT_, 0, min_msg, max_msg)) {
        m->hwnd = 0; m->msg = WM_QUIT_; m->w = quit_code; m->l = 0; m->tick = ms_now();
        if (do_remove) quit_requested = false;
        return true;
    }
    Window *a = win_get(main_hwnd);
    uint32_t paint_hwnd = dlg_pending_paint();
    if (paint_hwnd && msg_filter(paint_hwnd, WM_PAINT_, flt_hwnd, min_msg, max_msg)) { m->hwnd = paint_hwnd; m->msg = WM_PAINT_; m->w = m->l = 0; m->tick = ms_now(); return true; }
    if (a && a->invalid && a->visible && msg_filter(main_hwnd, WM_PAINT_, flt_hwnd, min_msg, max_msg)) { m->hwnd = main_hwnd; m->msg = WM_PAINT_; m->w = m->l = 0; m->tick = ms_now(); return true; }
    for (int i = 0; i < TIMER_MAX; i++) {
        TimerSlot *z = &timers[i];
        if (!z->active || !z->pending || !msg_filter(z->hwnd, WM_TIMER_, flt_hwnd, min_msg, max_msg)) continue;
        m->hwnd = z->hwnd; m->msg = WM_TIMER_; m->w = z->id; m->l = z->proc; m->tick = ms_now();
        if (do_remove) z->pending = false;
        return true;
    }
    return false;
}
static uint32_t dispatch(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l) {
    if (msg == WM_TIMER_ && l) { uint32_t a[4] = { hwnd, msg, w, ms_now() }; guest_call(l, 4, a); return 0; }
    if (!hwnd) return 0;
    uint32_t r = win_call(hwnd, msg, w, l);
    if (msg == WM_PAINT_) { Window *p = win_get(hwnd); if (p && p->is_dialog) p->invalid = false; }   /* even if the window procedure never calls BeginPaint */
    return r;
}
/* For modal loops: fetch and dispatch one message (leaves WM_QUIT alone) */
bool pump_one_message(void) {
    QMsg m;
    if (!msg_get(&m, 0, 0, 0, false) || m.msg == WM_QUIT_) return false;
    msg_get(&m, 0, 0, 0, true);
    dispatch(m.hwnd, m.msg, m.w, m.l);
    return true;
}
bool quit_pending(void) { return quit_requested; }
bool key_is_down(uint32_t vk) { return key_down_state[vk & 0xff] != 0; }
/* PeekMessageA(MSG*, hwnd, msgMin, msgMax, removeFlag) */
static uint32_t u_PeekMessageA(void) {
    uint32_t pm = ARG(0), flt_hwnd = ARG(1), min_msg = ARG(2), max_msg = ARG(3);
    timers_pump();
    events_pump();
    QMsg m;
    if (!msg_get(&m, flt_hwnd, min_msg, max_msg, (ARG(4) & 1) != 0)) return 0;
    msg_write(pm, m.hwnd, m.msg, m.w, m.l, m.tick);
    return 1;
}
/* TranslateMessage(MSG*): never generates WM_CHAR (the game does not use it) */
static uint32_t u_TranslateMessage(void) { uint32_t m = R32(ARG(0) + 4); return m == WM_KEYDOWN_ || m == WM_SYSKEYDOWN_; }
/* DispatchMessageA(MSG*): calls the TIMERPROC for WM_TIMER */
static uint32_t u_DispatchMessageA(void) {
    uint32_t pm = ARG(0);
    return dispatch(R32(pm), R32(pm + 4), R32(pm + 8), R32(pm + 12));
}
/* PostMessageA(hwnd, msg, wParam, lParam) - winmm.c also looks this up by name and calls it */
static uint32_t u_PostMessageA(void) {
    if (ARG(0) && !win_get(ARG(0))) return 0;
    post_message(ARG(0), ARG(1), ARG(2), ARG(3)); return 1;
}
/* SendMessageA(hwnd, msg, wParam, lParam): calls the window procedure directly */
static uint32_t u_SendMessageA(void) {
    if (!win_get(ARG(0))) { static int n; if (n++ < 10) log_msg("SendMessageA(%x, %x): no such window", ARG(0), ARG(1)); return 0; }
    return win_call(ARG(0), ARG(1), ARG(2), ARG(3));
}
/* PostQuitMessage(exitCode) */
static uint32_t u_PostQuitMessage(void) { quit_requested = true; quit_code = ARG(0); log_msg("PostQuitMessage(%u)", ARG(0)); return 0; }
/* BeginPaint(hwnd, PAINTSTRUCT*) -> DC; marks the window as valid */
static uint32_t u_BeginPaint(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    uint32_t dc = gdi_window_dc(ARG(0)), ps = ARG(1);
    memset(G(ps), 0, 64);
    W32(ps, dc); rect_write(ps + 8, 0, 0, client_w(p), client_h(p));
    if (p->paint) { memset(p->paint, 0, (size_t)client_w(p) * client_h(p) * 4); dlg_changed(); }
    p->invalid = false;
    return dc;
}
/* EndPaint(hwnd, PAINTSTRUCT*) */
static uint32_t u_EndPaint(void) { return 1; }
/* GetDC(hwnd) */
static uint32_t u_GetDC(void) { return gdi_window_dc(ARG(0)); }
/* ReleaseDC(hwnd, hdc): CS_OWNDC, nothing to release */
static uint32_t u_ReleaseDC(void) { return 1; }

/* SetTimer(hwnd, id, ms, proc) */
static uint32_t u_SetTimer(void) {
    uint32_t hwnd = ARG(0), id = ARG(1);
    TimerSlot *z = NULL;
    if (hwnd) for (int i = 0; i < TIMER_MAX; i++) if (timers[i].active && timers[i].hwnd == hwnd && timers[i].id == id) z = &timers[i];
    if (z) timer_stop(z);
    else for (int i = 0; i < TIMER_MAX; i++) if (!timers[i].active) { z = &timers[i]; break; }
    if (!z) return 0;
    if (!hwnd) id = (uint32_t)(z - timers) + 1;
    z->hwnd = hwnd; z->id = id; z->proc = ARG(3); z->pending = false;
    z->zid = timer_register(ARG(2), 1, timer_fired, z);
    z->active = z->zid > 0;
    return z->active ? id : 0;
}
/* KillTimer(hwnd, id) */
static uint32_t u_KillTimer(void) {
    for (int i = 0; i < TIMER_MAX; i++) if (timers[i].active && timers[i].hwnd == ARG(0) && timers[i].id == ARG(1)) { timer_stop(&timers[i]); return 1; }
    return 0;
}

/* GetAsyncKeyState(vk): bit 15 = currently down, bit 0 = pressed since the last query */
static uint32_t u_GetAsyncKeyState(void) {
    uint32_t vk = ARG(0) & 0xff;
    int m = game_menu_async_key(vk);                  /* title menu open: keys are menu keys; START: a key for the game */
    if (m >= 0) { key_was_pressed[vk] = 0; return m ? 0x8001u : 0; }
    uint32_t r = (key_down_state[vk] || game_menu_pad_vk(vk) ? 0x8000u : 0) | (key_was_pressed[vk] ? 1u : 0);   /* controller: game_menu_pad.c */
    key_was_pressed[vk] = 0;
    return r;
}
/* GetKeyNameTextA(lParam, buffer, size) */
static uint32_t u_GetKeyNameTextA(void) {
    uint32_t l = ARG(0), sc = (l >> 16) & 0xff, ext = (l >> 24) & 1;
    const char *name = NULL;
    for (size_t i = 0; i < KEYTABLE_LEN && !name; i++) if (KEYTABLE[i].set1 == sc && KEYTABLE[i].ext == ext) name = KEYTABLE[i].name;
    for (size_t i = 0; i < KEYTABLE_LEN && !name; i++) if (KEYTABLE[i].set1 == sc) name = KEYTABLE[i].name;
    if (!ARG(2)) return 0;
    if (!name) { M[ARG(1)] = 0; return 0; }
    snprintf((char *)G(ARG(1)), ARG(2), "%s", name);
    return (uint32_t)SDL_strlen((char *)G(ARG(1)));
}

/* ---------- menus (parsed and drawn by window_dialog.c) ---------- */
/* LoadMenuA(instance, name) */
static uint32_t u_LoadMenuA(void) { return menu_load(ARG(1)); }
/* SetMenu(hwnd, menu) */
static uint32_t u_SetMenu(void) { Window *p = win_get(ARG(0)); if (!p) return 0; p->menu = ARG(1); dlg_changed(); return 1; }
/* GetMenu(hwnd) */
static uint32_t u_GetMenu(void) { Window *p = win_get(ARG(0)); return p ? p->menu : 0; }
/* DestroyMenu(menu) */
static uint32_t u_DestroyMenu(void) { if (handle_type(ARG(0)) != H_MENU) return 0; menu_free(ARG(0)); return 1; }
/* DrawMenuBar(hwnd) */
static uint32_t u_DrawMenuBar(void) { dlg_changed(); return 1; }
/* CheckMenuItem(menu, id, flags) -> previous check state or -1 */
static uint32_t u_CheckMenuItem(void) { return (uint32_t)menu_flags(ARG(0), ARG(1), (ARG(2) & 0x400) != 0, 8, (int)ARG(2)); }
/* EnableMenuItem(menu, id, flags) -> previous enable state or -1 */
static uint32_t u_EnableMenuItem(void) { return (uint32_t)menu_flags(ARG(0), ARG(1), (ARG(2) & 0x400) != 0, 3, (int)ARG(2)); }

/* ---------- dialog boxes (engine in window_dialog.c) ---------- */
/* DialogBoxParamA(instance, template, parent, proc, param): modal dialog, returns the EndDialog result */
static uint32_t u_DialogBoxParamA(void) {
    log_msg("DialogBoxParamA(template %x, proc %08x)", ARG(1), ARG(3));
    uint32_t h = dlg_from_template(ARG(1), ARG(2), ARG(3), ARG(4), false);
    if (!h) return 0xffffffffu;
    /* game-style menus: the quit dialog (DialogProc 0x43a940, opened by Esc) becomes the pause menu */
    uint32_t r = ARG(3) == 0x43a940u && game_menu_enabled() ? game_menu_quit_dialog(h) : dlg_run_modal(h);
    log_msg("DialogBoxParamA -> %u", r);
    return r;
}
/* CreateDialogParamA(instance, template, parent, proc, param): modeless dialog */
static uint32_t u_CreateDialogParamA(void) {
    uint32_t h = dlg_from_template(ARG(1), ARG(2), ARG(3), ARG(4), false);
    Window *p = win_get(h);
    if (p && p->visible) dlg_refresh_present(false);
    return h;
}
/* EndDialog(hDlg, result) */
static uint32_t u_EndDialog(void) {
    Window *p = win_get(ARG(0)); if (!p) return 0;
    p->result = (int)ARG(1); p->done = true;
    if (!p->modal) win_destroy(ARG(0));
    return 1;
}
static Window *dlg_child(uint32_t dlg, uint32_t id) {
    Window *p = win_get(dlg); if (!p) return NULL;
    for (int i = 0; i < p->child_n; i++) { Window *c = win_get(p->children[i]); if (c && c->id == id) return c; }
    return NULL;
}
/* GetDlgItem(hDlg, id) */
static uint32_t u_GetDlgItem(void) { Window *c = dlg_child(ARG(0), ARG(1)); return c ? c->h : 0; }
/* GetDlgCtrlID(hwnd) */
static uint32_t u_GetDlgCtrlID(void) { Window *p = win_get(ARG(0)); return p ? p->id : 0; }
/* CheckDlgButton(hDlg, id, state) */
static uint32_t u_CheckDlgButton(void) { Window *c = dlg_child(ARG(0), ARG(1)); if (!c) return 0; win_call(c->h, 0xf1, ARG(2), 0); return 1; }
/* IsDlgButtonChecked(hDlg, id) */
static uint32_t u_IsDlgButtonChecked(void) { Window *c = dlg_child(ARG(0), ARG(1)); return c ? win_call(c->h, 0xf0, 0, 0) : 0; }
/* CheckRadioButton(hDlg, first, last, checked) */
static uint32_t u_CheckRadioButton(void) {
    for (uint32_t k = ARG(1); k <= ARG(2) && k - ARG(1) < 256; k++) { Window *c = dlg_child(ARG(0), k); if (c) win_call(c->h, 0xf1, k == ARG(3), 0); }
    return 1;
}
/* SendDlgItemMessageA(hDlg, id, msg, wParam, lParam) */
static uint32_t u_SendDlgItemMessageA(void) { Window *c = dlg_child(ARG(0), ARG(1)); return c ? win_call(c->h, ARG(2), ARG(3), ARG(4)) : 0; }

/* MessageBoxA(hwnd, text, caption, type): log + stderr; returns IDOK (IDYES for yes/no questions) */
static uint32_t u_MessageBoxA(void) {
    const char *m = ARG(1) ? GS(ARG(1)) : "", *b = ARG(2) ? GS(ARG(2)) : "";
    log_msg("MessageBoxA [%s] %s (type %x)", b, m, ARG(3));
    fprintf(stderr, "MessageBox [%s] %s\n", b, m);
    uint32_t kind = ARG(3) & 0xf;
    return kind == 3 || kind == 4 ? 6 : 1;
}

/* ---------- resources ---------- */
/* LoadStringA(instance, id, buffer, size): RT_STRING blocks (groups of 16 length-prefixed UTF-16 strings) */
static uint32_t u_LoadStringA(void) {
    uint32_t id = ARG(1), buf = ARG(2), n = ARG(3), size;
    if (!n) return 0;
    M[buf] = 0;
    uint32_t a = resource_find(RT_STRING_, id / 16 + 1, &size);
    if (!a) { log_msg("LoadStringA(%u): not found", id); return 0; }
    for (uint32_t i = 0; i < id % 16; i++) a += 2 + 2u * R16(a);
    uint32_t l = R16(a), k = 0;
    for (; k < l && k + 1 < n; k++) { uint16_t c = R16(a + 2 + 2 * k); M[buf + k] = (uint8_t)(c < 256 ? c : '?'); }
    M[buf + k] = 0;
    return k;
}
/* LoadBitmapA(instance, name) */
static uint32_t u_LoadBitmapA(void) {
    uint32_t size, a = resource_find(RT_BITMAP_, ARG(1), &size);
    if (!a) { log_msg("LoadBitmapA: not found"); return 0; }
    return gdi_bitmap_from_dib(a);
}

const ApiEntry API_USER32[] = {
    { "USER32", "AdjustWindowRect", 12, u_AdjustWindowRect },
    { "USER32", "BeginPaint", 8, u_BeginPaint },
    { "USER32", "CallWindowProcA", 20, u_CallWindowProcA },
    { "USER32", "CheckDlgButton", 12, u_CheckDlgButton },
    { "USER32", "CheckMenuItem", 12, u_CheckMenuItem },
    { "USER32", "CheckRadioButton", 16, u_CheckRadioButton },
    { "USER32", "ClientToScreen", 8, u_ClientToScreen },
    { "USER32", "CopyRect", 8, u_CopyRect },
    { "USER32", "CreateDialogParamA", 20, u_CreateDialogParamA },
    { "USER32", "CreateWindowExA", 48, u_CreateWindowExA },
    { "USER32", "DefWindowProcA", 16, u_DefWindowProcA },
    { "USER32", "DestroyMenu", 4, u_DestroyMenu },
    { "USER32", "DestroyWindow", 4, u_DestroyWindow },
    { "USER32", "DialogBoxParamA", 20, u_DialogBoxParamA },
    { "USER32", "DispatchMessageA", 4, u_DispatchMessageA },
    { "USER32", "DrawMenuBar", 4, u_DrawMenuBar },
    { "USER32", "EnableMenuItem", 12, u_EnableMenuItem },
    { "USER32", "EnableWindow", 8, u_EnableWindow },
    { "USER32", "EndDialog", 8, u_EndDialog },
    { "USER32", "EndPaint", 8, u_EndPaint },
    { "USER32", "FindWindowA", 8, u_FindWindowA },
    { "USER32", "GetAsyncKeyState", 4, u_GetAsyncKeyState },
    { "USER32", "GetClientRect", 8, u_GetClientRect },
    { "USER32", "GetDC", 4, u_GetDC },
    { "USER32", "GetDlgCtrlID", 4, u_GetDlgCtrlID },
    { "USER32", "GetDlgItem", 8, u_GetDlgItem },
    { "USER32", "GetFocus", 0, u_GetFocus },
    { "USER32", "GetKeyNameTextA", 12, u_GetKeyNameTextA },
    { "USER32", "GetMenu", 4, u_GetMenu },
    { "USER32", "GetSystemMetrics", 4, u_GetSystemMetrics },
    { "USER32", "GetWindowLongA", 8, u_GetWindowLongA },
    { "USER32", "GetWindowRect", 8, u_GetWindowRect },
    { "USER32", "IsDlgButtonChecked", 8, u_IsDlgButtonChecked },
    { "USER32", "KillTimer", 8, u_KillTimer },
    { "USER32", "LoadBitmapA", 8, u_LoadBitmapA },
    { "USER32", "LoadCursorA", 8, u_LoadCursorA },
    { "USER32", "LoadIconA", 8, u_LoadIconA },
    { "USER32", "LoadMenuA", 8, u_LoadMenuA },
    { "USER32", "LoadStringA", 16, u_LoadStringA },
    { "USER32", "MessageBeep", 4, u_MessageBeep },
    { "USER32", "MessageBoxA", 16, u_MessageBoxA },
    { "USER32", "MoveWindow", 24, u_MoveWindow },
    { "USER32", "PeekMessageA", 20, u_PeekMessageA },
    { "USER32", "PostMessageA", 16, u_PostMessageA },
    { "USER32", "PostQuitMessage", 4, u_PostQuitMessage },
    { "USER32", "PtInRect", 12, u_PtInRect },
    { "USER32", "RegisterClassA", 4, u_RegisterClassA },
    { "USER32", "ReleaseCapture", 0, u_ReleaseCapture },
    { "USER32", "ReleaseDC", 8, u_ReleaseDC },
    { "USER32", "ScreenToClient", 8, u_ScreenToClient },
    { "USER32", "SendDlgItemMessageA", 20, u_SendDlgItemMessageA },
    { "USER32", "SendMessageA", 16, u_SendMessageA },
    { "USER32", "SetCapture", 4, u_SetCapture },
    { "USER32", "SetCursor", 4, u_SetCursor },
    { "USER32", "SetForegroundWindow", 4, u_SetForegroundWindow },
    { "USER32", "SetMenu", 8, u_SetMenu },
    { "USER32", "SetTimer", 16, u_SetTimer },
    { "USER32", "SetWindowLongA", 12, u_SetWindowLongA },
    { "USER32", "SetWindowPos", 28, u_SetWindowPos },
    { "USER32", "ShowWindow", 8, u_ShowWindow },
    { "USER32", "SystemParametersInfoA", 16, u_SystemParametersInfoA },
    { "USER32", "TranslateMessage", 4, u_TranslateMessage },
    { "USER32", "UpdateWindow", 4, u_UpdateWindow },
    { "USER32", "WinHelpA", 16, u_WinHelpA },
    {0}
};
