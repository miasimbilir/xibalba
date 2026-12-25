/* Pitfall recomp - WINMM compatibility layer (audio group).
 * Time (timeGetTime/timeSetEvent), gamepad (joy*), CD music (mciSendCommandA "cdaudio" + aux volume),
 * sndPlaySoundA. Single threaded: timers and the CD completion notification run inside timers_pump()/audio_pump(). */
#include "common.h"
#include "audio_mixer.h"
#include "game_menu.h"   /* controller: game_menu_pad.c */
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

void cd_check(void);              /* below: has the CD track finished? send the notification */

/* ======================================================================
 * TIMERS
 * Shared table: the game's timeSetEvent and USER32's SetTimer can both use it (timer_register).
 * Lateness policy: an overdue periodic event is run at most TIMER_CATCHUP times in a row and the remaining backlog
 * is dropped (so the game does not speed up; in the original, events also merged when the separate thread fell behind).
 * ====================================================================== */
#define TIMER_MAX 32
#define TIMER_CATCHUP 2
typedef void (*timer_fn)(void *ctx);
typedef struct {
    int id;                 /* 0 = free */
    uint32_t interval, next;
    uint32_t frac_us;       /* microseconds past `next` (only used with an interval that is not a whole millisecond) */
    bool periodic;
    timer_fn fn; void *ctx;   /* host callback */
    uint32_t proc, user;    /* or the game's TimeProc (fn == NULL) */
} Timer;
static Timer timers[TIMER_MAX];
static int timer_last_id;

/* General registration (suggested for common.h). Returns: >0 id, 0 = no room. fn(ctx) is called when due. */
int timer_register(uint32_t interval_ms, int periodic, timer_fn fn, void *ctx);
void timer_remove(int id);
static int timer_add(uint32_t interval, bool periodic, timer_fn fn, void *ctx, uint32_t proc, uint32_t user) {
    for (int i = 0; i < TIMER_MAX; i++) if (!timers[i].id) {
        if (interval < 1) interval = 1;
        if (++timer_last_id <= 0) timer_last_id = 1;
        timers[i] = (Timer){ timer_last_id, interval, ms_now() + interval, 0, periodic, fn, ctx, proc, user };
        return timer_last_id;
    }
    log_msg("timer table full");
    return 0;
}
int timer_register(uint32_t interval_ms, int periodic, timer_fn fn, void *ctx) { return timer_add(interval_ms, periodic != 0, fn, ctx, 0, 0); }
void timer_remove(int id) { for (int i = 0; i < TIMER_MAX; i++) if (id && timers[i].id == id) timers[i].id = 0; }

/* Game speed (setting "game_speed"). The logic runs from the game's 17 ms timer (58.8 Hz). The original's 320x200 full
 * screen with "Sync Full Screen to Monitor" ticked ran it once per VGA refresh instead (mode 13h, 70.09 Hz): "70hz". */
#define GAME_TICK_PROC 0x444c20u
#define TICK_70HZ_US 14268u
static int speed_70hz = -1;
void game_speed_changed(void) { speed_70hz = -1; }
static int64_t timer_step_us(const Timer *t) {
    if (t->proc == GAME_TICK_PROC) {
        if (speed_70hz < 0) { speed_70hz = !SDL_strcasecmp(setting_get("game_speed", "normal"), "70hz"); log_msg("game speed: %s", speed_70hz ? "70 Hz" : "normal"); }
        if (speed_70hz) return TICK_70HZ_US;
    }
    return (int64_t)t->interval * 1000;
}

