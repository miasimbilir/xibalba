/* Xibalba - in-game style menus: pause menu, level select, options (see game_menu.h).
 *
 * Game addresses used (PITFALL.EXE, US release):
 *  0x450fa4  pointer to the shell's font sprite set (frames: 0-25 'A'-'Z', 26-35 '0'-'9', 36 ',', 37 '!', 38 '.'),
 *            drawn by 0x442960 ("PRESS ANY KEY TO START", "DEMONSTRATION") through the sprite blitter 0x4387c0.
 *            Sprite set header: +0x0a frame size (u16), +0x0c width (u8), +0x0e height (u8), pixels at +0x10 (8 bpp, 0 = transparent).
 *  0x445250  pause(on): what the game itself calls around its dialogs (WM_KEYDOWN Esc, WM_COMMAND handlers).
 *  0x43a940  DialogProc of the quit dialog (IDOK posts WM_CLOSE; any command ends the dialog).
 *  0x452600  "abandon the current game?" text (LoadString'd at runtime), shown by the level/new game commands.
 */
#include "game_menu.h"
#include "../version.h"
#include <stdlib.h>

#define GW 320
#define GH 224
#define ADDR_FONT      0x450fa4u
#define ADDR_PAUSE     0x445250u
#define ADDR_ABANDON   0x452600u
#define WM_KEYDOWN_    0x100u
#define WM_SYSKEYDOWN_ 0x104u
#define WM_CHAR_       0x102u
#define WM_COMMAND_    0x111u
#define MM_JOY1BUTTONDOWN_ 0x3b5u
#define CMD_NEW_GAME   40036u
#define CMD_PROPERTIES 40038u
#define CMD_LEVEL_1    40001u   /* the game's first level command: new game + load level 0 (CONTINUE redirects the load) */
bool progress_have_save(void);
void progress_continue_arm(void);

bool game_menu_enabled(void) { return true; }   /* the old "windows" menu style was removed from the options (20.12.2026) */

/* ---------- localized labels (the game's four languages; menu resource 214 EN, 215 FR, 216 IT, 217 ES) ---------- */
enum { L_PAUSED, L_RESUME, L_OPTIONS, L_LEVELS, L_QUIT, L_NEW_GAME, L_YES, L_NO, L_BACK, L_DIFFICULTY, L_SFX_VOLUME,
       L_MUSIC_VOLUME, L_LANGUAGE, L_KEYBOARD, L_GAMEPAD, L_DISPLAY, L_FULLSCREEN, L_WIDESCREEN, L_MENU_STYLE, L_ON, L_OFF,
       L_GAME, L_WINDOWS, L_PRESS_KEY, L_PRESS_BUTTON, L_RESTART, L_BUTTON, L_QUIT_ASK, L_ABANDON, L_CONTROLS, L_JOYSTICK,
       L_FILTER, L_SHARP, L_FAITHFUL, L_CRT, L_START, L_CONTROLLER, L_NO_CONTROLLER, L_CONTINUE, L_OVERWRITE,
       L_SPEED, L_SPEED_NORMAL, L_SPEED_70HZ, L_COUNT };
static const char *const LABELS[LANG_COUNT][L_COUNT] = {   /* EN FR IT ES (the game's), DE TR (UTF-8) */
    { "PAUSED", "RESUME", "OPTIONS", "LEVEL SELECT", "QUIT", "NEW GAME", "YES", "NO", "BACK", "DIFFICULTY", "EFFECTS VOLUME",
      "MUSIC VOLUME", "LANGUAGE", "KEYBOARD", "GAMEPAD", "DISPLAY", "FULL SCREEN", "WIDESCREEN", "MENU STYLE", "ON", "OFF",
      "GAME", "WINDOWS", "PRESS A KEY", "PRESS A BUTTON", "RESTART TO APPLY", "BUTTON", "QUIT THIS ADVENTURE?", "ABANDON THE CURRENT GAME?", "CONTROLS", "JOYSTICK",
      "FILTER", "SHARP", "FAITHFUL", "CRT", "START", "CONTROLLER", "NO CONTROLLER", "CONTINUE", "START A NEW GAME? YOUR SAVED PROGRESS WILL BE LOST.",
      "GAME SPEED", "NORMAL", "FAST 70 HZ" },
    { "PAUSE", "REPRENDRE", "OPTIONS", "CHOIX DU NIVEAU", "QUITTER", "NOUVEAU JEU", "OUI", "NON", "RETOUR", "DIFFICULTE", "VOLUME EFFETS",
      "VOLUME MUSIQUE", "LANGUE", "CLAVIER", "MANETTE", "AFFICHAGE", "PLEIN ECRAN", "ECRAN LARGE", "STYLE DE MENU", "OUI", "NON",
      "JEU", "WINDOWS", "APPUYEZ SUR UNE TOUCHE", "APPUYEZ SUR UN BOUTON", "REDEMARRER POUR APPLIQUER", "BOUTON", "QUITTER L'AVENTURE?", "ABANDONNER LA PARTIE?", "COMMANDES", "MANETTE",
      "FILTRE", "NET", "FIDELE", "CRT", "JOUER", "MANETTE", "AUCUNE MANETTE", "CONTINUER", "NOUVELLE PARTIE? LA PROGRESSION SAUVEGARDEE SERA PERDUE.",
      "VITESSE DU JEU", "NORMALE", "RAPIDE 70 HZ" },
    { "PAUSA", "RIPRENDI", "OPZIONI", "SCELTA LIVELLO", "ESCI", "NUOVA PARTITA", "SI", "NO", "INDIETRO", "DIFFICOLTA", "VOLUME EFFETTI",
      "VOLUME MUSICA", "LINGUA", "TASTIERA", "GAMEPAD", "SCHERMO", "SCHERMO INTERO", "PANORAMICO", "STILE MENU", "SI", "NO",
      "GIOCO", "WINDOWS", "PREMI UN TASTO", "PREMI UN PULSANTE", "RIAVVIA PER APPLICARE", "PULSANTE", "USCIRE DALL'AVVENTURA?", "ABBANDONARE LA PARTITA?", "COMANDI", "JOYSTICK",
      "FILTRO", "NITIDO", "FEDELE", "CRT", "GIOCA", "CONTROLLER", "NESSUN CONTROLLER", "CONTINUA", "NUOVA PARTITA? I PROGRESSI SALVATI ANDRANNO PERSI.",
      "VELOCITA GIOCO", "NORMALE", "VELOCE 70 HZ" },
    { "PAUSA", "CONTINUAR", "OPCIONES", "ELEGIR NIVEL", "SALIR", "JUEGO NUEVO", "SI", "NO", "VOLVER", "DIFICULTAD", "VOLUMEN EFECTOS",
      "VOLUMEN MUSICA", "IDIOMA", "TECLADO", "MANDO", "PANTALLA", "PANTALLA COMPLETA", "PANORAMICA", "ESTILO DE MENU", "SI", "NO",
      "JUEGO", "WINDOWS", "PULSA UNA TECLA", "PULSA UN BOTON", "REINICIA PARA APLICAR", "BOTON", "SALIR DE LA AVENTURA?", "ABANDONAR LA PARTIDA?", "CONTROLES", "MANDO",
      "FILTRO", "NITIDO", "FIEL", "CRT", "JUGAR", "MANDO", "SIN MANDO", "CONTINUAR", "PARTIDA NUEVA? SE PERDERA EL PROGRESO GUARDADO.",
      "VELOCIDAD", "NORMAL", "RAPIDA 70 HZ" },
    { "PAUSE", "FORTSETZEN", "OPTIONEN", "LEVELAUSWAHL", "BEENDEN", "NEUES SPIEL", "JA", "NEIN", "ZURÜCK", "SCHWIERIGKEIT", "EFFEKTLAUTSTÄRKE",
      "MUSIKLAUTSTÄRKE", "SPRACHE", "TASTATUR", "GAMEPAD", "ANZEIGE", "VOLLBILD", "BREITBILD", "MENÜSTIL", "AN", "AUS",
      "SPIEL", "WINDOWS", "TASTE DRÜCKEN", "TASTE DRÜCKEN", "ZUM ANWENDEN NEU STARTEN", "TASTE", "DIESES ABENTEUER BEENDEN?", "LAUFENDES SPIEL AUFGEBEN?", "STEUERUNG", "JOYSTICK",
      "FILTER", "SCHARF", "GETREU", "CRT", "START", "CONTROLLER", "KEIN CONTROLLER", "FORTSETZEN", "NEUES SPIEL STARTEN? DEIN GESPEICHERTER FORTSCHRITT GEHT VERLOREN.",
      "SPIELTEMPO", "NORMAL", "SCHNELL 70 HZ" },
    { "DURAKLATILDI", "DEVAM", "SEÇENEKLER", "BÖLÜM SEÇ", "ÇIKIŞ", "YENİ OYUN", "EVET", "HAYIR", "GERİ", "ZORLUK", "EFEKT SESİ",
      "MÜZİK SESİ", "DİL", "KLAVYE", "OYUN KOLU", "EKRAN", "TAM EKRAN", "GENİŞ EKRAN", "MENÜ STİLİ", "AÇIK", "KAPALI",
      "OYUN", "WINDOWS", "BİR TUŞA BAS", "BİR DÜĞMEYE BAS", "UYGULAMAK İÇİN YENİDEN BAŞLAT", "DÜĞME", "MACERADAN ÇIKILSIN MI?", "OYUNDAN VAZGEÇİLSİN Mİ?", "KONTROLLER", "JOYSTICK",
      "FİLTRE", "KESKİN", "ASLINA UYGUN", "CRT", "BAŞLA", "OYUN KOLU", "OYUN KOLU YOK", "DEVAM ET", "YENİ OYUN BAŞLASIN MI? KAYITLI İLERLEMEN SİLİNECEK.",
      "OYUN HIZI", "NORMAL", "HIZLI 70 HZ" },
};
static int lang(void) { return xb_lang(); }
/* German and Turkish replace the game's own Windows-side wording (dialogs, menus, string table; s./d./m. keys of lang/<code>.txt):
 * the game itself stays on English underneath. NULL for the other languages, which the game already has. */
