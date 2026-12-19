/* Xibalba - handwritten C hooks called from the generated code (table: tools/hooks.py).
 *
 * A hook `uint32_t fn(uint32_t eip)` runs right before the guest instruction at `eip`, with full access to the
 * emulated CPU (R) and memory (M, R8/R32/W32...). Return HOOK_CONTINUE to run that instruction, HOOK_SKIP to skip
 * it, or a guest address to continue there (e.g. emulate a whole function and return R32(R.esp) after POP()).
 */
#ifndef PIT_HOOKS_H
#define PIT_HOOKS_H
#include "../runtime/ops.h"

#define HOOK_CONTINUE 0u
#define HOOK_SKIP     1u

#endif
