/* KERNEL32 compatibility layer: C runtime startup, memory, files, library loading, TLS, resources.
 * Behaves like Windows 95 (GetVersion). Single threaded: critical sections are no-ops.
 * Files the game WRITES go under {data}/saves; reads look there first, then in the game folder. */
#include "common.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <ctype.h>

#define FAKE_EXE "C:\\PITFALL\\ASSETS\\PITFALL.EXE"
#define SYSTEM_DIR "C:\\WINDOWS\\SYSTEM"
#define TEMP_DIR "C:\\WINDOWS\\TEMP\\"

static uint32_t last_error;
static void set_error(uint32_t e) { last_error = e; }

/* ---------- preferences folder (also used by advapi32.c) ---------- */
const char *saves_dir(void) {
    static char path[1024];
    if (!path[0]) {
        /* RecompLauncher rule: write only under {data} -> {data}/saves/ (prepare.c data_dir) */
        extern const char *data_dir(void);
        snprintf(path, sizeof path, "%s/saves", data_dir());
        SDL_CreateDirectory(path);
        strcat(path, "/");
    }
    return path;       /* ends with a separator */
}

/* ---------- version, process, environment ---------- */
/* Win95 (4.00.950): top bit = Win9x */
static uint32_t k_GetVersion(void) { return 0xC3B60004u; }
static uint32_t k_GetCommandLineA(void) { static uint32_t a; if (!a) a = g_strdup(FAKE_EXE); return a; }
static uint32_t k_GetEnvironmentStrings(void) {
    static uint32_t a;
    if (!a) { static const char b[] = "windir=C:\\WINDOWS\0\0"; a = g_alloc(sizeof b); memcpy(M + a, b, sizeof b); }
    return a;
}
/* STARTUPINFO (68 bytes): only cb is filled, the rest is zero */
static uint32_t k_GetStartupInfoA(void) { uint32_t p = ARG(0); memset(G(p), 0, 68); W32(p, 68); return 0; }
static uint32_t k_GetCurrentProcess(void) { return 0xFFFFFFFFu; }
static uint32_t k_GetCurrentThreadId(void) { return 0x100; }
static uint32_t k_SetPriorityClass(void) { return 1; }
static uint32_t k_GetLastError(void) { return last_error; }
static uint32_t k_SetErrorMode(void) { static uint32_t old; uint32_t o = old; old = ARG(0); return o; }
static uint32_t k_GetACP(void) { return 1252; }
static uint32_t k_GetOEMCP(void) { return 437; }
static uint32_t k_GetCPInfo(void) {
    uint32_t p = ARG(1); memset(G(p), 0, 20);
    W32(p, 1); M[p + 4] = '?';        /* MaxCharSize=1, DefaultChar='?', LeadByte empty */
    return 1;
}
static uint32_t k_ExitProcess(void) {
    log_msg("ExitProcess(%u)", ARG(0));
    if (LOG_FILE) fflush(LOG_FILE);
    exit((int)ARG(0));
    return 0;
}
/* wait while also servicing timers and messages (on a single thread, timeSetEvent callbacks run here) */
static uint32_t k_Sleep(void) {
    uint32_t ms = ARG(0);
    static uint32_t zero_counter;
    timers_pump(); events_pump();
    if (!ms) { if ((++zero_counter & 63) == 0) SDL_Delay(1); return 0; }
    Uint64 end = SDL_GetTicks() + ms;
    for (;;) {
        Uint64 s = SDL_GetTicks();
        if (s >= end) break;
        SDL_Delay(1);
        timers_pump(); events_pump();
    }
    return 0;
}
static uint32_t k_UnhandledExceptionFilter(void) { fatal("UnhandledExceptionFilter: unhandled exception in game code"); return 1; }
/* The CRT calls this only on a real exception unwind; the translated code raises no exceptions */
static uint32_t k_RtlUnwind(void) { log_msg("RtlUnwind called (ignored)"); return 0; }