static const char *tr_key(const char *key) { int l = xb_lang(); return LANG_IS_OWN(l) ? lang_text(l, key) : NULL; }
static void tr_copy(char *o, size_t n, const char *key, const char *fallback) {
    const char *t = tr_key(key); SDL_strlcpy(o, t ? t : fallback, n);
    for (char *p = o; *p; p++) if (*p == '\n' || *p == '\t') *p = ' ';
}   /* lang.c: settings.ini "language", else the game's own choice */
static const char *T(int id) { return LABELS[lang()][id]; }

/* ---------- 320x224 drawing ---------- */
static uint32_t buf[GH][GW];
/* while a menu is open the game's palette is darkened (console pause look); text keeps the undarkened colors */
static uint8_t pal_saved[256][3], pal_dark[256][3]; static bool dimmed;
#define PAL (dimmed ? pal_saved : screen_palette)
static inline void px(int x, int y, uint32_t c) { if ((unsigned)x < GW && (unsigned)y < GH) buf[y][x] = c; }
static void fill(int x, int y, int w, int h, uint32_t c) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) px(i, j, c); }
static uint32_t shade(uint32_t c, int num, int den) {
    uint32_t r = ((c >> 16) & 255) * num / den, g = ((c >> 8) & 255) * num / den, b = (c & 255) * num / den;
    return 0xFF000000u | SDL_min(r, 255u) << 16 | SDL_min(g, 255u) << 8 | SDL_min(b, 255u);
}

/* built-in 5x7 glyphs: punctuation the game font lacks, and a fallback when the game font is not loaded yet */
static const char FB_CHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?:-'/()<>+%\"_";
static const uint8_t FB_GLYPHS[][7] = {
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},{31,16,16,30,16,16,31},
    {31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,2,18,12},
    {17,18,20,24,20,18,17},{16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,17,25,21,19,17,17},{14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},{17,17,17,10,4,4,4},
    {31,1,2,4,8,16,31},{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{31,2,4,2,1,17,14},
    {2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
    {14,17,17,15,1,2,12},{0,0,0,0,0,12,12},{0,0,0,0,12,4,8},{4,4,4,4,4,0,4},{14,17,1,2,4,0,4},
    {0,12,12,0,12,12,0},{0,0,0,31,0,0,0},{4,4,8,0,0,0,0},{1,1,2,4,8,16,16},{2,4,8,8,8,4,2},
    {8,4,2,2,2,4,8},{2,4,8,16,8,4,2},{8,4,2,1,2,4,8},{0,4,4,31,4,4,0},{24,25,2,4,8,19,3},
    {10,10,0,0,0,0,0},{0,0,0,0,0,0,31},
};

typedef struct { uint32_t set; int w, h, size; uint32_t ink; } Font;
static Font font;
static void font_load(void) {
    memset(&font, 0, sizeof font);
    uint32_t s = R32(ADDR_FONT);
    if (s >= 0x1000 && s < 0xF0000000u) {
        int w = R8(s + 0xc), h = R8(s + 0xe), size = R16(s + 0xa);
        if (w > 0 && w <= 16 && h > 0 && h <= 16 && size >= w * h) { font.set = s; font.w = w; font.h = h; font.size = size; }
    }
    if (!font.set) { font.h = 7; font.ink = 0xFFE8C860u; return; }
    /* ink for the built-in glyphs: the brightest color of the game's 'A' */
    uint32_t best = 0xFFE8C860u; int best_l = -1;
    for (int i = 0; i < font.w * font.h; i++) {
        uint8_t v = R8(font.set + 0x10 + (uint32_t)i); if (!v) continue;
        int l = PAL[v][0] * 3 + PAL[v][1] * 6 + PAL[v][2];
        if (l > best_l) { best_l = l; best = 0xFF000000u | (uint32_t)PAL[v][0] << 16 | (uint32_t)PAL[v][1] << 8 | PAL[v][2]; }
    }
    font.ink = best;
}
static int game_frame(int ch) {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= '0' && ch <= '9') return ch - '0' + 26;
    return ch == ',' ? 36 : ch == '!' ? 37 : ch == '.' ? 38 : -1;
}
/* Text comes as UTF-8 (our labels, translations) or cp1252 (the game's own dialog texts). A character is drawn as
 * an upper-case base glyph plus an accent mark drawn over or under it (game_frame has no accented letters). */
enum { MK_NONE, MK_ACUTE, MK_GRAVE, MK_CIRC, MK_DIAER, MK_TILDE, MK_RING, MK_CEDIL, MK_BREVE, MK_DOT };
static uint32_t next_cp(const char **ps) {
    const unsigned char *s = (const unsigned char *)*ps; uint32_t c = s[0];
    if (c >= 0xC2 && c <= 0xDF && (s[1] & 0xC0) == 0x80) { *ps += 2; return (c & 0x1F) << 6 | (s[1] & 0x3F); }
    if (c >= 0xE0 && c <= 0xEF && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) { *ps += 3; return (c & 0x0F) << 12 | (uint32_t)(s[1] & 0x3F) << 6 | (s[2] & 0x3F); }
    *ps += 1;
    if (c >= 0x80 && c < 0xA0) {                      /* cp1252 extras */
        switch (c) { case 0x8A: return 0x160; case 0x9A: return 0x161; case 0x8E: return 0x17D; case 0x9E: return 0x17E;
                     case 0x8C: return 0x152; case 0x9C: return 0x153; case 0x9F: return 0x178; case 0x91: case 0x92: return '\''; default: return '?'; }
    }
    return c;
}
static int fold_cp(uint32_t c, int *mark) {
    *mark = MK_NONE;
    if (c >= 0xC0 && c <= 0xFF) {
        static const char base[] = "AAAAAAACEEEEIIIIDNOOOOOXOUUUUYPSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYPY";
        static const uint8_t mk[] = { MK_GRAVE, MK_ACUTE, MK_CIRC, MK_TILDE, MK_DIAER, MK_RING, 0, MK_CEDIL, MK_GRAVE, MK_ACUTE, MK_CIRC, MK_DIAER,
            MK_GRAVE, MK_ACUTE, MK_CIRC, MK_DIAER, 0, MK_TILDE, MK_GRAVE, MK_ACUTE, MK_CIRC, MK_TILDE, MK_DIAER, 0, 0, MK_GRAVE, MK_ACUTE, MK_CIRC, MK_DIAER, MK_ACUTE, 0, 0 };
        *mark = mk[(c - 0xC0) & 31];
        if (c == 0xDF) { *mark = 0; return 'S'; }
        return base[c - 0xC0];
    }
    switch (c) {
    case 0x11E: case 0x11F: *mark = MK_BREVE; return 'G';
    case 0x130: *mark = MK_DOT; return 'I';
    case 0x131: return 'I';
    case 0x15E: case 0x15F: *mark = MK_CEDIL; return 'S';
    case 0x160: case 0x161: return 'S';
    case 0x17D: case 0x17E: return 'Z';
    case 0x152: case 0x153: return 'O';
    case 0x178: *mark = MK_DIAER; return 'Y';
    case 0xB4: case 0x60: case 0x2019: case 0x2018: return '\'';
    case 0xBF: case 0xA1: return c == 0xBF ? '?' : '!';
    }
    return c < 0x80 ? SDL_toupper((int)c) : '?';
}
/* one character of s (advancing it): the glyph drawn and its accent mark */
static int fold_next(const char **s, int *mark) { return fold_cp(next_cp(s), mark); }
static int fold(unsigned char c) { int m; return fold_cp(c, &m); }
/* proportional spacing: a glyph advances by its inked columns + 1 (the fixed 8 px left gaps around 'I') */
static int glyph_span(int ch, int *left) {
    *left = 0;
    if (ch == ' ') return 5;
    int f = font.set ? game_frame(ch) : -1;
    if (f < 0) return SDL_strchr(FB_CHARS, ch) && ch ? 6 : 0;
    uint32_t a = font.set + 0x10 + (uint32_t)(f * font.size);
    int lo = font.w, hi = -1;
    for (int j = 0; j < font.h; j++) for (int i = 0; i < font.w; i++) if (R8(a + (uint32_t)(j * font.w + i))) { lo = SDL_min(lo, i); hi = SDL_max(hi, i); }
    if (hi < 0) return 5;
    *left = lo; return hi - lo + 2;
}
static int text_w(const char *s) {
    int w = 0, l, m;
    while (*s) { if (*s == '&') { s++; continue; } w += glyph_span(fold_next(&s, &m), &l); }
    return w > 0 ? w - 1 : 0;
}
static void glyph(int x, int y, int ch, int num, int den) {
    int f = font.set ? game_frame(ch) : -1;
    if (f >= 0) {
        uint32_t a = font.set + 0x10 + (uint32_t)(f * font.size);
        for (int j = 0; j < font.h; j++) for (int i = 0; i < font.w; i++) {
            uint8_t v = R8(a + (uint32_t)(j * font.w + i)); if (!v) continue;
            uint32_t c = 0xFF000000u | (uint32_t)PAL[v][0] << 16 | (uint32_t)PAL[v][1] << 8 | PAL[v][2];
            px(x + i, y + j, num == den ? c : shade(c, num, den));
        }
        return;
    }
    const char *p = SDL_strchr(FB_CHARS, ch); if (!p || !ch) return;
    const uint8_t *g = FB_GLYPHS[p - FB_CHARS];
    uint32_t c = num == den ? font.ink : shade(font.ink, num, den);
    int oy = y + font.h - 7;                          /* bottom-aligned with the game glyphs */
    for (int j = 0; j < 7; j++) for (int i = 0; i < 5; i++) if (g[j] & (16 >> i)) { px(x + 1 + i, oy + j, 0xFF000000u); px(x + i, oy + j, c); }
}
/* accent marks: drawn in the font's ink with the same 1 px shadow as the built-in glyphs, centred on the glyph's ink */
static void mark_px(int x, int y, uint32_t c) { px(x + 1, y + 1, 0xFF000000u); px(x, y, c); }
static void draw_mark(int x, int w, int y, int mark, int num, int den) {
    uint32_t c = num == den ? font.ink : shade(font.ink, num, den);
    int cx = x + (w - 1) / 2, t = y - 2, b = y + font.h;
    switch (mark) {
    case MK_ACUTE: mark_px(cx + 1, t - 1, c); mark_px(cx, t, c); break;
    case MK_GRAVE: mark_px(cx - 1, t - 1, c); mark_px(cx, t, c); break;
    case MK_CIRC:  mark_px(cx - 1, t, c); mark_px(cx, t - 1, c); mark_px(cx + 1, t, c); break;
    case MK_DIAER: mark_px(cx - 2, t, c); mark_px(cx + 2, t, c); break;
    case MK_TILDE: mark_px(cx - 2, t, c); mark_px(cx - 1, t - 1, c); mark_px(cx, t, c); mark_px(cx + 1, t - 1, c); break;
    case MK_RING:  mark_px(cx, t - 1, c); mark_px(cx - 1, t, c); mark_px(cx + 1, t, c); break;
    case MK_BREVE: mark_px(cx - 2, t - 1, c); mark_px(cx - 1, t, c); mark_px(cx, t, c); mark_px(cx + 1, t, c); mark_px(cx + 2, t - 1, c); break;
    case MK_DOT:   mark_px(cx, t, c); break;
    case MK_CEDIL: mark_px(cx, b, c); mark_px(cx - 1, b + 1, c); break;
    }
}
static void text(int x, int y, const char *s, int num, int den) {
    while (*s) {
        if (*s == '&') { s++; continue; }
        int mark, ch = fold_next(&s, &mark), l, w = glyph_span(ch, &l);
        glyph(x - l, y, ch, num, den);
        if (mark) draw_mark(x, w - 1, y, mark, num, den);
        x += w;
    }
}
static void text_c(int cx, int y, const char *s, int num, int den) { text(cx - text_w(s) / 2, y, s, num, den); }


