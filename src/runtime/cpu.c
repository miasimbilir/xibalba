/* Pitfall recomp — runtime core: dispatcher, flags, string instructions, x87, I/O ports. */
#include "ops.h"
#include "api.h"
#include "tables.h"
#include <stdlib.h>
#include <stdarg.h>
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#endif
#if defined(__linux__) && defined(__x86_64__) && defined(__GLIBC__)
/* use the old versions of these two, so that the program also starts on systems with an older glibc */
__asm__(".symver fmod,fmod@GLIBC_2.2.5");
__asm__(".symver remainder,remainder@GLIBC_2.2.5");
#endif

uint8_t *M;
CPU R;
uint32_t FS_BASE;
FILE *LOG_FILE;

void log_msg(const char *fmt, ...) {
    if (!LOG_FILE) return;
    va_list v; va_start(v, fmt); vfprintf(LOG_FILE, fmt, v); va_end(v);
    fputc('\n', LOG_FILE); fflush(LOG_FILE);
}
void fatal_message_box(const char *text);   /* main.c (SDL message box) */
void fatal(const char *fmt, ...) {
    va_list v; char b[1024];
    va_start(v, fmt); vsnprintf(b, sizeof b, fmt, v); va_end(v);
    fprintf(stderr, "FATAL: %s\n", b);
    log_msg("FATAL: %s", b);
    log_msg("  eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x",
           R.eax, R.ecx, R.edx, R.ebx, R.esp, R.ebp, R.esi, R.edi);
    for (int i = 0; i < 12; i++) log_msg("  [esp+%02x] %08x", i * 4, R32(R.esp + 4u * i));
    /* Tell the player instead of closing silently (not in automated runs) */
    if (!getenv("PIT_AUTO")) {
        char m[1400];
        snprintf(m, sizeof m, "Xibalba stopped unexpectedly.\n\n%s\n\nThe details are in xibalba-log.txt in the data folder. "
                 "Please report this (with the log file) so it can be fixed.", b);
        fatal_message_box(m);
    }
    exit(3);
}

/* ---------------- flags ---------------- */
/* AC (bit 18) and ID (bit 21): the game's CPU check (0x435f6a) toggles them with pushfd/popfd and reads them back;
 * if they do not stick it prints "Requires a 486" and exits. Behave like a Pentium: both are writable. */
static uint32_t upper_flags;
uint32_t flags_get(void) {
    uint32_t e = 0x2 | upper_flags;
    if (CF_()) e |= FL_CF;
    if (PF_()) e |= FL_PF;
    if (ZF_()) e |= FL_ZF;
    if (SF_()) e |= FL_SF;
    if (OF_()) e |= FL_OF;
    if (R.fop == F_EFL) e |= R.fcf & FL_AF;
    return e;
}
void flags_set(uint32_t e) {
    upper_flags = e & 0x240000u;
    R.fop = F_EFL; R.fsz = 4; R.fcf = e & (FL_CF | FL_PF | FL_AF | FL_ZF | FL_SF | FL_OF);
    R.fr = (e & FL_ZF) ? 0 : 1;
}

/* ---------------- string instructions ---------------- */
static inline uint32_t step(uint32_t sz) { return R.df ? (uint32_t)-(int32_t)sz : sz; }
static inline uint32_t sz_read(uint32_t a, uint32_t sz) { return sz == 1 ? R8(a) : sz == 2 ? R16(a) : R32(a); }
static inline void sz_write(uint32_t a, uint32_t v, uint32_t sz) { if (sz == 1) W8(a, v); else if (sz == 2) W16(a, v); else W32(a, v); }

