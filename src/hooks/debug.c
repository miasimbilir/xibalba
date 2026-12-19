/* Xibalba - developer hooks.
 *   PIT_START_LEVEL=n   the first gameplay level the game loads (normally 0, Ceiba Jungle) becomes level n
 *                       (level numbers: see NOTLAR.md / the name table at 0x46f0a0). For screenshots and tests only:
 *                       the game's progress state is not adjusted.
 */
#include "hooks.h"
#include <stdlib.h>

/* sub_446450(level): loads a level (LEVELnn.PH) */
uint32_t dbg_level_load(uint32_t eip) {
    (void)eip;
    static int start = -2;
    if (start == -2) { const char *e = getenv("PIT_START_LEVEL"); start = e ? atoi(e) : -1; }
    if (start >= 0 && R32(R.esp + 4) == 0) { W32(R.esp + 4, (uint32_t)start); start = -1; }
    return HOOK_CONTINUE;
}
