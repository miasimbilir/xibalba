/* Pitfall recomp - WAIL32 (Miles Sound System 3.x, 32 bit) compatibility layer (audio group).
 * The game obtains it via LoadLibrary("WAIL32.DLL")+GetProcAddress; the kernel group's GetProcAddress looks up this
 * table with api_thunk_find("WAIL32", name). Calling convention is stdcall: the argument byte counts were verified
 * against the real WAIL32.DLL's `ret N` values and the game's call sites (no `add esp` after the call): startup 0,
 * shutdown 0, waveOutOpen 16, allocate_sample_handle 4, init_sample 4, set_sample_file 12, start_sample 4,
 * end_sample 4, sample_status 4, set_sample_volume 8, serve 0, last_error 0, FILE_read 8.
 * Game sounds are complete RIFF WAV images loaded into memory from INIT.PH; set_sample_file gives their address.
 * Mixing: each HSAMPLE is one SDL3 stream (audio_mixer.c); SDL does the resampling/channel conversion. */
#include "common.h"
#include "audio_mixer.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

void cd_check(void);   /* winmm.c */

enum { SMP_FREE = 1, SMP_DONE = 2, SMP_PLAYING = 4, SMP_STOPPED = 8 };
#define SMP_MAX 16
typedef struct {
    bool in_use, has_file;
    uint32_t addr, size;        /* WAV image in game memory */
    int vol;                    /* 0..127 */
    MixStream *stream;
} Smp;
static Smp smp[SMP_MAX];
static uint32_t driver_h;       /* fake HDIGDRIVER */
static uint32_t last_error_addr;

static Smp *smp_get(uint32_t h) { return (Smp *)handle_data(h, H_OTHER); }

/* AIL_startup(): start Miles */
static uint32_t a_startup(void) { return 1; }
static void release_all(void) {
    for (int i = 0; i < SMP_MAX; i++) if (smp[i].in_use) { mix_stream_stop(smp[i].stream); smp[i].in_use = false; }
}
/* AIL_shutdown(): */
static uint32_t a_shutdown(void) { release_all(); if (driver_h) { handle_free(driver_h); driver_h = 0; } return 0; }
/* AIL_waveOutOpen(HDIGDRIVER *drvr, HWAVEOUT *lphWaveOut, UINT wDeviceID, LPWAVEFORMAT lpFormat): 0 = success.
 * Every format (44.1/22.05/11.025 kHz 8 bit mono) is accepted; SDL adapts to the real device format. */
