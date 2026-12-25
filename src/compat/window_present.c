/* Pitfall recomp - SDL3 presentation: frame output, screen palette, sharp scaling, frame capture (PIT_CAPTURE).
 *
 * Environment variables:
 *   PIT_AUTO=1            hidden window, mouse not grabbed, no vsync (automated testing)
 *   PIT_VISIBLE=1         show the window anyway under PIT_AUTO
 *   PIT_CAPTURE=folder    saves presented frames as BMP (8 bpp, palettized); the first frame immediately
 *   PIT_CAPTURE_INTERVAL=ms  capture interval (default 1000; 0 = every frame)
 *   PIT_CAPTURE_FULL=1    capture the whole source buffer (448x256) instead of the presented rectangle
 *   PIT_CAPTURE_SCREEN=1  capture the whole screen (640x480: upscaled frame + dialog/menu overlay) as 24 bpp
 *   PIT_CAPTURE_FINAL=1   capture the final presented window image (after the upscaling filter and the fit) as 24 bpp
 *   PIT_FPS=1             print presents per second to stderr and the log
 *   PIT_WINDOW=WxH        initial window size (default 896x672)
 *   PIT_PALETTE=dib       use the source's DIB color table instead of the screen palette (true-color display behavior)
 *
 * Widescreen (setting "widescreen", src/hooks/widescreen.c): the game frame becomes a view of V pixels
 * (424 = 16:9, 384 = 16:10, same pixel aspect as 320x224 on 4:3). The hooks report how many extra columns
 * they drew left/right of the 320x224 rectangle (present_set_extent); a frame narrower than V gets black bars.
 * Dialogs, the menu and the mouse stay in the central 4:3 area.
 *
 * Filter (setting "filter"): "sharp" = integer nearest-neighbour upscale (GPU), "faithful" = MMPX, "smooth" = xBR with
 * dither protection (src/compat/upscale.c, CPU, split between a pool of worker threads). The filtered image (2x..4x)
 * is then fitted to the window with linear filtering; dialogs and the menu are drawn on top unfiltered.
 */
#include "window.h"
#include "upscale.h"
#include "game_menu.h"
#include <stdlib.h>

uint8_t screen_palette[256][3];

static SDL_Window   *win;
static SDL_Renderer *renderer;
static SDL_Texture  *tex, *big;      /* source-sized texture, integer-scaled intermediate texture */
static int tex_w, tex_h, big_k;
static SDL_Texture  *ov_tex, *ov_big; static int ov_big_k;   /* overlay (640x480 ARGB) */
static SDL_Texture  *ftex; static int ftex_w, ftex_h;        /* filtered frame (CPU upscale) */
static int filter_algo = -1;                                  /* UPSCALE_NEAREST = sharp (GPU path) */
static bool crt_on;                                           /* CRT look on the sharp path (scanlines, mask, glow, curve) */
static SDL_Texture *crt_glow, *crt_vignette; static int crt_glow_w, crt_glow_h;
static void crt_post(int tw, int th, int k);
static void crt_draw(SDL_Texture *src, const SDL_FRect *dst, float u0, float u1);
static SDL_Texture *amb_tex;
static void draw_ambient(SDL_Texture *src, const SDL_FRect *srect, const SDL_FRect *dst);
static bool side_mirror(void);
static bool side_black(void);
static void simon_icons_draw(SDL_FRect frame);
static void glyph_capture(const uint32_t *lut);
static bool draw_glyph_sides(const SDL_FRect *dst, const SDL_FRect *frame_dst);
static void draw_mirror_sides(SDL_Texture *src, float fx, float fw, float fh, float pad_l, float pad_r,
                              const SDL_FRect *dst, const SDL_FRect *frame_dst);

/* last presented frame: the whole source (top to bottom) + the presented rectangle */
static uint8_t *last_src; static size_t last_size;
static int last_src_w, last_src_h, last_x, last_y, last_w, last_h;
static int last_pad_l, last_pad_r;          /* black columns left/right of the frame (widescreen bars) */
static int view_w, ext_left, ext_right;     /* widescreen view width (320 = off), extra columns of the next frame */
static uint8_t last_dib_colors[1024];
static bool have_last;

static int auto_mode = -1;
bool test_auto(void) { if (auto_mode < 0) auto_mode = SDL_getenv("PIT_AUTO") && SDL_atoi(SDL_getenv("PIT_AUTO")) != 0; return auto_mode; }
static bool dib_palette_mode(void) { const char *p = SDL_getenv("PIT_PALETTE"); return p && !SDL_strcasecmp(p, "dib"); }

bool present_ready(void) { return win != NULL; }

/* Widescreen setting: 0 = 4:3 (320), 1 = 16:9 (424), 2 = 16:10 (384). Read at start and by present_apply_display_settings. */
static void read_view_setting(void) { int m = setting_get_int("widescreen", 0); view_w = m == 1 ? 424 : m == 2 ? 384 : 320; }
/* Filter setting: "sharp" (default) / "faithful" (MMPX) / "smooth" (xBR, dither-protected) */
static void read_filter_setting(void) {
    const char *f = setting_get("filter", "sharp");
    /* "smooth" (dither-protected xBR) was removed from the menu (it turned this game's noisy textures into
     * watercolour); an old setting falls back to "faithful". "crt" = sharp scaling + CRT look. */
    filter_algo = !SDL_strcasecmp(f, "faithful") || !SDL_strcasecmp(f, "smooth") ? UPSCALE_MMPX : UPSCALE_NEAREST;
    crt_on = !SDL_strcasecmp(f, "crt");
    /* SMOOTH strength: higher = more conservative edge smoothing (0 = plain dither-protected xBR) */
    extern int upscale_xbr_contrast;
    upscale_xbr_contrast = SDL_clamp(setting_get_int("smooth_contrast", 1), 0, 8);
}

