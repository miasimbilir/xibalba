/* Pitfall recomp — complex x86 operations that affect flags (helpers used by the translated code). */
#ifndef PIT_OPS_H
#define PIT_OPS_H
#include "cpu.h"

static inline uint32_t sx(uint32_t v, uint32_t sz) {
    return sz == 1 ? (uint32_t)(int32_t)(int8_t)v : sz == 2 ? (uint32_t)(int32_t)(int16_t)v : v;
}

/* ---- shifts: c = count (masked to 5 bits), flags unchanged if 0 ---- */
static inline uint32_t op_shl(uint32_t a, uint32_t c, uint32_t sz) {
    c &= 31; if (!c) return a;
    uint32_t bits = sz * 8, m = mask(sz);
    uint64_t w = (uint64_t)(a & m) << c;
    uint32_t r = (uint32_t)w & m;
    int cf = c <= bits ? (int)((w >> bits) & 1) : 0;
    FEFL(r, sz, cf, (int)sign_bit(r, sz) ^ cf);
    return r;
}
static inline uint32_t op_shr(uint32_t a, uint32_t c, uint32_t sz) {
    c &= 31; if (!c) return a;
    uint32_t m = mask(sz); a &= m;
    uint32_t r = c >= 32 ? 0 : a >> c;
    int cf = (int)(((uint64_t)a >> (c - 1)) & 1);
    FEFL(r, sz, cf, (int)sign_bit(a, sz));
    return r;
}
static inline uint32_t op_sar(uint32_t a, uint32_t c, uint32_t sz) {
    c &= 31; if (!c) return a;
    int64_t s = (int32_t)sx(a, sz);
    uint32_t r = (uint32_t)(s >> (c > 63 ? 63 : c)) & mask(sz);
    int cf = (int)((s >> (c - 1)) & 1);
    FEFL(r, sz, cf, 0);
    return r;
}
static inline uint32_t op_rol(uint32_t a, uint32_t c, uint32_t sz) {
    uint32_t bits = sz * 8, m = mask(sz);
    c &= 31; if (!c) return a;
    uint32_t k = c % bits; a &= m;
    uint32_t r = k ? ((a << k) | (a >> (bits - k))) & m : a;
    uint32_t e = flags_get() & ~(FL_CF | FL_OF);
    if (r & 1) e |= FL_CF;
    if (sign_bit(r, sz) ^ (r & 1)) e |= FL_OF;
    flags_set(e);
    return r;
}
static inline uint32_t op_ror(uint32_t a, uint32_t c, uint32_t sz) {
    uint32_t bits = sz * 8, m = mask(sz);
    c &= 31; if (!c) return a;
    uint32_t k = c % bits; a &= m;
    uint32_t r = k ? ((a >> k) | (a << (bits - k))) & m : a;
    uint32_t e = flags_get() & ~(FL_CF | FL_OF);
    if (sign_bit(r, sz)) e |= FL_CF;
    if (sign_bit(r, sz) ^ ((r >> (bits - 2)) & 1)) e |= FL_OF;
    flags_set(e);
    return r;
}
static inline uint32_t op_rcl(uint32_t a, uint32_t c, uint32_t sz) {
    uint32_t bits = sz * 8, m = mask(sz);
    c &= 31; if (!c) return a;
    c %= bits + 1;
    uint32_t e = flags_get(); uint32_t cf = e & FL_CF ? 1 : 0; a &= m;
    for (uint32_t i = 0; i < c; i++) { uint32_t n = sign_bit(a, sz); a = ((a << 1) | cf) & m; cf = n; }
    e &= ~(FL_CF | FL_OF); if (cf) e |= FL_CF; if (sign_bit(a, sz) ^ cf) e |= FL_OF;
    flags_set(e);
    return a;
}
static inline uint32_t op_rcr(uint32_t a, uint32_t c, uint32_t sz) {
    uint32_t bits = sz * 8, m = mask(sz);
    c &= 31; if (!c) return a;
    c %= bits + 1;
    uint32_t e = flags_get(); uint32_t cf = e & FL_CF ? 1 : 0; a &= m;
    uint32_t of = sign_bit(a, sz) ^ cf;
    for (uint32_t i = 0; i < c; i++) { uint32_t n = a & 1; a = (a >> 1) | (cf << (bits - 1)); cf = n; }
    e &= ~(FL_CF | FL_OF); if (cf) e |= FL_CF; if (of) e |= FL_OF;
    flags_set(e);
    return a;
}
static inline uint32_t op_shld(uint32_t a, uint32_t b, uint32_t c) {
    c &= 31; if (!c) return a;
    uint32_t r = (a << c) | (b >> (32 - c));
    FEFL(r, 4, (a >> (32 - c)) & 1, sign_bit(r, 4) ^ sign_bit(a, 4));
    return r;
}
static inline uint32_t op_shrd(uint32_t a, uint32_t b, uint32_t c) {
    c &= 31; if (!c) return a;
    uint32_t r = (a >> c) | (b << (32 - c));
    FEFL(r, 4, (a >> (c - 1)) & 1, sign_bit(r, 4) ^ sign_bit(a, 4));
    return r;
}

