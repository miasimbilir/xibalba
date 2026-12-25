/* Pitfall recomp - shared parts of the compatibility layer: handles, game path mapping, clock. */
#include "common.h"
#include <SDL3/SDL.h>
#include <ctype.h>
#include <stdlib.h>

char CDAUDIO_DIR[1024];
char REGISTRY_FILE[1024];

/* ---------- handles ---------- */
#define HANDLE_MAX 8192
static struct { int type; void *data; } handles[HANDLE_MAX];
uint32_t handle_new(int type, void *data) {
    for (int i = 1; i < HANDLE_MAX; i++)
        if (!handles[i].type) { handles[i].type = type; handles[i].data = data; return 0x1000u + (uint32_t)i * 4u; }
    fatal("handle table full");
    return 0;
}
static int handle_index(uint32_t h) {
    if (h < 0x1004u || ((h - 0x1000u) & 3)) return 0;
    uint32_t i = (h - 0x1000u) / 4u;
    return i < HANDLE_MAX ? (int)i : 0;
}
void *handle_data(uint32_t h, int type) { int i = handle_index(h); return i && handles[i].type == type ? handles[i].data : NULL; }
int handle_type(uint32_t h) { int i = handle_index(h); return i ? handles[i].type : H_NONE; }
void handle_free(uint32_t h) { int i = handle_index(h); if (i) { handles[i].type = H_NONE; handles[i].data = NULL; } }

/* ---------- file paths ---------- */
/* Find the directory entry whose name matches case-insensitively */
static bool find_in_dir(const char *dir, const char *name, char *output, size_t n) {
    int count = 0;
    char **list = SDL_GlobDirectory(dir, NULL, SDL_GLOB_CASEINSENSITIVE, &count);
    bool found = false;
    for (int i = 0; list && i < count; i++)
        if (!SDL_strcasecmp(list[i], name)) { snprintf(output, n, "%s/%s", dir, list[i]); found = true; break; }
    SDL_free(list);
    return found;
}
bool map_game_path(const char *game_path, char *real_path, size_t n) {
    /* Drop the drive letter and anything up to ASSETS; look up the remaining components under GAME_DIR */
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", game_path);
    for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';
    const char *rest = tmp;
    if (isalpha((unsigned char)rest[0]) && rest[1] == ':') rest += 2;
    while (*rest == '/') rest++;
    if (!SDL_strncasecmp(rest, "assets/", 7)) rest += 7;
    else if (!SDL_strncasecmp(rest, "./", 2)) rest += 2;
    /* walk component by component */
    char path[1024]; snprintf(path, sizeof path, "%s", GAME_DIR);
    char parts[1024]; snprintf(parts, sizeof parts, "%s", rest);
    char *save = NULL;
    for (char *c = SDL_strtok_r(parts, "/", &save); c; c = SDL_strtok_r(NULL, "/", &save)) {
        char next[1024];
        if (find_in_dir(path, c, next, sizeof next)) snprintf(path, sizeof path, "%s", next);
        else { /* not found: may be a new file */
            size_t l = strlen(path); snprintf(path + l, sizeof path - l, "/%s", c);
            snprintf(real_path, n, "%s", path);
            return false;
        }
    }
    snprintf(real_path, n, "%s", path);
    return true;
}

/* ---------- safe replacement of small files ---------- */
#ifdef _WIN32
#include <io.h>
#define file_sync(f) _commit(_fileno(f))
#else
#include <unistd.h>
#define file_sync(f) fsync(fileno(f))
#endif
FILE *save_file_open(const char *path) {
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    return fopen(tmp, "wb");
}
bool save_file_close(FILE *f, const char *path) {
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    bool ok = !fflush(f) && !ferror(f) && !file_sync(f);   /* on the disk before the old file goes */
    if (fclose(f)) ok = false;
    if (ok && SDL_RenamePath(tmp, path)) return true;       /* replaces an existing file */
    log_msg("could not write %s: %s", path, ok ? SDL_GetError() : "write error");
    SDL_RemovePath(tmp);
    return false;
}

/* ---------- clock ---------- */
uint32_t ms_now(void) { return (uint32_t)SDL_GetTicks(); }