/* ---- worker pool for the CPU filter: the frame is split into horizontal bands, the presenting thread takes one ---- */
static struct { int algo, k, w, h, stride, dpitch, parts; const uint8_t *src; uint32_t *dst; } job;
static SDL_Semaphore *job_go[8], *job_done;
static int n_workers = -1;
static void job_part(int i) {
    int y0 = job.h * i / job.parts, y1 = job.h * (i + 1) / job.parts;
    if (y1 > y0) upscale_frame(job.algo, job.k, job.src, job.stride, job.w, job.h, y0, y1, job.dst, job.dpitch);
}
static int job_worker(void *arg) {
    int i = (int)(intptr_t)arg;
    for (;;) { SDL_WaitSemaphore(job_go[i]); job_part(i + 1); SDL_SignalSemaphore(job_done); }
    return 0;
}
static void run_filter(int algo, int k, const uint8_t *src, int stride, int w, int h, uint32_t *dst, int dpitch) {
    if (n_workers < 0) {        /* first use: 3..7 workers (+ this thread), by logical core count */
        int cores = SDL_GetNumLogicalCPUCores(), n = SDL_clamp(cores / 2, 4, 8) - 1;
        n_workers = 0;
        job_done = SDL_CreateSemaphore(0);
        for (int i = 0; job_done && i < n; i++) {
            if (!(job_go[i] = SDL_CreateSemaphore(0))) break;
            SDL_Thread *t = SDL_CreateThread(job_worker, "upscale", (void *)(intptr_t)i);
            if (!t) { SDL_DestroySemaphore(job_go[i]); job_go[i] = NULL; break; }
            SDL_DetachThread(t);
            n_workers++;
        }
        log_msg("present: upscale filter pool, %d worker threads (%d logical cores)", n_workers, cores);
    }
    job.algo = algo; job.k = k; job.src = src; job.stride = stride; job.w = w; job.h = h; job.dst = dst; job.dpitch = dpitch;
    job.parts = n_workers + 1;
    for (int i = 0; i < n_workers; i++) SDL_SignalSemaphore(job_go[i]);
    job_part(0);
    for (int i = 0; i < n_workers; i++) SDL_WaitSemaphore(job_done);
}

int present_view_width(void) {
    if (!view_w) read_view_setting();
    return view_w;
}
void present_set_extent(int left, int right) { ext_left = left; ext_right = right; }
/* display aspect of the whole game view */
static float view_aspect(void) { return 4.f / 3.f * (float)present_view_width() / 320.f; }
SDL_Window *present_window(void) { return win; }

/* SDL video subsystem + window + renderer (starts hidden; ShowWindow shows it) */
void present_init(const char *title) {
    (void)title;
    if (win) return;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) fatal("SDL video init failed: %s", SDL_GetError());
    int h = 672, w = (int)(h * view_aspect() + 0.5f);
    const char *win_opt = SDL_getenv("PIT_WINDOW"); if (win_opt) SDL_sscanf(win_opt, "%dx%d", &w, &h);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN;
#ifdef __APPLE__
    flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;   /* Retina: draw in real pixels, not in points scaled up 2x */
#endif
    /* setting "renderer": auto (SDL's own order, Direct3D 11 first on Windows) or an SDL driver name such as direct3d12,
     * opengl, vulkan, software. Logged first: a graphics driver that ends the process here leaves no other trace. */
    const char *driver = setting_get("renderer", "auto");
    if (SDL_strcasecmp(driver, "auto")) SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver);
    log_msg("present: opening the window, video driver %s, renderer %s", SDL_GetCurrentVideoDriver(), driver);
    bool ok = SDL_CreateWindowAndRenderer("Xibalba", w, h, flags, &win, &renderer);   /* the game's own title is not used */
    if (!ok && SDL_strcasecmp(driver, "auto")) {
        log_msg("present: renderer %s failed (%s), trying the default", driver, SDL_GetError());
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
        ok = SDL_CreateWindowAndRenderer("Xibalba", w, h, flags, &win, &renderer);
    }
    if (!ok)
        fatal("could not open SDL window: %s", SDL_GetError());
    SDL_SetRenderVSync(renderer, test_auto() ? 0 : 1);
    /* initial screen palette: black (GDI writes the system colors) */
    memset(screen_palette, 0, sizeof screen_palette);
    log_msg("present: SDL window %dx%d (%s)%s", w, h, SDL_GetRendererName(renderer), test_auto() ? " [PIT_AUTO]" : "");
}

void present_show(bool show) {
    if (!win) return;
    if (test_auto() && !SDL_getenv("PIT_VISIBLE")) return;
    static bool shown_once;
    if (show && !shown_once) {      /* setting "fullscreen" (default 1): start in full screen; the menu offers the window mode */
        shown_once = true;
        if (setting_get_int("fullscreen", 1)) SDL_SetWindowFullscreen(win, true);
    }
    if (show) SDL_ShowWindow(win); else SDL_HideWindow(win);
}

void present_apply_display_settings(void) {
    int old = view_w;
    read_view_setting();
    if (view_w != old) { ext_left = ext_right = 0; log_msg("present: widescreen view %d", view_w); }
    int old_filter = filter_algo;
    read_filter_setting();
    if (filter_algo != old_filter) log_msg("present: filter %s", upscale_name(filter_algo));
    if (win) {
        /* Touch full screen only when the "fullscreen" setting itself changed: changing another option must not
         * undo a full screen entered with Alt+Enter (that also updates the setting, see present_toggle_fullscreen) */
        static int applied = -1;
        int want = setting_get_int("fullscreen", 1) != 0;
        bool full = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
        if (applied < 0) applied = full;
        if (want != applied) {
            applied = want;
            if (want != (int)full && !(test_auto() && !SDL_getenv("PIT_VISIBLE"))) SDL_SetWindowFullscreen(win, want != 0);
        }
        present_redraw();
    }
}

void present_toggle_fullscreen(void) {
    if (!win) return;
    bool full = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(win, !full);
    setting_set_int("fullscreen", !full);     /* remember it, and keep the menu's FULL SCREEN value in step */
    present_apply_display_settings();         /* records the new state as applied */
    present_redraw();
}

/* Game view inside the window (the original game showed 320x224 on a 4:3 monitor; widescreen keeps that pixel aspect) */
static SDL_FRect fit_view(int ow, int oh) {
    float ew = view_aspect(), eh = 1.f;
    float s = SDL_min((float)ow / ew, (float)oh / eh);
    SDL_FRect r = { (ow - ew * s) / 2, (oh - eh * s) / 2, ew * s, eh * s };
    /* within 2% of the window's shape (e.g. 424x224 "16:9" on a true 16:9 screen): fill it, no thin bars */
    if (SDL_fabsf((float)ow / (float)oh - ew) / ew < 0.02f) { r.x = 0; r.y = 0; r.w = (float)ow; r.h = (float)oh; }
    return r;
}
/* 4:3 area (dialogs, menu, mouse): the centre of the game view */
static SDL_FRect fit_4x3(int ow, int oh) {
    SDL_FRect v = fit_view(ow, oh);
    float w = v.h * 4.f / 3.f;
    SDL_FRect r = { v.x + (v.w - w) / 2, v.y, w, v.h };
    return r;
}