void str_movs(uint32_t sz, int rep) {
    if (!rep) { sz_write(R.edi, sz_read(R.esi, sz), sz); R.esi += step(sz); R.edi += step(sz); return; }
    if (!R.df && R.ecx) {
        uint32_t n = R.ecx * sz;
        if (R.edi + n <= R.esi || R.edi >= R.esi + n) {     /* no overlap: fast path */
            memcpy(M + R.edi, M + R.esi, n);
            R.esi += n; R.edi += n; R.ecx = 0; return;
        }
    }
    while (R.ecx) { sz_write(R.edi, sz_read(R.esi, sz), sz); R.esi += step(sz); R.edi += step(sz); R.ecx--; }
}
void str_stos(uint32_t sz, int rep) {
    uint32_t v = R.eax & mask(sz);
    if (!rep) { sz_write(R.edi, v, sz); R.edi += step(sz); return; }
    if (!R.df && sz == 1) { memset(M + R.edi, (int)v, R.ecx); R.edi += R.ecx; R.ecx = 0; return; }
    while (R.ecx) { sz_write(R.edi, v, sz); R.edi += step(sz); R.ecx--; }
}
void str_lods(uint32_t sz, int rep) {
    do {
        if (rep && !R.ecx) break;
        uint32_t v = sz_read(R.esi, sz);
        if (sz == 1) SETLO(R.eax, v); else if (sz == 2) SET16(R.eax, v); else R.eax = v;
        R.esi += step(sz);
        if (rep) R.ecx--;
    } while (rep);
}
void str_scas(uint32_t sz, int rep) {
    uint32_t a = R.eax & mask(sz);
    if (!rep) { uint32_t b = sz_read(R.edi, sz); FSET(F_SUB, sz, a, b, (a - b) & mask(sz)); R.edi += step(sz); return; }
    while (R.ecx) {
        uint32_t b = sz_read(R.edi, sz);
        FSET(F_SUB, sz, a, b, (a - b) & mask(sz));
        R.edi += step(sz); R.ecx--;
        int z = a == b;
        if (rep == 1 && z) break;     /* repne */
        if (rep == 2 && !z) break;    /* repe */
    }
}
void str_cmps(uint32_t sz, int rep) {
    if (!rep) {
        uint32_t a = sz_read(R.esi, sz), b = sz_read(R.edi, sz);
        FSET(F_SUB, sz, a, b, (a - b) & mask(sz)); R.esi += step(sz); R.edi += step(sz); return;
    }
    while (R.ecx) {
        uint32_t a = sz_read(R.esi, sz), b = sz_read(R.edi, sz);
        FSET(F_SUB, sz, a, b, (a - b) & mask(sz));
        R.esi += step(sz); R.edi += step(sz); R.ecx--;
        int z = a == b;
        if (rep == 1 && z) break;
        if (rep == 2 && !z) break;
    }
}

/* ---------------- x87 ---------------- */
void fpu_compare(double a, double b) {
    R.fsw &= ~0x4500u;                       /* C0, C2, C3 */
    if (a != a || b != b) R.fsw |= 0x4500u;
    else if (a < b) R.fsw |= 0x0100u;
    else if (a == b) R.fsw |= 0x4000u;
}
int64_t fpu_to_int(double v) {
    switch ((R.fcw >> 10) & 3) {
    case 0: return (int64_t)nearbyint(v);
    case 1: return (int64_t)floor(v);
    case 2: return (int64_t)ceil(v);
    default: return (int64_t)v;
    }
}
int64_t fpu_store_int(double v, int bits) {
    double r;
    switch ((R.fcw >> 10) & 3) { case 0: r = nearbyint(v); break; case 1: r = floor(v); break; case 2: r = ceil(v); break; default: r = trunc(v); }
    double lim = ldexp(1.0, bits - 1);                 /* 2^(bits-1) */
    if (r != r || r >= lim || r < -lim) return (int64_t)((uint64_t)1 << (bits - 1));   /* "integer indefinite": 0x8000, 0x80000000, 0x8000000000000000 */
    return (int64_t)r;
}
double fpu_round(double v) {
    switch ((R.fcw >> 10) & 3) { case 0: return nearbyint(v); case 1: return floor(v); case 2: return ceil(v); default: return trunc(v); }
}
double f80_read(uint32_t a) {
    uint64_t man = R64(a); uint16_t se = R16(a + 8);
    int s = se >> 15, e = se & 0x7fff;
    if (!e && !man) return s ? -0.0 : 0.0;
    double v = ldexp((double)man, e - 16383 - 63);
    return s ? -v : v;
}
void f80_write(uint32_t a, double v) {
    int s = v < 0 || (v == 0 && signbit(v)); if (s) v = -v;
    if (v == 0) { W64(a, 0); W16(a + 8, s ? 0x8000u : 0); return; }
    int e; double f = frexp(v, &e);        /* v = f * 2^e, 0.5 <= f < 1 */
    uint64_t man = (uint64_t)ldexp(f, 64);
    W64(a, man); W16(a + 8, (uint32_t)((s << 15) | (e - 1 + 16383)));
}

