/* Xibalba - the language the player sees (game texts and our menus).
 *
 * The original game has four languages (registry Option_Language -> [0x46ed00]: 0 English, 1 French, 2 Italian,
 * 3 Spanish), but they only change its Windows side (menus, dialogs, message boxes); the texts drawn inside the
 * game are English in all four. Xibalba adds Turkish and translates the in-game texts too.
 *
 * settings.ini "language" = en | fr | it | es | tr. When it is not set, the game's own choice is followed; on the
 * very first start (no choice anywhere yet) a Turkish system starts in Turkish. Choosing en/fr/it/es also sets the
 * game's own option (game_menu.c), Turkish keeps the game on English for its Windows side and we replace those
 * texts ourselves.
 */
#include "common.h"
#include <SDL3/SDL.h>

static const char *const CODES[LANG_COUNT] = { "en", "fr", "it", "es", "tr" };

int xb_lang(void) {
    const char *s = setting_get("language", "");
    for (int i = 0; i < LANG_COUNT; i++) if (!SDL_strcasecmp(s, CODES[i])) return i;
    uint32_t g = R32(0x46ed00u);
    return g <= 3 ? (int)g : LANG_EN;
}
const char *xb_lang_code(int lang) { return lang >= 0 && lang < LANG_COUNT ? CODES[lang] : "en"; }

/* first start: no settings.ini choice yet and the system prefers Turkish */
void xb_lang_first_start(void) {
    if (*setting_get("language", "")) return;
    int n = 0; SDL_Locale **l = SDL_GetPreferredLocales(&n);
    bool tr = l && n > 0 && l[0] && !SDL_strcasecmp(l[0]->language, "tr");
    SDL_free(l);
    if (tr) setting_set("language", "tr");
}