void timers_pump(void) {
    static bool inside;
    if (inside) return;                 /* re-entrant call from inside a callback: handled later */
    inside = true;
    uint32_t now = ms_now();
    for (int i = 0; i < TIMER_MAX; i++) {
        int id = timers[i].id;
        if (!id) continue;
        int64_t late = (int64_t)(int32_t)(now - timers[i].next) * 1000 - timers[i].frac_us, step = timer_step_us(&timers[i]);
        if (late < 0) continue;
        int64_t count = late / step + 1;
        Timer z = timers[i];
        if (z.periodic) {                                          /* drop the backlog, keep the phase */
            int64_t ahead = z.frac_us + count * step;
            timers[i].next += (uint32_t)(ahead / 1000); timers[i].frac_us = (uint32_t)(ahead % 1000);
        }
        else timers[i].id = 0;
        if (count > TIMER_CATCHUP) count = TIMER_CATCHUP;
        if (!z.periodic) count = 1;
        for (int64_t k = 0; k < count; k++) {
            if (z.fn) z.fn(z.ctx);
            else {
                uint32_t arg[5] = { (uint32_t)id, 0, z.user, 0, 0 };    /* TimeProc(uID, uMsg, dwUser, dw1, dw2) */
                guest_call(z.proc, 5, arg);
            }
            if (timers[i].id != id) break;                          /* the callback removed itself */
        }
    }
    inside = false;
    cd_check();
}

/* timeGetTime: shared clock */
static uint32_t w_timeGetTime(void) { return ms_now(); }
static uint32_t w_timeBeginPeriod(void) { return 0; }      /* TIMERR_NOERROR */
static uint32_t w_timeEndPeriod(void) { return 0; }
/* timeSetEvent(uDelay, uResolution, lpTimeProc, dwUser, fuEvent): TIME_PERIODIC=1; 0x10/0x20 (event/pulse) not supported */
static uint32_t w_timeSetEvent(void) {
    uint32_t delay = ARG(0), proc = ARG(2), user = ARG(3), ev = ARG(4);
    if (ev & 0x30) log_msg("timeSetEvent: event/pulse callbacks not supported (%x)", ev);
    return (uint32_t)timer_add(delay, (ev & 1) != 0, NULL, NULL, proc, user);
}
static uint32_t w_timeKillEvent(void) {
    int id = (int)ARG(0);
    for (int i = 0; i < TIMER_MAX; i++) if (id && timers[i].id == id) { timers[i].id = 0; return 0; }
    return 97;                                               /* TIMERR_NOCANDO */
}

/* ======================================================================
 * GAMEPAD (SDL3 gamepad). joy*: JOYINFO {wXpos,wYpos,wZpos,wButtons} 4 x UINT; axes 0..65535, center 32767
 * ====================================================================== */
/* the controller itself (hot-plug, mapping, names) lives in game_menu_pad.c */
static SDL_Gamepad *pad_get(void) { return gpad_get(); }
static uint32_t convert_axis(Sint16 v) {                      /* -32768..32767 -> 0..65535, 25% dead zone */
    if (v > -8192 && v < 8192) return 32767u;
    return (uint32_t)((int)v + 32768);
}
static uint32_t w_joyGetNumDevs(void) { return 1; }
/* joyGetDevCapsA(uJoyID, pjc, cbjc): JOYCAPSA is 404 bytes */
static uint32_t w_joyGetDevCapsA(void) {
    uint32_t id = ARG(0), p = ARG(1), cb = ARG(2);
    if (id != 0) return 165;                                  /* JOYERR_PARMS... JOYERR_BASE+1 */
    if (cb < 404) return 11;                                  /* MMSYSERR_INVALPARAM */
    memset(G(p), 0, 404);
    W16(p + 0, 1); W16(p + 2, 1);
    strcpy((char *)G(p + 4), "Gamepad");
    W32(p + 36, 0); W32(p + 40, 65535); W32(p + 44, 0); W32(p + 48, 65535); W32(p + 52, 0); W32(p + 56, 65535);
    W32(p + 60, 8);                                           /* wNumButtons */
    W32(p + 64, 10); W32(p + 68, 1000);                       /* polling period range */
    W32(p + 100, 2); W32(p + 104, 2); W32(p + 108, 8);        /* wMaxAxes, wNumAxes, wMaxButtons */
    return 0;
}
/* joyGetPos(uJoyID, pji): JOYERR_UNPLUGGED(167) if there is no pad */
static uint32_t w_joyGetPos(void) {
    uint32_t id = ARG(0), p = ARG(1);
    if (id != 0) return 165;
    SDL_Gamepad *g = pad_get();
    if (!g) return 167;
    uint32_t x = convert_axis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX));
    uint32_t y = convert_axis(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) x = 0;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) x = 65535;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP)) y = 0;
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) y = 65535;
    uint32_t b = game_menu_pad_joy_buttons();                 /* our controller mapping onto the game's Joy_* buttons */
    W32(p, x); W32(p + 4, y); W32(p + 8, 32767); W32(p + 12, b);
    return 0;
}
/* joySetCapture/joyReleaseCapture: the game polls joyGetPos instead of using gamepad messages; report success */
static uint32_t w_joySetCapture(void) { return 0; }
static uint32_t w_joyReleaseCapture(void) { return 0; }