/* ---------------- I/O ports / interrupts ---------------- */
void port_out_compat(uint32_t port, uint32_t v, int sz);   /* in the compat layer (VGA palette) */
uint32_t port_in_compat(uint32_t port, int sz);
void port_out(uint32_t port, uint32_t v, int sz) { port_out_compat(port & 0xffff, v, sz); }
uint32_t port_in(uint32_t port, int sz) { return port_in_compat(port & 0xffff, sz); }
void cpu_interrupt(uint32_t no, uint32_t eip) { fatal("int %u instruction (address %08x)", no, eip); }
void untranslated(uint32_t eip, const char *ne) { fatal("untranslated instruction %08x: %s", eip, ne); }
void divide_error(void) { fatal("divide by zero / overflow"); }

/* ---------------- import thunks ---------------- */
#define THUNK_MAX 1024
static ApiEntry thunk_table[THUNK_MAX];
static int thunk_count;

static const ApiEntry *api_lookup(const char *dll, const char *name) {
    const ApiEntry *tables[] = { API_KERNEL32, API_USER32, API_GDI32, API_WINMM, API_ADVAPI32, API_COMCTL32, API_WAIL32, API_DISPDIB };
    for (unsigned t = 0; t < sizeof tables / sizeof *tables; t++)
        for (const ApiEntry *k = tables[t]; k->name; k++)
            if (!_stricmp(k->name, name) && (!dll || !_stricmp(k->dll, dll))) return k;
    return NULL;
}
static uint32_t thunk_add(const char *dll, const char *name) {
    for (int i = 0; i < thunk_count; i++)
        if (!_stricmp(thunk_table[i].name, name) && !_stricmp(thunk_table[i].dll, dll)) return THUNK_BASE + 16u * i;
    if (thunk_count >= THUNK_MAX) fatal("thunk table full");
    const ApiEntry *k = api_lookup(dll, name);
    ApiEntry *e = &thunk_table[thunk_count];
    if (k) *e = *k;
    else { e->dll = dll; e->name = name; e->arg_bytes = 0; e->fn = NULL; }   /* stops if called */
    return THUNK_BASE + 16u * thunk_count++;
}
uint32_t api_thunk_find(const char *dll, const char *name) {
    if (!api_lookup(dll, name)) return 0;
    return thunk_add(dll, name);
}
static uint32_t thunk_call(uint32_t eip) {
    uint32_t i = (eip - THUNK_BASE) >> 4;
    if (i >= (uint32_t)thunk_count || ((eip - THUNK_BASE) & 15)) fatal("invalid thunk %08x", eip);
    ApiEntry *k = &thunk_table[i];
    if (!k->fn) fatal("unimplemented Windows function: %s!%s (return %08x)", k->dll, k->name, R32(R.esp));
    uint32_t result = k->fn();
    R.eax = result;
    uint32_t ret = POP();
    R.esp += k->arg_bytes;
    return ret;
}

/* ---------------- dispatcher ---------------- */
static uint16_t *chunk_index;          /* for every address in .text: chunk number + 1 */
static uint32_t T0, T1;

static void index_build(void) {
    T0 = CHUNKS[0].start; T1 = CHUNKS[CHUNK_COUNT - 1].end;
    chunk_index = calloc(T1 - T0, sizeof *chunk_index);
    for (int k = 0; k < CHUNK_COUNT; k++)
        for (uint32_t a = CHUNKS[k].start; a < CHUNKS[k].end; a++) chunk_index[a - T0] = (uint16_t)(k + 1);
}

