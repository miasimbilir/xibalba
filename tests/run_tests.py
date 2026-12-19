"""Pitfall recomp - differential test of the translated instruction semantics against the real CPU.

Usage: py -3 tests/run_tests.py [--cases N] [--seed S] [--only FILTER] [--outdir DIR]
Flow: generate forms -> MASM (x86 real-CPU runner) -> core bytes -> capstone -> recompile.translate_insn() -> C (x64) -> both runners -> compare.
"""
import sys, os, io, random, struct, subprocess, argparse, collections, time
sys.stdout.reconfigure(encoding="utf-8")
TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.dirname(TESTS_DIR)
sys.path.insert(0, TESTS_DIR); sys.path.insert(0, os.path.join(PROJECT_DIR, 'tools'))
import recompile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone.x86 import X86_OP_IMM
from forms import *
import form_gen, form_gen2

VC = r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build'
CASE_FMT = '<I8IIIdddd64s192s'            # form reg[8] efl fcw st[4] m1 m2
RESULT_FMT = '<8IIII4d64s192s16sI'            # reg[8] efl fsw fcw st[4] m1 m2 cc ok
CASE_BYTES = struct.calcsize(CASE_FMT); RESULT_BYTES = struct.calcsize(RESULT_FMT)

def run_cmd(cmd, cwd, task):
    r = subprocess.run(cmd, cwd=cwd, shell=True, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if r.returncode != 0:
        print(f'ERROR ({task}) rc={r.returncode & 0xffffffff:#x}:\n' + (r.stdout or '')[-3000:] + (r.stderr or '')[-3000:]); sys.exit(2)
    return r.stdout

def generate_forms(rng, name_filter):
    L = []
    for i in range(10):
        for bits in (8, 16, 32):
            for mn in form_gen.ALU2:
                shapes = ['rr', 'rm', 'mr', 'ri', 'mi'] if mn != 'test' else ['rr', 'mr', 'ri', 'mi']
                for sh in shapes:
                    if i >= 6 and sh in ('mi', 'mr') and mn not in ('cmp', 'add', 'sub'): continue
                    L.append(form_gen.alu2(rng, mn, bits, sh, i, same=(i == 3 and sh == 'rr'), acc=(i == 4 and sh == 'ri')))
            for mn in ('inc', 'dec', 'neg', 'not'):
                for sh in ('r', 'm'): L.append(form_gen.alu1(rng, mn, bits, sh, i))
            for mn in form_gen.SHIFT:
                for sh in ('r', 'm'):
                    for how in ('imm', 'one', 'cl'):
                        if i >= 6 and how == 'one': continue
                        L.append(form_gen.shift(rng, mn, bits, sh, how, i))
    for i in range(3): L += form_gen.mov_forms(rng, i)
    L += form_gen.stack_forms(rng)
    L += form_gen.mul_div_forms(rng)
    L += form_gen.bit_forms(rng)
    L += form_gen.setcc_forms(rng)
    L += form_gen.cc_chains(rng, 3)
    L += form_gen.fused_jcc(rng, 2)
    L += form_gen.extra_forms(rng)
    L += form_gen2.string_forms(rng)
    L += form_gen2.fpu_forms(rng, 3)
    if name_filter: L = [f for f in L if name_filter in f.name]
    return L

def write_asm(form_list, yol):
    o = io.StringIO()
    o.write('.686\n.387\n.model flat\n.code\n')
    for n, f in enumerate(form_list):
        o.write(f'_form_{n} PROC\n  pushad\n  mov ds:[08000200h], esp\n  fninit\n  fldcw word ptr ds:[08000024h]\n')
        for i in reversed(range(f.n_in)): o.write(f'  fld qword ptr ds:[{0x08000028 + 8 * i:08x}h]\n')
        o.write('  mov esp, 08000800h\n  push dword ptr ds:[08000020h]\n  popfd\n  mov esp, ds:[08000010h]\n')
        for r, off in (('eax', 0), ('ecx', 4), ('edx', 8), ('ebx', 12), ('ebp', 0x14), ('esi', 0x18), ('edi', 0x1c)):
            o.write(f'  mov {r}, dword ptr ds:[{0x08000000 + off:08x}h]\n')
        o.write(f'c_{n}::\n')
        for l in f.core: o.write('  ' + l.replace('@N', str(n)) + '\n')
        o.write(f'e_{n}::\n')
        for r, off in (('eax', 0), ('ecx', 4), ('edx', 8), ('ebx', 12), ('esp', 0x10), ('ebp', 0x14), ('esi', 0x18), ('edi', 0x1c)):
            o.write(f'  mov dword ptr ds:[{0x08000100 + off:08x}h], {r}\n')
        o.write('  mov esp, 08000800h\n  pushfd\n  pop dword ptr ds:[08000120h]\n  fnstsw word ptr ds:[08000124h]\n  fnstcw word ptr ds:[08000128h]\n')
        for i in range(f.n_out): o.write(f'  fstp qword ptr ds:[{0x08000130 + 8 * i:08x}h]\n')
        o.write('  fninit\n  mov esp, ds:[08000200h]\n  popad\n  cld\n  ret\n')
        o.write(f'_form_{n} ENDP\n')
    o.write('.data\nPUBLIC _ftab\n_ftab LABEL DWORD\n')
    for n in range(len(form_list)): o.write(f'  dd offset _form_{n}, offset c_{n}, offset e_{n}\n')
    o.write(f'PUBLIC _fcount\n_fcount dd {len(form_list)}\nEND\n')
    open(yol, 'w', encoding='ascii').write(o.getvalue())

def build32(outdir):
    bat = os.path.join(outdir, 'build32.bat')
    open(bat, 'w').write(f'@echo off\r\ncall "{VC}\\vcvars32.bat" >nul\r\ncd /d "{outdir}"\r\n'
        f'ml /nologo /c /coff /Fo forms32.obj forms32.asm || exit /b 1\r\n'
        f'cl /nologo /O1 /MT /I.. ..\\runner32.c forms32.obj /Fe:runner32.exe /link /SAFESEH:NO || exit /b 1\r\n')
    run_cmd(f'cmd /c "{bat}"', outdir, 'x86 build')

def build64(outdir):
    bat = os.path.join(outdir, 'build64.bat')
    open(bat, 'w').write(f'@echo off\r\ncall "{VC}\\vcvars64.bat" >nul\r\ncd /d "{outdir}"\r\n'
        f'cl /nologo /O1 /MT /w /I..\\..\\src /I.. forms64.c ..\\runner64.c ..\\stub64.c ..\\..\\src\\runtime\\cpu.c /Fe:runner64.exe || exit /b 1\r\n')
    run_cmd(f'cmd /c "{bat}"', outdir, 'x64 build')

def translate_forms(form_list, dump, outdir):
    """Decode the core bytes with capstone and generate C with recompile.write_chunk. Returns: skipped = {n: reason}."""
    md = Cs(CS_ARCH_X86, CS_MODE_32); md.detail = True
    d = open(dump, 'rb').read(); count = struct.unpack_from('<I', d, 0)[0]; p = 4
    assert count == len(form_list)
    o = io.StringIO(); skipped = {}; entries = []
    o.write('#include "common.h"\n')
    for n, f in enumerate(form_list):
        b, length = struct.unpack_from('<II', d, p); p += 8; code = d[p:p + length]; p += length
        ins = {}; covered = 0
        for x in md.disasm(bytes(code), b):
            ins[x.address] = x; covered += x.size
        entries.append(b)
        if covered != length: skipped[n] = 'capstone could not decode'; ins = {}
        f.insn = ins
        if not ins: continue
        adr = sorted(ins)
        leaders = {adr[0]}
        for a in adr:
            x = ins[a]; m = x.mnemonic; son = a + x.size
            if x.operands and x.operands[0].type == X86_OP_IMM and (m.startswith('j') or m == 'call' or m.startswith('loop')):
                if x.operands[0].imm in ins: leaders.add(x.operands[0].imm)
            if m == 'call' or (m.startswith('j') and m != 'jmp') or m.startswith('loop'):
                if son in ins: leaders.add(son)
        recompile.ins = ins; recompile.leader_set = leaders; recompile.chunk_of = {a: n for a in adr}
        before = sum(recompile.untranslated.values())
        buf = io.StringIO()
        recompile.write_chunk(buf, n, adr)
        if sum(recompile.untranslated.values()) != before:
            skipped[n] = 'not translated: ' + ', '.join(f'{k}' for k in recompile.untranslated)[:200]
            continue
        o.write(buf.getvalue())
    o.write('\nconst Form64 FORMS[] = {\n')
    for n, f in enumerate(form_list):
        if n in skipped or not f.insn: o.write(f'  {{0x{entries[n]:x}u, 0, {f.n_in}}},\n')
        else: o.write(f'  {{0x{entries[n]:x}u, P_{n:03d}, {f.n_in}}},\n')
    o.write('};\nconst uint32_t FORM_COUNT = %d;\n' % len(form_list))
    open(os.path.join(outdir, 'forms64.c'), 'w', encoding='utf-8').write(o.getvalue())
    return skipped

def generate_cases(form_list, rng, N, skipped):
    cases = []
    for n, f in enumerate(form_list):
        if n in skipped: continue
        sayac = 0; tries = 0
        while sayac < N and tries < N * 60:
            tries += 1
            c = {'st': [0.0] * 4, 'fcw': 0x27f}
            for p in f.prep: p(c, rng)
            if f.filt and not f.filt(c): continue
            cases.append((n, c)); sayac += 1
    return cases

def pack_cases(cases, yol):
    with open(yol, 'wb') as fo:
        for n, c in cases:
            fo.write(struct.pack(CASE_FMT, n, *c['reg'], c['efl'], c['fcw'], *c['st'], bytes(c['m1']), bytes(c['m2'])))

CC_DEPS = [OF, OF, CF, CF, ZF, ZF, CF | ZF, CF | ZF, SF, SF, PF, PF, SF | OF, SF | OF, ZF | SF | OF, ZF | SF | OF]
REG_NAMES = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']
def is_nan(x): return x != x
def compare(form_list, cases, g1, g2):
    d1 = open(g1, 'rb').read(); d2 = open(g2, 'rb').read()
    assert len(d1) == len(d2) == len(cases) * RESULT_BYTES, (len(d1), len(d2), len(cases) * RESULT_BYTES)
    failures = collections.defaultdict(list); counts = collections.Counter(); skipped_cases = 0
    for i, (n, c) in enumerate(cases):
        r = struct.unpack_from(RESULT_FMT, d1, i * RESULT_BYTES); e = struct.unpack_from(RESULT_FMT, d2, i * RESULT_BYTES)
        f = form_list[n]
        if r[-1] == 0: skipped_cases += 1; continue            # exception on the real CPU
        counts[n] += 1
        diffs = []
        for k in range(8):
            m = f.regmask.get(REG_NAMES[k], 0xffffffff)
            if (r[k] ^ e[k]) & m: diffs.append(f'{REG_NAMES[k]}: real={r[k]:08x} translated={e[k]:08x}')
        mk = f.mask_of(c)
        if (r[8] ^ e[8]) & mk:
            diffs.append(f'flags: real={r[8] & 0xcd5:03x} translated={e[8] & 0xcd5:03x} (mask {mk:03x}; diffs {(r[8] ^ e[8]) & mk:03x})')
        if f.is_x87:
            if (r[9] ^ e[9]) & f.fsw_mask: diffs.append(f'fsw: real={r[9]:04x} translated={e[9]:04x} (mask {f.fsw_mask:04x})')
            if (r[10] ^ e[10]) & 0xffff: diffs.append(f'fcw: real={r[10]:04x} translated={e[10]:04x}')
            for k in range(f.n_out):
                a, b = r[11 + k], e[11 + k]
                if not ((is_nan(a) and is_nan(b)) or struct.pack('<d', a) == struct.pack('<d', b)): diffs.append(f'st({k}): real={a!r} translated={b!r}')
        for w, idx, length in (('m1', 15, 64), ('m2', 16, 192)):
            a, b = r[idx], e[idx]
            if a != b:
                for j in range(length):
                    if a[j] != b[j] and not (f.mmask.get((w, j), 0xff) & (a[j] ^ b[j]) == 0):
                        diffs.append(f'{w}[{j:#x}]: real={a[j]:02x} translated={b[j]:02x}'); break
        bad_cc = [i for i in range(16) if r[17][i] != e[17][i] and not (CC_DEPS[i] & ~mk)]
        if bad_cc: diffs.append('cc: condition ' + ','.join(CC_NAMES[i] for i in bad_cc) + ': real=' + ''.join(str(x) for x in r[17]) + ' translated=' + ''.join(str(x) for x in e[17]))
        if diffs: failures[n].append((c, diffs))
    return failures, counts, skipped_cases

def input_summary(c):
    return 'input regs=' + ' '.join(f'{x:08x}' for x in c['reg']) + f' efl={c["efl"] & 0xcd5:03x} ' + ('st=' + ','.join(f'{x!r}' for x in c['st']) + f' fcw={c["fcw"]:04x} ' if c.get('fcw') != 0x27f or any(c['st']) else '') \
        + (f'eff={c["eff"]:#x} mem=' + bytes((c['m1'] if c['effw'] == 1 else c['m2'])[c['eff']:c['eff'] + 10]).hex() if c.get('eff') is not None else '')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', type=int, default=120); ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--only', default=''); ap.add_argument('--outdir', default=os.path.join(TESTS_DIR, 'output'))
    ap.add_argument('--detail', type=int, default=3, help='number of examples to show per failing form')
    a = ap.parse_args()
    outdir = os.path.abspath(a.outdir); os.makedirs(outdir, exist_ok=True)
    rng = random.Random(a.seed); t0 = time.time()
    form_list = generate_forms(rng, a.only)
    print(f'{len(form_list)} form samples generated')
    write_asm(form_list, os.path.join(outdir, 'forms32.asm'))
    build32(outdir); print(f'x86 runner built ({time.time() - t0:.0f} s)')
    run_cmd(f'.\\runner32.exe dump dump.bin x', outdir, 'dump')
    skipped = translate_forms(form_list, os.path.join(outdir, 'dump.bin'), outdir)
    build64(outdir); print(f'x64 runner built ({time.time() - t0:.0f} s); untranslatable forms: {len(skipped)}')
    cases = generate_cases(form_list, rng, a.cases, skipped)
    pack_cases(cases, os.path.join(outdir, 'cases.bin'))
    run_cmd('.\\runner32.exe run cases.bin real.bin', outdir, 'x86 run')
    run_cmd('.\\runner64.exe cases.bin translated.bin', outdir, 'x64 run')
    failures, counts, skipped_n = compare(form_list, cases, os.path.join(outdir, 'real.bin'), os.path.join(outdir, 'translated.bin'))
    report = io.StringIO()
    # summary by instruction name
    total_cases = sum(counts.values()); failed_cases = sum(len(v) for v in failures.values())
    report.write(f'form samples: {len(form_list)} (untranslatable {len(skipped)}), tests: {total_cases}, raised an exception on the real CPU (skipped): {skipped_n}, DIFFERENT results: {failed_cases}\n')
    family = collections.defaultdict(lambda: [0, 0])
    for n, f in enumerate(form_list):
        k = f.name.split(';')[0].split()[0] if f.name.split() else '?'
        family[k][0] += counts.get(n, 0); family[k][1] += len(failures.get(n, []))
    for n, reason in sorted(skipped.items()): report.write(f'NOT TRANSLATED: {form_list[n].name} -> {reason}\n')
    report.write('\n--- instruction family: tests / different ---\n')
    for k, (t, h) in sorted(family.items()): report.write(f'{k:10s} {t:7d} {h:6d}\n')
    report.write('\n--- failures (first examples per form) ---\n')
    for n in sorted(failures, key=lambda n: -len(failures[n])):
        f = form_list[n]
        report.write(f'\n[{n}] {f.name}   : {len(failures[n])}/{counts[n]} tests differ\n')
        for c, diffs in failures[n][:a.detail]:
            report.write('   ' + input_summary(c) + '\n')
            for x in diffs: report.write('      ' + x + '\n')
    open(os.path.join(outdir, 'report.txt'), 'w', encoding='utf-8').write(report.getvalue())
    s = report.getvalue(); print(s[:s.index('--- instruction family')])
    print('details: tests/output/report.txt   time %.0f s' % (time.time() - t0))
    return 1 if failures else 0

if __name__ == '__main__':
    sys.exit(main())