/* ---- multiply / divide (single-operand forms use eax/edx) ---- */
static inline void op_mul1(uint32_t s, uint32_t sz) {
    if (sz == 1) { uint32_t r = (R.eax & 0xff) * (s & 0xff); SET16(R.eax, r); FEFL(r, 1, (r >> 8) != 0, (r >> 8) != 0); }
    else if (sz == 2) { uint32_t r = (R.eax & 0xffff) * (s & 0xffff); SET16(R.eax, r); SET16(R.edx, r >> 16); FEFL(r, 2, (r >> 16) != 0, (r >> 16) != 0); }
    else { uint64_t r = (uint64_t)R.eax * s; R.eax = (uint32_t)r; R.edx = (uint32_t)(r >> 32); FEFL(R.eax, 4, R.edx != 0, R.edx != 0); }
}
static inline void op_imul1(uint32_t s, uint32_t sz) {
    if (sz == 1) { int32_t r = (int8_t)R.eax * (int8_t)s; SET16(R.eax, r); int f = r != (int8_t)r; FEFL(r, 1, f, f); }
    else if (sz == 2) { int32_t r = (int16_t)R.eax * (int16_t)s; SET16(R.eax, r); SET16(R.edx, (uint32_t)r >> 16); int f = r != (int16_t)r; FEFL(r, 2, f, f); }
    else { int64_t r = (int64_t)(int32_t)R.eax * (int32_t)s; R.eax = (uint32_t)r; R.edx = (uint32_t)((uint64_t)r >> 32); int f = r != (int32_t)r; FEFL(R.eax, 4, f, f); }
}
static inline uint32_t op_imul2(uint32_t a, uint32_t b, uint32_t sz) {
    int64_t r = (int64_t)(int32_t)sx(a, sz) * (int32_t)sx(b, sz);
    uint32_t v = (uint32_t)r & mask(sz);
    int f = r != (int32_t)sx(v, sz);
    FEFL(v, sz, f, f);
    return v;
}
void divide_error(void);
static inline void op_div1(uint32_t s, uint32_t sz) {
    if (sz == 1) { s &= 0xff; if (!s) divide_error(); uint32_t n = R.eax & 0xffff, q = n / s; if (q > 0xff) divide_error(); SETLO(R.eax, q); SETHI(R.eax, n % s); }
    else if (sz == 2) { s &= 0xffff; if (!s) divide_error(); uint32_t n = ((R.edx & 0xffff) << 16) | (R.eax & 0xffff), q = n / s; if (q > 0xffff) divide_error(); SET16(R.eax, q); SET16(R.edx, n % s); }
    else { if (!s) divide_error(); uint64_t n = ((uint64_t)R.edx << 32) | R.eax, q = n / s; if (q > 0xffffffffu) divide_error(); R.eax = (uint32_t)q; R.edx = (uint32_t)(n % s); }
}
static inline void op_idiv1(uint32_t s, uint32_t sz) {
    if (sz == 1) { int32_t d = (int8_t)s; if (!d) divide_error(); int32_t n = (int16_t)R.eax, q = n / d; if (q != (int8_t)q) divide_error(); SETLO(R.eax, q); SETHI(R.eax, n % d); }
    else if (sz == 2) { int32_t d = (int16_t)s; if (!d) divide_error(); int32_t n = (int32_t)(((R.edx & 0xffff) << 16) | (R.eax & 0xffff)); int32_t q = n / d; if (q != (int16_t)q) divide_error(); SET16(R.eax, q); SET16(R.edx, n % d); }
    else { int64_t d = (int32_t)s; if (!d) divide_error(); int64_t n = (int64_t)(((uint64_t)R.edx << 32) | R.eax); int64_t q = n / d; if (q != (int32_t)q) divide_error(); R.eax = (uint32_t)q; R.edx = (uint32_t)(n % d); }
}

/* ---- x87 helpers (from testing): "integer indefinite" on overflow, rounding that follows RC ---- */
int64_t fpu_store_int(double v, int bits);      /* fist/fistp: round per RC; out of range/NaN -> 0x8000.. (runtime/cpu.c) */
double  fpu_round(double v);            /* frndint: round to an integer per RC (as a double) */
void    fpu_prem(int ieee);              /* fprem (truncating, ieee=0) / fprem1 (round-to-nearest, ieee=1): ST0 = remainder of ST0/ST1 */
void    fpu_store_env(uint32_t a);       /* fnstenv: 28-byte protected-mode environment */
void    fpu_load_env(uint32_t a);        /* fldenv */
/* fst/fstp m32: the double is rounded to 32-bit float using RC (R.fcw bits 10-11) */
static inline void op_wf32(uint32_t a, double v) {
    float f = (float)v;
    uint32_t rc = (R.fcw >> 10) & 3;
    if (rc && f == f && !isinf((double)f) && (double)f != v) {
        if (rc == 1 && (double)f > v) f = nextafterf(f, -INFINITY);                    /* down */
        else if (rc == 2 && (double)f < v) f = nextafterf(f, INFINITY);                /* up */
        else if (rc == 3 && fabs((double)f) > fabs(v)) f = nextafterf(f, 0.0f);        /* toward zero */
    }
    memcpy(M + a, &f, 4);
}

/* ---- bit test ---- */
static inline int op_bt(uint32_t a, uint32_t b, uint32_t sz) {
    int cf = (a >> (b & (sz * 8 - 1))) & 1;
    uint32_t e = flags_get() & ~FL_CF; if (cf) e |= FL_CF; flags_set(e);
    return cf;
}

/* ---- string instructions (runtime/cpu.c) ---- */
void str_movs(uint32_t sz, int rep);
void str_stos(uint32_t sz, int rep);
void str_lods(uint32_t sz, int rep);
void str_scas(uint32_t sz, int rep);   /* rep: 0 none, 1 repne, 2 repe */
void str_cmps(uint32_t sz, int rep);

/* ---- flag instructions ---- */
static inline void op_stc(int v) { uint32_t e = flags_get() & ~FL_CF; if (v) e |= FL_CF; flags_set(e); }
static inline void op_cmc(void) { flags_set(flags_get() ^ FL_CF); }
#endif