static uint32_t last_eip[16]; static int last_i;
/* Crash dump: most recently entered chunk addresses + registers (called by the crash handler in main.c) */
void core_dump(void) {
    log_msg("last chunk entries (oldest to newest):");
    for (int i = 0; i < 16; i++) log_msg("  %08x", last_eip[(last_i + i) & 15]);
    log_msg("  eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x",
           R.eax, R.ecx, R.edx, R.ebx, R.esp, R.ebp, R.esi, R.edi);
}
void run_guest(uint32_t eip) {
    while (eip != STOP_ADDRESS) {
        if (eip >= THUNK_BASE) { eip = thunk_call(eip); continue; }
        if (eip < T0 || eip >= T1 || !chunk_index[eip - T0]) fatal("jump outside code: %08x (previous %08x)", eip, last_eip[(last_i + 15) & 15]);
        last_eip[last_i++ & 15] = eip;
        uint32_t n = CHUNKS[chunk_index[eip - T0] - 1].fn(eip);
        if (n == eip) fatal("unknown indirect target %08x (must be added to the table)", eip);
        eip = n;
    }
}

uint32_t guest_call(uint32_t addr, int n, const uint32_t *arg) {
    /* Host-to-game call: preserve registers (callbacks arrive from inside API calls) */
    CPU saved = R;
    for (int i = n - 1; i >= 0; i--) PUSH(arg[i]);
    PUSH(STOP_ADDRESS);
    uint32_t esp_expected = R.esp + 4u;
    run_guest(addr);
    uint32_t eax = R.eax;
    (void)esp_expected;
    uint32_t esp_final = R.esp;
    R = saved;
    (void)esp_final;
    return eax;
}

/* ---------------- loading ---------------- */
#include "pe.h"
void core_init(const uint8_t *exe, size_t size) {
    M = calloc(1, MEM_SIZE);
    if (!M) fatal("could not allocate game memory");
    pe_load(exe, size);
    index_build();
    /* fill the IAT with thunk addresses */
    for (int i = 0; i < IMPORT_COUNT; i++)
        W32(IMPORTS[i].iat, thunk_add(IMPORTS[i].dll, IMPORTS[i].name));
    /* TIB (fs:) and stack */
    FS_BASE = 0x00010000u;
    W32(FS_BASE + 0x00, 0xffffffffu);            /* end of SEH chain */
    W32(FS_BASE + 0x04, 0x00400000u);            /* stack top */
    W32(FS_BASE + 0x08, 0x00100000u);            /* stack bottom */
    W32(FS_BASE + 0x18, FS_BASE);               /* self pointer */
    R.esp = 0x003fff00u;
    R.fcw = 0x27f; R.top = 0;
    R.fop = F_LOGIC; R.fsz = 4; R.fr = 1;
}

/* ---------------- x87: partial remainder and environment (CRT fmod/remainder) ---------------- */
void fpu_prem(int ieee) {
    double a = ST(0), b = ST(1);
    R.fsw &= ~0x4700u;                              /* C0 C1 C2 C3 */
    if (b == 0 || a != a || b != b || isinf(a)) { ST(0) = NAN; return; }
    double q = ieee ? nearbyint(a / b) : trunc(a / b);
    double r = ieee ? remainder(a, b) : fmod(a, b);
    ST(0) = r;                                      /* complete in one step (C2 = 0) */
    uint64_t qi = (uint64_t)fabs(q);
    if (qi & 1) R.fsw |= 0x0200u;                   /* C1 = Q0 */
    if (qi & 2) R.fsw |= 0x4000u;                   /* C3 = Q1 */
    if (qi & 4) R.fsw |= 0x0100u;                   /* C0 = Q2 */
}
void fpu_store_env(uint32_t a) {
    W32(a + 0, R.fcw | 0xffff0000u);
    W32(a + 4, ((R.fsw & ~0x3800u) | ((R.top & 7) << 11)) | 0xffff0000u);
    W32(a + 8, 0xffffffffu);                        /* tag word: all empty (the CRT only reads/writes control/status) */
    W32(a + 12, 0); W32(a + 16, 0); W32(a + 20, 0); W32(a + 24, 0);
    R.fcw |= 0x3f;                                  /* fnstenv masks all exceptions */
}
void fpu_load_env(uint32_t a) {
    R.fcw = R16(a + 0);
    uint16_t sw = R16(a + 4);
    R.fsw = sw & ~0x3800u; R.top = (sw >> 11) & 7;
}