void present_map_screen(float px, float py, int *x, int *y) {
    int ow = 1, oh = 1;
    if (win) SDL_GetWindowSize(win, &ow, &oh);
    SDL_FRect r = fit_4x3(ow, oh);
    *x = (int)SDL_floorf((px - r.x) * SCREEN_W / (r.w > 0 ? r.w : 1));
    *y = (int)SDL_floorf((py - r.y) * SCREEN_H / (r.h > 0 ? r.h : 1));
}
void present_map_mouse(float px, float py, int *x, int *y) {
    int ow = 1, oh = 1;
    if (win) SDL_GetWindowSize(win, &ow, &oh);
    SDL_FRect r = fit_4x3(ow, oh);
    int w = last_w ? last_w : 320, h = last_h ? last_h : 224;
    if (present_view_width() > 320) { w = 320; h = 224; }    /* widescreen: the central 4:3 area is the game client */
    float fx = (px - r.x) * w / (r.w > 0 ? r.w : 1), fy = (py - r.y) * h / (r.h > 0 ? r.h : 1);
    *x = (int)SDL_floorf(fx); *y = (int)SDL_floorf(fy);
}

/* ---- capture / FPS ---- */
static uint64_t cap_last; static uint32_t cap_count;
static char final_path[1200];       /* PIT_CAPTURE_FINAL: the next presented image goes here */
/* PIT_CAPTURE_FINAL: read back the finished render target before it is presented */
static void capture_final(void) {
    if (!final_path[0]) return;
    SDL_Surface *s = SDL_RenderReadPixels(renderer, NULL);
    if (s) {
        if (!SDL_SaveBMP(s, final_path)) log_msg("PIT_CAPTURE: could not write %s: %s", final_path, SDL_GetError());
        else if (cap_count <= 3) log_msg("PIT_CAPTURE: %s (final %dx%d)", final_path, s->w, s->h);
        SDL_DestroySurface(s);
    }
    final_path[0] = 0;
}
static void capture_frame(const uint32_t *lut) {
    const char *dir = SDL_getenv("PIT_CAPTURE");
    if (!dir || !*dir) return;
    { static bool dir_made; if (!dir_made) { SDL_CreateDirectory(dir); dir_made = true; } }   /* create the capture folder if it does not exist */
    const char *interval_env = SDL_getenv("PIT_CAPTURE_INTERVAL");
    uint64_t interval = interval_env ? (uint64_t)SDL_atoi(interval_env) : 1000, t = SDL_GetTicks();
    if (cap_count && t - cap_last < interval) return;
    cap_last = t; cap_count++;
    char path[1200];
    SDL_snprintf(path, sizeof path, "%s/frame_%07llu.bmp", dir, (unsigned long long)t);
    if (SDL_getenv("PIT_CAPTURE_FINAL") && SDL_atoi(SDL_getenv("PIT_CAPTURE_FINAL"))) {   /* saved by render_frame */
        SDL_strlcpy(final_path, path, sizeof final_path);
        return;
    }
    if (SDL_getenv("PIT_CAPTURE_SCREEN") && SDL_atoi(SDL_getenv("PIT_CAPTURE_SCREEN"))) {
        SDL_Surface *s = SDL_CreateSurface(SCREEN_W, SCREEN_H, SDL_PIXELFORMAT_XRGB8888);
        if (!s) return;
        const uint32_t *overlay = NULL; bool have_overlay = dlg_layer(&overlay);
        for (int y = 0; y < SCREEN_H; y++) {
            uint32_t *d = (uint32_t *)((uint8_t *)s->pixels + (size_t)y * s->pitch);
            for (int x = 0; x < SCREEN_W; x++) {
                uint32_t c = 0xff000000u;
                if (have_last) c = lut[last_src[(size_t)(last_y + y * last_h / SCREEN_H) * last_src_w + last_x + x * last_w / SCREEN_W]];
                if (have_overlay && (overlay[y * SCREEN_W + x] >> 24)) c = overlay[y * SCREEN_W + x];
                d[x] = c;
            }
        }
        if (!SDL_SaveBMP(s, path)) log_msg("PIT_CAPTURE: could not write %s: %s", path, SDL_GetError());
        else if (cap_count <= 3) log_msg("PIT_CAPTURE: %s (screen %dx%d)", path, SCREEN_W, SCREEN_H);
        SDL_DestroySurface(s);
        return;
    }
    if (!have_last) return;
    bool full = SDL_getenv("PIT_CAPTURE_FULL") && SDL_atoi(SDL_getenv("PIT_CAPTURE_FULL"));
    if (!full && (last_pad_l || last_pad_r)) {          /* widescreen bars: save as 24 bpp with black bars */
        int tw = last_pad_l + last_w + last_pad_r;
        SDL_Surface *s = SDL_CreateSurface(tw, last_h, SDL_PIXELFORMAT_XRGB8888);
        if (!s) return;
        for (int r = 0; r < last_h; r++) {
            uint32_t *d = (uint32_t *)((uint8_t *)s->pixels + (size_t)r * s->pitch);
            const uint8_t *p = last_src + (size_t)(last_y + r) * last_src_w + last_x;
            for (int x = 0; x < tw; x++) d[x] = (x < last_pad_l || x >= last_pad_l + last_w) ? 0xff000000u : lut[p[x - last_pad_l]];
        }
        if (!SDL_SaveBMP(s, path)) log_msg("PIT_CAPTURE: could not write %s: %s", path, SDL_GetError());
        SDL_DestroySurface(s);
        return;
    }
    int x = full ? 0 : last_x, y = full ? 0 : last_y, w = full ? last_src_w : last_w, h = full ? last_src_h : last_h;
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_INDEX8);
    if (!s) return;
    SDL_Palette *p = SDL_CreateSurfacePalette(s);
    SDL_Color c[256];
    for (int i = 0; i < 256; i++) { c[i].r = (lut[i] >> 16) & 255; c[i].g = (lut[i] >> 8) & 255; c[i].b = lut[i] & 255; c[i].a = 255; }
    if (p) SDL_SetPaletteColors(p, c, 0, 256);
    for (int r = 0; r < h; r++) memcpy((uint8_t *)s->pixels + (size_t)r * s->pitch, last_src + (size_t)(y + r) * last_src_w + x, (size_t)w);
    if (!SDL_SaveBMP(s, path)) log_msg("PIT_CAPTURE: could not write %s: %s", path, SDL_GetError());
    else if (cap_count <= 3) log_msg("PIT_CAPTURE: %s (%dx%d)", path, w, h);
    SDL_DestroySurface(s);
}
static void fps_count(void) {
    static int enabled = -1; static uint64_t t0; static int n;
    if (enabled < 0) enabled = SDL_getenv("PIT_FPS") != NULL;
    if (!enabled) return;
    uint64_t t = SDL_GetTicks(); n++;
    if (!t0) t0 = t;
    if (t - t0 >= 1000) {
        fprintf(stderr, "[fps %llu] %d\n", (unsigned long long)t, n);
        log_msg("fps %llu: %d", (unsigned long long)t, n);
        n = 0; t0 = t;
    }
}