/* ---------- menu state ----------
 * Vertical lists in the game font (the user found the console-style carousel hard to use): one item per line in a
 * centred block, boomerang cursor at the left of the selected line, the value on the same line in a right column.
 * Up/Down = choose, Left/Right = change the value, Enter = select / change, Esc = back.
 * Screens: the title menu (over the game's title screen, the game keeps running), the pause menu (replaces the quit
 * dialog, the game is paused), a yes/no question, the options list (over the hidden property sheet), and the
 * sub-lists LEVEL SELECT, CONTROLS (keyboard) and JOYSTICK. Long lists scroll. */
enum { S_TITLE, S_PAUSE, S_CONFIRM, S_OPTIONS, S_LEVELS, S_KEYS, S_PAD };
typedef struct { int kind, sel, scroll; } Screen;
static Screen stack[8]; static int depth;
enum { ACT_NONE, ACT_RESUME, ACT_QUIT, ACT_OPTIONS, ACT_COMMAND, ACT_START };
static int pending, pending_cmd;                      /* action run outside input handling (modal loop / title tick) */
static int confirm_act, confirm_cmd; static char confirm_text[160];
static uint32_t quit_dlg, sheet;                      /* hidden quit dialog / property sheet being driven */
static bool sheet_done;
static int capture_row = -1; static uint64_t capture_t; static bool capture_pad_armed;
static uint32_t focus_ctl;

/* the game is stopped inside a modal call (pause menu or property sheet): only then is the palette dimmed */
static bool game_stopped(void) { return quit_dlg || sheet; }
static void dim_update(void) {
    bool want = depth > 0 && game_stopped();
    if (want && !dimmed) {
        memcpy(pal_saved, screen_palette, sizeof pal_saved);
        for (int i = 0; i < 256; i++) for (int k = 0; k < 3; k++) pal_dark[i][k] = (uint8_t)(screen_palette[i][k] * 2 / 5);
        memcpy(screen_palette, pal_dark, sizeof pal_dark);
        dimmed = true;
    } else if (!want && dimmed) {
        if (!memcmp(screen_palette, pal_dark, sizeof pal_dark)) memcpy(screen_palette, pal_saved, sizeof pal_saved);   /* unless the game set a new palette meanwhile */
        dimmed = false;
    }
}
bool game_menu_active(void) { return depth > 0; }
uint32_t game_menu_focus(void) { return depth > 0 ? focus_ctl : 0; }
static void push(int kind, int sel) { if (depth < 8) { memset(&stack[depth], 0, sizeof stack[depth]); stack[depth].kind = kind; stack[depth].sel = sel; depth++; } dim_update(); dlg_changed(); }
static void pop(void) { if (depth > 0) depth--; capture_row = -1; dim_update(); dlg_changed(); }
static Screen *top(void) { return depth ? &stack[depth - 1] : NULL; }
static bool from_title(void) { return depth > 0 && stack[0].kind == S_TITLE; }

/* ---------- property sheet controls ---------- */
static Window *page_with(uint32_t signature_id) {
    uint32_t pages[16]; int n = dlg_sheet_pages(sheet, pages, 16);
    for (int i = 0; i < n; i++) {
        Window *p = win_get(pages[i]); if (!p) continue;
        for (int k = 0; k < p->child_n; k++) { Window *c = win_get(p->children[k]); if (c && c->id == signature_id && c->kind != CTL_STATIC) return p; }
    }
    return NULL;
}
static Window *ctl_in(Window *page, uint32_t id) {
    if (!page) return NULL;
    for (int k = 0; k < page->child_n; k++) { Window *c = win_get(page->children[k]); if (c && c->id == id && c->kind != CTL_STATIC) return c; }
    return NULL;
}
static Window *ctl(uint32_t signature, uint32_t id) { return ctl_in(page_with(signature), id); }
static void trim_label(const char *s, char *o, int n) {          /* "   Normal" -> "Normal", "Jump:" -> "Jump" */
    while (*s == ' ') s++;
    SDL_strlcpy(o, s, (size_t)n);
    size_t l = SDL_strlen(o); while (l && (o[l - 1] == ':' || o[l - 1] == ' ')) o[--l] = 0;
}
/* i-th short static label of a page (labels of the key boxes, in template order) */
static bool static_label(Window *page, int idx, char *o, int n) {
    if (!page) return false;
    for (int k = 0, m = 0; k < page->child_n; k++) {
        Window *c = win_get(page->children[k]);
        if (!c || c->kind != CTL_STATIC || (c->style & 0x1f) == 3 || !c->text[0] || SDL_strlen(c->text) > 24) continue;
        if (m++ == idx) { trim_label(c->text, o, n); return true; }
    }
    return false;
}

/* option items (console order first: MUSIC VOLUME, DIFFICULTY, CONTROLS; then the PC/Xibalba extras) */
enum { R_MUSIC_VOL, R_DIFFICULTY, R_CONTROLS, R_PAD, R_MUSIC, R_AMBIENT, R_SFX, R_SFX_VOL, R_LANGUAGE, R_FULLSCREEN, R_WIDESCREEN, R_FILTER, R_MENU_STYLE, R_LINK, R_SPEED };
static const uint32_t KEY_IDS[8] = { 1038, 1037, 1039, 1041, 1033, 1034, 1035, 1036 };   /* Jump Shoot Whip Select Up Down Left Right */
static const uint32_t LANG_IDS[4] = { 1027, 1028, 1029, 1030 };
static const char *const LANG_NAMES[LANG_COUNT] = { "ENGLISH", "FRANÇAIS", "ITALIANO", "ESPAÑOL", "DEUTSCH", "TÜRKÇE" };

