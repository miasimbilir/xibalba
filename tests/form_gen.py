"""Instruction form generators: every instruction form used in the game + flag/condition-code chains."""
import random, struct
from forms import *
from values import val, POOL32, POOL_COUNT, imm_pool, M32

PRE = ['add edx, ebx', 'sub dl, bl', 'cmp edx, ebx', 'and dx, bx', 'test dl, bl', 'inc edx', 'dec bl', 'neg edx', 'shl edx, 1', 'shr bx, 1',
       'sar dl, 1', 'xor edx, ebx', 'or bl, dl', 'cmp bx, dx', 'adc edx, ebx', 'sbb dl, bl', 'dec dx', 'inc bh', 'neg bl', 'rol edx, 1',
       'ror dl, 1', 'sub edx, 1', 'cmp dl, bl', 'add bx, dx', 'sub bh, dh', 'and edx, 0ffh', 'cmp edx, 0', 'dec edx', 'test edx, edx', 'rcl bl, 1']
RES_PRE = ('edx', 'ebx')

def pick_pre(rng, i):
    """Flag-source line for sample i (None = none: flags come straight from the EFL input)."""
    if i % 3 == 0: return None, ()
    return PRE[(i * 7 + rng.randrange(len(PRE))) % len(PRE)], RES_PRE

def join_name(lines): return '; '.join(l.strip() for l in lines)

def mask_alu(mn):
    return ALL_FLAGS