static bool capture_only;   /* modal dialog loop: gets captured but is not counted for FPS */
/* Dialog / menu overlay: 640x480 ARGB -> integer upscale -> 4:3 area */
static void overlay_draw(SDL_FRect dst) {
    const uint32_t *px;
    if (!dlg_layer(&px)) return;
    if (!ov_tex) {
        ov_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
        SDL_SetTextureScaleMode(ov_tex, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(ov_tex, SDL_BLENDMODE_NONE);
    }
    SDL_UpdateTexture(ov_tex, NULL, px, SCREEN_W * 4);
    int k = (int)SDL_ceilf(dst.w / SCREEN_W); if (k < 1) k = 1; if (k > 6) k = 6;
    if (k != ov_big_k) {
        if (ov_big) SDL_DestroyTexture(ov_big);
        ov_big = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, SCREEN_W * k, SCREEN_H * k);
        SDL_SetTextureScaleMode(ov_big, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(ov_big, SDL_BLENDMODE_BLEND);
        ov_big_k = k;
    }
    SDL_SetRenderTarget(renderer, ov_big);
    SDL_RenderTexture(renderer, ov_tex, NULL, NULL);
    SDL_SetRenderTarget(renderer, NULL);
    SDL_RenderTexture(renderer, ov_big, NULL, &dst);
}

/* Draw the last frame (palette -> RGB -> integer upscale -> smooth downscale to the 4:3 area) */
static void render_frame(bool new_frame) {
    uint32_t lut[256];
    if (dib_palette_mode())
        for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | (uint32_t)last_dib_colors[i * 4 + 2] << 16 | (uint32_t)last_dib_colors[i * 4 + 1] << 8 | last_dib_colors[i * 4];
    else
        for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | (uint32_t)screen_palette[i][0] << 16 | (uint32_t)screen_palette[i][1] << 8 | screen_palette[i][2];
    if (new_frame) capture_frame(lut);
    if (new_frame) glyph_capture(lut);
    if (new_frame && have_last && !capture_only) fps_count();
    if (!renderer) return;
    int ow, oh;
    SDL_GetCurrentRenderOutputSize(renderer, &ow, &oh);
    SDL_FRect dst = fit_view(ow, oh), ui = fit_4x3(ow, oh);
    {   /* diagnostics: log the real output size and where the picture goes whenever they change */
        static int lw, lh, lv, lpad; int pad = last_pad_l + last_pad_r;
        if (ow != lw || oh != lh || present_view_width() != lv || pad != lpad) {
            int ww = 0, wh = 0; if (win) SDL_GetWindowSize(win, &ww, &wh);
            log_msg("present: output %dx%d (window %dx%d, %s), view %d, picture %.0f,%.0f %.0fx%.0f, scene bars %d",
                    ow, oh, ww, wh, win && (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) ? "full screen" : "windowed",
                    present_view_width(), dst.x, dst.y, dst.w, dst.h, pad);
            lw = ow; lh = oh; lv = present_view_width(); lpad = pad;
        }
    }
    if (!have_last) {                       /* no game frame yet: overlay only */
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        overlay_draw(ui);
        capture_final();
        SDL_RenderPresent(renderer);
        return;
    }
    int tw = last_pad_l + last_w + last_pad_r;      /* texture = frame + widescreen bars */
    if (filter_algo < 0) read_filter_setting();
    if (filter_algo != UPSCALE_NEAREST) {           /* CPU pixel-art filter at 2x or 4x (all it supports), then linear fit */
        int fk = dst.h / last_h >= 3 ? 4 : 2;
        if (!ftex || ftex_w != last_w * fk || ftex_h != last_h * fk) {
            if (ftex) SDL_DestroyTexture(ftex);
            ftex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, last_w * fk, last_h * fk);
            SDL_SetTextureScaleMode(ftex, SDL_SCALEMODE_LINEAR);
            ftex_w = last_w * fk; ftex_h = last_h * fk;
        }
        upscale_set_palette(lut);
        /* HUD corners (score, lives, item counters) stay unblended; they follow the visible game frame, which also
         * covers the 4:3 single-screen scenes with bars; only for the game's own 448x256 frame buffer */
        if (last_src_w == 448 && last_h == 224) {
            const int hud[4][4] = { { 0, 0, 72, 26 }, { last_w - 72, 0, 72, 26 }, { 0, last_h - 26, 64, 26 }, { last_w - 64, last_h - 26, 64, 26 } };
            upscale_set_protect(hud, 4);
        } else upscale_set_protect(NULL, 0);
        void *fpx; int fpitch;
        if (ftex && SDL_LockTexture(ftex, NULL, &fpx, &fpitch)) {
            run_filter(filter_algo, fk, last_src + (size_t)last_y * last_src_w + last_x, last_src_w, last_w, last_h, fpx, fpitch / 4);
            SDL_UnlockTexture(ftex);
        }
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_FRect fr = { dst.x + dst.w * last_pad_l / tw, dst.y, dst.w * last_w / tw, dst.h };
        if (last_pad_l || last_pad_r) {                                     /* 4:3 scene in widescreen: side fill */
            if (side_black()) {}
            else if (draw_glyph_sides(&dst, &fr)) {}
            else if (side_mirror()) draw_mirror_sides(ftex, 0, (float)ftex_w, (float)ftex_h, (float)(last_pad_l * fk), (float)(last_pad_r * fk), &dst, &fr);
            else draw_ambient(ftex, NULL, &dst);
        }
        SDL_RenderTexture(renderer, ftex, NULL, &fr);
        simon_icons_draw(fr);
        overlay_draw(ui);
        capture_final();
        SDL_RenderPresent(renderer);
        return;
    }
    if (!tex || tex_w != tw || tex_h != last_h) {
        if (tex) SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, tw, last_h);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
        tex_w = tw; tex_h = last_h; big_k = 0;
    }
    void *px; int pitch;
    if (SDL_LockTexture(tex, NULL, &px, &pitch)) {
        for (int y = 0; y < last_h; y++) {
            uint32_t *d = (uint32_t *)((uint8_t *)px + (size_t)y * pitch);
            const uint8_t *s = last_src + (size_t)(last_y + y) * last_src_w + last_x;
            for (int x = 0; x < last_pad_l; x++) *d++ = 0xff000000u;
            for (int x = 0; x < last_w; x++) d[x] = lut[s[x]];
            for (int x = 0; x < last_pad_r; x++) d[last_w + x] = 0xff000000u;
        }
        SDL_UnlockTexture(tex);
    }
    /* Sharp scaling: first an integer factor (k) with nearest-neighbor, then a linear filter down to the destination */
    int k = (int)SDL_ceilf(SDL_max(dst.w / tw, dst.h / last_h));
    if (k < 1) k = 1;
    if (crt_on && k < 2) k = 2;              /* scanlines need at least 2 rows per source row */
    if (k > 8) k = 8;
    if (k != big_k) {
        if (big) SDL_DestroyTexture(big);
        big = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, tw * k, last_h * k);
        SDL_SetTextureScaleMode(big, SDL_SCALEMODE_LINEAR);
        big_k = k;
    }
    SDL_SetRenderTarget(renderer, big);
    SDL_RenderTexture(renderer, tex, NULL, NULL);
    if (crt_on) crt_post(tw, last_h, k);
    SDL_SetRenderTarget(renderer, NULL);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (last_pad_l || last_pad_r) {          /* 4:3 scene in widescreen: blurred, darkened copy fills the sides */
        SDL_FRect src_frame = { (float)last_pad_l, 0, (float)last_w, (float)last_h };
        SDL_FRect big_frame = { (float)(last_pad_l * k), 0, (float)(last_w * k), (float)(last_h * k) };
        SDL_FRect frame_dst = { dst.x + dst.w * last_pad_l / tw, dst.y, dst.w * last_w / tw, dst.h };
        if (side_black()) {}
        else if (draw_glyph_sides(&dst, &frame_dst)) {}
        else if (side_mirror()) draw_mirror_sides(big, (float)(last_pad_l * k), (float)(last_w * k), (float)(last_h * k),
                                             (float)(last_pad_l * k), (float)(last_pad_r * k), &dst, &frame_dst);
        else draw_ambient(tex, &src_frame, &dst);
        if (crt_on) crt_draw(big, &frame_dst, (float)last_pad_l / tw, (float)(last_pad_l + last_w) / tw);
        else SDL_RenderTexture(renderer, big, &big_frame, &frame_dst);
    }
    else if (crt_on) crt_draw(big, &dst, 0.f, 1.f);
    else SDL_RenderTexture(renderer, big, NULL, &dst);
    {   SDL_FRect frame = { dst.x + dst.w * last_pad_l / tw, dst.y, dst.w * last_w / tw, dst.h }; simon_icons_draw(frame); }
    overlay_draw(ui);
    capture_final();
    SDL_RenderPresent(renderer);
}

