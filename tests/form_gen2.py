"""String instructions and x87 forms."""
import math, struct
from forms import *
from values import val, POOL32, M32
from form_gen import join_name, PRE

def string_forms(rng):
    out = []
    for sfx, sz in (('b', 1), ('w', 2), ('d', 4)):
        combos = []
        for root in ('movs', 'stos', 'lods'): combos += [(root, ''), (root, 'rep ')]
        for root in ('scas', 'cmps'): combos += [(root, ''), (root, 'repe '), (root, 'repne ')]
        for root, pref in combos:
            for k in range(3):
                t = f'{pref}{root}{sfx}'
                f = Builder(rng).finish(t, [t], df_rand=True)
                def pr(c, r, root=root, pref=pref, sz=sz):
                    eo = r.randrange(24, 41 - sz); do = r.randrange(24, 41 - sz)
                    c['reg'][6] = ADR_W1 + eo; c['reg'][7] = ADR_W1 + do
                    cnt = r.choice((0, 1, 2, 3, 4, 5, 5)) if pref else 1
                    c['reg'][1] = cnt if pref else c['reg'][1]
                    df = (c['efl'] >> 10) & 1; step = -sz if df else sz
                    if r.random() < 0.7: c['reg'][0] = (c['reg'][0] & ~msk(8 * sz) & M32) | (int.from_bytes(c['m1'][do:do + sz], 'little') if root == 'scas' and r.random() < 0.5 else val(r) & msk(8 * sz))
                    if root == 'cmps' and r.random() < 0.7:
                        eq = r.randrange(0, 6)
                        for i in range(eq):
                            if 0 <= eo + i * step and eo + i * step + sz <= 64 and 0 <= do + i * step and do + i * step + sz <= 64:
                                c['m1'][eo + i * step:eo + i * step + sz] = c['m1'][do + i * step:do + i * step + sz]
                    if root == 'scas' and r.random() < 0.6 and pref:
                        al = c['reg'][0] & msk(8 * sz)
                        j = r.randrange(0, 5)
                        p = do + j * step
                        if 0 <= p and p + sz <= 64: c['m1'][p:p + sz] = al.to_bytes(sz, 'little')
                f.prep.append(pr)
                out.append(f)
    return out

# ---------- x87 ----------
FV = [0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 3.5, 0.1, -0.1, 1 / 3, 100.25, -100.75, 65535.0, 65536.5, 32767.5, -32768.5, 32768.0,
      2147483647.0, 2147483647.5, -2147483648.0, -2147483649.0, 2147483648.0, 4294967296.0, 1e10, -1e10, 9.2e18, -9.2e18, 1e19, -1e19, 123456.789e5, -7.7,
      1e-5, 3.0, 7.0, 255.0, 256.0, 0.25, 1.75, 1e30, -1e30, 4503599627370496.0, 9007199254740993.0]
def fv(r):
    x = r.random()
    if x < 0.55: return r.choice(FV)
    if x < 0.7: return float(r.randrange(-70000, 70000)) + r.choice((0.0, 0.5, 0.25))
    return r.uniform(-1e4, 1e4)

def f80b(v):
    if v == 0: return (b'\x00' * 8) + struct.pack('<H', 0x8000 if math.copysign(1, v) < 0 else 0)
    s = v < 0; v = abs(v); m, e = math.frexp(v)
    mant = int(m * (1 << 64))
    return struct.pack('<QH', mant, (0x8000 if s else 0) | (e - 1 + 16383))

def f32ok(v):
    try:
        struct.pack('<f', v); return abs(v) < 3e38
    except Exception: return False

