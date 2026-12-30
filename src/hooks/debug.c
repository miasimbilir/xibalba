/* Xibalba - developer hooks.
 *   PIT_START_LEVEL=n   the first gameplay level the game loads (normally 0, Ceiba Jungle) becomes level n
 *                       (level numbers: see NOTLAR.md / the name table at 0x46f0a0). For screenshots and tests only:
 *                       the game's progress state is not adjusted.
 *   PIT_SWEEP=px        move the camera over the whole level, row by row, px (1..7) pixels a frame, with the game's
 *                       own scroll routines; the player stays where the level starts.
 *   PIT_SWEEP_WIDEN=n   with it: 4:3 until the camera has moved n steps, then 16:9 (as if switched in the menu)
 *   PIT_FLY="x,y;x,y"   carry the player over these map positions (6 pixels a step), then let go (x = -n: wait
 *                       n steps). Boss tests.
 *   PIT_WATCH=type,...  log the objects of these types whenever one comes or goes
 *   PIT_HURT=type       a boss of this type loses health by itself once its fight has started
 *   PIT_SPRITE_LOG=file write every sprite drawn in every frame (for tools/popin.py).
 */
#include "hooks.h"
#include "../compat/common.h"
#include "../compat/window.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* sub_446450(level): loads a level (LEVELnn.PH) */
uint32_t dbg_level_load(uint32_t eip) {
    (void)eip;
    static int start = -2;
    if (start == -2) { const char *e = getenv("PIT_START_LEVEL"); start = e ? atoi(e) : -1; }
    if (start >= 0 && R32(R.esp + 4) == 0) { W32(R.esp + 4, (uint32_t)start); start = -1; }
    return HOOK_CONTINUE;
}

/* PIT_WATCH=type,type: logs the objects of these types whenever one comes or goes */
static void watch(void) {
    static int types[8], n = -1; static uint32_t was;
    if (n < 0) { n = 0; const char *e = getenv("PIT_WATCH"); while (e && n < 8) { types[n++] = (int)strtol(e, NULL, 0); e = strchr(e, ','); if (e) e++; } }
    if (!n) return;
    static uint32_t level = ~0u;
    if (level != R32(0x451a2c)) {                         /* where the level's map has them */
        level = R32(0x451a2c); uint32_t map = R32(0x4504e4);
        for (int col = 0; col < 1024; col++) {
            uint32_t at = map + 4 + 2 * (uint32_t)col; int off = R8(at) << 8 | R8(at + 1);
            if (!off) continue;
            if (off > 0x7fff || (col && off < 4)) break;
            for (uint32_t e = map + (uint32_t)off, k = 0; k < 64 && R8(e) != 0xff; e += 2, k++) {
                uint32_t def = R8(e + 1) ? R32(0x4678c4 + 4u * R8(e + 1)) : 0;
                if (def) for (int i = 0; i < n; i++) if (R8(def) == types[i])
                    log_msg("watch: map has type %02x (entry %02x column %d row %d) at %d,%d", types[i], R8(e + 1), col, R8(e), col * 16 + 0x18 + (int16_t)R16(def + 10), R8(e) * 16 - 16 + (int16_t)R16(def + 12));
            }
        }
    }
    uint32_t now = 0; int count = 0;
    for (uint32_t o = R32(0x462848); o >= 0x462854 && o < 0x464ad4 && count < 80; o = R32(o + 0x18), count++)
        for (int i = 0; i < n; i++) if (R8(o + 8) == types[i]) now = now * 31 + o * 7 + R8(o + 9);
    if (now == was) return;
    was = now;
    log_msg("watch: camera %d,%d player %d,%d, %d objects", R16(0x4658b4), R16(0x4658b6), R16(0x465b0f), R16(0x465b13), (int)(0x464bf0u - R32(0x462850u)) / 4);
    for (uint32_t o = R32(0x462848); o >= 0x462854 && o < 0x464ad4 && count-- > 0; o = R32(o + 0x18))
        for (int i = 0; i < n; i++) if (R8(o + 8) == types[i])
            log_msg("watch:   %06x type %02x state %02x at %d,%d  parts %x %x %x of %x", o, types[i], R8(o + 9), (int16_t)R16(o), (int16_t)R16(o + 4), R32(o + 0x32), R32(o + 0x36), R32(o + 0x60), R32(o + 0x50));
}

/* PIT_HURT=type: these objects lose health all the time (0x6a counts the damage of a boss) */
static void hurt(void) {
    static int type = -1; static unsigned step;
    if (type < 0) { const char *e = getenv("PIT_HURT"); type = e ? (int)strtol(e, NULL, 0) : 0; }
    if (!type) return;
    int n = 0;
    if (++step % 8 == 0)
        for (uint32_t o = R32(0x462848); o >= 0x462854 && o < 0x464ad4 && n < 72; o = R32(o + 0x18), n++)
            if (R8(o + 8) == type && R8(0x466507)) {
                uint32_t at = type == 0x69 ? R32(o + 0x64) + 0x6a : o + (type == 0x9e ? 0x6c : 0x6a);
                if (at > 0x462854) W16(at, (uint16_t)(R16(at) + 6));
            }
}

/* carries the player (x at 0x465b0f, y at 0x465b13) from point to point */
static void fly(void) {
    static const char *at; static bool first = true; static int tx, ty, x, y, wait; static bool going;
    if (wait > 0) { wait--; return; }
    if (first) { first = false; at = getenv("PIT_FLY"); }
    if (!going) {
        if (!at || sscanf(at, "%d,%d", &tx, &ty) != 2) return;
        going = true; at = strchr(at, ';'); if (at) at++;
        if (tx < 0) { wait = -tx; going = false; return; }
        x = (int16_t)R16(0x465b0f); y = (int16_t)R16(0x465b13);
        log_msg("fly: from %d,%d to %d,%d", R16(0x465b0f), R16(0x465b13), tx, ty);
    }
    int dx = tx - x, dy = ty - y;
    int most = dx ? 6 : 14;                                /* straight down: as fast as a fall */
    x += dx > 6 ? 6 : dx < -6 ? -6 : dx; y += dy > most ? most : dy < -6 ? -6 : dy;
    W16(0x465b0f, (uint16_t)x); W16(0x465b13, (uint16_t)y);
    if (x == tx && y == ty) { going = false; log_msg("fly: at %d,%d, camera %d,%d, %d objects", x, y, R16(0x4658b4), R16(0x4658b6), (int)(0x464bf0u - R32(0x462850u)) / 4); }
}

/* sub_404714: moves the camera after the player, once per game step */
uint32_t dbg_camera(uint32_t eip) {
    (void)eip;
    watch(); hurt(); fly();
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
