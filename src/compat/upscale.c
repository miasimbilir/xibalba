/* Xibalba - pixel-art upscaling filters (see upscale.h). */
#include "upscale.h"
#include <stdlib.h>
#include <string.h>

#define PAD 3   /* border (clamped) around the working copy: MMPX reads up to 3 pixels away */

static uint32_t pal[256];           /* XRGB */
static uint8_t  canon[256];         /* first index with the same RGB: equality tests compare canonical indices */
static uint16_t luma[256];          /* r+g+b (MMPX) */
static uint16_t dist[256 * 256];    /* xBR YUV distance between two indices */
static int pal_valid;
static int cov_ready[9];
static void build_cov(int k);
int upscale_xbr_contrast = 1;
static int prot[8][4], nprot;       /* XBR_DP: rectangles left unblended (HUD) */

void upscale_set_protect(const int (*rects)[4], int n) {
    nprot = n < 0 ? 0 : n > 8 ? 8 : n;
    if (nprot) memcpy(prot, rects, sizeof(int) * 4 * nprot);
}
static int protected_at(int x, int y) {
    for (int i = 0; i < nprot; i++)
        if (x >= prot[i][0] && y >= prot[i][1] && x < prot[i][0] + prot[i][2] && y < prot[i][1] + prot[i][3]) return 1;
    return 0;
}      /* XBR_DP: edge step must exceed this x the variation along the edge (0 = off) */

const char *upscale_name(int algo) {
    static const char *names[] = { "nearest", "scale2x", "mmpx", "xbr", "xbr-dp" };
    return algo >= 0 && algo < UPSCALE_COUNT ? names[algo] : "?";
}

void upscale_set_palette(const uint32_t lut[256]) {
    if (pal_valid && !memcmp(pal, lut, sizeof pal)) return;
    memcpy(pal, lut, sizeof pal); pal_valid = 1;
    for (int k = 2; k <= 8; k++) if (!cov_ready[k]) build_cov(k);   /* here, not lazily: upscale_frame runs on several threads */
    int yy[256], uu[256], vv[256];
    for (int i = 0; i < 256; i++) {
        int r = (pal[i] >> 16) & 255, g = (pal[i] >> 8) & 255, b = pal[i] & 255;
        canon[i] = (uint8_t)i;
        for (int j = 0; j < i; j++) if (!((pal[j] ^ pal[i]) & 0xffffff)) { canon[i] = (uint8_t)j; break; }
        luma[i] = (uint16_t)(r + g + b);
        yy[i] = 299 * r + 587 * g + 114 * b; uu[i] = -169 * r - 331 * g + 500 * b; vv[i] = 500 * r - 419 * g - 81 * b;
    }
    for (int i = 0; i < 256; i++)
        for (int j = 0; j < 256; j++)
            dist[i * 256 + j] = (uint16_t)((48 * abs(yy[i] - yy[j]) + 7 * abs(uu[i] - uu[j]) + 6 * abs(vv[i] - vv[j])) / 1000);
}

/* Canonical-index working copy of rows [r0-PAD, r1+PAD) (clamped to the frame 0..h-1) with PAD clamped columns.
 * src points at frame row src_r0 (rows outside the caller's available range are never requested). */
static uint8_t *make_padded(const uint8_t *src, int stride, int src_r0, int w, int h, int r0, int r1, int *pw_out) {
    int pw = w + 2 * PAD, rows = r1 - r0 + 2 * PAD;
    uint8_t *buf = malloc((size_t)pw * rows);
    if (!buf) return NULL;
    for (int r = 0; r < rows; r++) {
        int y = r0 - PAD + r; if (y < 0) y = 0; if (y >= h) y = h - 1;
        const uint8_t *s = src + (size_t)(y - src_r0) * stride;
        uint8_t *d = buf + (size_t)r * pw;
        for (int x = 0; x < PAD; x++) d[x] = canon[s[0]];
        for (int x = 0; x < w; x++) d[PAD + x] = canon[s[x]];
        for (int x = 0; x < PAD; x++) d[PAD + w + x] = canon[s[w - 1]];
    }
    *pw_out = pw;
    return buf;
}

