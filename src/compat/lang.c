/* Xibalba - the language the player sees (game texts and our menus).
 *
 * The original game has four languages (registry Option_Language -> [0x46ed00]: 0 English, 1 French, 2 Italian,
 * 3 Spanish), but they only change its Windows side (menus, dialogs, message boxes); the texts drawn inside the
 * game are English in all four. Xibalba adds German and Turkish and translates the in-game texts too.
 *
 * settings.ini "language" = auto | en | fr | it | es | de | tr. "auto" (the default) follows the system language: a German,
 * Turkish, French, Italian or Spanish system plays in that language, any other in English. Choosing a language in the game's
 * options writes it here. At start-up the game's own language option (registry Option_Language) is set to match,
 * so its Windows-side texts follow too; German and Turkish keep the game on English underneath and we replace those texts.
 */
#include "common.h"
#include <SDL3/SDL.h>

static const char *const CODES[LANG_COUNT] = { "en", "fr", "it", "es", "de", "tr" };

static int system_lang(void) {
    static int cached = -1;
    if (cached >= 0) return cached;
    cached = LANG_EN;
    if (SDL_getenv("PIT_AUTO")) return cached;                        /* automated test runs: English unless set */
    int n = 0; SDL_Locale **l = SDL_GetPreferredLocales(&n);
    for (int i = 0; l && i < n && l[i] && cached == LANG_EN; i++) {
        for (int k = LANG_FR; k < LANG_COUNT; k++) if (!SDL_strcasecmp(l[i]->language, CODES[k])) { cached = k; break; }
        if (!SDL_strcasecmp(l[i]->language, "en")) break;          /* English preferred before any of ours */
    }
    SDL_free(l);
    return cached;
}
int xb_lang(void) {
    const char *s = setting_get("language", "auto");
    for (int i = 0; i < LANG_COUNT; i++) if (!SDL_strcasecmp(s, CODES[i])) return i;
    return system_lang();
}
const char *xb_lang_code(int lang) { return lang >= 0 && lang < LANG_COUNT ? CODES[lang] : "en"; }

/* start-up: the game's own language option follows ours (read by the game right after this) */
void registry_set_dword(const char *key, const char *name, uint32_t v);   /* advapi32.c */
void xb_lang_first_start(void) {
    int l = xb_lang();
    registry_set_dword("HKLM\\Software\\Activision\\Pitfall", "Option_Language", LANG_IS_OWN(l) ? 0u : (uint32_t)l);
}
