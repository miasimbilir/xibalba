/* Pitfall recomp - shared contract of the compatibility layer.
 *
 * ARCHITECTURE (ask the lead before changing it):
 *  - SINGLE THREADED. In the original game the timeSetEvent callback ran on its own thread; here, due
 *    callbacks run inside timers_pump(), called whenever game code enters Windows
 *    (PeekMessage/GetMessage/Sleep/...). Critical sections are no-ops.
 *  - Callbacks into game code go through guest_call() only (it preserves the registers).
 *  - SDL3: video + events belong to USER32/GDI32 (SDL_InitSubSystem(SDL_INIT_VIDEO)),
 *    audio + gamepad belong to WINMM/WAIL32 (SDL_INIT_AUDIO | SDL_INIT_GAMEPAD).
 *  - Files: the game asks for paths like "D:\ASSETS\LEVEL01.PH"; map_game_path() maps them to the real
 *    file under GAME_DIR (case-insensitive). CD music: CDAUDIO_DIR/trackNN.wav.
 *  - Handles (HWND, HDC, HBITMAP, files...): small integers via handle_new(type, pointer).
 */
#ifndef PIT_COMMON_H
#define PIT_COMMON_H
#include "../runtime/api.h"
#include <stdbool.h>
#include <stdio.h>

/* ---- handles (common.c) ---- */
enum { H_NONE, H_FILE, H_WINDOW, H_DC, H_BITMAP, H_PALETTE, H_MENU, H_FONT, H_BRUSH, H_PEN, H_CURSOR, H_ICON,
       H_EVENT, H_LIBRARY, H_REGKEY, H_TIMER, H_PROCESS, H_GLOBAL, H_OTHER };
uint32_t handle_new(int type, void *data);      /* starts at 0x1000, never returns 0 */
void    *handle_data(uint32_t h, int type);      /* NULL if the type does not match */
int      handle_type(uint32_t h);
void     handle_free(uint32_t h);

/* ---- file paths (common.c) ---- */
extern char CDAUDIO_DIR[1024];
bool map_game_path(const char *game_path, char *real_path, size_t n);   /* false if not found, but still writes a path */
/* Small text files that must survive a crash or power cut: written next to the target as "<path>.tmp", then put in its
 * place in one step. save_file_open returns NULL if it cannot write; save_file_close returns false if anything failed
 * (the old file is then still there, untouched). */
FILE *save_file_open(const char *path);
bool  save_file_close(FILE *f, const char *path);
extern char REGISTRY_FILE[1024];   /* ini file standing in for the registry (owned by ADVAPI32) */

/* ---- resources: .rsrc inside PITFALL.EXE (resources.c) ---- */
/* type/name: integer id (<0x10000) or the address of a string in game memory. On success returns the data address + size. */
uint32_t resource_find(uint32_t type, uint32_t name, uint32_t *size);
#define RT_CURSOR_ 1
#define RT_BITMAP_ 2
#define RT_ICON_ 3
#define RT_MENU_ 4
#define RT_DIALOG_ 5
#define RT_STRING_ 6
#define RT_RCDATA_ 10
#define RT_GROUP_CURSOR_ 12
#define RT_GROUP_ICON_ 14

/* ---- cross-layer calls ---- */
void timers_pump(void);        /* WINMM: run due timeSetEvent/SetTimer callbacks */
void events_pump(void);           /* USER32: move SDL events into the window message queue */
void audio_pump(void);                /* WAIL32: feed audio buffers (if needed) */
uint32_t ms_now(void);            /* WINMM: same clock as timeGetTime (common.c) */
/* Shared timer table (winmm.c): USER32 SetTimer/KillTimer use it; fn is called inside timers_pump */
typedef void (*timer_fn)(void *ctx);
int  timer_register(uint32_t interval_ms, int periodic, timer_fn fn, void *ctx);   /* returns an id (>0) */
void timer_remove(int id);
/* Xibalba's own settings: {data}/saves/settings.ini (settings.c). PIT_SET_<key> env var overrides for one run. */
const char *setting_get(const char *key, const char *def);
/* lang.c: the language the player sees; LANG_DE and LANG_TR are Xibalba's own (the game has EN/FR/IT/ES, on its Windows side only) */
enum { LANG_EN, LANG_FR, LANG_IT, LANG_ES, LANG_DE, LANG_TR, LANG_COUNT };
#define LANG_IS_OWN(l) ((l) >= LANG_DE)   /* the game stays on English underneath, we replace its Windows-side texts */
int  xb_lang(void);
const char *xb_lang_code(int lang);
void xb_lang_first_start(void);   /* start-up: sync the game's own language option */
/* hooks/text_strings.c (generated from the files in lang): a translation as UTF-8 with \n \t \\ decoded, or NULL */
const char *lang_text(int lang, const char *key);
int  setting_get_int(const char *key, int def);
void setting_set(const char *key, const char *value);
void setting_set_int(const char *key, int value);
/* Host-side message into the window queue (user32.c): same as PostMessageA */
void post_message(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l);
void port_out_compat(uint32_t port, uint32_t v, int sz);   /* GDI32/DISPDIB: VGA palette ports 3c8/3c9 */
uint32_t port_in_compat(uint32_t port, int sz);            /* 3da: vertical retrace bit */

/* Headless testing (DX-Ball style): PIT_AUTO=1 hidden window, PIT_DURATION=ms then exit,
 * PIT_CAPTURE=folder frame dump, PIT_INPUT="ms:KEY;..." fake input. Owners: USER32/GDI32. */
#endif