/* ---- Scale2x: rows [r0,r1) of the padded source (pointer p = frame row r0, column 0) -> 2x indices ---- */
static void scale2x_rows(const uint8_t *p, int pw, int w, int nrows, uint8_t *o, int ow) {
    for (int y = 0; y < nrows; y++) {
        const uint8_t *e = p + (size_t)y * pw;
        uint8_t *o0 = o + (size_t)(2 * y) * ow, *o1 = o0 + ow;
        for (int x = 0; x < w; x++, e++) {
            uint8_t B = e[-pw], D = e[-1], E = e[0], F = e[1], H = e[pw];
            if (B != H && D != F) {
                o0[2 * x] = D == B ? D : E; o0[2 * x + 1] = B == F ? F : E;
                o1[2 * x] = D == H ? D : E; o1[2 * x + 1] = H == F ? F : E;
            } else o0[2 * x] = o0[2 * x + 1] = o1[2 * x] = o1[2 * x + 1] = E;
        }
    }
}

/* ---- MMPX 2x on canonical indices ---- */
#define EQ3(e, a, b, c) ((e) == (a) && (e) == (b) && (e) == (c))
#define EQ4(e, a, b, c, d) ((e) == (a) && (e) == (b) && (e) == (c) && (e) == (d))
#define NONE2(e, a, b) ((e) != (a) && (e) != (b))
#define NONE4(e, a, b, c, d) ((e) != (a) && (e) != (b) && (e) != (c) && (e) != (d))
#define ANY3(e, a, b, c) ((e) == (a) || (e) == (b) || (e) == (c))
static void mmpx_rows(const uint8_t *p, int pw, int w, int nrows, uint8_t *o, int ow) {
    for (int y = 0; y < nrows; y++) {
        const uint8_t *e = p + (size_t)y * pw;
        uint8_t *o0 = o + (size_t)(2 * y) * ow, *o1 = o0 + ow;
        for (int x = 0; x < w; x++, e++) {
#define S(dx, dy) e[(dy) * pw + (dx)]
            uint8_t A = S(-1, -1), B = S(0, -1), C = S(1, -1), D = S(-1, 0), E = e[0], F = S(1, 0),
                    G = S(-1, 1), H = S(0, 1), I = S(1, 1);
            uint8_t J = E, K = E, L = E, M = E;
            if (A != E || B != E || C != E || D != E || F != E || G != E || H != E || I != E) {
                uint8_t P = S(0, -2), Q = S(-2, 0), R = S(2, 0), Sx = S(0, 2);
                int Bl = luma[B], Dl = luma[D], El = luma[E], Fl = luma[F], Hl = luma[H];
                /* 1:1 slope */
                if (D == B && D != H && D != F && (El >= Dl || E == A) && ANY3(E, A, C, G) && (El < Dl || A != D || E != P || E != Q)) J = D;
                if (B == F && B != D && B != H && (El >= Bl || E == C) && ANY3(E, A, C, I) && (El < Bl || C != B || E != P || E != R)) K = B;
                if (H == D && H != F && H != B && (El >= Hl || E == G) && ANY3(E, A, G, I) && (El < Hl || G != H || E != Sx || E != Q)) L = H;
                if (F == H && F != B && F != D && (El >= Fl || E == I) && ANY3(E, C, G, I) && (El < Fl || I != H || E != R || E != Sx)) M = F;
                /* intersections */
                if (E != F && EQ4(E, C, I, D, Q) && F == B && F == H && F != S(3, 0)) K = M = F;
                if (E != D && EQ4(E, A, G, F, R) && D == B && D == H && D != S(-3, 0)) J = L = D;
                if (E != H && EQ4(E, G, I, B, P) && H == D && H == F && H != S(0, 3)) L = M = H;
                if (E != B && EQ4(E, A, C, H, Sx) && B == D && B == F && B != S(0, -3)) J = K = B;
                /* triangle tips */
                if (Bl < El && EQ4(E, G, H, I, Sx) && NONE4(E, A, D, C, F)) J = K = B;
                if (Hl < El && EQ4(E, A, B, C, P) && NONE4(E, D, G, I, F)) L = M = H;
                if (Fl < El && EQ4(E, A, D, G, Q) && NONE4(E, B, C, I, H)) K = M = F;
                if (Dl < El && EQ4(E, C, F, I, R) && NONE4(E, B, A, G, H)) J = L = D;
                /* 2:1 slopes */
                if (H != B) {
                    if (H != A && H != E && H != C) {
                        if (EQ3(H, G, F, R) && NONE2(H, D, S(2, -1))) L = M;
                        if (EQ3(H, I, D, Q) && NONE2(H, F, S(-2, -1))) M = L;
                    }
                    if (B != I && B != G && B != E) {
                        if (EQ3(B, A, F, R) && NONE2(B, D, S(2, 1))) J = K;
                        if (EQ3(B, C, D, Q) && NONE2(B, F, S(-2, 1))) K = J;
                    }
                }
                if (F != D) {
                    if (D != I && D != E && D != C) {
                        if (EQ3(D, A, H, Sx) && NONE2(D, B, S(1, 2))) J = L;
                        if (EQ3(D, G, B, P) && NONE2(D, H, S(1, -2))) L = J;
                    }
                    if (F != E && F != A && F != G) {
                        if (EQ3(F, C, H, Sx) && NONE2(F, B, S(-1, 2))) K = M;
                        if (EQ3(F, I, B, P) && NONE2(F, H, S(-1, -2))) M = K;
                    }
                }
            }
#undef S
            o0[2 * x] = J; o0[2 * x + 1] = K; o1[2 * x] = L; o1[2 * x + 1] = M;
        }
    }
}

