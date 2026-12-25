/* Pitfall recomp — entry point.
 *   xibalba                               → play from {data}/game; if missing, first run: ask for the copy, prepare, play
 *   xibalba --prepare --game=<path>       → RecompLauncher preparation (prepare.c)
 *   xibalba --identify --game=<path>
 *   xibalba <ASSETS folder> [cdaudio]        → developer mode (log goes to the working folder)
 * {data}: RECOMPLAUNCHER_DATA or the recompdata folder next to the program. */
#include "runtime/api.h"
#include "runtime/pe.h"
#include "runtime/tables.h"
#include "compat/common.h"
#include "prepare.h"
#include "version.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <signal.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

char GAME_DIR[1024];

/* Error box for fatal() (runtime/cpu.c) */
void fatal_message_box(const char *text) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Xibalba", text, NULL); }
void core_dump(void);
static void crash_handler(int sig) { log_msg("HOST CRASH (signal %d)", sig); core_dump(); fflush(LOG_FILE); _exit(5); }

/* ---------------- first run: choose the copy + progress window ---------------- */
static bool is_turkish(void) {
    int n = 0; SDL_Locale **l = SDL_GetPreferredLocales(&n);
    bool t = l && n > 0 && l[0] && !SDL_strcasecmp(l[0]->language, "tr");
    SDL_free(l); return t;
}
static SDL_Window *progress_window; static SDL_Renderer *progress_renderer;
static void draw_progress(double o, const char *m) {
    SDL_Event e; while (SDL_PollEvent(&e)) {}
    if (!progress_renderer) return;
    SDL_SetRenderDrawColor(progress_renderer, 24, 28, 22, 255); SDL_RenderClear(progress_renderer);
    /* SDL 3.1.5 has no text drawing: the message goes in the window title */
    char b[300]; SDL_snprintf(b, sizeof b, "%s %d%% - %s", is_turkish() ? "Pitfall hazırlanıyor" : "Preparing Pitfall", (int)(o * 100), m);
    SDL_SetWindowTitle(progress_window, b);
    SDL_SetRenderDrawColor(progress_renderer, 230, 200, 120, 255);
    SDL_FRect c = { 20, 40, 440, 30 }; SDL_RenderRect(progress_renderer, &c);
    SDL_FRect d = { 23, 43, (float)(434 * (o < 0 ? 0 : o > 1 ? 1 : o)), 24 };
    SDL_SetRenderDrawColor(progress_renderer, 70, 150, 60, 255); SDL_RenderFillRect(progress_renderer, &d);
    SDL_RenderPresent(progress_renderer);
}
static char chosen_path[1024]; static int choice_state;   /* 0 waiting, 1 chosen, 2 cancelled */
static void SDLCALL choice_cb(void *u, const char *const *list, int f) {
    (void)u; (void)f;
    if (list && list[0]) { SDL_strlcpy(chosen_path, list[0], sizeof chosen_path); choice_state = 1; }
    else choice_state = 2;
}
static bool first_run(void) {
    bool tr = is_turkish();
    const char *title = "Xibalba";
    const char *info = tr
        ? "Oyunu oynamak için Pitfall: The Mayan Adventure (Windows 95) CD'sinin kendi kopyan gerekir.\n\n"
          "Bir sonraki pencerede CD görüntüsünü (.cue, .ccd ya da .iso) seç. Oyun dosyaları ve müzikler bir kez kopyalanır; "
          "orijinal dosyalarına dokunulmaz.\n\nZip içindeyse önce zip'i aç."
        : "You need your own copy of the Pitfall: The Mayan Adventure (Windows 95) CD.\n\n"
          "In the next window, choose the CD image (.cue, .ccd or .iso). The game files and music are copied once; "
          "your original files are not changed.\n\nIf it is inside a zip, extract it first.";
    for (;;) {
        const SDL_MessageBoxButtonData d[] = { { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, tr ? "Görüntü seç" : "Choose image" },
                                               { 0, 3, tr ? "Klasör seç" : "Choose folder" },
                                               { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 2, tr ? "Vazgeç" : "Cancel" } };
        SDL_MessageBoxData md = { SDL_MESSAGEBOX_INFORMATION, NULL, title, info, 3, d, NULL };
        int b = 2; SDL_ShowMessageBox(&md, &b);
        if (b == 2) return false;
        static const SDL_DialogFileFilter s[] = { { "CD image (*.cue, *.ccd, *.iso, *.img, *.bin)", "cue;ccd;iso;img;bin" } };
        choice_state = 0;
        if (b == 3) SDL_ShowOpenFolderDialog(choice_cb, NULL, NULL, NULL, false);
        else SDL_ShowOpenFileDialog(choice_cb, NULL, NULL, s, 1, NULL, false);
        while (!choice_state) { SDL_Event e; SDL_WaitEventTimeout(&e, 50); }
        if (choice_state == 2) continue;
        progress_window = SDL_CreateWindow(title, 480, 110, 0);
        progress_renderer = progress_window ? SDL_CreateRenderer(progress_window, NULL) : NULL;
        prepare_progress_cb = draw_progress;
        char reason[512];
        int r = prepare_run(chosen_path, reason, sizeof reason);
        prepare_progress_cb = NULL;
        SDL_DestroyRenderer(progress_renderer); SDL_DestroyWindow(progress_window); progress_renderer = NULL; progress_window = NULL;
        if (!r) {
            if (strstr(reason, "no CD music"))
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, title, tr ? "Hazır. Bu kopyada CD müzik izleri yok: oyun müziksiz çalışacak.\n"
                    "Müzik için .cue/.bin ya da .ccd/.img görüntüsü kullan." : "Ready. This copy has no CD music tracks: the game will run without music.\n"
                    "Use a .cue/.bin or .ccd/.img image for music.", NULL);
            return true;
        }
        char m[700]; SDL_snprintf(m, sizeof m, "%s\n\n%s", tr ? "Bu kopya kullanılamadı:" : "This copy could not be used:", reason);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, m, NULL);
    }
}

