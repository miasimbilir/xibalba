/* Tests: register/case layouts shared by the two runners (x86 real CPU / x64 recompiled code).
 * Memory layout (the SAME numeric addresses on both sides):
 *   0x08000000  input state (only the x86 runner prologue reads it), 0x08000100 output state
 *   0x08000f00  cc[16]: condition-code result bytes
 *   0x08001000  W1: 64-byte data window
 *   0x08002f80  W2: 192-byte stack window (esp on entry = 0x08003000)             */
#ifndef TESTS_COMMON_H
#define TESTS_COMMON_H
#include <stdint.h>
#define ADR_CTX 0x08000000u
#define ADR_CC  0x08000f00u
#define ADR_W1  0x08001000u
#define ADR_W2  0x08002f80u
#pragma pack(push, 1)
typedef struct { uint32_t form; uint32_t reg[8]; uint32_t efl, fcw; double st[4]; uint8_t m1[64]; uint8_t m2[192]; } Case;
typedef struct { uint32_t reg[8]; uint32_t efl, fsw, fcw; double st[4]; uint8_t m1[64]; uint8_t m2[192]; uint8_t cc[16]; uint32_t ok; } Result;
#pragma pack(pop)
/* reg order: eax ecx edx ebx esp ebp esi edi */
#endif
#ifndef TESTS_FORM64
#define TESTS_FORM64
typedef struct { uint32_t entry; uint32_t (*fn)(uint32_t); int n_in; } Form64;
#endif
