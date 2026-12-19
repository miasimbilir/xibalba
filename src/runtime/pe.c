/* Pitfall recomp — PE32 loader: copies the sections to their original addresses (no relocation needed). */
#include "pe.h"
#include "api.h"

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

void pe_load(const uint8_t *exe, size_t size) {
    if (size < 0x400 || exe[0] != 'M' || exe[1] != 'Z') fatal("PITFALL.EXE is not a valid PE");
    uint32_t pe = u32(exe + 0x3c);
    if (u32(exe + pe) != 0x4550) fatal("PE signature missing");
    uint16_t nsec = u16(exe + pe + 6), opt = u16(exe + pe + 20);
    const uint8_t *oh = exe + pe + 24;
    uint32_t base = u32(oh + 28), hdr = u32(oh + 60);
    memcpy(M + base, exe, hdr);
    const uint8_t *s = oh + opt;
    for (int i = 0; i < nsec; i++, s += 40) {
        uint32_t vsize = u32(s + 8), va = u32(s + 12), rsize = u32(s + 16), rofs = u32(s + 20);
        uint32_t n = rsize < vsize || !vsize ? rsize : vsize;
        if (rofs + n > size) fatal("section outside file");
        memcpy(M + base + va, exe + rofs, n);
        log_msg("section %.8s %08x size %x", (const char *)s, base + va, vsize);
    }
}