int main(int argc, char **argv) {
    int r = prepare_command(argc, argv);
    if (r >= 0) return r;

    bool dev_mode = argc > 1 && argv[1][0] != '-';
    const char *data = data_dir();
    char path[1200];
    if (dev_mode) LOG_FILE = fopen("xibalba-log.txt", "w");
    else { SDL_snprintf(path, sizeof path, "%s/xibalba-log.txt", data); LOG_FILE = fopen(path, "w"); }
    signal(SIGSEGV, crash_handler); signal(SIGILL, crash_handler); signal(SIGFPE, crash_handler);
#ifdef SIGBUS
    signal(SIGBUS, crash_handler);   /* macOS reports many bad memory accesses as SIGBUS */
#endif

    if (dev_mode) {
        snprintf(GAME_DIR, sizeof GAME_DIR, "%s", argv[1]);
        snprintf(CDAUDIO_DIR, sizeof CDAUDIO_DIR, "%s", argc > 2 ? argv[2] : "original/cdaudio");
    } else {
        if (!game_is_ready()) {
            if (SDL_getenv("PIT_AUTO")) fatal("game is not ready: run --prepare --game=<path> first");
            SDL_Init(SDL_INIT_VIDEO);
            if (!first_run()) return 0;
        }
        snprintf(GAME_DIR, sizeof GAME_DIR, "%s/game/ASSETS", data);
        snprintf(CDAUDIO_DIR, sizeof CDAUDIO_DIR, "%s/game/cdaudio", data);
    }

    snprintf(path, sizeof path, "%s/PITFALL.EXE", GAME_DIR);
    size_t n = 0; uint8_t *exe = SDL_LoadFile(path, &n);
    if (!exe) fatal("could not open %s", path);
    char h[65]; sha256_hex(exe, n, h);
    if (strcmp(h, EXE_SHA256)) fatal("PITFALL.EXE is a different version (SHA-256 %s); supported: US Windows 95 CD", h);
    core_init(exe, n);
    xb_lang_first_start();   /* the game's own language option follows ours ("auto" = the system language) */
    log_msg("Xibalba %s starting: entry %08x, game %s", PIT_VERSION, ENTRY_POINT, GAME_DIR);
    PUSH(STOP_ADDRESS);
    run_guest(ENTRY_POINT);
    log_msg("game finished, eax=%08x", R.eax);
    return (int)R.eax;
}