static int option_rows(int *r) {
    int n = 0;
    bool snd = ctl(1008, 1008) != NULL;
    if (snd) r[n++] = R_MUSIC_VOL;
    if (ctl(1005, 1005)) r[n++] = R_DIFFICULTY;
    r[n++] = R_SPEED;
    if (ctl(1038, 1038)) r[n++] = R_CONTROLS;
    r[n++] = R_PAD;                                   /* our controller list (game_menu_pad.c), not the game's joystick page */
    if (snd) { r[n++] = R_MUSIC; r[n++] = R_AMBIENT; r[n++] = R_SFX; r[n++] = R_SFX_VOL; }
    if (ctl(1027, 1027)) r[n++] = R_LANGUAGE;
    r[n++] = R_FULLSCREEN; r[n++] = R_WIDESCREEN; r[n++] = R_FILTER;
    if (from_title()) r[n++] = R_LINK;                /* not during a game */
    return n;
}
static Window *row_ctl(int row) {
    switch (row) {
    case R_SFX: return ctl(1008, 1008);
    case R_SFX_VOL: return ctl(1008, 1013);
    case R_MUSIC: return ctl(1008, 1010);
    case R_MUSIC_VOL: return ctl(1008, 1012);
    case R_AMBIENT: return ctl(1008, 1023);
    default: return NULL;
    }
}
/* names of the eight actions (Jump Shoot Whip Select Up Down Left Right), from the Keyboard page */
static bool action_label(int i, char *o, int n) {
    char key[24]; SDL_snprintf(key, sizeof key, "d.213.x%d", 9 + i);
    const char *t = tr_key(key);
    if (t) { trim_label(t, o, n); return true; }
    return static_label(page_with(1038), i, o, n);
}
static Window *key_ctl(int i) { return ctl(1038, KEY_IDS[i]); }
static bool fullscreen_now(void) { SDL_Window *w = present_window(); return w && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN); }
static const char *onoff(bool v) { return T(v ? L_ON : L_OFF); }
/* setting "filter": 0 sharp, 1 faithful, 2 smooth (window_present.c) */
static const char *const FILTERS[3] = { "sharp", "faithful", "crt" };   /* "smooth" (xBR) was removed */
static int filter_index(void) { const char *f = setting_get("filter", "sharp"); if (!SDL_strcasecmp(f, "smooth")) return 1; for (int i = 1; i < 3; i++) if (!SDL_strcasecmp(f, FILTERS[i])) return i; return 0; }
/* setting "game_speed": normal, 70hz (winmm.c) */
static bool speed_70hz(void) { return !SDL_strcasecmp(setting_get("game_speed", "normal"), "70hz"); }
void game_speed_changed(void);   /* winmm.c */
static void row_label(int row, char *o, int n) {
    Window *c = row_ctl(row);
    int id = row == R_MUSIC_VOL ? L_MUSIC_VOLUME : row == R_DIFFICULTY ? L_DIFFICULTY : row == R_CONTROLS ? L_CONTROLS : row == R_PAD ? L_CONTROLLER :
             row == R_SFX_VOL ? L_SFX_VOLUME : row == R_LANGUAGE ? L_LANGUAGE : row == R_FULLSCREEN ? L_FULLSCREEN : row == R_WIDESCREEN ? L_WIDESCREEN :
             row == R_FILTER ? L_FILTER : row == R_MENU_STYLE ? L_MENU_STYLE : row == R_SPEED ? L_SPEED : -1;
    if (row == R_LINK) SDL_strlcpy(o, "RECOMP: MIASIMBILIR", (size_t)n);
    else if (row == R_AMBIENT && lang() == LANG_IT) SDL_strlcpy(o, "SUONI AMBIENTE CD", (size_t)n);    /* the game's own */
    else if (row == R_AMBIENT && lang() == LANG_ES) SDL_strlcpy(o, "SONIDO AMBIENTE CD", (size_t)n);   /* wording leaves no room for the values */
    else if (id >= 0) SDL_strlcpy(o, T(id), (size_t)n);
    else if (c) {                                      /* the game's own wording: SOUND EFFECTS, CD MUSIC, CD AMBIENT SOUNDS */
        char key[32]; SDL_snprintf(key, sizeof key, "d.205.%d", row == R_SFX ? 1008 : row == R_MUSIC ? 1010 : 1023);
        const char *t = tr_key(key); trim_label(t ? t : c->text, o, n);
    }
    else o[0] = 0;
}
/* volume as the console shows it: 0..9 (vertical trackbars: the top, i.e. the minimum position, is full volume) */
static int vol_level(Window *c) { int range = c->tb_max - c->tb_min; return range > 0 ? ((c->tb_max - (int)c->state) * 9 + range / 2) / range : 0; }
static void row_value(int row, char *o, int n) {
    static const char *const WIDE[3] = { "4:3", "16:9", "16:10" };
    o[0] = 0;
    Window *c = row_ctl(row);
    switch (row) {
    case R_DIFFICULTY: {
        Window *h = ctl(1005, 1006), *nm = ctl(1005, 1005); bool hard = h && h->state;
        const char *t = tr_key(hard ? "d.203.1006" : "d.203.1005");
        trim_label(t ? t : hard ? h->text : nm ? nm->text : "", o, n); return;
    }
    case R_LANGUAGE: SDL_strlcpy(o, LANG_NAMES[xb_lang()], (size_t)n); return;
    case R_SFX_VOL: case R_MUSIC_VOL: if (c) SDL_snprintf(o, (size_t)n, "%d", vol_level(c)); return;
    case R_FULLSCREEN: SDL_strlcpy(o, onoff(fullscreen_now()), (size_t)n); return;
    case R_WIDESCREEN: SDL_strlcpy(o, WIDE[SDL_clamp(setting_get_int("widescreen", 0), 0, 2)], (size_t)n); return;
    case R_SPEED: SDL_strlcpy(o, T(speed_70hz() ? L_SPEED_70HZ : L_SPEED_NORMAL), (size_t)n); return;
    case R_FILTER: SDL_strlcpy(o, T(L_SHARP + filter_index()), (size_t)n); return;
    case R_MENU_STYLE: SDL_strlcpy(o, game_menu_enabled() ? T(L_GAME) : T(L_WINDOWS), (size_t)n); return;
    case R_CONTROLS: case R_PAD: case R_LINK: return;
    default: if (c) SDL_strlcpy(o, onoff(c->state != 0), (size_t)n); return;
    }
}

/* ---------- level list (the game's File menu: enabled items are the levels it has unlocked) ---------- */
typedef struct { uint16_t id; char text[64]; } Level;
static int levels_get(Level *lv, int max) {
    uint16_t ids[64], fl[64]; char tx[64][64];
    int n = dlg_menu_items(0, ids, fl, tx, 64), k = 0;
    for (int i = 0; i < n && k < max; i++) {
        /* level commands only: not Exit (40026), About (40025) or the help items */
        bool level = (ids[i] >= 40001 && ids[i] <= 40023 && (ids[i] < 40013 || ids[i] > 40015)) || (ids[i] >= 40031 && ids[i] <= 40034);
        if (ids[i] == CMD_NEW_GAME || (level && !(fl[i] & 3))) { lv[k].id = ids[i]; SDL_strlcpy(lv[k].text, tx[i], 64); k++; }
    }
    return k;
}
/* the game asks before abandoning a game in progress (same test as 0x43a2a0) */
static bool game_in_progress(void) {
    uint32_t st = R32(0x451a2c);
    return R32(0x451914) && R32(0x46fb54) >= 0x800 && st != 0xf && st != 0x15 && st != 0x16 && st != 0x17;
}

/* ---------- items of the current screen ---------- */
typedef struct { char label[64], value[96]; int tag; bool changeable, disabled; } Item;
enum { T_START, T_RESUME, T_OPTIONS, T_LEVELS, T_QUIT, T_YES, T_NO, T_CONTINUE };
#define ITEM_MAX 40
static int items(Item *it) {
    Screen *s = top(); if (!s) return 0;
    int n = 0;
    memset(it, 0, sizeof(Item) * ITEM_MAX);
    switch (s->kind) {
    case S_TITLE: case S_PAUSE: {
        int ids[4] = { s->kind == S_TITLE ? L_START : L_RESUME, L_OPTIONS, L_LEVELS, L_QUIT };
        int tags[4] = { s->kind == S_TITLE ? T_START : T_RESUME, T_OPTIONS, T_LEVELS, T_QUIT };
        if (s->kind == S_TITLE) ids[0] = L_NEW_GAME;        /* the title says NEW GAME (user's choice), CONTINUE above it when saved */
        if (s->kind == S_TITLE && progress_have_save()) { SDL_strlcpy(it[n].label, T(L_CONTINUE), 64); it[n].tag = T_CONTINUE; n++; }
        for (int i = 0; i < 4; i++, n++) { SDL_strlcpy(it[n].label, T(ids[i]), 64); it[n].tag = tags[i]; }
        break;
    }
    case S_CONFIRM:
        SDL_strlcpy(it[0].label, T(L_YES), 64); it[0].tag = T_YES;
        SDL_strlcpy(it[1].label, T(L_NO), 64); it[1].tag = T_NO; n = 2;
        break;
    case S_LEVELS: {
        Level lv[32]; int nl = levels_get(lv, 32);
        for (int i = 0; i < nl && n < ITEM_MAX; i++) {
            if (lv[i].id == CMD_NEW_GAME && from_title()) continue;   /* START does that on the title menu */
            char key[24]; SDL_snprintf(key, sizeof key, "m.%u", (unsigned)lv[i].id);
            if (lv[i].id == CMD_NEW_GAME) SDL_strlcpy(it[n].label, T(L_NEW_GAME), 64); else tr_copy(it[n].label, 64, key, lv[i].text);
            it[n].tag = lv[i].id; n++;
        }
        break;
    }
    case S_OPTIONS: {
        int r[16]; int nr = option_rows(r);
        for (int i = 0; i < nr; i++) {
            row_label(r[i], it[n].label, 64); row_value(r[i], it[n].value, 96); it[n].tag = r[i];
            Window *c = row_ctl(r[i]); it[n].disabled = c && c->disabled;
            it[n].changeable = r[i] != R_CONTROLS && r[i] != R_PAD && r[i] != R_LINK;
            n++;
        }
        break;
    }
    case S_KEYS: {
        bool blink = (SDL_GetTicks() / 400) & 1;
        for (int i = 0; i < 8; i++) {
            Window *c = key_ctl(i);
            it[n].tag = i; it[n].disabled = !c || c->disabled;
            if (!action_label(i, it[n].label, 64)) SDL_snprintf(it[n].label, 64, "%d", i + 1);
            if (capture_row == 1000 + i) SDL_strlcpy(it[n].value, blink ? T(L_PRESS_KEY) : "", 96);
            else SDL_strlcpy(it[n].value, c ? c->text : "?", 96);
            n++;
        }
        break;
    }
    case S_PAD: {                                     /* controller: the four actions (names from the Keyboard page) */
        static const char *const ACT[GP_ACTIONS] = { "JUMP", "SHOOT", "WHIP", "SELECT WEAPON" };
        bool blink = (SDL_GetTicks() / 400) & 1, have = gpad_get() != NULL;
        for (int i = 0; i < GP_ACTIONS; i++) {
            if (!action_label(i, it[n].label, 64)) SDL_strlcpy(it[n].label, ACT[i], 64);
            it[n].tag = i; it[n].disabled = !have;
            if (capture_row == 2000 + i) SDL_strlcpy(it[n].value, blink ? T(L_PRESS_BUTTON) : "", 96);
            else SDL_strlcpy(it[n].value, gpad_button_name(gpad_action_button(i)), 96);
            n++;
        }
        break;
    }
    }
    return n;
}