void present_frame(const uint8_t *src, int width, int height, int stride, bool bottom_up, int x, int y, int w, int h,
              const uint8_t *dib_colors) {
    if (width <= 0 || height <= 0) return;
    /* clip */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > width) w = width - x;
    if (y + h > height) h = height - y;
    if (w <= 0 || h <= 0) return;
    /* widescreen: the game frame (320x224 from the 448-wide buffer) grows by the columns the hooks drew;
     * whatever is still narrower than the view gets black bars (other frames keep their 4:3 shape) */
    int pad = 0, vw = present_view_width();
    if (vw > 320) {
        if (width == 448 && w == 320 && h == 224) {
            w += ext_left + ext_right;
            if (x + w > width) w = width - x;
            pad = vw - w;
        } else pad = w * vw / 320 - w;
        if (pad < 0) pad = 0;
    }
    last_pad_l = pad / 2; last_pad_r = pad - pad / 2;
    size_t size = (size_t)width * height;
    if (size > last_size) { last_src = realloc(last_src, size); last_size = size; }
    for (int r = 0; r < height; r++)
        memcpy(last_src + (size_t)r * width, src + (size_t)(bottom_up ? height - 1 - r : r) * stride, (size_t)width);
    last_src_w = width; last_src_h = height; last_x = x; last_y = y; last_w = w; last_h = h;
    if (dib_colors) memcpy(last_dib_colors, dib_colors, sizeof last_dib_colors);
    if (!have_last) log_msg("present: first frame (source %dx%d, area %d,%d %dx%d)", width, height, x, y, w, h);
    have_last = true;
    render_frame(true);
}

void present_redraw(void) { const uint32_t *p; if (have_last || dlg_layer(&p)) render_frame(false); }
void present_redraw_captured(void) { const uint32_t *p; if (have_last || dlg_layer(&p)) { capture_only = true; render_frame(true); capture_only = false; } }

void screen_palette_set(int first, int n, const uint8_t *rgb, int entry_size) {
    bool changed = false;
    for (int i = 0; i < n && first + i < 256; i++) {
        const uint8_t *e = rgb + (size_t)i * entry_size;
        if (memcmp(screen_palette[first + i], e, 3)) { memcpy(screen_palette[first + i], e, 3); changed = true; }
    }
    if (changed && !dib_palette_mode()) present_redraw();
}

/* ---------------- CRT look (ported from DX-Ball RE) ----------------
 * In the integer-scaled texture: darken the bottom of every source row (scanlines) and, from 3x up, an RGB
 * phosphor mask. Then the picture is drawn on a slightly curved mesh with an additive soft glow (a blurred
 * small copy) and a vignette that keeps the HUD corners readable. */
