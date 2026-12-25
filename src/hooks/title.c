/* Title screen hooks: while Xibalba's start menu is open over the title screen, the game must not start its
 * attract demo and must not draw the blinking "PRESS ANY KEY TO START" under the menu. The title frame counter
 * [0x45190c] keeps running, so the title animation (the walking jaguar) continues. */
#include "hooks.h"
#include "../compat/game_menu.h"

/* sub_443ff0, 0x444b43: reached when the title counter passed 0x5a0 — the attract demo is about to start
 * (level check, then counting to 3 and PostMessage 0x658). Skip to the function's normal continuation 0x444be4. */
uint32_t title_no_demo(uint32_t eip) {
    (void)eip;
    return game_menu_title_open() ? 0x444be4u : HOOK_CONTINUE;
}

/* sub_443ff0, 0x444b03: a key was pressed on the title screen and the game is about to start a new game. Before the
 * start menu is up (the logo is still falling) that would skip the menu and replace the saved progress without asking:
 * open the menu instead and continue at 0x444b33. A start chosen in the menu goes on. */
uint32_t title_key(uint32_t eip) {
    (void)eip;
    if (!game_menu_title_key()) return HOOK_CONTINUE;
    W32(0x4517f8u, 0); W32(0x46fb50u, 0);
    return 0x444b33u;
}

/* sub_442960 (entry): the shell's game-font text drawer ("PRESS ANY KEY TO START", "DEMONSTRATION").
 * Plain `ret` (caller cleans the stack): emulate the return when the start menu is open. */
uint32_t ws_hud_text(uint32_t eip);       /* widescreen.c: shared hook address */
uint32_t text_shell_draw(uint32_t eip);   /* text_strings.c: draws translations itself (else 0) */
uint32_t title_no_text(uint32_t eip) {
    if (game_menu_title_open()) return POP();
    uint32_t r = ws_hud_text(eip);
    return r ? r : text_shell_draw(eip);
}

/* pause(on) (sub_445250), 0x445274: the original refuses to pause in the Simon rooms (levels 11-13) — the falling
 * ceiling keeps coming while the Esc dialog (now Xibalba's pause menu) covers the screen, and the player dies in the
 * menu. A pause menu that does not pause is worse than an easier puzzle: skip that check (continue at 0x44528c). */
uint32_t pause_in_simon_rooms(uint32_t eip) {
    (void)eip;
    return 0x44528cu;
}