/* ---------- actions ---------- */
static void ask(int act, int cmd, const char *msg) {
    confirm_act = act; confirm_cmd = cmd; SDL_strlcpy(confirm_text, msg, sizeof confirm_text);
    push(S_CONFIRM, 1);                               /* default NO */
}
static void do_action(int act, int cmd) { pending = act; pending_cmd = cmd; }
static void quit_dialog_text(char *o, int n) {
    Window *d = win_get(quit_dlg); o[0] = 0;
    if (d) for (int k = 0; k < d->child_n; k++) { Window *c = win_get(d->children[k]); if (c && c->kind == CTL_STATIC && (c->style & 0x1f) != 3 && c->text[0]) { SDL_strlcpy(o, c->text, (size_t)n); return; } }
    SDL_strlcpy(o, T(L_QUIT_ASK), (size_t)n);
}
static int cur_tag(void) { Item it[ITEM_MAX]; Screen *s = top(); int n = items(it); return s && s->sel >= 0 && s->sel < n ? it[s->sel].tag : -1; }
static void start_capture(Window *c, int row) {
    if (!c || c->disabled) return;
    capture_row = row; capture_t = SDL_GetTicks(); capture_pad_armed = false;
    focus_ctl = c->h; dlg_set_focus(c->parent, c->h); dlg_changed();
}
/* Left (-1) / Right (+1): change the value of the selected line */
static void change(int dir) {
    Screen *s = top(); if (!s) return;
    if (s->kind != S_OPTIONS) return;
    int row = cur_tag(); Window *c = row_ctl(row);
    switch (row) {
    case R_DIFFICULTY: { Window *nm = ctl(1005, 1005), *h = ctl(1005, 1006); if (nm && h) dlg_click(h->state ? nm->h : h->h); return; }
    case R_LANGUAGE: {
        /* six choices: the game's own four (its radio buttons, so its Windows side follows), German and Turkish, which keep
         * the game on English underneath; our choice is kept in settings.ini "language" (lang.c) */
        int next = ((xb_lang() + (dir < 0 ? -1 : 1)) % LANG_COUNT + LANG_COUNT) % LANG_COUNT;
        Window *r = ctl(1027, LANG_IDS[LANG_IS_OWN(next) ? LANG_EN : next]);
        if (r && !r->disabled && !r->state) dlg_click(r->h);
        setting_set("language", xb_lang_code(next));
        dlg_changed();
        return;
    }
    case R_SFX_VOL: case R_MUSIC_VOL:
        if (c && !c->disabled) { int range = c->tb_max - c->tb_min, lvl = SDL_clamp(vol_level(c) + dir, 0, 9); dlg_track_set(c->h, c->tb_max - (range * lvl + 4) / 9); dlg_changed(); }
        return;
    case R_CONTROLS: case R_PAD: case R_LINK: return;
    case R_FULLSCREEN: setting_set_int("fullscreen", !fullscreen_now()); present_apply_display_settings(); dlg_changed(); return;
    case R_WIDESCREEN: setting_set_int("widescreen", (SDL_clamp(setting_get_int("widescreen", 0), 0, 2) + (dir < 0 ? 2 : 1)) % 3); present_apply_display_settings(); dlg_changed(); return;
    case R_SPEED: setting_set("game_speed", speed_70hz() ? "normal" : "70hz"); game_speed_changed(); dlg_changed(); return;
    case R_FILTER: setting_set("filter", FILTERS[(filter_index() + (dir < 0 ? 2 : 1)) % 3]); present_apply_display_settings(); dlg_changed(); return;
    case R_MENU_STYLE: setting_set("menu_style", game_menu_enabled() ? "windows" : "game"); dlg_changed(); return;
    default: if (c && c->kind == CTL_BUTTON && !c->disabled) dlg_click(c->h); return;
    }
}
#define VIS_MAX 9                                     /* rows shown at once; longer lists scroll */
static void move_sel(int dir) {
    Screen *s = top(); if (!s) return;
    Item it[ITEM_MAX]; int n = items(it); if (n <= 0) return;
    s->sel = ((s->sel + dir) % n + n) % n;            /* wraps around */
    dlg_changed();
}
/* the maker's page, in the player's browser; automated runs only log it */
static void open_link(void) {
    log_msg("link: " APP_LINK);
    if (!test_auto() && !SDL_OpenURL(APP_LINK)) log_msg("link: cannot open it: %s", SDL_GetError());
}
/* Enter on the selected line */
static void activate(void) {
    Screen *s = top(); if (!s) return;
    int tag = cur_tag(); if (tag < 0) return;
    switch (s->kind) {
    case S_TITLE: case S_PAUSE:
        if (tag == T_CONTINUE) { progress_continue_arm(); do_action(ACT_COMMAND, (int)CMD_LEVEL_1); }   /* src/hooks/progress.c */
        else if (tag == T_START) { if (s->kind == S_TITLE && progress_have_save()) ask(ACT_START, 0, T(L_OVERWRITE)); else do_action(ACT_START, 0); }
        else if (tag == T_RESUME) do_action(ACT_RESUME, 0);
        else if (tag == T_OPTIONS) do_action(ACT_OPTIONS, 0);
        else if (tag == T_LEVELS) { Level lv[32]; if (levels_get(lv, 32)) push(S_LEVELS, 0); }
        else { char q[160]; if (quit_dlg) quit_dialog_text(q, sizeof q); else SDL_strlcpy(q, T(L_QUIT_ASK), sizeof q); if (tr_key("d.124.x2")) tr_copy(q, sizeof q, "d.124.x2", q); ask(ACT_QUIT, 0, q); }
        return;
    case S_CONFIRM: if (tag == T_YES) do_action(confirm_act, confirm_cmd); else pop(); return;
    case S_LEVELS:
        if (game_in_progress()) { const char *m = GS(ADDR_ABANDON); char q[160]; tr_copy(q, sizeof q, "s.232", *m ? m : T(L_ABANDON)); ask(ACT_COMMAND, tag, q); }
        else if (progress_have_save()) ask(ACT_COMMAND, tag, T(L_OVERWRITE));   /* a level start replaces the save */
        else do_action(ACT_COMMAND, tag);
        return;
    case S_OPTIONS:
        if (tag == R_CONTROLS) push(S_KEYS, 0);
        else if (tag == R_PAD) push(S_PAD, 0);
        else if (tag == R_LINK) open_link();
        else if (tag != R_MUSIC_VOL && tag != R_SFX_VOL) change(1);
        return;
    case S_KEYS: start_capture(key_ctl(tag), 1000 + tag); return;
    case S_PAD: if (gpad_get()) { capture_row = 2000 + tag; capture_t = SDL_GetTicks(); capture_pad_armed = false; dlg_changed(); } return;
    }
}
static void back(void) {
    Screen *s = top(); if (!s) return;
    if (capture_row >= 0) { capture_row = -1; dlg_changed(); return; }
    if (s->kind == S_PAUSE) do_action(ACT_RESUME, 0);
    else if (s->kind == S_TITLE) { Item it[ITEM_MAX]; int n = items(it); if (cur_tag() != T_QUIT && n > 0) { s->sel = n - 1; dlg_changed(); } }   /* Esc on the title menu: go to QUIT */
    else pop();
}

/* ---------- input ---------- */
static void capture_key(uint32_t msg, uint32_t vk, uint32_t l) {
    Window *c = key_ctl(capture_row - 1000); capture_row = -1; dlg_changed();
    if (!c || vk == 0x1B) return;
    win_call(c->parent, 0, 0, 0);                     /* WM_NULL: the Keyboard/Joystick page procs store their hwnd (0x453300) on any message */
    /* same path as a key pressed in the game's key box (window_dialog.c dlg_key: subclassed edit control) */
    win_call(c->h, msg, vk, l);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == ' ')
        if (win_get(c->h)) win_call(c->h, WM_CHAR_, vk >= 'A' && vk <= 'Z' ? vk + 32 : vk, l);
    log_msg("game menu: key %02x assigned -> \"%s\"", vk, win_get(c->h) ? win_get(c->h)->text : "?");
}
bool game_menu_key(uint32_t msg, uint32_t vk, uint32_t l) {
    if (!depth) return false;
    if (msg != WM_KEYDOWN_ && msg != WM_SYSKEYDOWN_) return true;
    if (capture_row >= 1000 && capture_row < 2000) { if (!(l & (1u << 30))) capture_key(msg, vk, l); return true; }
    if (capture_row >= 0) { if (vk == 0x1B) back(); return true; }   /* waiting for a gamepad button */
    switch (vk) {
    case 0x26: move_sel(-1); break;
    case 0x28: move_sel(1); break;
    case 0x25: change(-1); break;
    case 0x27: change(1); break;
    case 0x0D: case 0x20: if (!(l & (1u << 30))) activate(); break;
    case 0x1B: if (!(l & (1u << 30))) back(); break;
    default: break;
    }
    return true;
}

/* ---------- geometry (computed while drawing, used by the mouse) ---------- */
static int geo_x0, geo_x1, geo_y0, geo_rh, geo_first, geo_vis, geo_vx;

bool game_menu_mouse(int kind, int x, int y, int button) {
    if (!depth) return false;
    if (capture_row >= 0) return true;
    Screen *s = top();
    int gx = x / 2, gy = y * GH / SCREEN_H;
    if (kind == 1 && button == 3) { back(); return true; }
    if (kind != 1 || geo_rh <= 0) return true;
    if (gx < geo_x0 - 16 || gx >= geo_x1 + 16) return true;
    if (gy < geo_y0 && gy >= geo_y0 - geo_rh && geo_first > 0) { move_sel(-1); return true; }   /* the "more above" marker */
    if (gy < geo_y0) return true;
    int r = (gy - geo_y0) / geo_rh;
    if (r >= geo_vis) { if (r == geo_vis) move_sel(1); return true; }
    int i = geo_first + r;
    Item it[ITEM_MAX]; int n = items(it); if (i >= n) return true;
    if (i != s->sel) { s->sel = i; dlg_changed(); return true; }
    if (it[i].changeable && s->kind == S_OPTIONS && geo_vx && gx >= geo_vx - 8) change(1);   /* click on the value: next value */
    else activate();
    return true;
}

