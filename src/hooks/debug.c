/* Xibalba - developer hooks.
 *   PIT_START_LEVEL=n   the first gameplay level the game loads (normally 0, Ceiba Jungle) becomes level n
 *                       (level numbers: see NOTLAR.md / the name table at 0x46f0a0). For screenshots and tests only:
 *                       the game's progress state is not adjusted.
 *   PIT_SWEEP=px        move the camera over the whole level, row by row, px (1..7) pixels a frame, with the game's
 *                       own scroll routines; the player stays where the level starts.
 *   PIT_SWEEP_WIDEN=n   with it: 4:3 until the camera has moved n steps, then 16:9 (as if switched in the menu)
 *   PIT_SPRITE_LOG=file write every sprite drawn in every frame (for tools/popin.py).
 */
#include "hooks.h"
#include "../compat/common.h"
#include "../compat/window.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>


/* sub_446450(level): loads a level (LEVELnn.PH) */
uint32_t dbg_level_load(uint32_t eip) {
    (void)eip;
    static int start = -2;
    if (start == -2) { const char *e = getenv("PIT_START_LEVEL"); start = e ? atoi(e) : -1; }
    if (start >= 0 && R32(R.esp + 4) == 0) { W32(R.esp + 4, (uint32_t)start); start = -1; }
    return HOOK_CONTINUE;
}

/* sub_404714: moves the camera after the player, once per game step */
uint32_t dbg_camera(uint32_t eip) {
    (void)eip;
    static int speed = -1, dir, rows, down, still, last; static uint32_t level = ~0u;
    if (speed < 0) { const char *e = getenv("PIT_SWEEP"); speed = e ? atoi(e) : 0; }
    if (!speed) return HOOK_CONTINUE;
    static int widen = -2;
    if (widen == -2) { const char *e = getenv("PIT_SWEEP_WIDEN"); widen = e ? atoi(e) : -1; }
    if (widen >= 0 && widen-- == 0) { setting_set_int("widescreen", 1); present_apply_display_settings(); log_msg("sweep: now 16:9"); }
    int x = R16(0x4658b4), y = R16(0x4658b6);
    if (level != R32(0x451a2c)) {
        level = R32(0x451a2c); dir = 0; rows = 0; still = 0; last = -1;
        log_msg("sweep: level %u, camera %d,%d, limits %d..%d, bottom %d", level, x, y, R16(0x465b09), R16(0x465b0b), R16(0x465b0d));
    }
    if (rows < 0) { uint32_t back = R32(R.esp); R.esp += 4; return back; }      /* done: stay */
    static int most, tiles; int used = (int)(0x464bf0u - R32(0x462850u)) / 4, t = 0;
    for (uint32_t a = 0x4627c7u; a < 0x462847u; a++) t += R8(a) != 0;
    if (used > most) log_msg("sweep: %d objects at a time", most = used);
    if (t > tiles) log_msg("sweep: %d sprite cells in use at a time", tiles = t);
    W8(0x465e64, 0); W16(0x465c54, 0); W32(0x460180, (uint32_t)speed);
    if (dir == 0) {                                       /* first to the top */
        if (y > 0) return 0x404f75u;
        dir = 1; last = -1;
    }
    if (down > 0) {
        down -= speed;
        if (y == last) { if (++still > 2) { log_msg("sweep: done, %d rows", rows); rows = -1; } } else still = 0;
        last = y;
        if (down <= 0) { down = 0; last = -1; }
        return 0x40503eu;
    }
    if (x == last) {
        if (++still > 2) { log_msg("sweep: row %d at %d ends at %d", rows++, y, x); dir = -dir; down = 160; still = 0; last = -1; }
    } else still = 0;
    if (!down) last = x;
    return dir > 0 ? 0x404ea2u : 0x404dcbu;
}

static FILE *sprites; static unsigned frame;
static bool sprite_log(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("PIT_SPRITE_LOG"); sprites = e ? fopen(e, "w") : NULL; on = sprites != NULL; }
    return on;
}
void dbg_frame(int left, int right) {
    if (!sprite_log()) return;
    fprintf(sprites, "F %u %u %d %d %d %d %d\n", ++frame, R32(0x451a2c), (int)R32(0x46fb68), (int)R32(0x46fb6c), left, right,
            (int)(0x464bf0u - R32(0x462850u)) / 4);          /* objects in use, of 72 */
}
/* ebp = sprite (+0 x, +4 y, +8 set), esi = frame (+0 width, +4 height, +8 x offset, +12 y offset) */
void dbg_sprite(bool flipped_x) {
    if (!sprite_log()) return;
    char name[9]; uint32_t n = R32(R32(R.ebp + 8) + 4);
    for (int i = 0; i < 8; i++) { uint8_t c = R8(n + (uint32_t)i); name[i] = (char)(c > 32 && c < 127 ? c : '_'); }
    name[8] = 0;
    int x = (int)R32(R.ebp), ox = (int)R32(R.esi + 8), w = (int)R32(R.esi);
    int x0 = flipped_x ? x - ox - w : x + ox, y0 = (int)R32(R.ebp + 4) + (int)R32(R.esi + 12);
    fprintf(sprites, "%d %d %d %d %d %s\n", x0, y0, w, (int)R32(R.esi + 4), x, name);
}

/* sub_40454e, no room in the sprite memory: the object goes back to the map */
uint32_t dbg_no_room(uint32_t eip) {
    if (sprite_log()) log_msg("no room (%s): camera %d,%d object at %d,%d", eip == 0x4046f3u ? "sprite cells" : "objects",
        R16(0x4658b4), R16(0x4658b6), eip == 0x4046f3u ? R16(R32(0x4601b4)) : 0, eip == 0x4046f3u ? R16(R32(0x4601b4) + 4) : 0);
    return HOOK_CONTINUE;
}