static void crt_post(int tw, int th, int k) {
    static SDL_FRect rows[256], cols[448 * 8 / 3 + 8];
    float h = (float)(k >= 3 ? k / 3 : 1);
    int n = th < 256 ? th : 256;
    for (int y = 0; y < n; y++) { rows[y].x = 0; rows[y].y = (float)(y * k + k) - h; rows[y].w = (float)(tw * k); rows[y].h = h; }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, k == 2 ? 110 : 140);
    SDL_RenderFillRects(renderer, rows, n);
    if (k >= 3) {
        static const uint8_t mask[3][3] = { { 255, 185, 185 }, { 185, 255, 185 }, { 185, 185, 255 } };
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_MOD);
        for (int c = 0; c < 3; c++) {
            int m = 0;
            for (int x = c; x < tw * k && m < (int)(sizeof cols / sizeof cols[0]); x += 3) { cols[m].x = (float)x; cols[m].y = 0; cols[m].w = 1; cols[m].h = (float)(th * k); m++; }
            SDL_SetRenderDrawColor(renderer, mask[c][0], mask[c][1], mask[c][2], 255);
            SDL_RenderFillRects(renderer, cols, m);
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    /* glow source: a quarter-size linear copy of the frame */
    if (!crt_glow || crt_glow_w != tw / 4 || crt_glow_h != th / 4) {
        if (crt_glow) SDL_DestroyTexture(crt_glow);
        crt_glow_w = tw / 4; crt_glow_h = th / 4;
        crt_glow = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, crt_glow_w, crt_glow_h);
        SDL_SetTextureScaleMode(crt_glow, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(crt_glow, SDL_BLENDMODE_ADD);
    }
    SDL_SetRenderTarget(renderer, crt_glow);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    SDL_RenderTexture(renderer, tex, NULL, NULL);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    if (!crt_vignette) {
        static uint32_t v[64 * 48];
        for (int y = 0; y < 48; y++)
            for (int x = 0; x < 64; x++) {
                float dx = (x + 0.5f) / 32.f - 1, dy = (y + 0.5f) / 24.f - 1;
                float d = SDL_sqrtf(dx * dx * 0.85f + dy * dy), a = (d - 0.80f) / 0.60f;   /* corners: HUD stays readable */
                a = a < 0 ? 0 : a > 1 ? 1 : a;
                v[y * 64 + x] = (uint32_t)(a * a * 150) << 24;
            }
        crt_vignette = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 64, 48);
        SDL_UpdateTexture(crt_vignette, NULL, v, 64 * 4);
        SDL_SetTextureScaleMode(crt_vignette, SDL_SCALEMODE_LINEAR);
        SDL_SetTextureBlendMode(crt_vignette, SDL_BLENDMODE_BLEND);
    }
}

static void crt_draw(SDL_Texture *src, const SDL_FRect *dst, float u0, float u1) {
    enum { NX = 32, NY = 24 };
    static SDL_Vertex v[(NX + 1) * (NY + 1)];
    static int idx[NX * NY * 6], ready;
    const float curve = 0.045f;
    for (int j = 0; j <= NY; j++)
        for (int i = 0; i <= NX; i++) {
            float u = (float)i / NX, w = (float)j / NY, cx = u * 2 - 1, cy = w * 2 - 1;
            float px = cx * (1 - curve * cy * cy), py = cy * (1 - curve * cx * cx);
            SDL_Vertex *q = &v[j * (NX + 1) + i];
            q->position.x = dst->x + (px + 1) * 0.5f * dst->w;
            q->position.y = dst->y + (py + 1) * 0.5f * dst->h;
            q->tex_coord.x = u0 + u * (u1 - u0); q->tex_coord.y = w;
            q->color.r = q->color.g = q->color.b = q->color.a = 1.f;
        }
    if (!ready) {
        int n = 0;
        for (int j = 0; j < NY; j++)
            for (int i = 0; i < NX; i++) {
                int a = j * (NX + 1) + i, b = a + 1, c = a + NX + 1, d = c + 1;
                idx[n++] = a; idx[n++] = b; idx[n++] = c; idx[n++] = b; idx[n++] = d; idx[n++] = c;
            }
        ready = 1;
    }
    SDL_RenderGeometry(renderer, src, v, (NX + 1) * (NY + 1), idx, NX * NY * 6);
    for (int k = 0; k < (NX + 1) * (NY + 1); k++) v[k].color.a = 0.32f;
    if (crt_glow) SDL_RenderGeometry(renderer, crt_glow, v, (NX + 1) * (NY + 1), idx, NX * NY * 6);
    if (crt_vignette) SDL_RenderTexture(renderer, crt_vignette, NULL, dst);
}

/* Side fill for 4:3 scenes shown in a widescreen view (title, single-screen rooms, the Atari 2600 level):
 * the scene shrunk to a tiny texture and stretched over the whole view gives a soft, dark ambient glow
 * instead of black bars; the real picture is drawn on top in the middle. */
static void draw_ambient(SDL_Texture *src, const SDL_FRect *srect, const SDL_FRect *dst) {
    if (!amb_tex) {
        amb_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, 24, 14);
        if (!amb_tex) return;
        SDL_SetTextureScaleMode(amb_tex, SDL_SCALEMODE_LINEAR);
    }
    SDL_ScaleMode old; SDL_GetTextureScaleMode(src, &old);
    SDL_SetTextureScaleMode(src, SDL_SCALEMODE_LINEAR);
    SDL_Texture *prev = SDL_GetRenderTarget(renderer);
    SDL_SetRenderTarget(renderer, amb_tex);
    SDL_RenderTexture(renderer, src, srect, NULL);
    SDL_SetRenderTarget(renderer, prev);
    SDL_SetTextureScaleMode(src, old);
    SDL_SetTextureColorMod(amb_tex, 85, 85, 85);
    SDL_RenderTexture(renderer, amb_tex, NULL, dst);
    SDL_SetTextureColorMod(amb_tex, 255, 255, 255);
}

/* Side fill mode for 4:3 scenes in a widescreen view: "glyph" (default) = faint carved totem faces and thin gold
 * rules on black (draw_glyph_sides); "black" = plain bars; "mirror" continues the scene's own left/right edges
 * as a mirror image (the jungle and stone walls of the title screen and the Simon rooms continue naturally);
 * "ambient" = blurred dark glow. The Atari 2600 level (20) always uses the glow: mirroring its playfield looks wrong. */
static const char *side_fill(void) { return setting_get("side_fill", "glyph"); }
static bool side_black(void) { return SDL_strcasecmp(side_fill(), "black") == 0; }
static bool side_mirror(void) {
    if (R32(0x451a2cu) == 20) return false;
    return SDL_strcasecmp(side_fill(), "mirror") == 0;
}
/* src: texture holding the frame at columns fx..fx+fw (height fh, already scaled); pad_l/pad_r: bar widths in the
 * same units. The leftmost pad_l columns of the frame are flipped into the left bar, the rightmost into the right. */
