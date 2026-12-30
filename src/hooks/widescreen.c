/* Xibalba - widescreen (setting "widescreen": 0 = original 4:3, 1 = 16:9, 2 = 16:10).
 *
 * How the game draws a frame (sub_443ff0, once per presented frame):
 *   - It copies the game's scroll values into drawing-only copies: plane A camera [0x46fb68]/[0x46fb6c],
 *     plane B (parallax) [0x46fb70]/[0x46fb74]. Game logic keeps its own (0x450504/0x450508, 0x450f94/0x450f98).
 *   - Origin of the visible screen in the 448x256 8-bit DIB: [0x4504f4] = bits + 9*448 + (camA & 7).
 *     Sprite cull window: [0x46fb68] .. [0x450530] = camA + 320 (x), [0x46fb6c] .. [0x450f9c] = camY + 224 (y).
 *   - Plane B: sub_436534 (by level: tile plane that wraps, forest bitmap with line scroll, waterfall strips).
 *     Plane A: sub_436fb4 (tile plane clamped to the map; high-priority tiles are queued and drawn after the
 *     sprites by sub_436b00). Both draw 41 tile columns (328 px) and 29 tile rows.
 *   - Sprites: sub_442a40 / sub_443120 walk the display list and call the RLE blitter sub_438140
 *     (screen x = world x - camA; no horizontal clipping). HUD: sub_443300 (digits sub_4387c0, text sub_442960).
 *   - sub_443ef0 BitBlts the 320x224 rectangle at (camA & 7, 9) to the window.
 *
 * Widescreen = a wider view of V pixels (424 for 16:9, 384 for 16:10 with the original pixel aspect):
 *   - The drawing camera moves left by `left` pixels (both planes), so the visible screen starts `left` pixels
 *     earlier; the planes draw more tile columns; the cull window grows by left + right.
 *   - At the ends of a level the view does not go past the map: the extra pixels move to the other side.
 *     A level narrower than V (or a fixed screen) keeps 4:3 content; the presenter adds black bars.
 *   - Sprites are clipped to the visible width (the buffer is only 448 wide, so big sprites would wrap).
 *   - HUD: items on the right half of the original screen are moved to the new right edge.
 * Gameplay is unchanged: only the drawing copies of the camera are touched.
 */
#include "hooks.h"
#include "../compat/window.h"
#include <stdlib.h>
#include <string.h>

void log_msg(const char *fmt, ...);
void dbg_frame(int left, int right);      /* src/hooks/debug.c */
void dbg_sprite(bool flipped_x);

#define CAM_A_X   0x46fb68u
#define CAM_B_X   0x46fb70u
#define ORIGIN    0x4504f4u
#define CULL_X    0x450530u
#define LEVEL     0x451a2cu
#define PLANE_A   0x450fc4u
#define HAS_A     0x450fccu
#define COLUMNS   0x46b1f0u
#define FULLSCR   0x46dffcu       /* DISPDIB full-screen mode (not used by Xibalba) */

static int left, right, columns = 41;   /* this frame: extra pixels on each side, tile columns per plane row */
static bool hud;                  /* inside sub_443300 */
static int32_t sprite_x;          /* screen x of the current sprite's first pixel (sub_438140) */
static bool extend_left;          /* current sprite is drawn out to the left edge of the view (see ws_sprite_place) */

static int ws_extra(void) { return left + right; }
static bool ws_on(void) { return ws_extra() > 0; }

/* How far plane B moves when the camera is at x, by level (the game's own formulas, sub_4436d0, table 0x443e8c).
 * 0 = the backdrop does not follow the camera (it stands still or scrolls by itself). */
static int32_t plane_b_follow(uint32_t level, int32_t x) {
    switch (level) {
    case 0: case 5: case 7:            return x >> 1;   /* forests, ruins */
    case 2:                            return x >> 2;   /* mine */
    case 1: case 6: case 18: case 9:   return x;        /* waterfalls (strips tied to the map), 9 with its own drift */
    case 21:                           return x * 8 / 7; /* intro: the vines in front */
    default:                           return 0;
    }
}

