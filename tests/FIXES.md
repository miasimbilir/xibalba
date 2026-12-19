# Bugs found by the tests and their fixes

| Instruction | Symptom | Cause | Fix |
|---|---|---|---|
| fxch st(i) | Every fxch did nothing (99 places in the game) | capstone gives two operands (st(0), st(i)); the translator used ops[0] (= st(0)): st(0)<->st(0) | recompile.py: use the last operand (`ops[-1]`) |
| fisubr / fidivr | Behaved like fisub / fidiv (sign reversed) | the `m[:5]` prefix could not tell the reversed forms apart | recompile.py: the six instructions are handled separately (`m - st0`, `m / st0`) |
| fist/fistp m16/m32/m64 | Out-of-range/NaN values gave an overflowed truncated value (real: 0x8000/0x80000000/0x8000...) | `(int64)nearbyint` UB + truncated low bits | cpu.c `fpu_store_int(v,bits)`: rounds according to RC, "integer indefinite" on overflow; recompile.py calls it |
| frndint | Gave -9.22e18 for |value| > 2^63 | rounded through int64 | cpu.c `fpu_round`: rounds as double according to RC |
| fst/fstp m32 | Last bit differed when RC (rounding control) was down/up/toward zero | `(float)` always rounds to nearest | ops.h `op_wf32`: applies RC |
| bt/bts/btr/btc [mem], reg | The bit offset was masked to 31 and the memory address did not move (bit string), wrong bit/flags | Intel: in the memory+register form a signed offset shifts the address | recompile.py: `addr += (ofs >> 5) * 4` (`>>4 * 2` for 16 bit), bit = ofs & (size-1). The game only has bt [m],imm (not affected) |
| pushfd | IF(0x200)=1 on the real CPU, 0 in the translation | IF is always set in user mode | recompile.py: `| 0x202` |

Lead's changes were kept: cpu.c `upper_flags` (AC/ID) and the fall-through line in recompile.py write_chunk.
The flag logic (add/sub/adc/sbb/inc/dec/neg/shl/shr/sar/rol/ror/rcl/rcr/mul/imul/div/idiv/sahf/lahf/popfd, 8/16/32 bit,
ah/ch/dh/bh, string instructions, fused and non-fused jcc/setcc) matched the REAL CPU exactly on the first run; no further bugs were found.
recompile.py is now importable (`prepare/split/write_chunk/generate`; the main flow is under `__main__`); the generated gen/ output is unchanged (verified).

Test-suite fix (seed 5): form generation crashed with IndexError in `Builder.reg` (empty candidate list) when a memory
operand's base+index consumed every byte-addressable register before an 8-bit register operand was picked. `Builder.memop` now keeps one
of eax/ecx/edx/ebx free in that situation; seeds 1..20 all generate forms.
