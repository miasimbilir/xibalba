/* ADVAPI32 compatibility layer: the registry is emulated with a text file in the preferences folder (REGISTRY_FILE).
 * Format: each line is "key<TAB>value name<TAB>type<TAB>hex data". Keys are case-insensitive. */
#include "common.h"
#include <ctype.h>
#include <SDL3/SDL.h>
#include <stdlib.h>
#ifndef _WIN32
#define _strdup strdup
#endif

const char *saves_dir(void);   /* kernel32.c */

#define ERR_NONE 0
#define ERR_NOT_FOUND 2
#define ERR_INVALID_HANDLE 6
#define ERR_MORE_DATA 234

typedef struct { char *key; char *name; uint32_t type; uint8_t *data; uint32_t size; } Value;
static Value *values; static int value_count, value_cap;
static char **keys; static int key_count, key_cap;
static bool loaded;

static bool same(const char *a, const char *b) { return !SDL_strcasecmp(a, b); }
static void key_add(const char *path) {
    for (int i = 0; i < key_count; i++) if (same(keys[i], path)) return;
    if (key_count == key_cap) { key_cap = key_cap ? key_cap * 2 : 16; keys = realloc(keys, key_cap * sizeof *keys); }
    keys[key_count++] = _strdup(path);
}
/* for "A\B\C" treat keys A, A\B, A\B\C as existing */
static void key_add_all(const char *path) {
    char t[512]; snprintf(t, sizeof t, "%s", path);
    for (char *p = t; ; p++) {
        if (*p == '\\' || !*p) { char s = *p; *p = 0; key_add(t); *p = s; if (!s) break; }
    }
}
static bool key_exists(const char *path) {
    for (int i = 0; i < key_count; i++) if (same(keys[i], path)) return true;
    return false;
}
static Value *value_find(const char *key, const char *name) {
    for (int i = 0; i < value_count; i++) if (same(values[i].key, key) && same(values[i].name, name)) return &values[i];
    return NULL;
}

static void save(void) {
    FILE *f = save_file_open(REGISTRY_FILE);
    if (!f) { log_msg("could not write registry file: %s", REGISTRY_FILE); return; }
    for (int i = 0; i < key_count; i++) fprintf(f, "%s\t\t-\t\n", keys[i]);     /* type '-' = key only */
    for (int i = 0; i < value_count; i++) {
        fprintf(f, "%s\t%s\t%u\t", values[i].key, values[i].name, values[i].type);
        for (uint32_t k = 0; k < values[i].size; k++) fprintf(f, "%02x", values[i].data[k]);
        fputc('\n', f);
    }
    save_file_close(f, REGISTRY_FILE);
}
static void value_put(const char *key, const char *name, uint32_t type, const uint8_t *data, uint32_t size) {
    Value *d = value_find(key, name);
    if (!d) {
        if (value_count == value_cap) { value_cap = value_cap ? value_cap * 2 : 64; values = realloc(values, value_cap * sizeof *values); }
        d = &values[value_count++]; memset(d, 0, sizeof *d);
        d->key = _strdup(key); d->name = _strdup(name);
    }
    free(d->data);
    d->data = malloc(size ? size : 1); memcpy(d->data, data, size); d->size = size; d->type = type;
}
static void load(void) {
    if (loaded) return;
    loaded = true;
    snprintf(REGISTRY_FILE, sizeof REGISTRY_FILE, "%sregistry.ini", saves_dir());
    FILE *f = fopen(REGISTRY_FILE, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        char *a = line, *b = strchr(a, '\t'); if (!b) continue; *b++ = 0;
        char *c = strchr(b, '\t'); if (!c) continue; *c++ = 0;
        char *d = strchr(c, '\t'); if (!d) continue; *d++ = 0;
        key_add_all(a);
        if (c[0] == '-') continue;
        uint32_t type = (uint32_t)atoi(c), n = 0; uint8_t data[2048];
        for (; isxdigit((unsigned char)d[0]) && isxdigit((unsigned char)d[1]) && n < sizeof data; d += 2) { char h[3] = { d[0], d[1], 0 }; data[n++] = (uint8_t)strtoul(h, NULL, 16); }
        value_put(a, b, type, data, n);
    }
    fclose(f);
    log_msg("registry file loaded: %s (%d keys, %d values)", REGISTRY_FILE, key_count, value_count);
}