/* How far the view reaches past the original 320 pixels on each side when the game's camera is at cam. */
static void view_at(int32_t cam, int *l, int *r) {
    *l = *r = 0;
    int extra = present_view_width() - 320;      /* can change at run time (menu) */
    uint32_t level = R32(LEVEL);
    /* single screens: continue, title, the Simon rooms (11-13, 320 pixels wide, the plane would repeat), Atari 2600 */
    bool fixed_screen = level == 0x0e || level == 0x0f || (level >= 0x0b && level <= 0x0d) || level == 0x14;
    if (extra <= 0 || fixed_screen || R32(FULLSCR)) return;
    /* the second scene of the ending has its own, 320 pixels wide map (sub_436fb4) */
    uint32_t plane = level == 0x16 && R8(0x456049u) ? 0x4504f0u : PLANE_A;
    int32_t map_w = R32(HAS_A) ? (int32_t)R32(R32(plane)) * 8 : 0x7fffffff;
    int32_t room_left = cam, room_right = map_w - 320 - cam;      /* map pixels beyond the 4:3 view */
    if (room_left < 0) room_left = 0;
    if (room_right < 0) room_right = 0;
    *l = extra / 2;
    if (*l > room_left) *l = room_left;
    *r = extra - *l;
    if (*r > room_right) { *r = room_right; *l = extra - *r; if (*l > room_left) *l = room_left; }
}

/* sub_443ff0, after the camera copies: choose this frame's view and shift the drawing camera */
uint32_t ws_frame_camera(uint32_t eip) {
    (void)eip;
    int32_t cam = (int32_t)R32(CAM_A_X);
    uint32_t level = R32(LEVEL);
    view_at(cam, &left, &right);
    if (ws_on()) {
        W32(CAM_A_X, R32(CAM_A_X) - (uint32_t)left);
        /* Plane B belongs to the view that is really shown. Near the end of a level the wide view stops earlier than
         * the game's camera; the backdrop must stop with it, so it is taken for a camera in the middle of the view. */
        int32_t half = ws_extra() / 2, middle = cam - left + half;
        W32(CAM_B_X, R32(CAM_B_X) + (uint32_t)(plane_b_follow(level, middle) - plane_b_follow(level, cam) - half));
    }
    if (getenv("PIT_DEBUG_CAMERA")) log_msg("camera level %u game %d/%d drawn %d/%d view %d+%d", level, (int)R32(0x450504u),
        (int)R32(0x450f94u), (int)R32(CAM_A_X), (int)R32(CAM_B_X), left, right);
    dbg_frame(left, right);
    columns = (320 + ws_extra() + 14) / 8;        /* enough for the view plus 7 pixels of fine scroll */
    present_set_extent(left, right);
    return HOOK_CONTINUE;
}

/* sub_443ff0, after [0x450530] = camA + 320: widen the sprite cull window */
uint32_t ws_frame_cull(uint32_t eip) {
    (void)eip;
    W32(CULL_X, R32(CULL_X) + (uint32_t)ws_extra());
    return HOOK_CONTINUE;
}

/* mov [0x46b1f0], 0x29: tile columns per row */
uint32_t ws_plane_columns(uint32_t eip) {
    if (!ws_on()) return HOOK_CONTINUE;
    W32(COLUMNS, (uint32_t)columns);
    (void)eip;
    return HOOK_SKIP;
}

/* add edi, 0xcb8 / lea edi, [edi + 0xcb8]: from the end of a tile row to the start of the next (8 lines down) */
uint32_t ws_plane_row_advance(uint32_t eip) {
    if (!ws_on()) return HOOK_CONTINUE;
    uint32_t a = R.edi, b = 8u * 0x1c0u - 8u * (uint32_t)columns;
    R.edi = a + b;
    if (R8(eip) != 0x8d) FSET(F_ADD, 4, a, b, R.edi);   /* add sets flags, lea does not */
    return HOOK_SKIP;
}

/* plane A (clamped): [0x46b1f4] = map words skipped after a drawn row (width*2 - 2*41) */
uint32_t ws_planeA_map_stride(uint32_t eip) {
    (void)eip;
    if (ws_on()) W32(0x46b1f4u, R32(0x46b1f4u) - 2u * (uint32_t)(columns - 41));
    return HOOK_CONTINUE;
}

/* plane A (clamped): cmp eax, ecx with ecx = map width*8 - 320 -> clamp to map width*8 - view */
uint32_t ws_planeA_clamp(uint32_t eip) {
    (void)eip;
    if (ws_on()) R.ecx -= (uint32_t)ws_extra();
    return HOOK_CONTINUE;
}

/* plane A (clamped, full-screen mode only): add esi, 0x52 = skip one map row of 41 words */
uint32_t ws_planeA_skip_row(uint32_t eip) {
    (void)eip;
    if (!ws_on()) return HOOK_CONTINUE;
    uint32_t a = R.esi, b = 2u * (uint32_t)columns;
    R.esi = a + b; FSET(F_ADD, 4, a, b, R.esi);
    return HOOK_SKIP;
}