/* ---------- gamepad ---------- */
static uint32_t pad_prev;
enum { P_UP = 1, P_DOWN = 2, P_LEFT = 4, P_RIGHT = 8, P_A = 16, P_B = 32, P_START = 64 };
/* menu buttons: positional South (A / Cross) confirm, East (B / Circle) back, Start */
static uint32_t pad_state(void) {
    SDL_Gamepad *g = gpad_get(); if (!g) return 0;
    uint32_t b = 0;
    if (gpad_dir(0)) b |= P_UP;
    if (gpad_dir(1)) b |= P_DOWN;
    if (gpad_dir(2)) b |= P_LEFT;
    if (gpad_dir(3)) b |= P_RIGHT;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH)) b |= P_A;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST)) b |= P_B;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START)) b |= P_START;
    return b;
}
bool game_menu_pad_start(void) {
    if (depth || !game_menu_enabled()) return false;
    uint32_t b = pad_state(), pressed = b & ~pad_prev; pad_prev = b;
    return (pressed & P_START) != 0;
}
static void pad_dir(uint32_t d) {
    if (d & P_UP) move_sel(-1);
    if (d & P_DOWN) move_sel(1);
    if (d & P_LEFT) change(-1);
    if (d & P_RIGHT) change(1);
}
static void pad_poll(void) {
    gpad_block_game_input();
    static uint64_t repeat_t; static uint32_t repeat_dir;
    uint32_t b = pad_state(), pressed = b & ~pad_prev; pad_prev = b;
    uint64_t t = SDL_GetTicks();
    if (capture_row >= 2000) {                        /* remapping: the next controller button (Start cancels) */
        int btn = gpad_any_button();
        if (btn < 0) capture_pad_armed = true;
        else if (capture_pad_armed) {
            int a = capture_row - 2000; capture_row = -1; dlg_changed();
            if (btn != SDL_GAMEPAD_BUTTON_START) gpad_assign(a, btn);
            pad_prev = b | P_A | P_B | P_START;      /* the button that was just assigned does not also act in the menu */
        }
        if (t - capture_t > 8000 || !gpad_get()) { capture_row = -1; dlg_changed(); }
        return;
    }
    if (capture_row >= 1000) return;                  /* waiting for a keyboard key */
    pad_dir(pressed);
    if (pressed & P_A) activate();
    if (pressed & P_B) back();
    if (pressed & P_START) {                          /* Start: closes the pause menu, START on the title menu */
        Screen *s = top();
        if (s && s->kind == S_PAUSE) do_action(ACT_RESUME, 0);
        else if (s && s->kind == S_TITLE) activate();
        else back();
    }
    uint32_t dir = b & (P_UP | P_DOWN | P_LEFT | P_RIGHT);
    if (pressed & dir) { repeat_dir = dir; repeat_t = t + 350; }
    else if (dir && dir == repeat_dir && t >= repeat_t) { repeat_t = t + 110; pad_dir(dir); }
    else if (!dir) repeat_dir = 0;
}

/* ---------- drawing ---------- */
/* boomerang cursor (the Genesis menus use the boomerang icon), drawn as pixel art: '#' wood, '+' light edge */
static void boomerang(int x, int y) {
    static const char *const art[7] = { "++.....", ".#++...", "..##++.", "...###+", "..###..", ".##....", "##....." };
    for (int j = 0; j < 7; j++) for (int i = 0; art[j][i]; i++) {
        char c = art[j][i]; if (c == '.') continue;
        px(x + i + 1, y + j + 1, 0xFF000000u);
        px(x + i, y + j, c == '+' ? 0xFFF4C878u : 0xFFB86A28u);
    }
}
static void wrap_lines(const char *s, char out[3][40], int max_chars) {
    for (int i = 0; i < 3; i++) out[i][0] = 0;
    int line = 0; const char *p = s;
    while (*p && line < 3) {
        while (*p == ' ') p++;
        int n = (int)SDL_strlen(p); if (n <= max_chars) { SDL_strlcpy(out[line], p, 40); break; }
        int cut = max_chars; while (cut > 0 && p[cut] != ' ') cut--;
        if (cut == 0) cut = max_chars;
        SDL_strlcpy(out[line], p, (size_t)SDL_min(cut + 1, 40)); p += cut; line++;
    }
}
#define GOLD 0xFFF4C878u
/* small solid triangle: dir 0 up, 1 down, 2 left, 3 right (h = 4 px) */
static void tri(int x, int y, int dir) {
    for (int j = 0; j < 4; j++) {
        int a = dir == 0 || dir == 2 ? j : 3 - j;    /* half-width grows away from the tip */
        if (dir < 2) { fill(x - a + 1, y + j + 1, 2 * a + 1, 1, 0xFF000000u); fill(x - a, y + j, 2 * a + 1, 1, GOLD); }
        else { fill(x + j + 1, y - a + 1, 1, 2 * a + 1, 0xFF000000u); fill(x + j, y - a, 1, 2 * a + 1, GOLD); }
    }
}
/* the flag beside the language name: 15x9 game pixels, drawn here (W white, K black, R red, B blue, G green, Y yellow, M maroon) */
#define FLAG_W 15
#define FLAG_H 9
#define FLAG_GAP 6                                    /* between the name and the flag */
#define FLAG_ROWS3(r) r, r, r
static const char *const FLAGS[LANG_COUNT][FLAG_H] = {
    [LANG_EN] = { "RWBBBBWRWBBBBWR", "WRWBBBWRWBBBWRW", "BWRWBBWRWBBWRWB", "WWWWWWWRWWWWWWW", "RRRRRRRRRRRRRRR",
                  "WWWWWWWRWWWWWWW", "BWRWBBWRWBBWRWB", "WRWBBBWRWBBBWRW", "RWBBBBWRWBBBBWR" },
    [LANG_FR] = { FLAG_ROWS3("BBBBBWWWWWRRRRR"), FLAG_ROWS3("BBBBBWWWWWRRRRR"), FLAG_ROWS3("BBBBBWWWWWRRRRR") },
    [LANG_IT] = { FLAG_ROWS3("GGGGGWWWWWRRRRR"), FLAG_ROWS3("GGGGGWWWWWRRRRR"), FLAG_ROWS3("GGGGGWWWWWRRRRR") },
    [LANG_ES] = { "RRRRRRRRRRRRRRR", "RRRRRRRRRRRRRRR", "YYYYYYYYYYYYYYY", "YYYMMYYYYYYYYYY", "YYYMMYYYYYYYYYY",
                  "YYYMMYYYYYYYYYY", "YYYYYYYYYYYYYYY", "RRRRRRRRRRRRRRR", "RRRRRRRRRRRRRRR" },
    [LANG_DE] = { FLAG_ROWS3("KKKKKKKKKKKKKKK"), FLAG_ROWS3("RRRRRRRRRRRRRRR"), FLAG_ROWS3("YYYYYYYYYYYYYYY") },
    [LANG_TR] = { "RRRRRRRRRRRRRRR", "RRRRWWWRRRRRRRR", "RRRWWRRWRRRRRRR", "RRWWRRRRRWRRRRR", "RRWWRRRRWWWRRRR",
                  "RRWWRRRRRWRRRRR", "RRRWWRRWRRRRRRR", "RRRRWWWRRRRRRRR", "RRRRRRRRRRRRRRR" },
};
static void draw_flag(int x, int y, int l, int num, int den) {
    fill(x - 1, y - 1, FLAG_W + 2, FLAG_H + 2, shade(0xFFB0A090u, num, den));   /* thin frame: keeps the black band readable */
    for (int j = 0; j < FLAG_H; j++)
        for (int i = 0; i < FLAG_W; i++) {
            uint32_t c;
            switch (FLAGS[l][j][i]) {
            case 'W': c = 0xFFF4F4F4u; break;
            case 'R': c = 0xFFD8202Cu; break;
            case 'B': c = 0xFF20409Cu; break;
            case 'G': c = 0xFF109048u; break;
            case 'Y': c = 0xFFF8C820u; break;
            case 'M': c = 0xFF983018u; break;
            default:  c = 0xFF101010u; break;
            }
            px(x + i, y + j, shade(c, num, den));
        }
}
static int value_w(const Screen *s, const Item *it) {   /* a row's value, with the flag on the language row */
    return text_w(it->value) + (s->kind == S_OPTIONS && it->tag == R_LANGUAGE ? FLAG_GAP + FLAG_W + 1 : 0);
}
static void draw_menu(void) {
    Screen *s = top(); if (!s) return;
    int fh = font.h ? font.h : 7, rh = fh + 5;
    bool blink = (SDL_GetTicks() / 400) & 1;
    Item it[ITEM_MAX];
    int n = items(it);
    if (n <= 0) { geo_rh = 0; return; }
    s->sel = SDL_clamp(s->sel, 0, n - 1);
    int vis = SDL_min(n, VIS_MAX);
    bool title_box = s->kind == S_TITLE && !game_stopped() && from_title();
    if (title_box && n > 4) rh = fh + 4;              /* five title rows: a little tighter, so the box ends above the version line */
    if (s->sel < s->scroll) s->scroll = s->sel;
    if (s->sel >= s->scroll + vis) s->scroll = s->sel - vis + 1;
    s->scroll = SDL_clamp(s->scroll, 0, n - vis);
    /* columns: labels left-aligned, values left-aligned in a second column */
    int lw = 0, vw = 0;
    for (int i = 0; i < n; i++) { lw = SDL_max(lw, text_w(it[i].label)); vw = SDL_max(vw, value_w(s, &it[i])); }
    if (s->kind == S_KEYS || s->kind == S_PAD) vw = SDL_max(vw, text_w(T(s->kind == S_KEYS ? L_PRESS_KEY : L_PRESS_BUTTON)));
    int gap = vw ? 24 : 0, max_w = GW - 40;
    if (lw + gap + vw > max_w) vw = SDL_max(0, max_w - lw - gap);   /* values are clipped rather than pushed off screen */
    int bw = lw + gap + vw, x0 = (GW - bw) / 2 + 6, vx = x0 + lw + gap;   /* +6: labels and the cursor (12 px left) are centred together */
    int bh = vis * rh;
    int y0 = s->kind == S_TITLE ? 150 : s->kind == S_CONFIRM ? GH / 2 + 4 : (GH - bh) / 2 + 8;
    if (!game_stopped() && from_title()) {             /* over the running title: below the logo */
        y0 = SDL_max(40, GH - bh - 22);
        if (title_box) y0 = n > 4 ? 153 : 154;         /* box top just below the banner's stones */
    }
    /* heading */
    const char *head = s->kind == S_OPTIONS ? T(L_OPTIONS) : s->kind == S_LEVELS ? T(L_LEVELS) : s->kind == S_KEYS ? T(L_CONTROLS) : s->kind == S_PAD ? T(L_CONTROLLER) : NULL;
    char lines[3][40]; int nl = 0;
    if (s->kind == S_CONFIRM) { wrap_lines(confirm_text, lines, 34); nl = lines[2][0] ? 3 : lines[1][0] ? 2 : 1; }
    else if (head) {
        SDL_strlcpy(lines[0], head, 40); nl = 1;
        if (s->kind == S_PAD) { const char *nm = gpad_name(); char u[40]; SDL_strlcpy(u, nm ? nm : T(L_NO_CONTROLLER), sizeof u); SDL_strlcpy(lines[1], u, 40); nl = 2; }
    }
    int head_y = y0 - 8 - nl * (fh + 3) - (s->scroll > 0 || n > vis ? 4 : 0);
    /* over the running title screen (palette not dimmed) a dark translucent plaque keeps the words readable */
    if (!dimmed) {
        int px0 = x0 - 24, px1 = x0 + bw + 12, py0 = (nl ? head_y : y0) - 6, py1 = y0 + bh + (n > vis ? 8 : 2);
        for (int i = 0; i < nl; i++) { int w = text_w(lines[i]); px0 = SDL_min(px0, GW / 2 - w / 2 - 12); px1 = SDL_max(px1, GW / 2 + w / 2 + 12); }
        /* (the plaque used to be widened over the game's "PRESS ANY KEY TO START"; that text is now hidden by the
         *  title_no_text hook, so the plaque stays as wide as its words and clear of the two totems' chins) */
        if (title_box) { px0 = SDL_min(px0, 80); px1 = SDL_max(px1, 240); }   /* as wide as the "THE MAYAN ADVENTURE" banner (80..240) */
        { int half = SDL_max(GW / 2 - px0, px1 - GW / 2); px0 = GW / 2 - half; px1 = GW / 2 + half; }   /* symmetric about the centre */
        fill(px0, py0, px1 - px0, py1 - py0, from_title() && !game_stopped() ? 0xFF1A1008u : 0xE0100804u);
        fill(px0, py0, px1 - px0, 1, 0xFF8A5A24u); fill(px0, py1 - 1, px1 - px0, 1, 0xFF8A5A24u);
        fill(px0, py0, 1, py1 - py0, 0xFF8A5A24u); fill(px1 - 1, py0, 1, py1 - py0, 0xFF8A5A24u);
    }
    for (int i = 0; i < nl; i++) text_c(GW / 2, head_y + i * (fh + 3), lines[i], 1, 1);
    /* rows */
    for (int r = 0; r < vis; r++) {
        int i = s->scroll + r, y = y0 + r * rh;
        bool sel = i == s->sel, dis = it[i].disabled;
        int num = dis ? (sel ? 1 : 2) : (sel ? 1 : 3), den = dis ? (sel ? 2 : 5) : (sel ? 1 : 4);
        text(x0, y, it[i].label, num, den);
        if (it[i].value[0] && vw > 0) {
            char v[96]; SDL_strlcpy(v, it[i].value, sizeof v);
            while (v[0] && text_w(v) > vw) v[SDL_strlen(v) - 1] = 0;
            text(vx, y, v, num, den);
            int end = vx + text_w(v);
            if (s->kind == S_OPTIONS && it[i].tag == R_LANGUAGE) {
                draw_flag(end + FLAG_GAP, y + (fh - FLAG_H) / 2, xb_lang(), num, den);
                end += FLAG_GAP + FLAG_W + 1;
            }
            if (sel && it[i].changeable && !dis && capture_row < 0) {   /* Left/Right markers around the selected value */
                tri(vx - 9, y + fh / 2, 2);
                tri(end + 5, y + fh / 2, 3);
            }
        }
        if (sel) boomerang(x0 - 16 - (blink ? 1 : 0), y + (fh - 7) / 2);
    }
    /* scroll markers */
    if (s->scroll > 0) tri(GW / 2, y0 - 7, 0);
    if (s->scroll + vis < n) tri(GW / 2, y0 + bh, 1);
    geo_x0 = x0; geo_x1 = x0 + bw; geo_y0 = y0; geo_rh = rh; geo_first = s->scroll; geo_vis = vis; geo_vx = vw ? vx : 0;
}