/* ---------- critical sections: no-ops ---------- */
static uint32_t k_critical(void) { return 0; }

/* ---------- TLS ---------- */
static uint32_t tls_value[64]; static int tls_count;
static uint32_t k_TlsAlloc(void) { return tls_count < 64 ? (uint32_t)tls_count++ : 0xFFFFFFFFu; }
static uint32_t k_TlsGetValue(void) { uint32_t i = ARG(0); set_error(0); return i < 64 ? tls_value[i] : 0; }
static uint32_t k_TlsSetValue(void) { uint32_t i = ARG(0); if (i >= 64) { set_error(87); return 0; } tls_value[i] = ARG(1); return 1; }

/* ---------- standard handles ---------- */
#define STD_IN  0x10u
#define STD_OUT 0x14u
#define STD_ERR 0x18u
static uint32_t k_GetStdHandle(void) {
    switch ((int32_t)ARG(0)) { case -10: return STD_IN; case -11: return STD_OUT; case -12: return STD_ERR; }
    set_error(87); return 0xFFFFFFFFu;
}
static uint32_t k_SetStdHandle(void) { return 1; }
static uint32_t k_GetFileType(void) {
    uint32_t h = ARG(0);
    if (h == STD_IN || h == STD_OUT || h == STD_ERR) return 2;   /* FILE_TYPE_CHAR */
    return handle_data(h, H_FILE) ? 1 : 0;                       /* FILE_TYPE_DISK / UNKNOWN */
}

/* ---------- memory ---------- */
static uint32_t k_GlobalAlloc(void) { return g_alloc(ARG(1)); }                 /* handle = address */
static uint32_t k_GlobalReAlloc(void) { return g_realloc(ARG(0), ARG(1)); }
static uint32_t k_GlobalLock(void) { return ARG(0); }
static uint32_t k_GlobalUnlock(void) { return 0; }
static uint32_t k_GlobalFree(void) { g_free(ARG(0)); return 0; }
static uint32_t k_LocalAlloc(void) { return g_alloc(ARG(1)); }
static uint32_t k_LocalFree(void) { g_free(ARG(0)); return 0; }

/* VirtualAlloc: reserve a 64K-aligned region; "commit" inside a reserved region just returns the address */
#define REGION_MAX 64
static struct { uint32_t base, raw, size; } region[REGION_MAX];
static uint32_t k_VirtualAlloc(void) {
    uint32_t addr = ARG(0), size = ARG(1), type = ARG(2);
    size = (size + 0xFFFu) & ~0xFFFu;
    if (addr) {
        for (int i = 0; i < REGION_MAX; i++)
            if (region[i].base && addr >= region[i].base && addr < region[i].base + region[i].size) return addr & ~0xFFFu;
        set_error(487); return 0;
    }
    if (!(type & 0x3000) || !size) { set_error(87); return 0; }
    for (int i = 0; i < REGION_MAX; i++)
        if (!region[i].base) {
            uint32_t raw = g_alloc(size + 0x10000u);
            if (!raw) { set_error(8); return 0; }
            region[i].raw = raw; region[i].base = (raw + 0xFFFFu) & ~0xFFFFu; region[i].size = size;
            return region[i].base;
        }
    set_error(8); return 0;
}
static uint32_t k_VirtualFree(void) {
    uint32_t addr = ARG(0), size = ARG(1), type = ARG(2);
    for (int i = 0; i < REGION_MAX; i++)
        if (region[i].base && addr >= region[i].base && addr < region[i].base + region[i].size) {
            if (type & 0x8000) {                      /* MEM_RELEASE */
                if (addr != region[i].base) { set_error(87); return 0; }
                g_free(region[i].raw); memset(&region[i], 0, sizeof region[i]);
            } else {                                  /* MEM_DECOMMIT: make it read as zero on re-commit */
                uint32_t b = size ? size : region[i].size - (addr - region[i].base);
                uint32_t end = region[i].base + region[i].size;
                if (addr + b > end) b = end - addr;
                memset(M + addr, 0, b);
            }
            return 1;
        }
    set_error(487); return 0;
}