typedef void (*rows2x_fn)(const uint8_t *p, int pw, int w, int nrows, uint8_t *o, int ow);

/* 2x or 4x (2x twice) index filter for source rows [y0,y1) -> XRGB */
static int run_2x(rows2x_fn fn, int k, const uint8_t *src, int sstride, int w, int h, int y0, int y1, uint32_t *dst, int dpitch) {
    int pw, ret = -1;
    if (k == 2) {
        uint8_t *p = make_padded(src, sstride, 0, w, h, y0, y1, &pw);
        uint8_t *o = malloc((size_t)4 * w * (y1 - y0));
        if (p && o) {
            fn(p + PAD * pw + PAD, pw, w, y1 - y0, o, 2 * w);
            for (int r = 0; r < 2 * (y1 - y0); r++) {
                uint32_t *d = dst + (size_t)(2 * y0 + r) * dpitch; const uint8_t *s = o + (size_t)r * 2 * w;
                for (int x = 0; x < 2 * w; x++) d[x] = pal[s[x]];
            }
            ret = 0;
        }
        free(p); free(o);
        return ret;
    }
    /* 4x: first pass over source rows [a,b) (2-row margin), second pass over 2x rows [2y0, 2y1) */
    int a = y0 - 2 < 0 ? 0 : y0 - 2, b = y1 + 2 > h ? h : y1 + 2, w2 = 2 * w, pw2;
    uint8_t *p = make_padded(src, sstride, 0, w, h, a, b, &pw);
    uint8_t *mid = malloc((size_t)w2 * 2 * (b - a)), *p2 = NULL, *o = malloc((size_t)4 * w2 * 2 * (y1 - y0));
    if (p && mid && o) {
        fn(p + PAD * pw + PAD, pw, w, b - a, mid, w2);
        p2 = make_padded(mid, w2, 2 * a, w2, 2 * h, 2 * y0, 2 * y1, &pw2);   /* canon[] of canonical = identity */
        if (p2) {
            fn(p2 + PAD * pw2 + PAD, pw2, w2, 2 * (y1 - y0), o, 2 * w2);
            for (int r = 0; r < 4 * (y1 - y0); r++) {
                uint32_t *d = dst + (size_t)(4 * y0 + r) * dpitch; const uint8_t *s = o + (size_t)r * 2 * w2;
                for (int x = 0; x < 2 * w2; x++) d[x] = pal[s[x]];
            }
            ret = 0;
        }
    }
    free(p); free(mid); free(p2); free(o);
    return ret;
}

/* ---- xBR level 2, any integer scale ---- */
static inline uint32_t mix(uint32_t a, uint32_t b, int t) {   /* t = 0..256 */
    uint32_t rb = ((((a & 0xff00ff) * (uint32_t)(256 - t)) + ((b & 0xff00ff) * (uint32_t)t)) >> 8) & 0xff00ff;
    uint32_t g = ((((a & 0x00ff00) * (uint32_t)(256 - t)) + ((b & 0x00ff00) * (uint32_t)t)) >> 8) & 0x00ff00;
    return 0xff000000u | rb | g;
}