/* a tiny 6 px high pixel font of our own (drawn on the 640x480 layer, i.e. at half the game's pixel size) for the
 * version line on the title menu: light letters with a dark shadow, like the game's font */
typedef struct { char ch; uint8_t w; uint8_t rows[6]; } TinyGlyph;
static const TinyGlyph TINY[] = {
    { 'A', 4, { 6, 9, 9, 15, 9, 9 } },
    { 'B', 4, { 14, 9, 14, 9, 9, 14 } },
    { 'C', 4, { 7, 8, 8, 8, 8, 7 } },
    { 'D', 4, { 14, 9, 9, 9, 9, 14 } },
    { 'E', 4, { 15, 8, 14, 8, 8, 15 } },
    { 'F', 4, { 15, 8, 14, 8, 8, 8 } },
    { 'G', 4, { 7, 8, 11, 9, 9, 7 } },
    { 'H', 4, { 9, 9, 15, 9, 9, 9 } },
    { 'I', 3, { 7, 2, 2, 2, 2, 7 } },
    { 'J', 4, { 3, 1, 1, 1, 9, 6 } },
    { 'K', 4, { 9, 10, 12, 10, 9, 9 } },
    { 'L', 4, { 8, 8, 8, 8, 8, 15 } },
    { 'M', 5, { 17, 27, 21, 17, 17, 17 } },
    { 'N', 4, { 9, 13, 11, 9, 9, 9 } },
    { 'O', 4, { 6, 9, 9, 9, 9, 6 } },
    { 'P', 4, { 14, 9, 9, 14, 8, 8 } },
    { 'Q', 4, { 6, 9, 9, 9, 10, 5 } },
    { 'R', 4, { 14, 9, 9, 14, 10, 9 } },
    { 'S', 4, { 7, 8, 6, 1, 1, 14 } },
    { 'T', 3, { 7, 2, 2, 2, 2, 2 } },
    { 'U', 4, { 9, 9, 9, 9, 9, 6 } },
    { 'V', 4, { 9, 9, 9, 9, 6, 6 } },
    { 'W', 5, { 17, 17, 17, 21, 27, 17 } },
    { 'X', 4, { 9, 9, 6, 6, 9, 9 } },
    { 'Y', 3, { 5, 5, 5, 2, 2, 2 } },
    { 'Z', 4, { 15, 1, 2, 4, 8, 15 } },
    { '0', 4, { 6, 9, 11, 13, 9, 6 } },
    { '1', 3, { 2, 6, 2, 2, 2, 7 } },
    { '2', 4, { 6, 9, 2, 4, 8, 15 } },
    { '3', 4, { 14, 1, 6, 1, 1, 14 } },
    { '4', 4, { 9, 9, 15, 1, 1, 1 } },
    { '5', 4, { 15, 8, 14, 1, 1, 14 } },
    { '6', 4, { 6, 8, 14, 9, 9, 6 } },
    { '7', 4, { 15, 1, 2, 4, 4, 4 } },
    { '8', 4, { 6, 9, 6, 9, 9, 6 } },
    { '9', 4, { 6, 9, 9, 7, 1, 6 } },
    { '.', 1, { 0, 0, 0, 0, 0, 1 } },
    { ':', 1, { 0, 1, 0, 0, 1, 0 } },
    { '-', 3, { 0, 0, 7, 0, 0, 0 } },
};
static int tiny_w(const char *s) { int w = 0; for (; *s; s++) { if (*s == ' ') { w += 3; continue; } for (size_t k = 0; k < SDL_arraysize(TINY); k++) if (TINY[k].ch == *s) { w += TINY[k].w + 1; break; } } return w > 0 ? w - 1 : 0; }
static void tiny_text(uint32_t *layer, int x, int y, const char *s, uint32_t ink) {
    for (; *s; s++) {
        if (*s == ' ') { x += 3; continue; }
        const TinyGlyph *g = NULL; for (size_t k = 0; k < SDL_arraysize(TINY); k++) if (TINY[k].ch == *s) g = &TINY[k];
        if (!g) continue;
        for (int pass = 0; pass < 2; pass++)
            for (int j = 0; j < 6; j++) for (int i = 0; i < g->w; i++) if (g->rows[j] & (1 << (g->w - 1 - i))) {
                int X = x + i + (pass ? 0 : 1), Y = y + j + (pass ? 0 : 1);
                if ((unsigned)X < SCREEN_W && (unsigned)Y < SCREEN_H) layer[(size_t)Y * SCREEN_W + X] = pass ? ink : 0xFF1A0A06u;
            }
        x += g->w + 1;
    }
}
void game_menu_render(uint32_t *layer, const char *loading_text) {
    font_load();
    memset(buf, 0, sizeof buf);
    if (depth) draw_menu();
    else if (loading_text) {
        char t[64]; tr_copy(t, sizeof t, "d.201.x1", loading_text);
        text_c(GW / 2, GH / 2 - 4, t, 1, 1);
    } else return;
    for (int y = 0; y < SCREEN_H; y++) {
        const uint32_t *src = buf[y * GH / SCREEN_H];
        uint32_t *d = layer + (size_t)y * SCREEN_W;
        for (int x = 0; x < SCREEN_W; x++) { uint32_t c = src[x >> 1]; if (c >> 24) d[x] = c; }
    }
    if (depth == 1 && stack[0].kind == S_TITLE && !game_stopped()) {   /* version and maker, bottom right corner */
        static const char *const corner[2] = { "XIBALBA " PIT_VERSION, "RECOMP: MIASIMBILIR" };
        for (int i = 0; i < 2; i++) tiny_text(layer, SCREEN_W - 6 - tiny_w(corner[i]), SCREEN_H - 20 + i * 9, corner[i], 0xFFC8B48Cu);
    }
}