/* no plane A in this level: clear the visible screen (320x224 originally) */
uint32_t ws_planeA_clear(uint32_t eip) {
    (void)eip;
    if (!ws_on()) return HOOK_CONTINUE;
    uint32_t edi = R32(ORIGIN);
    for (int y = 0; y < 224; y++, edi += 0x1c0u) memset(M + edi, 0, (size_t)(320 + ws_extra()));
    return 0x437598u;               /* pop registers, ret */
}

/* plane B of the forest levels (0, 5): a bitmap [0x450f90] of width [0x450940] with a line scroll table
 * (0x450fd0, one signed byte per line when [0x46fb08], else one value); same as 0x43682c..0x436995, any width */
uint32_t ws_bitmap_plane(uint32_t eip) {
    (void)eip;
    if (!ws_on()) return HOOK_CONTINUE;
    uint32_t w = R32(0x450940u), h = R32(0x450944u), y = R32(0x46fb74u);
    if (!w) return HOOK_CONTINUE;
    uint32_t edi = R32(ORIGIN), src = R32(0x450f90u) + y * w, table = 0x450fd0u;
    int rows = 0x6a;
    if (R32(LEVEL) != 0x0e) { rows = 0xe0; if (y + 0xe0u >= h) rows -= (int)(y + 0xe0u - h); }
    uint32_t step = R32(0x46fb08u) ? 1u : 0u;
    if (R32(FULLSCR) && !R32(0x453188u)) { rows -= 16; edi += 0xe00u; }
    int n = 320 + ws_extra();
    for (; rows > 0; rows--, src += w, edi += 0x1c0u) {
        int32_t s = ((int32_t)(int8_t)R8(table) + (int32_t)R32(CAM_B_X)) % (int32_t)w;
        table += step;
        if (s < 0) s += (int32_t)w;
        for (int i = 0; i < n; i++) { M[edi + (uint32_t)i] = M[src + (uint32_t)s]; if (++s == (int32_t)w) s = 0; }
    }
    return 0x436904u;               /* pop registers, ret */
}

/* sub_438140 after the cull test: remember the screen x where the sprite's rows start.
 * esi = frame header (+0 width, +8 x offset), ebp = sprite (+0 world x). Flipped variants draw leftwards. */
uint32_t ws_sprite_place(uint32_t eip) {
    dbg_sprite(eip == 0x4384a1u || eip == 0x4386a8u);
    if (!ws_on()) return HOOK_CONTINUE;
    int32_t x = (int32_t)R32(R.ebp), ox = (int32_t)R32(R.esi + 8), cam = (int32_t)R32(CAM_A_X);
    bool flipped_x = eip == 0x4384a1u || eip == 0x4386a8u;
    sprite_x = (flipped_x ? x - ox : x + ox) - cam;
    /* The intro's long shadow ("fxishado", Harry's father off-screen) is drawn from the left edge of the 4:3 screen:
     * its art starts with a blunt end there. In the wider view its rows are continued to the new left edge. */
    uint32_t name = R32(R32(R.ebp + 8) + 4);
    extend_left = !flipped_x && sprite_x > 0 && memcmp(M + name, "fxishado", 8) == 0;
    return HOOK_CONTINUE;
}

/* sub_438140 row loop: the whole RLE blit in C, clipped to the visible width.
 * Bytes: 0x80+n = n-0x7f literal pixels, <0x7e = skip, 0x7e = end, 0x7f = next row. ebx = rows left. */
