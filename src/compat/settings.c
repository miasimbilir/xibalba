/* Xibalba's own settings (not the game's registry emulation): {data}/saves/settings.ini, "key=value" lines.
 * RecompLauncher can edit the same file (package/recomplauncher.json "config"/"settings").
 * Read once at first use; every set rewrites the file. Environment variable PIT_SET_<key>=value overrides
 * a value for one run (for automated tests), without writing it. */
#include "common.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

#define MAX_SETTINGS 64
static struct { char key[48]; char value[208]; } items[MAX_SETTINGS];
static int count, loaded;

const char *saves_dir(void);   /* kernel32.c — ends with a path separator */

static void settings_path(char *out, size_t n) { SDL_snprintf(out, n, "%ssettings.ini", saves_dir()); }

static void load(void) {
    if (loaded) return;
    loaded = 1;
    char path[1100]; settings_path(path, sizeof path);
    FILE *f = fopen(path, "rb"); if (!f) return;
    char line[300];
    while (fgets(line, sizeof line, f) && count < MAX_SETTINGS) {
        char *eq = strchr(line, '='); if (!eq || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        *eq = 0; char *v = eq + 1; size_t l = strlen(v);
        while (l && (v[l - 1] == '\n' || v[l - 1] == '\r' || v[l - 1] == ' ')) v[--l] = 0;
        char *k = line; while (*k == ' ') k++;
        size_t kl = strlen(k); while (kl && k[kl - 1] == ' ') k[--kl] = 0;
        SDL_strlcpy(items[count].key, k, sizeof items[count].key);
        SDL_strlcpy(items[count].value, v, sizeof items[count].value);
        count++;
    }
    fclose(f);
}

static void save(void) {
    char path[1100]; settings_path(path, sizeof path);
    FILE *f = save_file_open(path); if (!f) { log_msg("settings: cannot write %s", path); return; }
    fputs("# Xibalba settings (the game's own options are in registry.ini)\r\n", f);
    for (int i = 0; i < count; i++) fprintf(f, "%s=%s\r\n", items[i].key, items[i].value);
    save_file_close(f, path);
}

const char *setting_get(const char *key, const char *def) {
    char env[80]; SDL_snprintf(env, sizeof env, "PIT_SET_%s", key);
    const char *e = SDL_getenv(env); if (e) return e;
    load();
    for (int i = 0; i < count; i++) if (!SDL_strcasecmp(items[i].key, key)) return items[i].value;
    return def;
}

int setting_get_int(const char *key, int def) {
    const char *v = setting_get(key, NULL);
    return v && *v ? atoi(v) : def;
}

void setting_set(const char *key, const char *value) {
    load();
    int i = 0;
    while (i < count && SDL_strcasecmp(items[i].key, key)) i++;
    if (i == count) { if (count == MAX_SETTINGS) return; count++; SDL_strlcpy(items[i].key, key, sizeof items[i].key); }
    SDL_strlcpy(items[i].value, value, sizeof items[i].value);
    save();
}

void setting_set_int(const char *key, int value) { char b[24]; SDL_snprintf(b, sizeof b, "%d", value); setting_set(key, b); }
