/* Pitfall recomp - audio helpers (shared by WINMM + WAIL32): WAV parsing and the SDL3 mixer stream.
 * Owned by the audio group. Independent of game memory (testable). */
#ifndef PIT_AUDIO_MIXER_H
#define PIT_AUDIO_MIXER_H
#include <stdint.h>
#include <stdbool.h>

/* Decoded RIFF/WAVE image. data: pointer to the PCM inside the image (not copied). */
typedef struct {
    int      channels, hz, bits;  /* 1/2 channels; 8 (unsigned) or 16 (signed) bits */
    const uint8_t *data;
    uint32_t size;                /* PCM size in bytes */
} WavInfo;
bool wav_parse(const uint8_t *g, uint32_t n, WavInfo *w);   /* plain PCM only; false on failure */
uint32_t wav_duration_ms(const WavInfo *w);

/* Mixer stream: a single audio source bound to the SDL device. If the device cannot be opened (no server/sound),
 * it runs silently but with correct timing: completion is decided by time, not by the device. */
typedef struct MixStream MixStream;
MixStream *mix_stream_new(void);
void     mix_stream_play(MixStream *a, int bits, int channels, int hz, const void *data, uint32_t size);  /* play from the start */
void     mix_stream_stop(MixStream *a);
void     mix_stream_gain(MixStream *a, float k);          /* 0..1 */
bool     mix_stream_is_playing(const MixStream *a);
uint32_t mix_stream_elapsed_ms(const MixStream *a);       /* since playback started */
#endif