static void draw_mirror_sides(SDL_Texture *src, float fx, float fw, float fh, float pad_l, float pad_r,
                              const SDL_FRect *dst, const SDL_FRect *frame_dst) {
    float left_w = frame_dst->x - dst->x, right_x = frame_dst->x + frame_dst->w, right_w = dst->x + dst->w - right_x;
    SDL_SetTextureColorMod(src, 215, 215, 215);           /* a touch darker: the eye stays on the real picture */
    if (pad_l > 0 && left_w > 0) {
        SDL_FRect s = { fx, 0, SDL_min(pad_l, fw), fh }, d = { dst->x, dst->y, left_w, dst->h };
        SDL_RenderTextureRotated(renderer, src, &s, &d, 0, NULL, SDL_FLIP_HORIZONTAL);
    }
    if (pad_r > 0 && right_w > 0) {
        SDL_FRect s = { fx + fw - SDL_min(pad_r, fw), 0, SDL_min(pad_r, fw), fh }, d = { right_x, dst->y, right_w, dst->h };
        SDL_RenderTextureRotated(renderer, src, &s, &d, 0, NULL, SDL_FLIP_HORIZONTAL);
    }
    SDL_SetTextureColorMod(src, 255, 255, 255);
}

/* ---------- "glyph" side fill: faint totem faces on black ----------
 * The face is taken from the player's own game: the left totem of the title screen's stone wall, grabbed once the
 * title has settled (nothing from the game ships with this program). Until then the bars stay plain black. */
#define GLYPH_X 31
#define GLYPH_Y 106
#define GLYPH_W 48
#define GLYPH_H 42
const char *saves_dir(void);   /* kernel32.c */
static SDL_Texture *glyph_tex;
static bool glyph_tried_file;
static void glyph_make(const uint32_t *px) {
    glyph_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, GLYPH_W, GLYPH_H);
    if (!glyph_tex) return;
    SDL_UpdateTexture(glyph_tex, NULL, px, GLYPH_W * 4);
    SDL_SetTextureBlendMode(glyph_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(glyph_tex, SDL_SCALEMODE_NEAREST);
}
/* The face is kept in {saves}/side_glyph.bin (made from the player's own copy) so later runs show it at once. */
static void glyph_path(char *out, size_t n) { SDL_snprintf(out, n, "%sside_glyph.bin", saves_dir()); }
static void glyph_capture(const uint32_t *lut) {
    static uint32_t px[GLYPH_W * GLYPH_H];
    if (glyph_tex || !renderer) return;
    if (!glyph_tried_file) {
        glyph_tried_file = true;
        char path[1200]; glyph_path(path, sizeof path);
        size_t n = 0; void *data = SDL_LoadFile(path, &n);
        if (data && n == sizeof px) { memcpy(px, data, sizeof px); glyph_make(px); }
        SDL_free(data);
        if (glyph_tex) return;
    }
    if (!have_last || R32(0x451a2cu) != 15) return;                          /* title screen only */
    if (last_w < GLYPH_X + GLYPH_W || last_h < GLYPH_Y + GLYPH_H) return;
    /* the stone wall slides in and fades: take the face once that spot has stayed the same for a second */
    static uint32_t prev_sum; static int stable;
    uint32_t sum = 0, lum = 0;
    for (int y = 0; y < GLYPH_H; y++)
        for (int x = 0; x < GLYPH_W; x++) {
            uint32_t c = lut[last_src[(size_t)(last_y + GLYPH_Y + y) * last_src_w + last_x + GLYPH_X + x]];
            sum = sum * 31 + c; lum += ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255);
        }
    if (sum != prev_sum || lum < (uint32_t)(GLYPH_W * GLYPH_H * 3 * 40)) { prev_sum = sum; stable = 0; return; }
    if (++stable < 60) return;
    for (int y = 0; y < GLYPH_H; y++)
        for (int x = 0; x < GLYPH_W; x++) {
            uint32_t c = lut[last_src[(size_t)(last_y + GLYPH_Y + y) * last_src_w + last_x + GLYPH_X + x]];
            int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            int l = (r * 30 + g * 59 + b * 11) / 100;
            l = SDL_clamp((l - 40) * 3 / 2, 0, 255);                         /* more contrast: carved look */
            px[y * GLYPH_W + x] = (uint32_t)(l * 55 / 100) << 24 | 120u << 16 | 85u << 8 | 35u;
        }
    glyph_make(px);
    char path[1200]; glyph_path(path, sizeof path);
    SDL_IOStream *f = SDL_IOFromFile(path, "wb");
    if (f) { SDL_WriteIO(f, px, sizeof px); SDL_CloseIO(f); }
    log_msg("present: side glyph taken from the title screen");
}
static bool draw_glyph_sides(const SDL_FRect *dst, const SDL_FRect *frame_dst) {
    if (SDL_strcasecmp(side_fill(), "glyph") != 0 || R32(0x451a2cu) == 20) return false;
    if (!glyph_tex) return true;                                             /* not grabbed yet: plain black */
    float px = frame_dst->h / 224.f;                                         /* one game pixel */
    float bars[2][2] = { { dst->x, frame_dst->x - dst->x }, { frame_dst->x + frame_dst->w, dst->x + dst->w - (frame_dst->x + frame_dst->w) } };
    for (int i = 0; i < 2; i++) {
        float bx = bars[i][0], bw = bars[i][1];
        if (bw < 8 * px) continue;
        float s = px; if (GLYPH_W * s > bw * 0.78f) s = bw * 0.78f / GLYPH_W;  /* narrow (16:10) bars: smaller faces */
        float fw = GLYPH_W * s, fh = GLYPH_H * s, cx = bx + bw / 2;
        static const float rows[3] = { 0.194f, 0.5f, 0.806f };
        for (int r = 0; r < 3; r++) {
            SDL_FRect d = { SDL_floorf(cx - fw / 2), SDL_floorf(dst->y + dst->h * rows[r] - fh / 2), fw, fh };
            SDL_RenderTexture(renderer, glyph_tex, NULL, &d);
        }
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(renderer, 90, 62, 25, 255);
        float lw = SDL_max(1.f, SDL_floorf(px * 0.67f));
        for (int k = -1; k <= 1; k += 2) {
            SDL_FRect l = { SDL_floorf(cx + k * (fw / 2 + px)), dst->y + dst->h * 0.028f, lw, dst->h * 0.944f };
            SDL_RenderFillRect(renderer, &l);
        }
    }
    return true;
}