/* neighbours in the rotated frame (bottom-right corner of E): A B C D F G H I F4 I4 H5 I5 */
enum { nA, nB, nC, nD, nF, nG, nH, nI, nF4, nI4, nH5, nI5, NN };
static const int8_t nb_xy[NN][2] = { {-1,-1},{0,-1},{1,-1},{-1,0},{1,0},{-1,1},{0,1},{1,1},{2,0},{2,1},{0,2},{1,2} };

static uint8_t cov[8 + 1][4][3][64];   /* coverage 0..256 per scale k, rotation, line (main/left/up), sub-pixel */
static void build_cov(int k) {
    for (int r = 0; r < 4; r++)
        for (int sy = 0; sy < k; sy++)
            for (int sx = 0; sx < k; sx++) {
                float ox = (sx + 0.5f) / k - 0.5f, oy = (sy + 0.5f) / k - 0.5f, x, y;   /* real offset from the centre */
                switch (r) { case 0: x = ox; y = oy; break; case 1: x = oy; y = -ox; break;
                             case 2: x = -ox; y = -oy; break; default: x = -oy; y = ox; }
                const float s[3] = { x + y, y + 0.5f * x, 2 * x + y }, c[3] = { 0.5f, 0.25f, 0.5f },
                            g[3] = { 1.41421f, 1.11803f, 2.23607f };
                for (int l = 0; l < 3; l++) {
                    float a = (s[l] - c[l]) * k / g[l] + 0.5f;
                    if (a < 0) a = 0; if (a > 1) a = 1;
                    cov[k][r][l][sy * k + sx] = (uint8_t)(a * 255.f + 0.5f);
                }
            }
    cov_ready[k] = 1;
}