uint32_t ws_sprite_blit(uint32_t eip) {
    if (!ws_on()) return HOOK_CONTINUE;
    int dir = (eip == 0x43850au || eip == 0x438711u) ? -1 : 1;
    int32_t row_step = (eip == 0x438616u || eip == 0x438711u) ? -0x1c0 : 0x1c0;
    int32_t width = 320 + ws_extra();
    uint32_t edi = R.edi, esi = R.esi, rows = R.ebx, row = edi;
    int32_t x = sprite_x;
    bool row_start = true;
    for (;;) {
        uint8_t c = R8(esi++);
        if (row_start && extend_left && dir == 1) {   /* row starts at (or within 3 pixels of) column 0: repeat its first pixel */
            int32_t gap = c < 4 ? c : 0;
            uint8_t lit = gap ? R8(esi) : c;
            if (lit & 0x80) {
                uint8_t px = M[esi + (gap ? 1u : 0u)];
                for (int32_t i = -gap; i < sprite_x; i++) if (sprite_x - 1 - i < width) M[row - 1u - (uint32_t)i] = px;
            }
        }
        row_start = false;
        if (c & 0x80) {
            for (int n = c - 0x7f; n > 0; n--, esi++, edi += (uint32_t)dir, x += dir)
                if (x >= 0 && x < width) M[edi] = M[esi];
        } else if (c < 0x7e) {
            edi += (uint32_t)(dir * c); x += dir * c;
        } else if (c == 0x7e) {
            break;
        } else {
            row += (uint32_t)row_step; edi = row; x = sprite_x; row_start = true;
            if (--rows == 0) break;
        }
    }
    R.edi = edi; R.esi = esi; R.ebx = rows; R.ecx = 0;
    return 0x438780u;               /* common exit of sub_438140 */
}

/* HUD (sub_443300): items right of the original centre move to the new right edge */
uint32_t ws_hud_begin(uint32_t eip) { (void)eip; hud = true; return HOOK_CONTINUE; }
uint32_t ws_hud_end(uint32_t eip) { (void)eip; hud = false; return HOOK_CONTINUE; }

/* sub_438140 entry: HUD sprites are placed in world coordinates (camera + offset) */
uint32_t ws_hud_sprite(uint32_t eip) {
    (void)eip;
    if (!hud || !ws_on()) return HOOK_CONTINUE;
    uint32_t sprite = R32(R.esp + 4);
    if ((int32_t)(R32(sprite) - R32(CAM_A_X)) >= 160) W32(sprite, R32(sprite) + (uint32_t)ws_extra());
    return HOOK_CONTINUE;
}

/* sub_4387c0(x, y, image, frame): HUD digits in screen coordinates */
uint32_t ws_hud_digit(uint32_t eip) {
    (void)eip;
    if (!hud || !ws_on()) return HOOK_CONTINUE;
    if ((int32_t)R32(R.esp + 4) >= 160) W32(R.esp + 4, R32(R.esp + 4) + (uint32_t)ws_extra());
    return HOOK_CONTINUE;
}

/* sub_442960(x, y, text): centred HUD text ("DEMONSTRATION") stays centred */
uint32_t ws_hud_text(uint32_t eip) {
    (void)eip;
    if (!hud || !ws_on()) return HOOK_CONTINUE;
    W32(R.esp + 4, R32(R.esp + 4) + (uint32_t)(ws_extra() / 2));
    return HOOK_CONTINUE;
}

/* plane B of the waterfall levels (1, 6, 18): 16-pixel strips, each with its own vertical scroll (sub_436701).
 * The game builds the strip table for 320 pixels (sub_4436d0 at 0x4439c4.. -> 0x450fd0: source column, then one
 * scroll value per strip, -1 = empty strip); here it is rebuilt with the same formulas for the wider view. */
uint32_t ws_strip_plane(uint32_t eip) {
    (void)eip;
    if (!ws_on()) return HOOK_CONTINUE;
    static uint32_t scroll;                   /* one dword of guest memory for sub_436701's [ebx] */
    if (!scroll && !(scroll = g_alloc(16))) return HOOK_CONTINUE;
    uint32_t x = R32(CAM_A_X), plane = R32(0x450f90u), level = R32(LEVEL), src;
    if (level == 1) src = plane + 0x14u + ((x >= 0x80u && x < 0x390u) ? ((x - 0x80u) & 0xfffffff3u) >> 2 : 0u);
    else src = plane + 0x18u + ((x & 0xf0u) >> 2);
    uint32_t fine = R32(CAM_B_X) & 0xfu, edi = R32(ORIGIN) - fine;
    int strips = (320 + ws_extra() + (int)fine + 15) / 16;  /* just enough: the 448-wide buffer wraps */
    for (int i = 0; i < strips; i++) {
        uint32_t col = (x & 0xfffffff0u) + 16u * (uint32_t)i, v;
        if (level == 1) v = (col >= 0x80u && col < 0x380u) ? (R32(0x450008u + (col >> 2)) & 0x1ff0000u) >> 16 : 0xffffffffu;
        else v = (R32(0x450028u + ((col & 0x70u) >> 2)) & 0x1ff0000u) >> 16;
        W32(scroll, v);
        R.ebx = scroll; R.esi = src + 4u * (uint32_t)i; R.edi = edi + 16u * (uint32_t)i;
        guest_call(0x436701u, 0, NULL);       /* draws one strip; registers are restored afterwards */
    }
    return 0x4366f9u;               /* pop registers, ret */
}