/* ======================================================================
 * aux (CD volume): a single device, AUXCAPS_CDAUDIO
 * ====================================================================== */
static uint32_t aux_volume = 0xffffffffu;
static void cd_apply_gain(void);
static uint32_t w_auxGetNumDevs(void) { return 1; }
/* auxGetDevCapsA(uDeviceID, lpCaps, cbCaps): AUXCAPSA is 48 bytes */
static uint32_t w_auxGetDevCapsA(void) {
    uint32_t id = ARG(0), p = ARG(1), cb = ARG(2);
    if (id != 0) return 2;                                    /* MMSYSERR_BADDEVICEID */
    if (cb < 48) return 11;
    memset(G(p), 0, 48);
    W16(p, 1); W16(p + 2, 1); W32(p + 4, 0x0400);
    strcpy((char *)G(p + 8), "CD Audio");
    W16(p + 40, 1);                                           /* wTechnology = AUXCAPS_CDAUDIO */
    W32(p + 44, 3);                                           /* AUXCAPS_VOLUME | AUXCAPS_LRVOLUME */
    return 0;
}
static uint32_t w_auxGetVolume(void) {
    if (ARG(0) != 0) return 2;
    W32(ARG(1), aux_volume);
    return 0;
}
static uint32_t w_auxSetVolume(void) {
    if (ARG(0) != 0) return 2;
    aux_volume = ARG(1);
    cd_apply_gain();
    return 0;
}
static uint32_t w_waveOutGetNumDevs(void) { return 1; }

/* ======================================================================
 * sndPlaySoundA(lpszSound, fuSound): SND_MEMORY(4) WAV in memory; NULL = stop; SND_ASYNC(1)
 * ====================================================================== */
static MixStream *snd_stream;
static uint8_t *snd_copy;
static uint32_t w_sndPlaySoundA(void) {
    uint32_t addr = ARG(0), fl = ARG(1);
    if (!snd_stream) snd_stream = mix_stream_new();
    if (!addr) { mix_stream_stop(snd_stream); return 1; }
    WavInfo w; bool ok = false;
    free(snd_copy); snd_copy = NULL;
    if (fl & 4) {                                             /* memory image */
        uint32_t n = MEM_SIZE - addr;
        if (n >= 8) { uint32_t rb = R32(addr + 4) + 8u; if (rb < n && !memcmp(G(addr), "RIFF", 4)) n = rb; }
        ok = wav_parse((const uint8_t *)G(addr), n, &w);
    } else if (!(fl & 0x00010000u)) {                         /* file name (aliases not supported) */
        char path[1100];
        map_game_path(GS(addr), path, sizeof path);
        FILE *f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
            snd_copy = malloc((size_t)n);
            if (snd_copy && fread(snd_copy, 1, (size_t)n, f) == (size_t)n) ok = wav_parse(snd_copy, (uint32_t)n, &w);
            fclose(f);
        }
    }
    if (!ok) { log_msg("sndPlaySound: could not play (addr=%08x fl=%x)", addr, fl); return 0; }
    mix_stream_play(snd_stream, w.bits, w.channels, w.hz, w.data, w.size);
    if (!(fl & 1)) while (mix_stream_is_playing(snd_stream)) SDL_Delay(5);   /* SND_SYNC */
    return 1;
}

/* ======================================================================
 * MCI "cdaudio": CDAUDIO_DIR/trackNN.wav (NN = track number; track 01 is the data track, audio tracks are 02..24)
 * Game: MCI_OPEN(cdaudio) -> MCI_SET time format MSF -> MCI_STATUS length (tracks 8 and 7, used as a disc check!) ->
 * MCI_SET TMSF -> MCI_PLAY from=track to=track+1 + MCI_NOTIFY(hwnd). When the track ends, MM_MCINOTIFY(1, device) arrives
 * and the window procedure (0x439dab) restarts the track (loop). MCI_STOP/MCI_CLOSE.
 * ====================================================================== */
