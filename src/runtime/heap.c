/* Pitfall recomp — simple heap in the game address space (for GlobalAlloc/LocalAlloc/HeapAlloc/VirtualAlloc).
 * Every block is preceded by a 16-byte header: [size][signature][free][-]. First-fit free block, otherwise append at the end. */
#include "api.h"
#include <stdlib.h>

#define HEAP_START 0x01000000u
#define HEAP_END 0x0FF00000u
#define SIGNATURE 0x50495446u   /* 'PITF' */
static uint32_t top = HEAP_START;

uint32_t g_alloc(uint32_t n) {
    n = (n + 15u) & ~15u; if (!n) n = 16;
    /* look for a free block (first fit) */
    for (uint32_t a = HEAP_START; a < top; a += 16 + R32(a)) {
        if (R32(a + 8) && R32(a) >= n) {
            uint32_t b = R32(a);
            if (b >= n + 64) {   /* split */
                W32(a, n); W32(a + 16 + n, b - n - 16); W32(a + 16 + n + 4, SIGNATURE); W32(a + 16 + n + 8, 1);
            }
            W32(a + 8, 0);
            memset(M + a + 16, 0, R32(a));
            return a + 16;
        }
    }
    if (top + 16 + n > HEAP_END) return 0;
    uint32_t a = top; top += 16 + n;
    W32(a, n); W32(a + 4, SIGNATURE); W32(a + 8, 0);
    memset(M + a + 16, 0, n);
    return a + 16;
}
void g_free(uint32_t p) {
    if (!p) return;
    uint32_t a = p - 16;
    if (a < HEAP_START || a >= top || R32(a + 4) != SIGNATURE) { log_msg("g_free: invalid %08x", p); return; }
    W32(a + 8, 1);
}
uint32_t g_size(uint32_t p) { return p ? R32(p - 16) : 0; }
uint32_t g_realloc(uint32_t p, uint32_t n) {
    if (!p) return g_alloc(n);
    uint32_t old_size = g_size(p);
    if (n <= old_size) return p;
    uint32_t q = g_alloc(n);
    if (!q) return 0;
    memcpy(M + q, M + p, old_size);
    g_free(p);
    return q;
}
uint32_t g_strdup(const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1, a = g_alloc(n);
    memcpy(M + a, s, n);
    return a;
}
