/* Pitfall recomp - audio helpers: WAV parser + SDL3 mixer (see audio_mixer.h). */
#include "audio_mixer.h"
#include "common.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

/* ---------- WAV ---------- */
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

bool wav_parse(const uint8_t *g, uint32_t n, WavInfo *w) {
    memset(w, 0, sizeof *w);
    if (n < 12 || memcmp(g, "RIFF", 4) || memcmp(g + 8, "WAVE", 4)) return false;
    bool have_fmt = false;
    uint32_t p = 12;
    while (p + 8 <= n) {
        uint32_t size = le32(g + p + 4), body = p + 8;
        if (!memcmp(g + p, "fmt ", 4) && size >= 16 && body + 16 <= n) {
            if (le16(g + body) != 1) return false;                 /* not PCM (ADPCM etc.) */
            w->channels = (int)le16(g + body + 2); w->hz = (int)le32(g + body + 4); w->bits = (int)le16(g + body + 14);
            have_fmt = true;
        } else if (!memcmp(g + p, "data", 4)) {
            if (!have_fmt || (w->bits != 8 && w->bits != 16) || w->channels < 1 || w->channels > 2 || w->hz < 1000) return false;
            if (size > n - body) size = n - body;                  /* truncated file / wrong size */
            w->data = g + body; w->size = size - size % (uint32_t)(w->channels * w->bits / 8);
            return true;
        }
        if (size > n - body) return false;                         /* damaged: would run past the end (or wrap around) */
        p = body + size + (size & 1);
    }
    return false;
}
uint32_t wav_duration_ms(const WavInfo *w) {
    uint64_t bps = (uint64_t)w->hz * (uint64_t)w->channels * (uint64_t)(w->bits / 8);
    return bps ? (uint32_t)((uint64_t)w->size * 1000u / bps) : 0;
}

/* ---------- mixer ---------- */
struct MixStream { SDL_AudioStream *s; uint32_t start, duration; bool active; float gain; };
static SDL_AudioDeviceID g_dev;
static bool g_tried;

static bool open_device(void) {
    if (g_dev) return true;
    if (g_tried) return false;            /* try once; if it fails, carry on silently */
    g_tried = true;
    const char *k = SDL_getenv("PIT_NO_AUDIO");
    if (k && *k == '1') { log_msg("audio: PIT_NO_AUDIO set, device not opened"); return false; }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { log_msg("audio: SDL_INIT_AUDIO unavailable: %s", SDL_GetError()); return false; }
    g_dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, NULL);
    if (!g_dev) { log_msg("audio: could not open device: %s", SDL_GetError()); return false; }
    SDL_ResumeAudioDevice(g_dev);
    log_msg("audio: device opened");
    return true;
}

MixStream *mix_stream_new(void) {
    MixStream *a = calloc(1, sizeof *a);
    if (a) a->gain = 1.0f;
    return a;                              /* the SDL stream is created on first play (depends on the format) */
}
static void stream_setup(MixStream *a, const SDL_AudioSpec *src) {
    if (!open_device()) return;
    if (!a->s) {
        SDL_AudioSpec dst; SDL_GetAudioDeviceFormat(g_dev, &dst, NULL);
        a->s = SDL_CreateAudioStream(src, &dst);
        if (!a->s || !SDL_BindAudioStream(g_dev, a->s)) { log_msg("audio: could not create stream: %s", SDL_GetError()); if (a->s) SDL_DestroyAudioStream(a->s); a->s = NULL; }
        else SDL_SetAudioStreamGain(a->s, a->gain);
    } else SDL_SetAudioStreamFormat(a->s, src, NULL);
}
void mix_stream_play(MixStream *a, int bits, int channels, int hz, const void *data, uint32_t size) {
    if (!a) return;
    SDL_AudioSpec src = { bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16, channels, hz };
    stream_setup(a, &src);
    if (a->s) { SDL_ClearAudioStream(a->s); SDL_PutAudioStreamData(a->s, data, (int)size); SDL_FlushAudioStream(a->s); }
    uint64_t bps = (uint64_t)hz * (uint64_t)channels * (uint64_t)(bits / 8);
    a->duration = bps ? (uint32_t)((uint64_t)size * 1000u / bps) : 0;
    a->start = ms_now(); a->active = true;
}
void mix_stream_stop(MixStream *a) {
    if (!a) return;
    if (a->s) SDL_ClearAudioStream(a->s);
    a->active = false;
}
void mix_stream_gain(MixStream *a, float k) { if (!a) return; a->gain = k; if (a->s) SDL_SetAudioStreamGain(a->s, k); }
bool mix_stream_is_playing(const MixStream *a) { return a && a->active && (uint32_t)(ms_now() - a->start) < a->duration; }
uint32_t mix_stream_elapsed_ms(const MixStream *a) { return a && a->active ? (uint32_t)(ms_now() - a->start) : 0; }