/* ---------- title menu ----------
 * The game's title screen is level 15 ([0x451a2c]) with the frame counter [0x45190c]; outside the attract demo
 * ([0x46fb54] >= 0x800). There any game key starts a new game (the key state is polled with GetAsyncKeyState),
 * "PRESS ANY KEY TO START" blinks from counter 0x173 (bit 0x20) and the attract demo starts at 0x245.
 * While the title menu is open: the keys are kept from the game (game_menu_async_key), the counter is held at
 * 0x240 (no demo, the blinking text stays hidden), START presses a key for the game. */
#define ADDR_LEVEL     0x451a2cu
#define ADDR_COUNTER   0x45190cu
#define ADDR_DEMO_PTR  0x46fb54u
#define TITLE_LEVEL    15u
#define TITLE_HOLD     0x240u
#define TITLE_READY    0x173u   /* logo landed, "PRESS ANY KEY" starts blinking */
static uint64_t start_force_until, start_retry_until, title_quiet_until;
static bool title_screen(void) { return R32(ADDR_LEVEL) == TITLE_LEVEL && R32(ADDR_DEMO_PTR) >= 0x800; }
int game_menu_async_key(uint32_t vk) {
    (void)vk;
    if (SDL_GetTicks() < start_force_until) return 1;            /* START: every key the game asks for is "down" */
    if (depth > 0 && from_title() && !game_stopped()) return 0;  /* menu keys are not game keys */
    return -1;
}
static void title_start(void) {
    log_msg("game menu: start");
    while (depth) pop();
    uint64_t t = SDL_GetTicks();
    start_force_until = t + 250; start_retry_until = title_quiet_until = t + 3000;
    if (main_window()) { post_message(main_window(), WM_KEYDOWN_, 0x0D, 0x001C0001u); post_message(main_window(), 0x101, 0x0D, 0xC01C0001u); }
}
/* hook title_key: opens the start menu early; false = the game may start (START was just chosen) */
bool game_menu_title_key(void) {
    if (!game_menu_enabled() || !title_screen() || SDL_GetTicks() < title_quiet_until) { start_retry_until = 0; return false; }
    if (depth == 0 && !quit_dlg && !sheet) { push(S_TITLE, 0); log_msg("game menu: title menu (key)"); }
    return true;
}
static void run_pending(void);
void game_menu_tick(void) {
    run_pending();
    if (!game_menu_enabled() || quit_dlg || sheet) return;
    uint64_t t = SDL_GetTicks();
    bool title = title_screen();
    /* while the logo is falling the title script can swallow the START key: repeat it until the game takes it (title_key) */
    if (!title) start_retry_until = 0;
    else if (t < start_retry_until) W32(0x46fb50u, 1);
    /* show it only once the title animation is over (Harry's run, the PITFALL logo has dropped): that is when the
     * game itself starts blinking "PRESS ANY KEY TO START" (counter 0x173) */
    if (title && depth == 0 && t >= title_quiet_until && R32(ADDR_COUNTER) >= TITLE_READY) { push(S_TITLE, 0); log_msg("game menu: title menu"); }
    else if (!title && depth > 0 && from_title()) { while (depth) pop(); }   /* the game left the title by itself */
    /* (the attract demo and the blinking "PRESS ANY KEY TO START" are suppressed by hooks while this menu is open:
     *  src/hooks/title.c; the title counter keeps running so the jaguar walks) */
    if (depth > 0 && from_title()) pad_poll();
}

/* ---------- modal loops ---------- */
static void game_pause(int on) { uint32_t a = (uint32_t)on; guest_call(ADDR_PAUSE, 1, &a); }
static void modal_loop(bool (*finished)(void)) {
    uint64_t last_t = 0;
    while (!finished()) {
        if (quit_pending()) break;
        timers_pump();
        events_pump();
        pad_poll();
        int count = 0;
        while (!finished() && count++ < 32 && pump_one_message()) {}
        run_pending();
        if (finished()) break;
        uint64_t t = SDL_GetTicks();
        if (t - last_t >= 15) { last_t = t; dlg_changed(); dlg_refresh_present(true); }
        SDL_Delay(test_auto() ? 2 : 1);
    }
}
static int pause_base = -1; static bool pause_done;
static bool pause_finished(void) { return pause_done || !win_get(quit_dlg); }
static void run_pending(void) {
    int act = pending, cmd = pending_cmd; pending = ACT_NONE;
    if (act == ACT_NONE) return;
    if (act == ACT_OPTIONS) {
        /* the game's own File > Properties command: pause, property sheet (game_menu_property_sheet), resume */
        log_msg("game menu: options (WM_COMMAND %u)", CMD_PROPERTIES);
        if (quit_dlg) {
            if (main_window()) win_call(main_window(), WM_COMMAND_, CMD_PROPERTIES, 0);
            game_pause(1);                              /* the command handler resumed the game: we are still in the pause menu */
        } else if (main_window()) post_message(main_window(), WM_COMMAND_, CMD_PROPERTIES, 0);   /* title menu: the game's own message loop runs it */
        return;
    }
    if (!quit_dlg) {                                   /* title menu */
        if (act == ACT_START) { title_start(); return; }
        while (depth) pop();
        title_quiet_until = SDL_GetTicks() + 3000;
        if (act == ACT_COMMAND && main_window()) { log_msg("game menu: WM_COMMAND %d", cmd); post_message(main_window(), WM_COMMAND_, (uint32_t)cmd, 0); }
        if (act == ACT_QUIT && main_window()) { log_msg("game menu: quit"); post_message(main_window(), 0x10, 0, 0); }   /* WM_CLOSE, as the quit dialog's OK does */
        return;
    }
    while (depth > pause_base + 1) pop();
    if (act == ACT_QUIT) { log_msg("game menu: quit"); win_call(quit_dlg, WM_COMMAND_, 1, 0); }     /* IDOK: the dialog posts WM_CLOSE */
    else {
        win_call(quit_dlg, WM_COMMAND_, 2, 0);          /* IDCANCEL: the game resumes after DialogBoxParamA returns */
        if (act == ACT_COMMAND && main_window()) { log_msg("game menu: WM_COMMAND %d", cmd); post_message(main_window(), WM_COMMAND_, (uint32_t)cmd, 0); }
    }
    pause_done = true;
}

uint32_t game_menu_quit_dialog(uint32_t hdlg) {
    Window *p = win_get(hdlg); if (!p) return 2;
    if (title_screen()) {   /* Esc or the controller's Start while the logo is falling: no game to pause, open the start menu */
        win_destroy(hdlg);
        game_menu_title_key();
        return 2;
    }
    p->visible = false; p->modal = true;
    uint32_t saved_dlg = quit_dlg; int saved_base = pause_base; bool saved_done = pause_done;
    quit_dlg = hdlg; pause_done = false; pause_base = depth;
    push(S_PAUSE, 0);
    log_msg("game menu: pause menu");
    modal_loop(pause_finished);
    while (depth > pause_base) pop();
    p = win_get(hdlg);
    uint32_t r = p ? (uint32_t)p->result : 2;
    if (p) win_destroy(hdlg);
    quit_dlg = saved_dlg; pause_base = saved_base; pause_done = saved_done;
    dim_update();
    dlg_changed();
    dlg_refresh_present(false);
    return r;
}

static int sheet_base;
static bool sheet_finished(void) { return sheet_done || depth <= sheet_base; }
uint32_t game_menu_property_sheet(uint32_t hs) {
    uint32_t saved_sheet = sheet; int saved_base = sheet_base; bool saved_done = sheet_done;
    sheet = hs; sheet_done = false; sheet_base = depth;
    push(S_OPTIONS, 0);
    {   /* log the controls once: useful when checking that the game's values arrive */
        Window *v = ctl(1008, 1013), *m = ctl(1008, 1012);
        log_msg("game menu: options (sfx vol %d [%d..%d], cd vol %d [%d..%d])", v ? (int)v->state : -1, v ? v->tb_min : 0, v ? v->tb_max : 0,
                m ? (int)m->state : -1, m ? m->tb_min : 0, m ? m->tb_max : 0);
    }
    modal_loop(sheet_finished);
    while (depth > sheet_base) pop();
    capture_row = -1; focus_ctl = 0;
    sheet = saved_sheet; sheet_base = saved_base; sheet_done = saved_done;
    dim_update();
    return 1;                                         /* leaving the options screen applies them (window_dialog.c presses OK) */
}

/* The start menu over the title screen is open (src/hooks/title.c suppresses the demo and "PRESS ANY KEY") */
bool game_menu_title_open(void) { return depth > 0 && from_title(); }
