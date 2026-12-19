/* Pitfall recomp - PITFALL.EXE .rsrc directory reader (the image is loaded in memory, so it works on game addresses). */
#include <stdlib.h>
#include "common.h"

static uint32_t rsrc_base(void) {
    uint32_t pe = 0x400000u + R32(0x40003cu);
    uint32_t rva = R32(pe + 0x18 + 0x70);   /* Data Directory[2] = resources */
    return rva ? 0x400000u + rva : 0;
}
static int name_equal(uint32_t base, uint32_t entry_name, uint32_t name) {
    if (!(entry_name & 0x80000000u)) return name < 0x10000u && name == entry_name;
    if (name < 0x10000u) return 0;
    uint32_t p = base + (entry_name & 0x7fffffffu);
    uint16_t n = R16(p); const char *s = GS(name);
    if (s[0] == '#') return 0;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t c = R16(p + 2 + 2u * i);
        if (!s[i] || (c < 128 ? (c >= 'a' && c <= 'z' ? c - 32 : c) : c) != (uint16_t)((s[i] >= 'a' && s[i] <= 'z') ? s[i] - 32 : (unsigned char)s[i])) return 0;
    }
    return s[n] == 0;
}
static uint32_t find_in_dir(uint32_t base, uint32_t dir, uint32_t name, int first) {
    uint16_t n_named = R16(dir + 12), n_id = R16(dir + 14);
    for (uint32_t i = 0; i < (uint32_t)n_named + n_id; i++) {
        uint32_t e = dir + 16 + 8 * i;
        if (first || name_equal(base, R32(e), name)) return R32(e + 4);
    }
    return 0xffffffffu;
}
uint32_t resource_find(uint32_t type, uint32_t name, uint32_t *size) {
    uint32_t t = rsrc_base(); if (!t) return 0;
    /* "#123" form */
    if (name >= 0x10000u && GS(name)[0] == '#') name = (uint32_t)atoi(GS(name) + 1);
    if (type >= 0x10000u && GS(type)[0] == '#') type = (uint32_t)atoi(GS(type) + 1);
    uint32_t e = find_in_dir(t, t, type, 0); if (e == 0xffffffffu || !(e & 0x80000000u)) return 0;
    e = find_in_dir(t, t + (e & 0x7fffffffu), name, 0); if (e == 0xffffffffu || !(e & 0x80000000u)) return 0;
    e = find_in_dir(t, t + (e & 0x7fffffffu), 0, 1); if (e == 0xffffffffu || (e & 0x80000000u)) return 0;
    uint32_t data = t + e;
    if (size) *size = R32(data + 4);
    return 0x400000u + R32(data);
}