#define MCI_DEV_ID 1u
#define MM_MCINOTIFY 0x3B9u
#define CD_MAX_TRACK 24
#define CD_COUNT_SKEW 148     /* tracks ripped from the disc are 148 frames shorter than the real disc length (verified with tracks 07/08) */
static struct {
    bool open, playing;
    int format;                 /* MCI time format: 0 ms, 1 hms, 2 msf, 3 frames, 10 tmsf */
    int track, last_track, last_offset;   /* current track; last track to play; cut-off in the last track (frames, 0 = to the end) */
    int offset;                 /* playback start offset (frames) */
    uint32_t hwnd; bool notify;
    MixStream *stream;
    bool silent;                /* current track has no WAV: it "plays" in silence for its real length */
    uint64_t silent_start; uint32_t silent_ms;
} cd;
static int32_t track_length[CD_MAX_TRACK + 2];   /* frames; -1 unknown, -2 missing */
/* Audio track lengths of the retail disc (frames, ripped length = disc length - CD_COUNT_SKEW), tracks 02..24.
 * Used when a track's WAV is missing (an .iso or a folder copy has no music): the game measures tracks 7 and 8
 * as its disc check and refuses to start without them, so the disc must still look complete, only silent. */
static const int32_t DISC_FRAMES[CD_MAX_TRACK - 1] = {
    1894, 3217, 10849, 16582, 6923, 18410, 20264, 11291, 7251, 17381, 13424, 14425,
    17284, 18651, 19225, 13470, 7638, 9909, 8518, 8393, 1822, 10072, 3134 };
static bool cd_busy(void) {
    if (cd.silent) return SDL_GetTicks() - cd.silent_start < cd.silent_ms;
    return mix_stream_is_playing(cd.stream);
}
static uint32_t cd_elapsed_ms(void) {
    if (cd.silent) return (uint32_t)(SDL_GetTicks() - cd.silent_start);
    return mix_stream_elapsed_ms(cd.stream);
}

