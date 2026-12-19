/* Xibalba - "continue where you left off".
 *
 * The original game has no saves. Every time a gameplay level starts, the state the game carries from level to level
 * is written to {saves}/continue.ini; CONTINUE on the title menu starts a new game through the game's own level
 * command (the same path as LEVEL SELECT) and puts that state back before the level loads.
 *
 * The carried state is exactly what the game's new-game routine sub_4324c6 resets: score, lives, gold, the three
 * weapons and their counts, continues and a few flags. Restoring it right after that routine ran (at the level
 * loader's entry) is therefore the same as having played up to that level.
 */
#include "hooks.h"
#include <SDL3/SDL.h>
#include <stdbool.h>

void log_msg(const char *fmt, ...);
const char *saves_dir(void);      /* compat/kernel32.c, ends with a separator */
uint32_t dbg_level_load(uint32_t eip);

typedef struct { uint32_t addr; int size; const char *key; } Field;
static const Field FIELDS[] = {
    { 0x46653bu, 4, "score" },      { 0x466527u, 1, "lives" },     { 0x466526u, 1, "gold" },
    { 0x466528u, 1, "stones" },     { 0x466529u, 1, "boomerangs" }, { 0x46652au, 1, "dynamite" },
    { 0x46650bu, 1, "weapon" },     { 0x465ae3u, 1, "continues" },
    /* flags the new-game routine clears as well */
    { 0x465b39u, 1, "flag_465b39" }, { 0x465b19u, 1, "flag_465b19" }, { 0x46fa00u, 4, "flag_46fa00" },
    { 0x46b178u, 4, "flag_46b178" }, { 0x465896u, 1, "flag_465896" }, { 0x466504u, 1, "flag_466504" },
    { 0x46a884u, 2, "flag_46a884" }, { 0x46a886u, 2, "flag_46a886" }, { 0x46a888u, 2, "flag_46a888" },
    { 0x466524u, 1, "flag_466524" }, { 0x466525u, 1, "flag_466525" },
};
#define NFIELDS ((int)(sizeof FIELDS / sizeof FIELDS[0]))

#define ADDR_LEVEL 0x451a2cu
#define ADDR_GAME  0x46fb54u      /* >= 0x800: a real game, below: the attract demo */

/* levels worth continuing from: the eleven main levels and the three extra ones (16 ruins3, 17 temple3,
 * 18 waterfal). Not the Simon rooms, the continue screen, the title, the map, the 2600 game or the intro. */
static bool continuable(uint32_t lv) { return lv <= 10 || (lv >= 16 && lv <= 18); }

static void save_path(char *o, size_t n) { SDL_snprintf(o, n, "%scontinue.ini", saves_dir()); }

typedef struct { bool ok; uint32_t level; uint32_t v[NFIELDS]; } Save;
static Save loaded; static bool loaded_tried;

static bool read_save(Save *s) {
    char path[1200]; save_path(path, sizeof path);
    size_t n = 0; char *text = (char *)SDL_LoadFile(path, &n);
    SDL_zerop(s);
    if (!text) return false;
    bool have_level = false; int have = 0;
    char *save_ptr = NULL;
    for (char *line = SDL_strtok_r(text, "\r\n", &save_ptr); line; line = SDL_strtok_r(NULL, "\r\n", &save_ptr)) {
        char *eq = SDL_strchr(line, '='); if (!eq) continue;
        *eq = 0; uint32_t val = (uint32_t)SDL_strtoul(eq + 1, NULL, 0);
        if (!SDL_strcmp(line, "level")) { s->level = val; have_level = true; continue; }
        for (int i = 0; i < NFIELDS; i++) if (!SDL_strcmp(line, FIELDS[i].key)) { s->v[i] = val; have++; }
    }
    SDL_free(text);
    s->ok = have_level && have == NFIELDS && continuable(s->level);
    return s->ok;
}
static void write_save(uint32_t level) {
    char path[1200]; save_path(path, sizeof path);
    SDL_IOStream *f = SDL_IOFromFile(path, "w"); if (!f) { log_msg("continue: cannot write %s", path); return; }
    SDL_IOprintf(f, "; Xibalba - state at the start of the last level reached (CONTINUE on the title menu)\nlevel=%u\n", level);
    for (int i = 0; i < NFIELDS; i++) {
        uint32_t a = FIELDS[i].addr, v = FIELDS[i].size == 4 ? R32(a) : FIELDS[i].size == 2 ? R16(a) : R8(a);
        SDL_IOprintf(f, "%s=%u\n", FIELDS[i].key, v);
        loaded.v[i] = v;
    }
    SDL_CloseIO(f);
    loaded.ok = true; loaded.level = level; loaded_tried = true;
    log_msg("continue: saved at the start of level %u (score %u, lives %u)", level, R32(0x46653bu), R8(0x466527u));
}

bool progress_have_save(void) {
    if (!loaded_tried) { loaded_tried = true; read_save(&loaded); }
    return loaded.ok;
}
static bool continue_armed;
/* the menu arms this, then sends the game's "level 1" command (WM_COMMAND 40001) */
void progress_continue_arm(void) { continue_armed = progress_have_save(); }

/* sub_446450(level): the level loader */
uint32_t progress_level_load(uint32_t eip) {
    dbg_level_load(eip);                                   /* PIT_START_LEVEL (developer switch) */
    uint32_t level = R32(R.esp + 4);
    if (continue_armed) {
        continue_armed = false;
        W32(R.esp + 4, loaded.level);
        for (int i = 0; i < NFIELDS; i++) {
            uint32_t a = FIELDS[i].addr, v = loaded.v[i];
            if (FIELDS[i].size == 4) W32(a, v); else if (FIELDS[i].size == 2) W16(a, v); else W8(a, v);
        }
        log_msg("continue: level %u restored (score %u, lives %u)", loaded.level, loaded.v[0], loaded.v[1]);
        return HOOK_CONTINUE;
    }
    if (continuable(level) && R32(ADDR_GAME) >= 0x800u) write_save(level);
    return HOOK_CONTINUE;
}