KIND = {'f32': 4, 'f64': 8, 'f80': 10, 'i16': 2, 'i32': 4, 'i64': 8}
def mem_deger(kind, r):
    if kind == 'f32':
        v = fv(r)
        while not f32ok(v): v = fv(r)
        return struct.pack('<f', v)
    if kind == 'f64': return struct.pack('<d', fv(r))
    if kind == 'f80': return f80b(fv(r))
    n = KIND[kind] * 8
    if r.random() < 0.6: v = r.choice([0, 1, -1, 2, 100, -100, 0x7f, 0x80, 0x7fff, -0x8000, 0x7fffffff, -0x80000000, 12345, 65535]) & msk(n)
    else: v = r.getrandbits(n)
    if n == 64 and r.random() < 0.5: v = r.getrandbits(40) | (r.getrandbits(1) << 63)
    return v.to_bytes(n // 8, 'little')

def fp(rng, core, n_in, delta, mem=None, kind=None, fsw=0, fcw_rand=False, fcw_mem=False, i=0, nan=False, eax=None, mm=None, win=1):
    """core: list of lines ({m} is replaced by the memory operand)."""
    y = Builder(rng)
    bits = {'f32': 32, 'f64': 64, 'f80': 80, 'i16': 16, 'i32': 32, 'i64': 64}.get(kind)
    ms = y.memop(bits) if mem else None
    if mem and bits == 80: pass
    lines = [l.replace('{m}', ms) if ms else l for l in core]
    f = y.finish(join_name(lines), lines)
    f.is_x87 = True; f.n_in = n_in; f.n_out = max(0, min(4, n_in + delta)); f.fsw_mask = 0x3800 | fsw
    if eax: f.regmask = {'eax': eax}
    if mm: f.mmask = mm
    def pr(c, r):
        c['st'] = [fv(r) for _ in range(4)]
        if nan and r.random() < 0.12: c['st'][r.randrange(0, 3)] = r.choice((float('nan'), float('inf'), float('-inf')))
        if r.random() < 0.3: c['st'][1] = c['st'][0]
        if r.random() < 0.15: c['st'][2] = c['st'][0]
        c['fcw'] = 0x27f | ((r.randrange(4) << 10) if fcw_rand else 0)
        if kind:
            data = mem_deger(kind, r)
            w = 'm1' if c['effw'] == 1 else 'm2'
            c[w][c['eff']:c['eff'] + len(data)] = data
            if fcw_mem:
                c[w][c['eff']:c['eff'] + 2] = struct.pack('<H', 0x27f | (r.randrange(4) << 10))
    f.prep.append(pr)
    return f

def fpu_forms(rng, K=3):
    out = []
    A = out.append
    for k in range(K):
        for kd in ('f32', 'f64', 'f80'): A(fp(rng, ['fld {m}'], 3, 1, True, kd))
        for kd in ('i16', 'i32', 'i64'): A(fp(rng, ['fild {m}'], 3, 1, True, kd))
        for kd in ('f32', 'f64'): A(fp(rng, ['fst {m}'], 3, 0, True, kd, fcw_rand=True)); A(fp(rng, ['fstp {m}'], 3, -1, True, kd, fcw_rand=True))
        A(fp(rng, ['fstp {m}'], 3, -1, True, 'f80'))
        for kd in ('i16', 'i32', 'i64'):
            if kd != 'i64': A(fp(rng, ['fist {m}'], 3, 0, True, kd, fcw_rand=True))
            A(fp(rng, ['fistp {m}'], 3, -1, True, kd, fcw_rand=True))
    for t in ('fld st(0)', 'fld st(1)', 'fld st(2)', 'fld1', 'fldz'): A(fp(rng, [t], 3, 1))
    for t in ('fst st(1)', 'fst st(2)', 'fstp st(1)', 'fstp st(2)', 'fstp st(0)'):
        A(fp(rng, [t], 3, -1 if t.startswith('fstp') else 0))
    for t in ('fxch st(1)', 'fxch st(2)', 'fxch'): A(fp(rng, [t], 3, 0))
    for op in ('fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr'):
        for kd in ('f32', 'f64'):
            for k in range(2): A(fp(rng, [op + ' {m}'], 3, 0, True, kd))
        for kd in ('i16', 'i32'):
            for k in range(2): A(fp(rng, ['fi' + op[1:] + ' {m}'], 3, 0, True, kd))
        for d, s in (('st(0)', 'st(1)'), ('st(0)', 'st(2)'), ('st(1)', 'st(0)'), ('st(2)', 'st(0)')):
            A(fp(rng, [f'{op} {d}, {s}'], 3, 0))
        for d in ('st(1)', 'st(2)'):
            A(fp(rng, [f'{op}p {d}, st(0)'], 3, -1))
        A(fp(rng, [f'{op}p'], 3, -1))
    for op in ('fcom', 'fcomp', 'fucom', 'fucomp'):
        for t in ('st(1)', 'st(2)', ''):
            for k in range(3):
                A(fp(rng, [f'{op} {t}'.strip(), 'fnstsw ax'], 3, -1 if op.endswith('p') else 0, fsw=0x4500, nan=True, eax=0xffff7d00))
        for kd in ('f32', 'f64'):
            for k in range(3):
                if op in ('fcom', 'fcomp'): A(fp(rng, [op + ' {m}', 'fnstsw ax'], 3, -1 if op.endswith('p') else 0, True, kd, fsw=0x4500, eax=0xffff7d00))
    for op in ('fcompp', 'fucompp'):
        for k in range(4): A(fp(rng, [op, 'fnstsw ax'], 3, -2, fsw=0x4500, nan=True, eax=0xffff7d00))
    for op in ('fcomp', 'fcom'):
        for k in range(3):
            A(fp(rng, [op + ' st(1)', 'fnstsw ax', 'sahf'] + [f'set{c} byte ptr ds:[{ADR_CC + i:08x}h]' for i, c in enumerate(CC_NAMES)],
                 3, -1 if op.endswith('p') else 0, fsw=0x4500, nan=True, eax=0xffff7d00))
            A(fp(rng, [op + ' st(1)', 'fnstsw ax', 'test ah, 45h'] + [f'set{c} byte ptr ds:[{ADR_CC + i:08x}h]' for i, c in enumerate(CC_NAMES)],
                 3, -1 if op.endswith('p') else 0, fsw=0x4500, nan=True, eax=0xffff7d00))
    for t in ('fchs', 'fabs', 'fsqrt', 'frndint'): 
        for k in range(3): A(fp(rng, [t], 3, 0, fcw_rand=(t == 'frndint')))
    for k in range(4):
        A(fp(rng, ['fnstcw {m}'], 3, 0, True, 'i16', fcw_rand=True))
        A(fp(rng, ['fldcw {m}', 'fistp dword ptr ds:[%08xh]' % (ADR_W1 + 56)], 3, -1, True, 'i16', fcw_mem=True))
        A(fp(rng, ['fldcw {m}', 'frndint'], 3, 0, True, 'i16', fcw_mem=True))
    A(fp(rng, ['fnstsw ax'], 3, 0, fsw=0, eax=0xffff3800))
    A(fp(rng, ['fwait'], 3, 0))
    return out