/* ---------- file paths ---------- */
static const char *base_name(const char *y) {
    const char *b = y;
    for (const char *p = y; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    return b;
}
static bool path_exists(const char *y) { SDL_PathInfo pi; return SDL_GetPathInfo(y, &pi); }
/* write path: always the preferences folder */
static void write_path(const char *game, char *o, size_t n) { snprintf(o, n, "%s%s", saves_dir(), base_name(game)); }
/* read path: preferences folder first, then the game folder; false if not found */
static bool read_path(const char *game, char *o, size_t n) {
    char y[1100]; write_path(game, y, sizeof y);
    if (*base_name(game) && path_exists(y)) { snprintf(o, n, "%s", y); return true; }
    return map_game_path(game, o, n) && path_exists(o);
}

typedef struct { FILE *f; } GameFile;
static uint32_t file_open(const char *real, const char *mode) {
    FILE *f = fopen(real, mode);
    if (!f) { set_error(2); return 0; }
    GameFile *d = malloc(sizeof *d); d->f = f;
    return handle_new(H_FILE, d);
}

static uint32_t k_CreateFileA(void) {
    const char *name = GS(ARG(0)); uint32_t access = ARG(1), disposition = ARG(4);
    char y[1100]; uint32_t h;
    bool is_write = (access & 0x40000000u) != 0;
    if (!is_write) {
        if (!read_path(name, y, sizeof y)) { log_msg("CreateFileA(read) not found: %s", name); set_error(2); return 0xFFFFFFFFu; }
        h = file_open(y, "rb");
    } else {
        write_path(name, y, sizeof y);
        bool exists = path_exists(y);
        const char *mode;
        switch (disposition) {
        case 1: if (exists) { set_error(80); return 0xFFFFFFFFu; } mode = "w+b"; break;       /* CREATE_NEW */
        case 2: mode = "w+b"; break;                                                          /* CREATE_ALWAYS */
        case 3: if (!exists) { set_error(2); return 0xFFFFFFFFu; } mode = "r+b"; break;       /* OPEN_EXISTING */
        case 4: mode = exists ? "r+b" : "w+b"; break;                                         /* OPEN_ALWAYS */
        case 5: if (!exists) { set_error(2); return 0xFFFFFFFFu; } mode = "w+b"; break;       /* TRUNCATE_EXISTING */
        default: set_error(87); return 0xFFFFFFFFu;
        }
        h = file_open(y, mode);
        log_msg("CreateFileA(write) %s -> %s %s", name, y, h ? "ok" : "FAILED");
    }
    return h ? h : 0xFFFFFFFFu;
}
static FILE *file_of(uint32_t h) { GameFile *d = handle_data(h, H_FILE); return d ? d->f : NULL; }
static uint32_t k_ReadFile(void) {
    FILE *f = file_of(ARG(0)); uint32_t n = ARG(2), p_read = ARG(3);
    if (!f) { set_error(6); return 0; }
    size_t r = fread(G(ARG(1)), 1, n, f);
    if (p_read) W32(p_read, (uint32_t)r);
    return 1;
}
static uint32_t k_WriteFile(void) {
    uint32_t h = ARG(0), n = ARG(2), pwritten = ARG(3);
    if (h == STD_OUT || h == STD_ERR) {
        log_msg("%s: %.*s", h == STD_OUT ? "stdout" : "stderr", (int)n, GS(ARG(1)));
        if (pwritten) W32(pwritten, n);
        return 1;
    }
    FILE *f = file_of(h);
    if (!f) { set_error(6); return 0; }
    size_t r = fwrite(G(ARG(1)), 1, n, f);
    if (pwritten) W32(pwritten, (uint32_t)r);
    return r == n;
}
static uint32_t k_SetFilePointer(void) {
    FILE *f = file_of(ARG(0)); uint32_t method = ARG(3);
    if (!f) { set_error(6); return 0xFFFFFFFFu; }
    if (fseek(f, (long)(int32_t)ARG(1), method == 1 ? SEEK_CUR : method == 2 ? SEEK_END : SEEK_SET)) { set_error(131); return 0xFFFFFFFFu; }
    if (ARG(2)) W32(ARG(2), 0);
    return (uint32_t)ftell(f);
}
static uint32_t k_CloseHandle(void) {
    uint32_t h = ARG(0);
    GameFile *d = handle_data(h, H_FILE);
    if (d) { fclose(d->f); free(d); handle_free(h); return 1; }
    if (handle_type(h) != H_NONE) { handle_free(h); return 1; }
    if (h == STD_IN || h == STD_OUT || h == STD_ERR) return 1;
    set_error(6); return 0;
}
static uint32_t k_FlushFileBuffers(void) { FILE *f = file_of(ARG(0)); if (f) fflush(f); return f ? 1 : 0; }

/* old 16-bit style: HFILE_ERROR = -1 */
static uint32_t k__lopen(void) {
    const char *name = GS(ARG(0)); uint32_t mode = ARG(1) & 3, h; char y[1100];
    if (mode == 0) {
        if (!read_path(name, y, sizeof y)) { set_error(2); return 0xFFFFFFFFu; }
        h = file_open(y, "rb");
    } else {                       /* write/read-write: only a file in the preferences folder; if missing, the game falls back to _lcreat */
        write_path(name, y, sizeof y);
        if (!path_exists(y)) { set_error(2); return 0xFFFFFFFFu; }
        h = file_open(y, "r+b");
    }
    return h ? h : 0xFFFFFFFFu;
}
static uint32_t k__lcreat(void) {
    char y[1100]; write_path(GS(ARG(0)), y, sizeof y);
    uint32_t h = file_open(y, "w+b");
    log_msg("_lcreat %s -> %s", GS(ARG(0)), y);
    return h ? h : 0xFFFFFFFFu;
}
static uint32_t k__lclose(void) {
    uint32_t h = ARG(0); GameFile *d = handle_data(h, H_FILE);
    if (!d) return 0xFFFFFFFFu;
    fclose(d->f); free(d); handle_free(h); return 0;
}
static uint32_t k__llseek(void) {
    FILE *f = file_of(ARG(0)); uint32_t y = ARG(2);
    if (!f) return 0xFFFFFFFFu;
    if (fseek(f, (long)(int32_t)ARG(1), y == 1 ? SEEK_CUR : y == 2 ? SEEK_END : SEEK_SET)) return 0xFFFFFFFFu;
    return (uint32_t)ftell(f);
}
static uint32_t k__lwrite(void) {
    FILE *f = file_of(ARG(0));
    if (!f) return 0xFFFFFFFFu;
    return (uint32_t)fwrite(G(ARG(1)), 1, ARG(2), f);
}

static uint32_t k_GetFileAttributesA(void) {
    const char *name = GS(ARG(0));
    /* the fake system/temp folders are assumed to exist */
    char k[64]; snprintf(k, sizeof k, "%s", name);
    size_t u = strlen(k); while (u && k[u - 1] == '\\') k[--u] = 0;
    if (!SDL_strcasecmp(k, "C:\\WINDOWS") || !SDL_strcasecmp(k, SYSTEM_DIR) || !SDL_strcasecmp(k, "C:\\WINDOWS\\TEMP")) return 0x10;
    char y[1100], p[1100]; write_path(name, p, sizeof p);
    if (*base_name(name) && path_exists(p)) return 0x80;
    if (!read_path(name, y, sizeof y)) { set_error(2); return 0xFFFFFFFFu; }
    SDL_PathInfo pi;
    if (SDL_GetPathInfo(y, &pi) && pi.type == SDL_PATHTYPE_DIRECTORY) return 0x10;
    return 0x01;                   /* file from the CD: read-only */
}
static uint32_t k_SetFileAttributesA(void) { return 1; }
/* only files in the preferences folder are deleted; game files are never touched */
static uint32_t k_DeleteFileA(void) {
    char y[1100]; write_path(GS(ARG(0)), y, sizeof y);
    if (!path_exists(y)) { set_error(2); return 0; }
    return SDL_RemovePath(y) ? 1 : 0;
}
static uint32_t copy_string(const char *s, uint32_t buffer, uint32_t size) {
    uint32_t n = (uint32_t)strlen(s);
    if (n + 1 > size) return n + 1;
    memcpy(M + buffer, s, n + 1);
    return n;
}
static uint32_t k_GetTempPathA(void) { return copy_string(TEMP_DIR, ARG(1), ARG(0)); }          /* (size, buffer) */
static uint32_t k_GetSystemDirectoryA(void) { return copy_string(SYSTEM_DIR, ARG(0), ARG(1)); }  /* (buffer, size) */
static uint32_t k_GetModuleFileNameA(void) {
    uint32_t h = ARG(0), buffer = ARG(1), size = ARG(2);
    char b[300];
    if (!h || h == 0x400000u) snprintf(b, sizeof b, "%s", FAKE_EXE);
    else { const char *d = handle_data(h, H_LIBRARY); snprintf(b, sizeof b, SYSTEM_DIR "\\%s.DLL", d ? d : "UNKNOWN"); }
    uint32_t n = (uint32_t)strlen(b);
    if (!size) return 0;
    if (n >= size) n = size - 1;
    memcpy(M + buffer, b, n); M[buffer + n] = 0;
    return n;
}

/* ---------- resources ---------- */
static uint32_t k_FindResourceA(void) {          /* (hModule, name, type) */
    uint32_t size = 0, a = resource_find(ARG(2), ARG(1), &size);
    if (!a) set_error(1814);
    return a;
}
static uint32_t k_LoadResource(void) { return ARG(1); }
static uint32_t k_LockResource(void) { return ARG(0); }

/* ---------- libraries ---------- */
static const char *known[] = { "KERNEL32", "USER32", "GDI32", "WINMM", "ADVAPI32", "COMCTL32", "WAIL32", "DISPDIB", NULL };
/* "C:\X\Y\WAIL32.DLL" -> canonical name ("WAIL32") or NULL */
static const char *library_name(const char *path) {
    char b[64]; const char *t = base_name(path);
    snprintf(b, sizeof b, "%s", t);
    char *dot = strrchr(b, '.'); if (dot) *dot = 0;
    for (int i = 0; known[i]; i++) if (!SDL_strcasecmp(b, known[i])) return known[i];
    return NULL;
}
static uint32_t library_handle(const char *canonical) {
    static uint32_t handles[16];
    for (int i = 0; known[i]; i++)
        if (known[i] == canonical) { if (!handles[i]) handles[i] = handle_new(H_LIBRARY, (void *)canonical); return handles[i]; }
    return 0;
}
static uint32_t k_LoadLibraryA(void) {
    const char *k = library_name(GS(ARG(0)));
    log_msg("LoadLibraryA(%s) -> %s", GS(ARG(0)), k ? k : "none");
    if (!k) { set_error(126); return 0; }
    return library_handle(k);
}
static uint32_t k_GetModuleHandleA(void) {
    uint32_t a = ARG(0);
    if (!a) return 0x400000u;
    const char *name = GS(a);
    if (!SDL_strcasecmp(base_name(name), "PITFALL.EXE") || !SDL_strcasecmp(base_name(name), "PITFALL")) return 0x400000u;
    const char *k = library_name(name);
    return k ? library_handle(k) : 0;
}
static uint32_t k_GetProcAddress(void) {
    uint32_t h = ARG(0), name = ARG(1);
    const char *dll = handle_data(h, H_LIBRARY);
    if (!dll || name < 0x10000u) { set_error(127); return 0; }
    uint32_t t = api_thunk_find(dll, GS(name));
    if (!t) { log_msg("GetProcAddress(%s, %s): not found", dll, GS(name)); set_error(127); }
    return t;
}
static uint32_t k_FreeLibrary(void) { return 1; }
/* 16-bit LoadModule: the game uses it only for DISPDIB.DLL (>=32 = success) */
static uint32_t k_LoadModule(void) {
    const char *k = library_name(GS(ARG(0)));
    log_msg("LoadModule(%s) -> %s", GS(ARG(0)), k ? k : "none");
    return k ? library_handle(k) : 2;
}
/* KILLPIT.EXE etc. are not run: return failure (the game ignores the failure silently) */
static uint32_t k_CreateProcessA(void) {
    log_msg("CreateProcessA(%s) -> refused", ARG(0) ? GS(ARG(0)) : "(null)");
    set_error(2); return 0;
}

/* ---------- character conversion (Latin-1) ---------- */
static uint32_t k_MultiByteToWideChar(void) {        /* (cp, flags, src, src_size, dst, dst_size) */
    uint32_t src = ARG(2), n = ARG(3), dst = ARG(4), dst_size = ARG(5);
    if ((int32_t)n < 0) n = (uint32_t)strlen(GS(src)) + 1;
    if (!dst_size) return n;
    if (dst_size < n) { set_error(122); return 0; }
    for (uint32_t i = 0; i < n; i++) W16(dst + 2 * i, M[src + i]);
    return n;
}
static uint32_t k_WideCharToMultiByte(void) {        /* (cp, flags, src, src_size, dst, dst_size, default_char, used_default) */
    uint32_t src = ARG(2), n = ARG(3), dst = ARG(4), dst_size = ARG(5), used = ARG(7);
    if ((int32_t)n < 0) { n = 0; while (R16(src + 2 * n)) n++; n++; }
    if (used) W32(used, 0);
    if (!dst_size) return n;
    if (dst_size < n) { set_error(122); return 0; }
    for (uint32_t i = 0; i < n; i++) { uint32_t c = R16(src + 2 * i); if (c > 255) { c = '?'; if (used) W32(used, 1); } M[dst + i] = (uint8_t)c; }
    return n;
}

const ApiEntry API_KERNEL32[] = {
    {"KERNEL32", "GetVersion", 0, k_GetVersion},
    {"KERNEL32", "GetCommandLineA", 0, k_GetCommandLineA},
    {"KERNEL32", "GetEnvironmentStrings", 0, k_GetEnvironmentStrings},
    {"KERNEL32", "GetStartupInfoA", 4, k_GetStartupInfoA},
    {"KERNEL32", "GetModuleHandleA", 4, k_GetModuleHandleA},
    {"KERNEL32", "GetModuleFileNameA", 12, k_GetModuleFileNameA},
    {"KERNEL32", "GetACP", 0, k_GetACP},
    {"KERNEL32", "GetOEMCP", 0, k_GetOEMCP},
    {"KERNEL32", "GetCPInfo", 8, k_GetCPInfo},
    {"KERNEL32", "TlsAlloc", 0, k_TlsAlloc},
    {"KERNEL32", "TlsGetValue", 4, k_TlsGetValue},
    {"KERNEL32", "TlsSetValue", 8, k_TlsSetValue},
    {"KERNEL32", "GetStdHandle", 4, k_GetStdHandle},
    {"KERNEL32", "SetStdHandle", 8, k_SetStdHandle},
    {"KERNEL32", "GetFileType", 4, k_GetFileType},
    {"KERNEL32", "WriteFile", 20, k_WriteFile},
    {"KERNEL32", "ReadFile", 20, k_ReadFile},
    {"KERNEL32", "CreateFileA", 28, k_CreateFileA},
    {"KERNEL32", "SetFilePointer", 16, k_SetFilePointer},
    {"KERNEL32", "CloseHandle", 4, k_CloseHandle},
    {"KERNEL32", "FlushFileBuffers", 4, k_FlushFileBuffers},
    {"KERNEL32", "_lopen", 8, k__lopen},
    {"KERNEL32", "_lcreat", 8, k__lcreat},
    {"KERNEL32", "_lclose", 4, k__lclose},
    {"KERNEL32", "_llseek", 12, k__llseek},
    {"KERNEL32", "_lwrite", 12, k__lwrite},
    {"KERNEL32", "GetFileAttributesA", 4, k_GetFileAttributesA},
    {"KERNEL32", "SetFileAttributesA", 8, k_SetFileAttributesA},
    {"KERNEL32", "DeleteFileA", 4, k_DeleteFileA},
    {"KERNEL32", "GetTempPathA", 8, k_GetTempPathA},
    {"KERNEL32", "GetSystemDirectoryA", 8, k_GetSystemDirectoryA},
    {"KERNEL32", "MultiByteToWideChar", 24, k_MultiByteToWideChar},
    {"KERNEL32", "WideCharToMultiByte", 32, k_WideCharToMultiByte},
    {"KERNEL32", "UnhandledExceptionFilter", 4, k_UnhandledExceptionFilter},
    {"KERNEL32", "RtlUnwind", 16, k_RtlUnwind},
    {"KERNEL32", "ExitProcess", 4, k_ExitProcess},
    {"KERNEL32", "GetLastError", 0, k_GetLastError},
    {"KERNEL32", "SetErrorMode", 4, k_SetErrorMode},
    {"KERNEL32", "GetCurrentProcess", 0, k_GetCurrentProcess},
    {"KERNEL32", "GetCurrentThreadId", 0, k_GetCurrentThreadId},
    {"KERNEL32", "SetPriorityClass", 8, k_SetPriorityClass},
    {"KERNEL32", "Sleep", 4, k_Sleep},
    {"KERNEL32", "GlobalAlloc", 8, k_GlobalAlloc},
    {"KERNEL32", "GlobalReAlloc", 12, k_GlobalReAlloc},
    {"KERNEL32", "GlobalLock", 4, k_GlobalLock},
    {"KERNEL32", "GlobalUnlock", 4, k_GlobalUnlock},
    {"KERNEL32", "GlobalFree", 4, k_GlobalFree},
    {"KERNEL32", "LocalAlloc", 8, k_LocalAlloc},
    {"KERNEL32", "LocalFree", 4, k_LocalFree},
    {"KERNEL32", "VirtualAlloc", 16, k_VirtualAlloc},
    {"KERNEL32", "VirtualFree", 12, k_VirtualFree},
    {"KERNEL32", "FindResourceA", 12, k_FindResourceA},
    {"KERNEL32", "LoadResource", 8, k_LoadResource},
    {"KERNEL32", "LockResource", 4, k_LockResource},
    {"KERNEL32", "LoadLibraryA", 4, k_LoadLibraryA},
    {"KERNEL32", "FreeLibrary", 4, k_FreeLibrary},
    {"KERNEL32", "GetProcAddress", 8, k_GetProcAddress},
    {"KERNEL32", "LoadModule", 8, k_LoadModule},
    {"KERNEL32", "CreateProcessA", 40, k_CreateProcessA},
    {"KERNEL32", "InitializeCriticalSection", 4, k_critical},
    {"KERNEL32", "EnterCriticalSection", 4, k_critical},
    {"KERNEL32", "LeaveCriticalSection", 4, k_critical},
    {"KERNEL32", "DeleteCriticalSection", 4, k_critical},
    {0}
};
