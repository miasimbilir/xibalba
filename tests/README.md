# Differential tests

Verifies the instruction semantics of the translation (tools/recompile.py + src/runtime/ops.h + src/runtime/cpu.c) against the REAL processor.

Run: `sh tests/run.sh [--cases N] [--seed S] [--only TEXT]` (from the project root; ~20-40 s). Default is 120 cases per form.
Requirements: py -3 + capstone, VS 2022 BuildTools (ml.exe, cl x86/x64).

Flow: `form_gen.py` / `form_gen2.py` produce form samples (random registers / memory / immediates) -> MASM (`output/forms32.asm`) -> the x86
runner (`runner32.c`) executes them on the real CPU and dumps the core bytes -> capstone -> `recompile.translate_insn()` / `write_chunk()` produce C
(`output/forms64.c`) -> x64 runner (`runner64.c` + the real `cpu.c`) -> comparison (`output/report.txt`).
Edge values: 0,1,-1,0x7f/80/ff,0x7fffffff,0x80000000, shift counts 0/1/7/8/15/16/31/32/33, input flags random.
Flag-producer chains: after every producer, 16 conditions (setcc) and the fused cmp/test+jcc path (16 conditions) are checked.

Not compared (undefined per Intel or not modelled): AF everywhere; mul/imul SF/ZF/PF; shift/rotate OF (count != 1);
bt* OF/SF/PF/AF; div/idiv all flags; shld/shrd OF (count != 1). Condition codes are compared only if they depend on defined flags.
Not tested: call/ret/jmp (dispatcher), loop/jecxz, in/out/int, fs: segment, segment push/pop, 16-bit shld/shrd (not in the game),
f80 mantissa beyond double precision (the model is double), x87 exponential/trigonometric instructions (not in the game), x87 exception flags (PE/IE...) and C1.
Form distribution: `py -3 tests/form_stats.py` prints how often each form occurs in the game.
