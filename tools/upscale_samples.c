/* Offline sampler for src/compat/upscale.c: upscales an 8-bit captured frame (PIT_CAPTURE BMP) with every filter,
 * writes 24-bit BMPs and prints the time per frame. Sheets are assembled by tools/upscale_sheets.py.
 *   upscale_samples <in.bmp> <out_prefix> [k=4] [iterations=50] [threads=1]
 * Build (VS x64 prompt): cl /O2 /I src/compat tools/upscale_samples.c src/compat/upscale.c */
#include "upscale.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static uint8_t *read_bmp8(const char *path, int *w, int *h, uint32_t lut[256]) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n); fread(b, 1, n, f); fclose(f);
    uint32_t off = *(uint32_t *)(b + 10), hs = *(uint32_t *)(b + 14);
    int32_t bw = *(int32_t *)(b + 18), bh = *(int32_t *)(b + 22);
    uint16_t bpp = *(uint16_t *)(b + 28); uint32_t ncol = *(uint32_t *)(b + 46);
    if (bpp != 8) { fprintf(stderr, "%s: not 8 bpp\n", path); return NULL; }
    if (!ncol) ncol = 256;
    memset(lut, 0, 1024);
    for (uint32_t i = 0; i < ncol && i < 256; i++) { const uint8_t *c = b + 14 + hs + i * 4; lut[i] = 0xff000000u | c[2] << 16 | c[1] << 8 | c[0]; }
    int H = bh < 0 ? -bh : bh, stride = (bw + 3) & ~3;
    uint8_t *px = malloc((size_t)bw * H);
    for (int y = 0; y < H; y++) memcpy(px + (size_t)y * bw, b + off + (size_t)(bh < 0 ? y : H - 1 - y) * stride, bw);
    free(b); *w = bw; *h = H;
    return px;
}

static void write_bmp24(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb"); if (!f) return;
    int stride = (w * 3 + 3) & ~3; uint32_t size = 54 + stride * h;
    uint8_t hd[54] = { 'B', 'M' };
    *(uint32_t *)(hd + 2) = size; *(uint32_t *)(hd + 10) = 54; *(uint32_t *)(hd + 14) = 40;
    *(int32_t *)(hd + 18) = w; *(int32_t *)(hd + 22) = h; *(uint16_t *)(hd + 26) = 1; *(uint16_t *)(hd + 28) = 24;
    fwrite(hd, 1, 54, f);
    uint8_t *row = calloc(stride, 1);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) { uint32_t c = px[(size_t)y * w + x]; row[x * 3] = c & 255; row[x * 3 + 1] = (c >> 8) & 255; row[x * 3 + 2] = (c >> 16) & 255; }
        fwrite(row, 1, stride, f);
    }
    free(row); fclose(f);
}

typedef struct { int algo, k, w, h, y0, y1; const uint8_t *src; uint32_t *dst; } job_t;
static DWORD WINAPI job_run(LPVOID p) { job_t *j = p; upscale_frame(j->algo, j->k, j->src, j->w, j->w, j->h, j->y0, j->y1, j->dst, j->w * j->k); return 0; }

static void run(int algo, int k, const uint8_t *src, int w, int h, uint32_t *dst, int threads) {
    if (threads <= 1) { upscale_frame(algo, k, src, w, w, h, 0, h, dst, w * k); return; }
    job_t jobs[32]; HANDLE th[32];
    for (int i = 0; i < threads; i++) {
        jobs[i] = (job_t){ algo, k, w, h, h * i / threads, h * (i + 1) / threads, src, dst };
        th[i] = CreateThread(NULL, 0, job_run, &jobs[i], 0, NULL);
    }
    WaitForMultipleObjects(threads, th, TRUE, INFINITE);
    for (int i = 0; i < threads; i++) CloseHandle(th[i]);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: upscale_samples <in.bmp> <out_prefix> [k] [iterations] [threads]\n"); return 1; }
    int k = argc > 3 ? atoi(argv[3]) : 4, iters = argc > 4 ? atoi(argv[4]) : 50, threads = argc > 5 ? atoi(argv[5]) : 1;
    int w, h; uint32_t lut[256];
    uint8_t *src = read_bmp8(argv[1], &w, &h, lut);
    if (!src) return 1;
    upscale_set_palette(lut);
    { const int hud[4][4] = { { 0, 0, 72, 26 }, { w - 72, 0, 72, 26 }, { 0, h - 26, 64, 26 }, { w - 64, h - 26, 64, 26 } };
      upscale_set_protect(hud, getenv("NO_HUD_PROTECT") ? 0 : 4); }
    { extern int upscale_xbr_contrast; const char *c = getenv("XBR_CONTRAST"); if (c) upscale_xbr_contrast = atoi(c); }
    uint32_t *dst = malloc((size_t)w * k * h * k * 4);
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    for (int a = 0; a < UPSCALE_COUNT; a++) {
        run(a, k, src, w, h, dst, threads);      /* warm-up */
        LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
        for (int i = 0; i < iters; i++) run(a, k, src, w, h, dst, threads);
        QueryPerformanceCounter(&t1);
        printf("%s %dx%d x%d threads=%d: %.3f ms/frame\n", upscale_name(a), w, h, k, threads,
               (t1.QuadPart - t0.QuadPart) * 1000.0 / fq.QuadPart / iters);
        char path[1024]; snprintf(path, sizeof path, "%s_%s.bmp", argv[2], upscale_name(a));
        write_bmp24(path, dst, w * k, h * k);
    }
    return 0;
}