# ---- binary ALU ----
ALU2 = ['add', 'sub', 'cmp', 'and', 'or', 'xor', 'test', 'adc', 'sbb']
def alu2(rng, mn, bits, shape, i, same=False, acc=False):
    pre, rs = pick_pre(rng, i)
    y = Builder(rng, rs)
    if shape == 'rr':
        d, (du, dh) = y.reg(bits) if not acc else (None, None) if False else y.reg(bits)
        if same: s_, (su, sh) = y.reg(bits, same_as=(du, dh))
        else: s_, (su, sh) = y.reg(bits)
        txt = f'{mn} {d}, {s_}'
        def pr(c, rng_, du=du, dh=dh, su=su, sh=sh):
            if rng_.random() < 0.35: setreg(c, du, bits, dh, near_value(rng_, getreg(c, su, bits, sh), bits))
        y.prep.append(pr)
    elif shape == 'rm':
        d, (du, dh) = y.reg(bits); m = y.memop(bits); txt = f'{mn} {d}, {m}'
        def pr(c, rng_):
            if rng_.random() < 0.35: setreg(c, du, bits, dh, near_value(rng_, read_mem(c, bits // 8), bits))
        y.prep.append(pr)
    elif shape == 'mr':
        m = y.memop(bits); s_, (su, sh) = y.reg(bits); txt = f'{mn} {m}, {s_}'
        def pr(c, rng_):
            if rng_.random() < 0.35: write_mem(c, bits // 8, near_value(rng_, getreg(c, su, bits, sh), bits))
        y.prep.append(pr)
    elif shape == 'ri':
        if acc: u = 'eax'; y.used.add(u); d = rname(u, bits); dh = False
        else: d, (u, dh) = y.reg(bits)
        im = y.imm(bits); txt = f'{mn} {d}, {im:#x}' if im < 10 else f'{mn} {d}, {im:#x}'
        if im > 9: txt = f'{mn} {d}, 0{im:x}h'
        else: txt = f'{mn} {d}, {im}'
        def pr(c, rng_, im=im, u=u, dh=dh):
            if rng_.random() < 0.4: setreg(c, u, bits, dh, near_value(rng_, im, bits))
        y.prep.append(pr)
    elif shape == 'mi':
        m = y.memop(bits); im = y.imm(bits)
        txt = f'{mn} {m}, 0{im:x}h' if im > 9 else f'{mn} {m}, {im}'
        def pr(c, rng_, im=im):
            if rng_.random() < 0.4: write_mem(c, bits // 8, near_value(rng_, im, bits))
        y.prep.append(pr)
    core = ([pre] if pre else []) + [txt]
    return y.finish(join_name(core), core, mask=mask_alu(mn))

def alu1(rng, mn, bits, shape, i):
    pre, rs = pick_pre(rng, i)
    y = Builder(rng, rs)
    if shape == 'r': d, _ = y.reg(bits)
    else: d = y.memop(bits)
    core = ([pre] if pre else []) + [f'{mn} {d}']
    return y.finish(join_name(core), core, mask=(0 if mn == 'not' else ALL_FLAGS) if False else ALL_FLAGS)

SHIFT = ['shl', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr', 'sal']
def mask_shift(mn, bits, cfn):
    """cfn(c) -> raw count (unmasked). Flags undefined per the Intel SDM are excluded."""
    def f(c):
        cnt = cfn(c) & 31
        if cnt == 0: return ALL_FLAGS                                 # flags unchanged
        if mn in ('rol', 'ror', 'rcl', 'rcr'):
            m = ALL_FLAGS
            if cnt != 1: m &= ~OF
            return m
        m = ALL_FLAGS
        if cnt != 1: m &= ~OF
        return m
    return f

def shift(rng, mn, bits, shape, how, i):
    """how: 'imm' | 'one' | 'cl'"""
    pre, rs = pick_pre(rng, i)
    y = Builder(rng, rs + (('ecx',) if how == 'cl' else ()))
    if shape == 'r': d, _ = y.reg(bits)
    else: d = y.memop(bits)
    if how == 'imm':
        n = rng.choice([0, 1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 24, 31, 32, 33, 5, 6])
        op = f'{d}, {n}'; cfn = lambda c, n=n: n
    elif how == 'one':
        op = f'{d}, 1'; cfn = lambda c: 1
    else:
        op = f'{d}, cl'; cfn = lambda c: c['reg'][1] & 0xff
        y.force['ecx'] = lambda r: (r.choice(POOL_COUNT) | (r.getrandbits(24) << 8 if r.random() < 0.5 else 0)) & M32
    core = ([pre] if pre else []) + [f'{mn} {op}']
    return y.finish(join_name(core), core, mask=mask_shift(mn, bits, cfn))

# ---- mov family ----
def mov_forms(rng, i):
    out = []
    for bits in (8, 16, 32):
        for shape in ('rr', 'rm', 'mr', 'ri', 'mi'):
            y = Builder(rng)
            if shape == 'rr': d, _ = y.reg(bits); s_, _ = y.reg(bits); t = f'mov {d}, {s_}'
            elif shape == 'rm': d, _ = y.reg(bits); t = f'mov {d}, {y.memop(bits)}'
            elif shape == 'mr': m = y.memop(bits); s_, _ = y.reg(bits); t = f'mov {m}, {s_}'
            elif shape == 'ri': d, _ = y.reg(bits); im = y.imm(bits); t = f'mov {d}, 0{im:x}h'
            else: m = y.memop(bits); im = y.imm(bits); t = f'mov {m}, 0{im:x}h'
            out.append(y.finish(t, [t]))
    # accumulator <-> absolute address (A0..A3)
    for bits in (8, 16, 32):
        y = Builder(rng); off = rng.randrange(0, 64 - bits // 8); a = rname('eax', bits)
        y.mem = dict(win=1, base=None, idx=None, size=bits // 8, abs=off)
        t = f'mov {a}, {PTR[bits]} ds:[{ADR_W1 + off:08x}h]'
        out.append(y.finish(t, [t]))
        y = Builder(rng); y.mem = dict(win=1, base=None, idx=None, size=bits // 8, abs=off)
        t = f'mov {PTR[bits]} ds:[{ADR_W1 + off:08x}h], {a}'
        out.append(y.finish(t, [t]))
    # movzx/movsx
    for mn in ('movzx', 'movsx'):
        for db, sb in ((16, 8), (32, 8), (32, 16)):
            for shape in ('r', 'm'):
                y = Builder(rng); d, _ = y.reg(db)
                s_ = y.reg(sb)[0] if shape == 'r' else y.memop(sb)
                t = f'{mn} {d}, {s_}'
                out.append(y.finish(t, [t]))
    # lea
    for bits in (32, 16):
        for k in range(3):
            y = Builder(rng); d, _ = y.reg(bits)
            m = y.memop(8, kind=rng.choice(['bd', 'bid', 'bi', 'b'])).replace('byte ptr ', '')
            t = f'lea {d}, {m}'
            f = y.finish(t, [t]); f.mem = None
            out.append(f)
    # xchg / bswap / cdq ...
    for bits in (8, 32):
        y = Builder(rng); a, _ = y.reg(bits); b, _ = y.reg(bits); t = f'xchg {a}, {b}'; out.append(y.finish(t, [t]))
    y = Builder(rng); u = rng.choice(R32[1:]); t = f'xchg eax, {u}'; out.append(y.finish(t, [t]))
    y = Builder(rng); t = f'xchg {y.memop(32)}, {y.reg(32)[0]}'; out.append(y.finish(t, [t]))
    for k in range(2):
        y = Builder(rng); d, _ = y.reg(32); t = f'bswap {d}'; out.append(y.finish(t, [t]))
    for t in ('cdq', 'cwde', 'cbw', 'cwd'):
        out.append(Builder(rng).finish(t, [t]))
    return out

# ---- stack ----
def stack_forms(rng):
    out = []
    for k in range(3):
        y = Builder(rng); r_ = y.reg(32)[0]; t = f'push {r_}'; out.append(y.finish(t, [t]))
        y = Builder(rng); r_ = y.reg(32)[0]; t = f'pop {r_}'; out.append(y.finish(t, [t]))
        y = Builder(rng); r_ = y.reg(16)[0]; t = f'push {r_}'; out.append(y.finish(t, [t]))
        y = Builder(rng); r_ = y.reg(16)[0]; t = f'pop {r_}'; out.append(y.finish(t, [t]))
        im = imm_pool(rng, 32); t = f'push 0{im:x}h'; out.append(Builder(rng).finish(t, [t]))
        im = imm_pool(rng, 32, True); t = f'push {im}'; out.append(Builder(rng).finish(t, [t]))
        y = Builder(rng); t = f'push {y.memop(32)}'; out.append(y.finish(t, [t]))
        y = Builder(rng); t = f'pop {y.memop(32)}'; out.append(y.finish(t, [t]))
        y = Builder(rng); t = f'push {y.memop(16)}'; out.append(y.finish(t, [t]))
        y = Builder(rng); t = f'pop {y.memop(16)}'; out.append(y.finish(t, [t]))
    # pop [esp+x] (address computed AFTER the pop) and push [esp+x]
    for d in (0, 4, -4, 8):
        y = Builder(rng); y.mem = dict(win=2, base=None, idx=None, size=4, esp=d)
        t = f'pop dword ptr [esp{d:+d}]' if d else 'pop dword ptr [esp]'
        out.append(y.finish(t, [t]))
        y = Builder(rng); y.mem = dict(win=2, base=None, idx=None, size=4, esp=d)
        t = f'push dword ptr [esp{d:+d}]' if d else 'push dword ptr [esp]'
        out.append(y.finish(t, [t]))
    # leave: ebp inside the stack window
    y = Builder(rng); f = y.finish('leave', ['leave'])
    f.prep.append(lambda c, r: c['reg'].__setitem__(5, ADR_W2 + 0x20 + 4 * r.randrange(0, 16)))
    out.append(f)
    # pushfd / popfd / pushad / popad / lahf / sahf / flag instructions
    f = Builder(rng).finish('pushfd', ['pushfd'], df_rand=True)
    f.mmask = {('m2', 0x7c): 0xef}     # AF (bit 4) does not exist in the lazy model
    out.append(f)
    for pre_ in [None] + PRE[:10]:
        core = ([pre_] if pre_ else []) + ['pushfd']
        f = Builder(rng).finish(join_name(core), core, df_rand=True); f.mmask = {('m2', 0x7c): 0xef}; out.append(f)
    for k in range(4):
        f = Builder(rng).finish('popfd', ['popfd'], df_rand=True)
        def pr(c, r):
            w = 2 | (r.getrandbits(1) * CF) | (r.getrandbits(1) * PF) | (r.getrandbits(1) * ZF) | (r.getrandbits(1) * SF) | (r.getrandbits(1) * OF) | (r.getrandbits(1) * DF) | (r.getrandbits(1) * AF)
            c['m2'][0x80:0x84] = struct.pack('<I', w)
        f.prep.append(pr); out.append(f)
        core = ['popfd', 'pushfd', 'popfd']; f = Builder(rng).finish('popfd; pushfd; popfd', core, df_rand=True)
        f.prep.append(pr); f.mmask = {('m2', 0x7c): 0xef}; out.append(f)
    f = Builder(rng).finish('pushad', ['pushad']); out.append(f)
    f = Builder(rng).finish('popad', ['popad']); f.regmask = {}; out.append(f)
    f = Builder(rng).finish('pushad;popad', ['pushad', 'popad']); out.append(f)
    for pre_ in [None] + PRE[:12]:
        core = ([pre_] if pre_ else []) + ['lahf']
        f = Builder(rng).finish(join_name(core), core); f.regmask = {'eax': 0xffffefff}; out.append(f)
        core = ([pre_] if pre_ else []) + ['sahf']
        f = Builder(rng).finish(join_name(core), core); out.append(f)
        core = ([pre_] if pre_ else []) + ['sahf'] + [f'set{c} byte ptr ds:[{ADR_CC + k:08x}h]' for k, c in enumerate(CC_NAMES)]
        f = Builder(rng).finish('sahf+setcc', core); out.append(f)
    for t in ('clc', 'stc', 'cmc', 'cld', 'std'):
        f = Builder(rng).finish(t, [t], df_rand=True); out.append(f)
        for p_ in PRE[:6]:
            f = Builder(rng).finish(p_ + '; ' + t, [p_, t], df_rand=True); out.append(f)
    return out

# ---- multiply / divide ----
def mul_div_forms(rng):
    out = []
    mm = CF | OF | DF
    for mn in ('mul', 'imul'):
        for bits in (8, 16, 32):
            for shape in ('r', 'm'):
                for k in range(3):
                    y = Builder(rng, ('eax', 'edx'))
                    d = y.reg(bits)[0] if shape == 'r' else y.memop(bits)
                    out.append(y.finish(f'{mn} {d}', [f'{mn} {d}'], mask=mm))
    for bits in (16, 32):
        for shape in ('r', 'm'):
            for k in range(4):
                y = Builder(rng); d = y.reg(bits)[0]
                s_ = y.reg(bits)[0] if shape == 'r' else y.memop(bits)
                if k == 3 and shape == 'r': s_ = d
                t = f'imul {d}, {s_}'; out.append(y.finish(t, [t], mask=mm))
                y = Builder(rng); d = y.reg(bits)[0]
                s_ = y.reg(bits)[0] if shape == 'r' else y.memop(bits)
                im = imm_pool(rng, bits, bool(k & 1))
                sv = im if im < 0 else (im - (1 << bits) if im >> (bits - 1) else im)
                t = f'imul {d}, {s_}, {sv}'
                out.append(y.finish(t, [t], mask=mm))
    # division
    for mn in ('div', 'idiv'):
        for bits in (8, 16, 32):
            for shape in ('r', 'm'):
                for k in range(4):
                    y = Builder(rng, ('eax', 'edx'))
                    if shape == 'r':
                        d, (du, dh) = y.reg(bits)
                        rd = lambda c, du=du, dh=dh, bits=bits: getreg(c, du, bits, dh)
                    else:
                        d = y.memop(bits); rd = lambda c, bits=bits: read_mem(c, bits // 8)
                    f = y.finish(f'{mn} {d}', [f'{mn} {d}'], mask=DF)
                    def pr(c, r, rd=rd, mn=mn, bits=bits):
                        dv = rd(c)
                        if r.random() < 0.8 and dv:
                            # shrink the upper half so the quotient is valid
                            if mn == 'div':
                                lim = (1 << bits) // 1
                                hi = r.randrange(0, dv) if dv < (1 << bits) else 0
                                lo = r.getrandbits(bits)
                            else:
                                sd = dv - (1 << bits) if dv >> (bits - 1) else dv
                                lo = r.getrandbits(bits)
                                slo = lo - (1 << bits) if lo >> (bits - 1) else lo
                                if r.random() < 0.5: hi = ((1 << bits) - 1) if slo < 0 else 0
                                else:
                                    q = r.randrange(-(1 << (bits - 1)), 1 << (bits - 1)); n = q * sd + (r.randrange(0, abs(sd)) * (1 if q >= 0 else -1) if sd else 0)
                                    n &= (1 << (2 * bits)) - 1; hi = n >> bits; lo = n & ((1 << bits) - 1)
                            if bits == 8: c['reg'][0] = (c['reg'][0] & 0xffff0000) | (hi << 8) | lo
                            elif bits == 16: c['reg'][0] = (c['reg'][0] & 0xffff0000) | lo; c['reg'][2] = (c['reg'][2] & 0xffff0000) | hi
                            else: c['reg'][0] = lo; c['reg'][2] = hi
                    f.prep.append(pr)
                    def flt(c, mn=mn, bits=bits, rd=rd):
                        dv = rd(c)
                        if dv == 0: return False
                        if bits == 8: n = c['reg'][0] & 0xffff
                        elif bits == 16: n = ((c['reg'][2] & 0xffff) << 16) | (c['reg'][0] & 0xffff)
                        else: n = (c['reg'][2] << 32) | c['reg'][0]
                        w2 = 2 * bits
                        if mn == 'div': return n // dv < (1 << bits)
                        sn = n - (1 << w2) if n >> (w2 - 1) else n
                        sd = dv - (1 << bits) if dv >> (bits - 1) else dv
                        q = abs(sn) // abs(sd)
                        q = q if (sn < 0) == (sd < 0) else -q
                        return -(1 << (bits - 1)) <= q < (1 << (bits - 1))
                    f.filt = flt
                    out.append(f)
    return out

# ---- bit instructions ----
def bit_forms(rng):
    out = []
    for mn in ('bt', 'bts', 'btr', 'btc'):
        for shape in ('ri', 'mi', 'rr', 'mr'):
            for k in range(5):
                pre, rs = pick_pre(rng, k)
                y = Builder(rng, rs)
                if shape == 'ri':
                    d, _ = y.reg(32); n = rng.choice((0, 1, 5, 7, 8, 15, 16, 31, 32, 33, 63)); t = f'{mn} {d}, {n}'
                elif shape == 'mi':
                    d = y.memop(32); n = rng.choice((0, 1, 5, 7, 8, 15, 16, 31, 32, 33)); t = f'{mn} {d}, {n}'
                elif shape == 'rr':
                    d, _ = y.reg(32); s_, (su, sh) = y.reg(32); t = f'{mn} {d}, {s_}'
                    y.prep.append(lambda c, r, su=su: c['reg'].__setitem__(REG_INDEX[su], r.choice(POOL_COUNT + [r.getrandbits(32)])))
                else:
                    # bit string: [mem], reg - offset range -256..255, base in the middle of the window
                    free = [u for u in R32 if u not in y.used]
                    b = rng.choice(free); i_ = rng.choice([u for u in free if u != b])
                    t = f'{mn} dword ptr [{b}], {i_}'
                    y.mem = dict(win=1, base=None, idx=None, size=4, abs=32)
                    def pr(c, r, b=b, i_=i_):
                        c['reg'][REG_INDEX[b]] = ADR_W1 + 32; c['reg'][REG_INDEX[i_]] = r.randrange(-250, 250) & M32
                    y.prep.append(pr)
                core = ([pre] if pre else []) + [t]
                f = y.finish(join_name(core), core, mask=CF | ZF | DF)
                if shape == 'mr': f.mem = None
                out.append(f)
    return out

# ---- setcc ----
def setcc_forms(rng):
    out = []
    for cc in CC_NAMES:
        for k in range(3):
            pre, rs = pick_pre(rng, k * 2 + 1 + CC_NAMES.index(cc))
            y = Builder(rng, rs)
            d = y.reg(8)[0] if k < 2 else y.memop(8)
            core = ([pre] if pre else []) + [f'set{cc} {d}']
            out.append(y.finish(join_name(core), core))
    return out

# ---- condition chains: producer + 16 setcc / fused jcc ----
PRODUCERS = ['cmp {a32}, {b32}', 'cmp {a16}, {b16}', 'cmp {a8}, {b8}', 'cmp {a32}, {i32}', 'cmp {a16}, {i16}', 'cmp {a8}, {i8}', 'cmp {a32}, {is8}',
           'cmp dword ptr {m}, {i32}', 'cmp word ptr {m}, {i16}', 'cmp byte ptr {m}, {i8}', 'cmp dword ptr {m}, {a32}', 'cmp {a32}, dword ptr {m}',
           'cmp byte ptr {m}, {a8}', 'cmp word ptr {m}, {a16}', 'cmp {a8}, byte ptr {m}',
           'test {a32}, {b32}', 'test {a16}, {b16}', 'test {a8}, {b8}', 'test {a32}, {i32}', 'test {a8}, {i8}', 'test byte ptr {m}, {i8}',
           'test dword ptr {m}, {a32}', 'test {a32}, {a32}', 'test {a8}, {a8}',
           'add {a32}, {b32}', 'add {a8}, {b8}', 'add {a16}, {i16}', 'sub {a32}, {b32}', 'sub {a16}, {b16}', 'sub {a8}, {i8}',
           'and {a32}, {b32}', 'and {a8}, {i8}', 'or {a32}, {b32}', 'or {a16}, {b16}', 'xor {a32}, {b32}', 'xor {a8}, {b8}', 'xor {a32}, {a32}',
           'inc {a32}', 'inc {a8}', 'dec {a32}', 'dec {a16}', 'neg {a32}', 'neg {a8}', 'adc {a32}, {b32}', 'adc {a8}, {b8}', 'sbb {a32}, {b32}', 'sbb {a16}, {b16}',
           'shl {a32}, 1', 'shr {a32}, 1', 'sar {a32}, 1', 'shl {a32}, 3', 'shr {a16}, 2', 'sar {a8}, 3', 'shl {a8}, 1', 'shr {a8}, 1', 'sar {a16}, 1',
           'shl {a32}, cl', 'sar {a32}, cl', 'imul {a32}, {b32}', 'imul {a16}, {b16}', 'mul {b32}', 'imul {b32}', 'mul {b8}', 'rol {a32}, 1', 'ror {a32}, 3', 'rcl {a32}, 1',
           'rcr {a8}, 1', 'bt {a32}, 5', 'bt {a32}, {b32}', 'clc', 'stc', 'cmc', 'sahf', 'popfd', 'neg dword ptr {m}', 'inc dword ptr {m}', 'dec byte ptr {m}',
           'add dword ptr {m}, {i32}', 'sub word ptr {m}, {a16}', 'sbb dword ptr {m}, {a32}', 'adc word ptr {m}, {i16}']
def undef_flag_mask(txt):
    """Flag mask for the condition reads used in chain forms (flags the producer leaves undefined are excluded)."""
    mn = txt.split()[0]
    m = ALL_FLAGS
    if mn in ('mul', 'imul'): m &= ~(SF | ZF | PF)
    if mn in ('shl', 'shr', 'sar') :
        m &= ~OF if not txt.rstrip().endswith(', 1') else m
        if txt.rstrip().endswith('cl'): m &= ~OF
    if mn in ('rol', 'ror', 'rcl', 'rcr') and not txt.rstrip().endswith(', 1'): m &= ~OF
    if mn == 'bt': m &= ~(OF | SF | PF)
    return m

def _pick_regs(rng, y, tpl):
    cl = 'cl' in tpl
    a32 = rng.choice(['eax', 'edx', 'ebx'])
    b = rng.choice([u for u in ['eax', 'ecx', 'edx', 'ebx'] if u != a32 and not (cl and u == 'ecx')])
    y.used |= {a32, b} | ({'ecx'} if cl else set())
    fill = dict(a32=a32, a16=R16[a32], a8=R8[a32][rng.randrange(2)], b32=b, b16=R16[b], b8=R8[b][rng.randrange(2)],
                i32='0%xh' % imm_pool(rng, 32), i16='0%xh' % imm_pool(rng, 16), i8='0%xh' % imm_pool(rng, 8), is8=str(imm_pool(rng, 8, True)))
    if cl: y.force['ecx'] = lambda r: r.choice(POOL_COUNT)
    if '{m}' in tpl: fill['m'] = y.memop(8).replace('byte ptr ', '')
    return a32, b, fill

def cc_chains(rng, K=3):
    out = []
    for tpl in PRODUCERS:
        for k in range(K):
            y = Builder(rng)
            a32, b, fill = _pick_regs(rng, y, tpl)
            if tpl.startswith(('mul', 'imul {b')):
                bb = rng.choice(['ecx', 'ebx']); tpl2 = f'{tpl.split()[0]} ' + (bb if '32' in tpl else R8[bb][0]); txt = tpl2
            else:
                txt = tpl.format(**fill)
            if tpl.startswith('bt {a32}, {b32}'):
                y.prep.append(lambda c, r, b=b: c['reg'].__setitem__(REG_INDEX[b], r.choice(POOL_COUNT)))
            core = [txt] + [f'set{c} byte ptr ds:[{ADR_CC + i:08x}h]' for i, c in enumerate(CC_NAMES)]
            f = y.finish(txt + ' ;setcc*16', core, mask=undef_flag_mask(txt))
            if 'popfd' in txt:
                def pr(c, r):
                    w = 2 | (r.getrandbits(1) * CF) | (r.getrandbits(1) * PF) | (r.getrandbits(1) * ZF) | (r.getrandbits(1) * SF) | (r.getrandbits(1) * OF) | (r.getrandbits(1) * AF)
                    c['m2'][0x80:0x84] = struct.pack('<I', w)
                f.prep.append(pr)
            out.append(f)
    return out

def fused_jcc(rng, K=2):
    """cmp/test + jcc fused path: every condition code."""
    out = []
    sizes = [('cmp {a32}, {b32}', 32), ('cmp {a16}, {b16}', 16), ('cmp {a8}, {b8}', 8), ('cmp {a32}, {i32}', 32), ('cmp {a32}, {is8}', 32),
             ('cmp {a16}, {i16}', 16), ('cmp {a8}, {i8}', 8), ('cmp dword ptr {m}, {i32}', 32), ('cmp word ptr {m}, {i16}', 16),
             ('cmp byte ptr {m}, {i8}', 8), ('cmp {a32}, dword ptr {m}', 32), ('cmp dword ptr {m}, {a32}', 32), ('cmp byte ptr {m}, {a8}', 8),
             ('test {a32}, {b32}', 32), ('test {a16}, {b16}', 16), ('test {a8}, {b8}', 8), ('test {a32}, {a32}', 32), ('test {a8}, {a8}', 8),
             ('test {a32}, {i32}', 32), ('test {a8}, {i8}', 8), ('test byte ptr {m}, {i8}', 8), ('test dword ptr {m}, {a32}', 32),
             ('cmp {a32}, 0', 32), ('cmp {a8}, 0', 8)]
    for tpl, bits in sizes:
        for ci, cc in enumerate(CC_NAMES):
            for k in range(K):
                y = Builder(rng)
                a32, b, fill = _pick_regs(rng, y, tpl)
                txt = tpl.format(**fill)
                core = [txt, f'j{cc} T@N', f'mov byte ptr ds:[{ADR_CC + ci:08x}h], 0', 'jmp E@N', 'T@N:', f'mov byte ptr ds:[{ADR_CC + ci:08x}h], 1', 'E@N:']
                f = y.finish(txt + f' ;j{cc} (fused)', core)
                def pr(c, r, a32=a32, b=b, bits=bits):
                    if r.random() < 0.4:
                        va = c['reg'][REG_INDEX[b]]; c['reg'][REG_INDEX[a32]] = (c['reg'][REG_INDEX[a32]] & ~msk(bits) & M32) | near_value(r, va, bits)
                f.prep.append(pr)
                out.append(f)
    return out

# ---- extra forms: lock prefix, stack (esp) operands, shld/shrd, xchg memory ----
def extra_forms(rng):
    out = []
    for k in range(4):
        for mn, bits, sh in (('add', 8, 'mr'), ('sbb', 32, 'mr'), ('add', 32, 'mi'), ('and', 16, 'mi'), ('or', 8, 'mr'), ('xor', 32, 'mr'), ('sub', 16, 'mr'), ('adc', 32, 'mi')):
            f = alu2(rng, mn, bits, sh, 1 + 3 * k)
            f.core[-1] = 'lock ' + f.core[-1]; f.name = 'lock ' + f.name; out.append(f)
        for mn in ('inc', 'dec', 'neg', 'not'):
            f = alu1(rng, mn, 32, 'm', 1); f.core[-1] = 'lock ' + f.core[-1]; f.name = 'lock ' + f.name; out.append(f)
    # esp accesses
    for mn in ('mov', 'add', 'sub', 'cmp', 'and', 'or', 'xor', 'test', 'adc', 'sbb'):
        for bits in (8, 16, 32):
            for sh in ('rm', 'mr', 'mi'):
                if mn == 'test' and sh == 'rm': continue
                for k in range(2):
                    y = Builder(rng); m = y.memop(bits, win=2)
                    if sh == 'rm': r_ = y.reg(bits)[0]; t = f'{mn} {r_}, {m}'
                    elif sh == 'mr': r_ = y.reg(bits)[0]; t = f'{mn} {m}, {r_}'
                    else: t = f'{mn} {m}, 0{imm_pool(rng, bits):x}h'
                    out.append(y.finish(t, [t]))
    for t in ('mov ebp, esp', 'sub esp, 0ch', 'add esp, 8', 'sub esp, 400h', 'add esp, 0ffffff80h', 'lea eax, [esp+8]', 'lea ecx, [esp-4]', 'push esp', 'pop esp', 'mov eax, esp', 'cmp esp, eax', 'add eax, esp', 'xchg esp, eax'):
        y = Builder(rng); f = y.finish(t, [t])
        if t in ('pop esp',): f.prep.append(lambda c, r: c['m2'].__setitem__(slice(0x80, 0x84), struct.pack('<I', ESP0 - 4 * r.randrange(1, 8))))
        if t == 'xchg esp, eax': f.prep.append(lambda c, r: c['reg'].__setitem__(0, ESP0 - 4 * r.randrange(1, 8)))
        out.append(f)
    for t in ('mov esp, ebp', 'mov esp, esi', 'leave'):
        y = Builder(rng); f = y.finish(t, [t])
        f.prep.append(lambda c, r: (c['reg'].__setitem__(5, ESP0 - 4 * r.randrange(0, 12)), c['reg'].__setitem__(6, ESP0 - 4 * r.randrange(0, 12))))
        out.append(f)
    # xchg memory
    for bits in (8, 16, 32):
        for k in range(3):
            y = Builder(rng); m = y.memop(bits); r_ = y.reg(bits)[0]; t = f'xchg {m}, {r_}'; out.append(y.finish(t, [t]))
    # shld/shrd (32 bit)
    for mn in ('shld', 'shrd'):
        for how in ('imm', 'cl'):
            for k in range(6):
                y = Builder(rng, ('ecx',) if how == 'cl' else ())
                d, _ = y.reg(32); s_, _ = y.reg(32)
                if how == 'imm':
                    n = rng.choice((0, 1, 2, 4, 8, 16, 24, 31, 32, 3)); op = f'{mn} {d}, {s_}, {n}'; cfn = lambda c, n=n: n
                else:
                    op = f'{mn} {d}, {s_}, cl'; cfn = lambda c: c['reg'][1] & 0xff
                    y.force['ecx'] = lambda r: r.choice(POOL_COUNT)
                def mk(c, cfn=cfn):
                    n = cfn(c) & 31
                    if n == 0: return ALL_FLAGS
                    return (ALL_FLAGS if n == 1 else ALL_FLAGS & ~OF)
                out.append(y.finish(op, [op], mask=mk))
    return out