static uint32_t a_waveOutOpen(void) {
    uint32_t pdrv = ARG(0), phwo = ARG(1), fmt = ARG(3);
    if (!driver_h) driver_h = handle_new(H_OTHER, &driver_h);
    if (pdrv) W32(pdrv, driver_h);
    if (phwo) W32(phwo, 0);
    log_msg("AIL_waveOutOpen: %u Hz %u bit %u channels", fmt ? R32(fmt + 4) : 0, fmt ? R16(fmt + 14) : 0, fmt ? R16(fmt + 2) : 0);
    return 0;
}
/* AIL_allocate_sample_handle(HDIGDRIVER dig): HSAMPLE or 0 */
static uint32_t a_allocate(void) {
    for (int i = 0; i < SMP_MAX; i++) if (!smp[i].in_use) {
        memset(&smp[i], 0, sizeof smp[i]);
        smp[i].in_use = true; smp[i].vol = 127;
        smp[i].stream = mix_stream_new();
        return handle_new(H_OTHER, &smp[i]);
    }
    return 0;
}
/* AIL_init_sample(HSAMPLE S): reset, status SMP_DONE */
static uint32_t a_init_sample(void) {
    Smp *s = smp_get(ARG(0));
    if (s) { mix_stream_stop(s->stream); s->has_file = false; s->vol = 127; mix_stream_gain(s->stream, 1.0f); }
    return 0;
}
/* Find the real size of a RIFF image (inside game memory) */
static uint32_t riff_size(uint32_t addr) {
    uint32_t n = MEM_SIZE - addr;
    if (n >= 12 && !memcmp(G(addr), "RIFF", 4)) { uint32_t rb = R32(addr + 4) + 8u; if (rb < n) n = rb; }
    return n;
}
/* AIL_set_sample_file(HSAMPLE S, void *file_image, S32 block): 1 = success */
static uint32_t a_set_sample_file(void) {
    Smp *s = smp_get(ARG(0)); uint32_t addr = ARG(1);
    if (!s || !addr) return 0;
    WavInfo w;
    uint32_t n = riff_size(addr);
    if (!wav_parse((const uint8_t *)G(addr), n, &w)) { log_msg("AIL_set_sample_file: unsupported file %08x", addr); s->has_file = false; return 0; }
    s->addr = addr; s->size = n; s->has_file = true;
    return 1;
}
static void apply_gain(Smp *s) { mix_stream_gain(s->stream, (float)s->vol / 127.0f); }
/* AIL_start_sample(HSAMPLE S): play from the start */
static uint32_t a_start_sample(void) {
    Smp *s = smp_get(ARG(0));
    if (!s || !s->has_file) return 0;
    WavInfo w;
    if (!wav_parse((const uint8_t *)G(s->addr), s->size, &w)) return 0;
    mix_stream_play(s->stream, w.bits, w.channels, w.hz, w.data, w.size);
    apply_gain(s);
    return 0;
}
/* AIL_end_sample(HSAMPLE S): stop (status SMP_DONE) */
static uint32_t a_end_sample(void) { Smp *s = smp_get(ARG(0)); if (s) mix_stream_stop(s->stream); return 0; }
/* AIL_sample_status(HSAMPLE S): SMP_FREE/DONE/PLAYING */
static uint32_t a_sample_status(void) {
    Smp *s = smp_get(ARG(0));
    if (!s || !s->in_use) return SMP_FREE;
    return mix_stream_is_playing(s->stream) ? SMP_PLAYING : SMP_DONE;
}
/* AIL_set_sample_volume(HSAMPLE S, S32 volume 0..127) */
static uint32_t a_set_sample_volume(void) {
    Smp *s = smp_get(ARG(0)); int v = (int)ARG(1);
    if (s) { s->vol = v < 0 ? 0 : v > 127 ? 127 : v; apply_gain(s); }
    return 0;
}
/* AIL_serve(): background service; empty because SDL mixes on its own thread */
static uint32_t a_serve(void) { return 0; }
/* AIL_last_error(): error text (empty string in game memory) */
static uint32_t a_last_error(void) { if (!last_error_addr) last_error_addr = g_strdup(""); return last_error_addr; }
/* FILE_read(char *filename, void *dest): read the file; if dest is NULL, allocate it in game memory. The game does not call this. */
static uint32_t a_FILE_read(void) {
    char path[1100]; uint32_t dest = ARG(1);
    map_game_path(GS(ARG(0)), path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (!dest) dest = g_alloc((uint32_t)n);
    if (dest && fread(G(dest), 1, (size_t)n, f) != (size_t)n) dest = 0;
    fclose(f);
    return dest;
}

const ApiEntry API_WAIL32[] = {
    {"WAIL32", "AIL_startup", 0, a_startup},
    {"WAIL32", "AIL_shutdown", 0, a_shutdown},
    {"WAIL32", "AIL_waveOutOpen", 16, a_waveOutOpen},
    {"WAIL32", "AIL_allocate_sample_handle", 4, a_allocate},
    {"WAIL32", "AIL_init_sample", 4, a_init_sample},
    {"WAIL32", "AIL_set_sample_file", 12, a_set_sample_file},
    {"WAIL32", "AIL_start_sample", 4, a_start_sample},
    {"WAIL32", "AIL_end_sample", 4, a_end_sample},
    {"WAIL32", "AIL_sample_status", 4, a_sample_status},
    {"WAIL32", "AIL_set_sample_volume", 8, a_set_sample_volume},
    {"WAIL32", "AIL_serve", 0, a_serve},
    {"WAIL32", "AIL_last_error", 0, a_last_error},
    {"WAIL32", "FILE_read", 8, a_FILE_read},
    {0}
};

/* audio_pump(): SDL mixes on its own thread; here only check whether the CD track has finished */
void audio_pump(void) { cd_check(); }