static int xbr(int k, int protect, const uint8_t *src, int sstride, int w, int h, int y0, int y1, uint32_t *dst, int dpitch) {
    int pw;
    uint8_t *p = make_padded(src, sstride, 0, w, h, y0, y1, &pw);
    if (!p) return -1;
    /* dither protection: pixels inside an ordered-dither / checkerboard / 1-px alternation pattern are never blended */
    uint8_t *dm = NULL;
    if (protect) {
        int rows = y1 - y0 + 2 * PAD;
        dm = calloc((size_t)pw * rows, 1);
        if (!dm) { free(p); return -1; }
        for (int r = 1; r < rows - 1; r++)
            for (int c = 1; c < pw - 1; c++) {
                const uint8_t *q = p + (size_t)r * pw + c; uint8_t E = q[0], B = q[-pw], D = q[-1], F = q[1], H = q[pw];
                int hx = D == F && D != E, vy = B == H && B != E;
                int d4 = (B != E) + (D != E) + (F != E) + (H != E);
                dm[(size_t)r * pw + c] = (uint8_t)((hx && vy) || (d4 == 4 && (hx || vy)) ||
                                                   (hx && q[-pw - 1] == E && q[-pw + 1] == E) || (vy && q[-pw - 1] == E && q[pw - 1] == E));
            }
    }
    int off[4][NN];
    for (int r = 0; r < 4; r++)
        for (int n = 0; n < NN; n++) {
            int dx = nb_xy[n][0], dy = nb_xy[n][1], rx, ry;
            switch (r) { case 0: rx = dx; ry = dy; break; case 1: rx = -dy; ry = dx; break;
                         case 2: rx = -dx; ry = -dy; break; default: rx = dy; ry = -dx; }
            off[r][n] = ry * pw + rx;
        }
#define DF(a, b) dist[(a) * 256 + (b)]
    for (int y = y0; y < y1; y++) {
        const uint8_t *e = p + (size_t)(y - y0 + PAD) * pw + PAD;
        const uint8_t *dme = dm ? dm + (e - p) : NULL;
        for (int x = 0; x < w; x++, e++) {
            uint8_t E = e[0];
            int dE = dme ? dme[x] || (nprot && protected_at(x, y)) : 0;
            uint32_t ce = pal[E], col[4];
            int on[4], any = 0;
            for (int r = 0; r < 4; r++) {
                const int *o = off[r];
                uint8_t A = e[o[nA]], B = e[o[nB]], C = e[o[nC]], D = e[o[nD]], F = e[o[nF]], G = e[o[nG]],
                        H = e[o[nH]], I = e[o[nI]];
                on[r] = 0;
                if (E == F || E == H) continue;
                if (dme && (dE || dme[x + o[nF]] || dme[x + o[nH]])) continue;   /* protected: no blending inside dither */
                uint8_t F4 = e[o[nF4]], I4 = e[o[nI4]], H5 = e[o[nH5]], I5 = e[o[nI5]];
                /* level 1 restriction: keeps corners of solid shapes and pixel-font strokes */
                if (!((F != B && F != C) || (H != D && H != G) || (E == I && ((F != F4 && F != I4) || (H != H5 && H != I5))) ||
                      E == G || E == C)) continue;
                int wd1 = DF(E, C) + DF(E, G) + DF(I, H5) + DF(I, F4) + 4 * DF(H, F);
                int wd2 = DF(H, D) + DF(H, I5) + DF(F, I4) + DF(F, B) + 4 * DF(E, I);
                if (wd1 >= wd2) continue;
                /* protected: only real contours - the colour step across the edge must dominate the variation along it */
                if (dme && upscale_xbr_contrast && upscale_xbr_contrast * DF(H, F) >= (DF(E, F) <= DF(E, H) ? DF(E, F) : DF(E, H))) continue;
                int fg = DF(F, G), hc = DF(H, C);
                on[r] = 1 | ((2 * fg <= hc && E != G && D != G) ? 2 : 0) | ((fg >= 2 * hc && E != C && B != C) ? 4 : 0);
                col[r] = pal[DF(E, F) <= DF(E, H) ? F : H];
                any = 1;
            }
            uint32_t *d = dst + (size_t)y * k * dpitch + (size_t)x * k;
            if (!any) {
                for (int sy = 0; sy < k; sy++, d += dpitch) for (int sx = 0; sx < k; sx++) d[sx] = ce;
                continue;
            }
            for (int sy = 0; sy < k; sy++, d += dpitch)
                for (int sx = 0; sx < k; sx++) {
                    uint32_t c = ce; int i = sy * k + sx;
                    for (int r = 0; r < 4; r++) {
                        if (!on[r]) continue;
                        int a = cov[k][r][0][i];
                        if ((on[r] & 2) && cov[k][r][1][i] > a) a = cov[k][r][1][i];
                        if ((on[r] & 4) && cov[k][r][2][i] > a) a = cov[k][r][2][i];
                        if (a) c = mix(c, col[r], a + (a >> 7));
                    }
                    d[sx] = c;
                }
        }
    }
#undef DF
    free(p); free(dm);
    return 0;
}

int upscale_frame(int algo, int k, const uint8_t *src, int sstride, int w, int h, int y0, int y1,
                  uint32_t *dst, int dpitch) {
    if (!pal_valid || w <= 0 || h <= 0 || y0 < 0 || y1 > h || y0 >= y1 || k < 1) return -1;
    switch (algo) {
    case UPSCALE_NEAREST:
        for (int y = y0; y < y1; y++) {
            const uint8_t *s = src + (size_t)y * sstride;
            uint32_t *d = dst + (size_t)y * k * dpitch;
            for (int x = 0; x < w; x++) { uint32_t c = pal[s[x]]; for (int i = 0; i < k; i++) d[x * k + i] = c; }
            for (int i = 1; i < k; i++) memcpy(d + (size_t)i * dpitch, d, (size_t)w * k * 4);
        }
        return 0;
    case UPSCALE_SCALE2X: return k == 2 || k == 4 ? run_2x(scale2x_rows, k, src, sstride, w, h, y0, y1, dst, dpitch) : -1;
    case UPSCALE_MMPX:    return k == 2 || k == 4 ? run_2x(mmpx_rows, k, src, sstride, w, h, y0, y1, dst, dpitch) : -1;
    case UPSCALE_XBR:     return k >= 2 && k <= 8 ? xbr(k, 0, src, sstride, w, h, y0, y1, dst, dpitch) : -1;
    case UPSCALE_XBR_DP:  return k >= 2 && k <= 8 ? xbr(k, 1, src, sstride, w, h, y0, y1, dst, dpitch) : -1;
    }
    return -1;
}