/* handle -> full key path. Predefined roots: 0x80000000.. */
/* for Xibalba's own code (lang.c): set a DWORD value as the game would, keys created as needed */
void registry_set_dword(const char *key, const char *name, uint32_t v) {
    load();
    key_add_all(key);
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    value_put(key, name, 4, b, 4);
    save();
}
static const char *root_name(uint32_t h) {
    switch (h) { case 0x80000000u: return "HKCR"; case 0x80000001u: return "HKCU"; case 0x80000002u: return "HKLM";
                 case 0x80000003u: return "HKU"; case 0x80000004u: return "HKPD"; case 0x80000005u: return "HKCC"; case 0x80000006u: return "HKDD"; }
    return NULL;
}
static const char *handle_path(uint32_t h) { const char *k = root_name(h); return k ? k : handle_data(h, H_REGKEY); }
static bool full_path(uint32_t parent, uint32_t sub, char *o, size_t n) {
    const char *u = handle_path(parent); if (!u) return false;
    const char *a = sub ? GS(sub) : "";
    while (*a == '\\') a++;
    snprintf(o, n, "%s%s%s", u, *a ? "\\" : "", a);
    size_t l = strlen(o); while (l && o[l - 1] == '\\') o[--l] = 0;
    return true;
}

static uint32_t a_RegOpenKeyA(void) {            /* (hKey, subkey, &result) */
    load();
    char y[512];
    if (!full_path(ARG(0), ARG(1), y, sizeof y)) return ERR_INVALID_HANDLE;
    bool sub_empty = !ARG(1) || !GS(ARG(1))[0];
    if (!sub_empty && !key_exists(y)) { log_msg("RegOpenKeyA(%s): not found", y); return ERR_NOT_FOUND; }
    W32(ARG(2), handle_new(H_REGKEY, _strdup(y)));
    return ERR_NONE;
}
static uint32_t a_RegCreateKeyA(void) {          /* (hKey, subkey, &result) */
    load();
    char y[512];
    if (!full_path(ARG(0), ARG(1), y, sizeof y)) return ERR_INVALID_HANDLE;
    if (!key_exists(y)) { key_add_all(y); save(); }
    W32(ARG(2), handle_new(H_REGKEY, _strdup(y)));
    return ERR_NONE;
}
static uint32_t a_RegCloseKey(void) {
    uint32_t h = ARG(0); char *y = handle_data(h, H_REGKEY);
    if (y) { free(y); handle_free(h); }
    return ERR_NONE;
}
static uint32_t a_RegFlushKey(void) { load(); save(); return ERR_NONE; }
static uint32_t a_RegQueryValueExA(void) {       /* (h, name, reserved, &type, data, &size) */
    load();
    const char *y = handle_path(ARG(0));
    if (!y) return ERR_INVALID_HANDLE;
    Value *d = value_find(y, ARG(1) ? GS(ARG(1)) : "");
    if (!d) return ERR_NOT_FOUND;
    if (ARG(3)) W32(ARG(3), d->type);
    uint32_t data = ARG(4), psize = ARG(5);
    if (!data) { if (psize) W32(psize, d->size); return ERR_NONE; }
    if (!psize) return 87;
    if (R32(psize) < d->size) { W32(psize, d->size); return ERR_MORE_DATA; }
    memcpy(G(data), d->data, d->size);
    W32(psize, d->size);
    return ERR_NONE;
}
static uint32_t a_RegSetValueExA(void) {         /* (h, name, reserved, type, data, size) */
    load();
    const char *y = handle_path(ARG(0));
    if (!y) return ERR_INVALID_HANDLE;
    key_add_all(y);
    value_put(y, ARG(1) ? GS(ARG(1)) : "", ARG(3), M + ARG(4), ARG(5));
    save();
    return ERR_NONE;
}

const ApiEntry API_ADVAPI32[] = {
    {"ADVAPI32", "RegOpenKeyA", 12, a_RegOpenKeyA},
    {"ADVAPI32", "RegCreateKeyA", 12, a_RegCreateKeyA},
    {"ADVAPI32", "RegCloseKey", 4, a_RegCloseKey},
    {"ADVAPI32", "RegFlushKey", 4, a_RegFlushKey},
    {"ADVAPI32", "RegQueryValueExA", 24, a_RegQueryValueExA},
    {"ADVAPI32", "RegSetValueExA", 24, a_RegSetValueExA},
    {0}
};
