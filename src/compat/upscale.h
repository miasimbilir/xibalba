/* Xibalba - pixel-art upscaling filters for the 8-bit game frame (CPU, palette-indexed input, XRGB output).
 * Self-contained (no SDL): also built by tools/upscale_samples.c. Own implementations written from the
 * published algorithm descriptions:
 *   SCALE2X - Andrea Mazzoleni's Scale2x/EPX rules (4x = applied twice)
 *   MMPX    - M. McGuire, M. Gagiu, "MMPX Style-Preserving Pixel Art Magnification", JCGT 2021 (4x = applied twice;
 *             it never invents colors, so both passes run on palette indices)
 *   XBR     - Hyllian's xBR level 2 edge rules, evaluated per output sub-pixel with anti-aliased edge lines
 *             (any integer scale, blends in RGB)
 *   XBR_DP  - xBR with dither protection: only exact two-colour edges, never inside checkerboard / ordered-dither
 *             / 1-px alternation patterns (keeps the game's dithered textures crisp) */
#pragma once
#include <stdint.h>

enum { UPSCALE_NEAREST = 0, UPSCALE_SCALE2X, UPSCALE_MMPX, UPSCALE_XBR, UPSCALE_XBR_DP, UPSCALE_COUNT };

const char *upscale_name(int algo);
/* Set the 256-entry XRGB palette (cheap when unchanged). Must be called before upscale_frame. */
void upscale_set_palette(const uint32_t lut[256]);
/* XBR_DP: up to 8 rectangles {x, y, w, h} in source pixels that are never blended (the HUD); n = 0 clears. */
void upscale_set_protect(const int (*rects)[4], int n);
/* src: w x h palette indices (row stride sstride bytes). dst: (w*k) x (h*k) XRGB pixels, row pitch dpitch (in pixels).
 * k: NEAREST any >= 1; SCALE2X/MMPX 2 or 4; XBR/XBR_DP 2..8. Output rows [y0*k, y1*k) only (source rows y0..y1-1), so the
 * caller can split the frame between threads. Returns 0 on success, -1 on bad arguments / no memory. */
int upscale_frame(int algo, int k, const uint8_t *src, int sstride, int w, int h, int y0, int y1,
                  uint32_t *dst, int dpitch);