static void track_path(int t, char *y, size_t n) { snprintf(y, n, "%s/track%02d.wav", CDAUDIO_DIR, t); }
/* Track length (frames, 1/75 s) - from the WAV header, without loading the file */
static int32_t track_frames(int t) {
    if (t < 1 || t > CD_MAX_TRACK) return -2;
    if (track_length[t] != 0) return track_length[t];
    char y[1100]; track_path(t, y, sizeof y);
    FILE *f = fopen(y, "rb");
    int32_t r = -2;
    if (f) {
        uint8_t b[128]; size_t k = fread(b, 1, sizeof b, f);
        WavInfo w; fseek(f, 0, SEEK_END); long size = ftell(f);
        /* start of the data inside the header: enough of it for wav_parse (fix the data size from the file size) */
        uint32_t total = (uint32_t)size;
        if (k >= 44 && wav_parse(b, (uint32_t)k, &w)) {
            uint32_t data_offset = (uint32_t)(w.data - b), data_size = total - data_offset;
            r = (int32_t)(data_size / 2352u);
        }
        fclose(f);
    }
    if (r < 0 && t >= 2) r = DISC_FRAMES[t - 2];   /* no WAV: the retail length, played as silence */
    track_length[t] = r;
    return r;
}
static int track_count(void) { int n = 0; for (int t = 2; t <= CD_MAX_TRACK; t++) if (track_frames(t) >= 0) n = t; return n; }
static void cd_apply_gain(void) {
    uint32_t l = aux_volume & 0xffff, r = aux_volume >> 16;
    float g = (float)(l > r ? l : r) / 65535.0f;
    if (cd.stream) mix_stream_gain(cd.stream, g);
}
/* Find USER32!PostMessageA (window group) in the table and call it: the stack layout matches ARG(i) */
static void send_message(uint32_t hwnd, uint32_t msg, uint32_t w, uint32_t l) {
    for (const ApiEntry *k = API_USER32; k->dll; k++)
        if (!strcmp(k->name, "PostMessageA")) {
            CPU saved = R;
            R.esp -= 20; W32(R.esp, 0); W32(R.esp + 4, hwnd); W32(R.esp + 8, msg); W32(R.esp + 12, w); W32(R.esp + 16, l);
            k->fn();
            R = saved;
            return;
        }
    log_msg("cd: PostMessageA entry missing, could not send MM_MCINOTIFY");
}
/* play track t from frame offset ofs; on the last track, cut at last_offset */
static bool cd_play_track(int t, int ofs) {
    char y[1100]; track_path(t, y, sizeof y);
    FILE *f = fopen(y, "rb");
    if (!f) {
        /* no WAV for this track: keep the disc's timing so the game behaves as with music, only silent */
        static bool told;
        if (!told) { told = true; log_msg("cd: %s missing, CD music plays as silence", y); }
        if (cd.stream) mix_stream_stop(cd.stream);
        int32_t len = track_frames(t);
        if (t == cd.last_track && cd.last_offset > 0 && cd.last_offset < len) len = cd.last_offset;
        len -= ofs; if (len < 0) len = 0;
        cd.silent = true; cd.silent_start = SDL_GetTicks(); cd.silent_ms = (uint32_t)((uint64_t)len * 1000u / 75u);
        cd.track = t; cd.offset = ofs;
        return true;
    }
    cd.silent = false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n);
    WavInfo w; bool ok = b && fread(b, 1, (size_t)n, f) == (size_t)n && wav_parse(b, (uint32_t)n, &w);
    fclose(f);
    if (!ok) { free(b); log_msg("cd: %s is corrupt", y); return false; }
    uint32_t start = (uint32_t)ofs * 2352u, end = w.size;
    if (t == cd.last_track && cd.last_offset > 0 && (uint32_t)cd.last_offset * 2352u < end) end = (uint32_t)cd.last_offset * 2352u;
    if (start > end) start = end;
    if (!cd.stream) cd.stream = mix_stream_new();
    mix_stream_play(cd.stream, w.bits, w.channels, w.hz, w.data + start, end - start);
    cd_apply_gain();
    free(b);
    cd.track = t; cd.offset = ofs;
    return true;
}
static void cd_stop(void) {
    if (cd.stream) mix_stream_stop(cd.stream);
    cd.playing = false; cd.silent = false;
}
/* If the track has finished, move to the next one; when all are done, send MM_MCINOTIFY(SUCCESSFUL) */
void cd_check(void) {
    if (!cd.playing || cd_busy()) return;
    int last = cd.last_track;
    int next = cd.track + 1;
    int limit = track_count();
    if (next <= last && next <= limit && cd_play_track(next, 0)) return;
    cd.playing = false;
    if (cd.notify && cd.hwnd) { uint32_t h = cd.hwnd; cd.notify = false; send_message(h, MM_MCINOTIFY, 1, MCI_DEV_ID); }
}
/* time value <-> frames (depending on the format) */
static uint32_t frames_in_format(int t, int32_t fr, bool with_track) {
    uint32_t f = fr < 0 ? 0 : (uint32_t)fr;
    switch (cd.format) {
    case 0: return (uint32_t)((uint64_t)f * 1000u / 75u);
    case 3: return f;
    case 10: return (with_track ? (uint32_t)t : 0u) | ((f / 75u / 60u) << 8) | (((f / 75u) % 60u) << 16) | ((f % 75u) << 24);
    case 1: return ((f / 75u / 3600u)) | (((f / 75u / 60u) % 60u) << 8) | (((f / 75u) % 60u) << 16);
    default: return (f / 75u / 60u) | (((f / 75u) % 60u) << 8) | ((f % 75u) << 16);   /* MSF */
    }
}
/* from/to value of MCI_PLAY -> (track, frame offset). Only TMSF is fully supported; other formats use an absolute position */
static void parse_time(uint32_t v, int *track, int *ofs) {
    if (cd.format == 10) { *track = (int)(v & 0xff); *ofs = (int)(((v >> 8) & 0xff) * 60 * 75 + ((v >> 16) & 0xff) * 75 + ((v >> 24) & 0xff)); return; }
    int32_t f = 0;
    switch (cd.format) {
    case 0: f = (int32_t)((uint64_t)v * 75u / 1000u); break;
    case 3: f = (int32_t)v; break;
    case 1: f = (int32_t)((v & 0xff) * 3600 * 75 + ((v >> 8) & 0xff) * 60 * 75 + ((v >> 16) & 0xff) * 75); break;
    default: f = (int32_t)((v & 0xff) * 60 * 75 + ((v >> 8) & 0xff) * 75 + ((v >> 16) & 0xff)); break;   /* MSF (the disc start includes 150 frames) */
    }
    f -= 150; if (f < 0) f = 0;
    int pos = 0;                                              /* count the audio tracks in order (data track 01 is not counted) */
    for (int t = 2; t <= CD_MAX_TRACK; t++) { int32_t l = track_frames(t); if (l < 0) continue; l += CD_COUNT_SKEW; if (f < pos + l || t == CD_MAX_TRACK) { *track = t; *ofs = f - pos; return; } pos += l; }
    *track = 2; *ofs = 0;
}
/* absolute start of track t on the disc (frames; includes the 150-frame lead-in, data track 01 ignored) */
static int32_t track_start(int t) {
    int32_t pos = 150;
    for (int k = 2; k < t; k++) { int32_t l = track_frames(k); if (l >= 0) pos += l + CD_COUNT_SKEW; }
    return pos;
}
/* mciSendCommandA(IDDevice, uMsg, fdwCommand, dwParam) */
static uint32_t mci_send(uint32_t dev, uint32_t msg, uint32_t fl, uint32_t p) {
    if (msg == 0x803) {                                        /* MCI_OPEN */
        if (!p) return 267;
        if (fl & 0x2000) {                                     /* MCI_OPEN_TYPE: device type string */
            const char *name = GS(R32(p + 8));
            if (SDL_strcasecmp(name, "cdaudio")) return 263;   /* MCIERR_INVALID_DEVICE_NAME */
        } else if (!(fl & 0x1000) || R32(p + 8) != 516) return 287;   /* or the MCI_DEVTYPE_CD_AUDIO type id */
        if (cd.open) return 265;                               /* MCIERR_DEVICE_OPEN */
        cd.open = true; cd.playing = false; cd.format = 0;
        W32(p + 4, MCI_DEV_ID);
        return 0;
    }
    if (dev != MCI_DEV_ID && dev != 0xffffffffu) return 257;   /* MCIERR_INVALID_DEVICE_ID */
    if (!cd.open) return 257;
    switch (msg) {
    case 0x804: cd_stop(); cd.open = false; return 0;          /* MCI_CLOSE */
    case 0x808: case 0x809: case 0x807: cd_stop(); return 0;   /* MCI_STOP / PAUSE (treated as stop) / SEEK */
    case 0x80B: case 0x80A: return 0;                          /* MCI_GETDEVCAPS / INFO: unused */
    case 0x80D:                                                /* MCI_SET */
        if (fl & 0x400) {                                      /* MCI_SET_TIME_FORMAT */
            uint32_t b = R32(p + 4);
            if (b != 0 && b != 1 && b != 2 && b != 3 && b != 10) return 293;
            cd.format = (int)b;
        }
        return 0;
    case 0x814: {                                              /* MCI_STATUS */
        if (!(fl & 0x100) || !p) return 273;                   /* MCIERR_MISSING_PARAMETER */
        uint32_t item = R32(p + 8); int t = (fl & 0x10) ? (int)R32(p + 12) : 0;
        uint32_t v = 0;
        switch (item) {
        case 1: {                                              /* MCI_STATUS_LENGTH */
            int32_t fr = 0;
            if (t) { int32_t l = track_frames(t); if (l < 0) return 282; fr = l + CD_COUNT_SKEW; }
            else for (int k = 2; k <= CD_MAX_TRACK; k++) { int32_t l = track_frames(k); if (l >= 0) fr += l + CD_COUNT_SKEW; }
            v = frames_in_format(t, fr, false); break;
        }
        case 2: {                                              /* MCI_STATUS_POSITION */
            if (t) { if (track_frames(t) < 0) return 282; v = cd.format == 10 ? (uint32_t)t : frames_in_format(t, track_start(t), false); }
            else {
                int it = cd.playing ? cd.track : 2;
                int32_t g = cd.playing ? cd.offset + (int32_t)(cd_elapsed_ms() * 75ull / 1000u) : 0;
                v = cd.format == 10 ? frames_in_format(it, g, true) : frames_in_format(it, track_start(it) + g, false);
            }
            break;
        }
        case 3: v = (uint32_t)track_count(); break;            /* MCI_STATUS_NUMBER_OF_TRACKS */
        case 4: v = cd.playing ? 526u : 525u; break;           /* MCI_STATUS_MODE: PLAY / STOP */
        case 5: case 7: v = 1; break;                          /* MEDIA_PRESENT / READY */
        case 6: v = (uint32_t)cd.format; break;                /* TIME_FORMAT */
        case 8: v = cd.playing ? (uint32_t)cd.track : 2u; break;  /* CURRENT_TRACK */
        default: return 274;                                   /* MCIERR_UNSUPPORTED_FUNCTION */
        }
        W32(p + 4, v);
        return 0;
    }
    case 0x806: {                                              /* MCI_PLAY: dwCallback, dwFrom, dwTo */
        int track = cd.track >= 2 ? cd.track : 2, ofs = 0, last = track_count(), last_ofs = 0;
        if (fl & 4) parse_time(R32(p + 4), &track, &ofs);
        if (fl & 8) { parse_time(R32(p + 8), &last, &last_ofs); if (last_ofs == 0) last--; }
        if (last > track_count()) { last = track_count(); last_ofs = 0; }
        if (track < 2 || track > track_count() || last < track) return 282;   /* MCIERR_OUTOFRANGE */
        if (cd.playing) cd_stop();                             /* real MCI would send ABORTED for the old notification; the game only checks SUCCESSFUL */
        cd.last_track = last; cd.last_offset = last_ofs;
        cd.hwnd = (fl & 1) ? R32(p) : 0; cd.notify = (fl & 1) != 0;
        if (!cd_play_track(track, ofs)) return 275;            /* MCIERR_FILE_NOT_FOUND */
        cd.playing = true;
        if (fl & 2) { while (cd.playing) { SDL_Delay(5); cd_check(); } }   /* MCI_WAIT */
        return 0;
    }
    }
    log_msg("mciSendCommand: unsupported command %x", msg);
    return 261;                                                /* MCIERR_UNRECOGNIZED_COMMAND */
}
static uint32_t w_mciSendCommandA(void) { return mci_send(ARG(0), ARG(1), ARG(2), ARG(3)); }