/* water ripple of levels 6 and 18 (sub_437ba0): every line below the water surface is rotated by a table value;
 * same as 0x437be3..0x437c85 with the wider line */
uint32_t ws_water_ripple(uint32_t eip) {
    (void)eip;
    if (!ws_on()) return HOOK_CONTINUE;
    int32_t rows = (int32_t)R.ebp, w = 320 + ws_extra();
    uint32_t idx = R32(0x4513d0u), line = R32(ORIGIN) + (uint32_t)((0xe0 - rows) * 0x1c0);
    uint8_t tmp[448];
    for (; rows > 0; rows--, line += 0x1c0u) {
        int32_t d = (int32_t)R32(0x455090u + idx * 4u);
        if (d) {
            d %= w; if (d < 0) d += w;        /* rotate right by d */
            memcpy(tmp, M + line, (size_t)w);
            for (int i = 0; i < w; i++) M[line + (uint32_t)((i + d) % w)] = tmp[i];
        }
        idx++;
        if (R32(0x455090u + idx * 4u) == 0x8000u) idx = 0;
    }
    return 0x437c8bu;               /* pop registers, ret */
}

/* ---- objects at the edges of the wide view ----
 * The level's objects lie in columns of 16 pixels. When the camera enters a new column, the game creates the objects of
 * one column outside the 4:3 screen (sub_403fa0 left, sub_404016 right; sub_404269 / sub_4042fe a row above or below;
 * sub_405114 the whole surroundings at the start), and objects far enough outside are put back (sub_424ec4). In the wide
 * view these places are inside the picture, so they move outwards with its edges, in whole columns. With 4:3 nothing changes. */
static int start_l, start_r; static bool starting;       /* sub_405114 moves the camera variable itself */

static bool plain;               /* the second look, at the game's own distance */

static void object_margin(int *l, int *r) {
    if (plain) { *l = *r = 0; return; }
    if (starting) { *l = start_l; *r = start_r; return; }
    view_at((int16_t)R16(0x4658b4u), l, r);
    *l = (*l + 15) & ~15; *r = (*r + 15) & ~15;
}
static int made_width;           /* the view the surroundings were created for */
/* sub_404714, the camera step: when the player has just switched to a wider view in the middle of a level, the game goes
 * over the surroundings once more; what is already there is not created twice (its place on the map is empty). */
uint32_t dbg_camera(uint32_t eip);
uint32_t ws_camera_step(uint32_t eip) {
    int width = present_view_width();
    if (made_width && width > made_width) { made_width = width; R.esp -= 4; W32(R.esp, eip); return 0x405114u; }
    made_width = width;
    return dbg_camera(eip);
}
#define VALUE 0x460180u          /* the game's scratch word the distance is worked out in */

uint32_t ws_objects_start(uint32_t eip) {                /* sub_405114: 33 columns from camera - 112 */
    (void)eip;
    made_width = present_view_width();
    object_margin(&start_l, &start_r);
    starting = true;
    return HOOK_CONTINUE;
}
uint32_t ws_objects_start_count(uint32_t eip) {          /* mov [0x46019c], 0x20 */
    (void)eip;
    W16(0x46019cu, (uint16_t)(0x20 + (start_l + start_r) / 16));
    return HOOK_SKIP;
}
uint32_t ws_objects_start_end(uint32_t eip) { (void)eip; starting = false; return HOOK_CONTINUE; }

/* sub_403fa0, sub_404016: a new column on the left / right. Some objects stay only when the player is in the right place
 * at that moment and otherwise go back to the map at once: the leopards of the Lost City of Copan, the bosses of Ceiba
 * Jungle and the Tikal Ruins. The wide view asks them too early, and a column it already holds is not looked at again.
 * So the game also looks at the column where it would have looked in 4:3; what is there already is not created twice. */
uint32_t ws_objects_column(uint32_t eip) {
    if (plain) { plain = false; return HOOK_CONTINUE; }  /* back from the second look: now the wide one */
    int l, r; object_margin(&l, &r);
    if (starting || l + r == 0) return HOOK_CONTINUE;
    plain = true;
    R.esp -= 4; W32(R.esp, eip);
    return HOOK_CONTINUE;
}