/* ---------- Simon rooms (levels 11-13): controller buttons under the 1 / 2 / 3 signs ----------
 * The game asks for the number keys; with a controller the face buttons by position (west, north, east) work as
 * 1 / 2 / 3 (game_menu_pad.c). While a controller is connected and no menu is open, the matching button is drawn in
 * the gap between each sign and its hook, as printed on that controller (Xbox X/Y/B, PlayStation square/triangle/
 * circle, Nintendo Y/X/A). Sign columns measured in all three rooms; room 13 hangs them 16 pixels lower. */
static const char *const ICON_FONT[][7] = {        /* 5x7 letters */
    { ".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#" },   /* A */
    { "####.", "#...#", "#...#", "####.", "#...#", "#...#", "####." },   /* B */
    { "#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#" },   /* X */
    { "#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.." },   /* Y */
    { "#####", "#...#", "#...#", "#...#", "#...#", "#...#", "#####" },   /* square */
    { "..#..", "..#..", ".#.#.", ".#.#.", "#...#", "#...#", "#####" },   /* triangle */
    { ".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###." },   /* circle */
    { "#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#" },   /* cross */
};
enum { IC_A, IC_B, IC_X, IC_Y, IC_SQUARE, IC_TRIANGLE, IC_CIRCLE, IC_CROSS, IC_COUNT };
static SDL_Texture *icon_tex[IC_COUNT][2];         /* [icon][0 = Xbox colours, 1 = Nintendo colours] */
static uint32_t icon_colour(int ic, int nin) {
    switch (ic) {
    case IC_A: return nin ? 0xffe0463cu : 0xff4cc04cu;
    case IC_B: return nin ? 0xfff0c828u : 0xffe0463cu;
    case IC_X: return nin ? 0xff3c78e6u : 0xff3c78e6u;
    case IC_Y: return nin ? 0xff3cb45au : 0xfff0c828u;
    case IC_SQUARE: return 0xffe684c8u;
    case IC_TRIANGLE: return 0xff3cc8a0u;
    case IC_CIRCLE: return 0xffe64646u;
    default: return 0xff7896e6u;
    }
}
static SDL_Texture *icon_get(int ic, int nin) {
    if (icon_tex[ic][nin]) return icon_tex[ic][nin];
    uint32_t px[11 * 11];
    for (int y = 0; y < 11; y++)
        for (int x = 0; x < 11; x++) {
            float dx = x - 5.f, dy = y - 5.f, d = SDL_sqrtf(dx * dx + dy * dy);
            px[y * 11 + x] = d <= 5.4f ? (d > 4.5f ? 0xf0a08c64u : 0xe0100c08u) : 0;   /* dark button, carved gold rim */
        }
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 5; x++)
            if (ICON_FONT[ic][y][x] == '#') px[(y + 2) * 11 + x + 3] = icon_colour(ic, nin);
    SDL_Texture *t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 11, 11);
    if (!t) return NULL;
    SDL_UpdateTexture(t, NULL, px, 11 * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    return icon_tex[ic][nin] = t;
}
static int icon_for(const char *name) {
    if (!name) return -1;
    if (!SDL_strcmp(name, "A")) return IC_A;
    if (!SDL_strcmp(name, "B")) return IC_B;
    if (!SDL_strcmp(name, "X")) return IC_X;
    if (!SDL_strcmp(name, "Y")) return IC_Y;
    if (!SDL_strcmp(name, "SQUARE")) return IC_SQUARE;
    if (!SDL_strcmp(name, "TRIANGLE")) return IC_TRIANGLE;
    if (!SDL_strcmp(name, "CIRCLE")) return IC_CIRCLE;
    if (!SDL_strcmp(name, "CROSS")) return IC_CROSS;
    return -1;
}
static void simon_icons_draw(SDL_FRect frame) {
    uint32_t level = R32(0x451a2cu);
    if (level < 11 || level > 13 || last_w != 320 || last_h != 224 || game_menu_active()) return;
    SDL_Gamepad *g = gpad_get(); if (!g) return;
    bool nin = SDL_GetGamepadType(g) >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && SDL_GetGamepadType(g) <= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
    static const int col_x[3] = { 118, 166, 214 };                     /* sign centres */
    static const SDL_GamepadButton btn[3] = { SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_EAST };
    float sx = frame.w / 320.f, sy = frame.h / 224.f, cy = level == 13 ? 113.f : 97.f;
    /* follow the game's own fades (death, room change): the icons take the signs' current brightness.
     * The three signs (13x17 each) average luminance 104 at full brightness, in all three rooms. */
    int sign_y = level == 13 ? 88 : 72; uint32_t lum = 0, cnt = 0;
    uint32_t lut[256];
    if (dib_palette_mode()) for (int i = 0; i < 256; i++) lut[i] = (uint32_t)last_dib_colors[i * 4 + 2] << 16 | (uint32_t)last_dib_colors[i * 4 + 1] << 8 | last_dib_colors[i * 4];
    else for (int i = 0; i < 256; i++) lut[i] = (uint32_t)screen_palette[i][0] << 16 | (uint32_t)screen_palette[i][1] << 8 | screen_palette[i][2];
    static const int sign_x[3] = { 113, 159, 209 };
    for (int i = 0; i < 3; i++)
        for (int y = sign_y; y < sign_y + 17; y++)
            for (int x = sign_x[i]; x < sign_x[i] + 13; x++) {
                uint32_t c = lut[last_src[(size_t)(last_y + y) * last_src_w + last_x + x]];
                lum += (((c >> 16) & 255) * 30 + ((c >> 8) & 255) * 59 + (c & 255) * 11) / 100; cnt++;
            }
    float f = SDL_clamp((float)lum / (float)cnt / 104.f, 0.f, 1.f);
    if (f < 0.08f) return;
    for (int i = 0; i < 3; i++) {
        int ic = icon_for(gpad_button_name(btn[i])); if (ic < 0) continue;
        SDL_Texture *t = icon_get(ic, nin ? 1 : 0); if (!t) continue;
        SDL_FRect d = { SDL_floorf(frame.x + (col_x[i] - 5.5f) * sx), SDL_floorf(frame.y + (cy - 5.5f) * sy), 11 * sx, 11 * sy };
        SDL_SetTextureAlphaModFloat(t, f);
        SDL_RenderTexture(renderer, t, NULL, &d);
    }
}