const ApiEntry API_WINMM[] = {
    {"WINMM", "timeGetTime", 0, w_timeGetTime},
    {"WINMM", "timeBeginPeriod", 4, w_timeBeginPeriod},
    {"WINMM", "timeEndPeriod", 4, w_timeEndPeriod},
    {"WINMM", "timeSetEvent", 20, w_timeSetEvent},
    {"WINMM", "timeKillEvent", 4, w_timeKillEvent},
    {"WINMM", "joyGetNumDevs", 0, w_joyGetNumDevs},
    {"WINMM", "joyGetDevCapsA", 12, w_joyGetDevCapsA},
    {"WINMM", "joyGetPos", 8, w_joyGetPos},
    {"WINMM", "joySetCapture", 16, w_joySetCapture},
    {"WINMM", "joyReleaseCapture", 4, w_joyReleaseCapture},
    {"WINMM", "auxGetNumDevs", 0, w_auxGetNumDevs},
    {"WINMM", "auxGetDevCapsA", 12, w_auxGetDevCapsA},
    {"WINMM", "auxGetVolume", 8, w_auxGetVolume},
    {"WINMM", "auxSetVolume", 8, w_auxSetVolume},
    {"WINMM", "mciSendCommandA", 16, w_mciSendCommandA},
    {"WINMM", "waveOutGetNumDevs", 0, w_waveOutGetNumDevs},
    {"WINMM", "sndPlaySoundA", 8, w_sndPlaySoundA},
    {0}
};