uint32_t ws_objects_left(uint32_t eip) {                 /* before sub [0x460180], 0x40 */
    (void)eip;
    int l, r; object_margin(&l, &r);
    W16(VALUE, (uint16_t)(R16(VALUE) - l));
    return HOOK_CONTINUE;
}
uint32_t ws_objects_right(uint32_t eip) {                /* before add [0x460180], 0x160 */
    (void)eip;
    int l, r; object_margin(&l, &r);
    W16(VALUE, (uint16_t)(R16(VALUE) + r));
    return HOOK_CONTINUE;
}
uint32_t ws_objects_row(uint32_t eip) {                  /* mov [0x46019c], 0x1c: 29 columns of a row */
    (void)eip;
    int l, r; object_margin(&l, &r);
    W32(0x46019cu, (uint32_t)(0x1c + (l + r) / 16));
    return HOOK_SKIP;
}
/* Distance from the camera, before the test against the left limit: inside the extra part of the view it counts as the
 * nearest pixel of the 4:3 screen, and what lies further out is that much nearer.
 * The game has room for 72 objects. The wide view holds a few more of them; where it gets tight (one place in level 9),
 * they are put back 80 pixels outside the picture instead of 120, still further out than where they are created. */
#define OBJECTS_USED ((int)(0x464bf0u - R32(0x462850u)) / 4)
uint32_t ws_object_far(uint32_t eip) {
    (void)eip;
    int l, r; object_margin(&l, &r);
    int32_t d = (int16_t)R16(VALUE), tight = l + r && OBJECTS_USED >= 58 ? 40 : 0;
    if (d < 0) d = d < -l ? d + l - tight : 0; else if (d >= 320) d = d >= 320 + r ? d - r + tight : 319;
    W16(VALUE, (uint16_t)d);
    return HOOK_CONTINUE;
}
/* sub_424f40 (a little outside the screen) decides more than one thing; only the thrown object that is removed there follows the view */
uint32_t ws_thrown_far(uint32_t eip) { return R32(R.esp) == 0x40645au ? ws_object_far(eip) : HOOK_CONTINUE; }

/* ---- tiles drawn after the sprites ----
 * sub_436fb4 queues them at 0x46b25c, 6 bytes each, room for 1260: enough for 41 x 29 tiles, not for the wide view
 * (54 x 29). The bytes after the queue hold its own pointer, so the game crashed where most of the picture is such tiles. */
static uint32_t queue;
uint32_t ws_queue_reset(uint32_t eip) {                  /* mov [0x46cfe4], 0x46b25c */
    (void)eip;
    if (!queue) queue = g_alloc(6u * 64u * 32u);
    W32(0x46cfe4u, queue);
    return HOOK_SKIP;
}
uint32_t ws_queue_end(uint32_t eip) {                    /* sub_436b00: cmp esi, 0x46b25c / je */
    (void)eip;
    return R.esi == queue || R.esi == 0x46b25cu ? 0x436b24u : 0x436b15u;
}

/* ---- the two leopards of the Lost City of Copan (sub_41c4c2, type 0x8c) ----
 * The fight takes for granted that both are there; with one, the health display of the other reads a wild pointer. */
#define LEOPARD 0x8c
static bool leopard_on_map(void) {                       /* one that has not been created yet */
    uint32_t map = R32(0x4504e4u);
    for (uint32_t col = 0; col < R16(0x465b0bu) / 16u + 32u; col++) {
        uint32_t list = (uint32_t)(R8(map + 4 + 2 * col) << 8 | R8(map + 5 + 2 * col));
        if (!list) continue;
        for (uint32_t e = map + list, n = 0; n < 128 && R8(e) != 0xff; e += 2, n++) {
            uint32_t def = R8(e + 1) ? R32(0x4678c4u + 4u * R8(e + 1)) : 0;
            if (def && R8(def) == LEOPARD) return true;
        }
    }
    return false;
}
uint32_t boss_leopards_start(uint32_t eip) {             /* 41c697: the fight starts */
    (void)eip;
    int here = 0;
    for (uint32_t o = R32(0x462848u), n = 0; o != 0xffffffffu && n < 72; o = R32(o + 0x18), n++) here += R8(o + 8) == LEOPARD;
    return here < 2 && leopard_on_map() ? 0x41c97du : HOOK_CONTINUE;      /* wait for the second one */
}
uint32_t boss_health_none(uint32_t eip) {                /* 41031c: a health display without a boss of its own */
    (void)eip;
    return R32(LEVEL) == 3 ? 0x4104b5u : HOOK_CONTINUE;  /* the second leopard is gone: keep it hidden */
}
