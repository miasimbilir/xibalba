"""Tested instruction "forms" (core asm text + input generation + flag mask).

Each Form: MASM text (core), effective-address info if there is a memory operand, input preparer (prepare),
flag mask to compare (undefined flags excluded) and x87 depth."""
import random, struct
from values import val, POOL32, POOL_COUNT, imm_pool, M32

ADR_W1, ADR_W2, ADR_CC = 0x08001000, 0x08002f80, 0x08000f00
ESP0 = 0x08003000
CF, PF, AF, ZF, SF, DF, OF = 0x1, 0x4, 0x10, 0x40, 0x80, 0x400, 0x800
ALL_FLAGS = CF | PF | ZF | SF | OF | DF           # AF is never compared (the lazy flag model does not produce AF)
COUNTED_FLAGS = CF | PF | ZF | SF | OF
CC_NAMES = ['o', 'no', 'b', 'ae', 'e', 'ne', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']
R32 = ['eax', 'ecx', 'edx', 'ebx', 'ebp', 'esi', 'edi']
R16 = {'eax': 'ax', 'ecx': 'cx', 'edx': 'dx', 'ebx': 'bx', 'ebp': 'bp', 'esi': 'si', 'edi': 'di'}
R8 = {'eax': ('al', 'ah'), 'ecx': ('cl', 'ch'), 'edx': ('dl', 'dh'), 'ebx': ('bl', 'bh')}
REG_INDEX = {'eax': 0, 'ecx': 1, 'edx': 2, 'ebx': 3, 'esp': 4, 'ebp': 5, 'esi': 6, 'edi': 7}
PTR = {8: 'byte ptr', 16: 'word ptr', 32: 'dword ptr', 64: 'qword ptr', 80: 'tbyte ptr'}

class Form:
    def __init__(s, name, core, **kw):
        s.name = name; s.core = core
        s.n_in = 0; s.n_out = 0
        s.mask = ALL_FLAGS                 # int or callable(c)->int ; c['reg'] holds the input registers
        s.prep = []                  # prepare(c, rng) hooks
        s.filt = None
        s.regmask = {}               # register name -> mask (default: all bits)
        s.mmask = {}                 # ('m1'|'m2', ofs) -> byte mask
        s.fsw_mask = 0               # x87 status word comparison mask
        s.df_rand = False
        s.is_x87 = False                 # is this an x87 form
        s.fcw_rand = False
        s.st_cmp = 0                 # number of st registers to compare
        s.klass = ''
        s.__dict__.update(kw)
    def mask_of(s, c):
        return s.mask(c) if callable(s.mask) else s.mask

# ---------- helpers ----------
def rname(u, bits, hi=False):
    if bits == 32: return u
    if bits == 16: return R16[u]
    return R8[u][1 if hi else 0]

class Builder:
    """Builds one instruction instance (picks registers / memory / immediates)."""
    def __init__(s, rng, reserved=()):
        s.rng = rng; s.used = set(reserved); s.prep = []; s.force = {}; s.text = []
        s.mem = None
    def reg(s, bits, same_as=None, avoid_hi=False):
        rng = s.rng
        if same_as is not None:
            u, hi = same_as
            return rname(u, bits, hi), (u, hi)
        cand = [u for u in (R8 if bits == 8 else R32) if u not in s.used]
        u = rng.choice(cand); s.used.add(u)
        hi = bits == 8 and rng.random() < 0.4
        return rname(u, bits, hi), (u, hi)
    def memop(s, bits, win=1, kind=None):
        rng = s.rng
        k = kind or rng.choice(['b', 'bd', 'bid', 'bid', 'abs', 'bi'])
        if bits == 80: pass
        pre = PTR[bits] + ' '
        size = max(bits // 8, 1)
        if win == 2:
            d = rng.randrange(-64, 56)
            s.mem = dict(win=2, base=None, idx=None, size=size, esp=d)
            return f'{pre}[esp{d:+d}]'
        if k == 'abs':
            off = rng.randrange(0, 64 - size + 1)
            s.mem = dict(win=1, base=None, idx=None, size=size, abs=off)
            return f'{pre}ds:[{ADR_W1 + off:08x}h]'
        def free_regs():
            free = [u for u in R32 if u not in s.used]
            # Keep at least one byte-addressable register (eax/ecx/edx/ebx) free for a later 8-bit operand;
            # otherwise Builder.reg(8) would have an empty candidate list (crashed with seed 5).
            if sum(1 for u in R8 if u not in s.used) <= 1:
                free = [u for u in free if u not in R8]
            preferred = [u for u in free if u in ('esi', 'edi', 'ebp')]
            return preferred if preferred and rng.random() < 0.85 else free
        b = rng.choice(free_regs()); s.used.add(b)
        disp = rng.randrange(-12, 13) if k != 'b' else 0
        if k in ('bid', 'bi'):
            i = rng.choice(free_regs()); s.used.add(i); sc = rng.choice((1, 2, 4, 8))
            if k == 'bi': disp = 0
            s.mem = dict(win=1, base=b, idx=i, scale=sc, disp=disp, size=size)
            t = f'[{b}+{i}*{sc}' + (f'{disp:+d}' if disp else '') + ']'
        else:
            s.mem = dict(win=1, base=b, idx=None, scale=1, disp=disp, size=size)
            t = f'[{b}' + (f'{disp:+d}' if disp else '') + ']'
        return pre + t
    def imm(s, bits, signed8=False):
        v = imm_pool(s.rng, bits, signed8)
        return v
    def finish(s, name, core, **kw):
        f = Form(name, core, **kw)
        mem = s.mem; force = dict(s.force); preps = list(s.prep)
        def prepare(c, rng):
            # base: register values
            c['reg'] = [val(rng) for _ in range(8)]
            c['reg'][4] = ESP0
            c['efl'] = 2 | (rng.getrandbits(1) * CF) | (rng.getrandbits(1) * PF) | (rng.getrandbits(1) * AF) | (rng.getrandbits(1) * ZF) \
                | (rng.getrandbits(1) * SF) | (rng.getrandbits(1) * OF) | ((rng.getrandbits(1) * DF) if f.df_rand else 0)
            c['m1'] = bytearray(); c['m2'] = bytearray()
            for _ in range(16): c['m1'] += struct.pack('<I', val(rng))
            for _ in range(48): c['m2'] += struct.pack('<I', val(rng))
            c['eff'] = None
            if mem is not None:
                size = mem['size']
                if mem['win'] == 2:
                    c['eff'] = ESP0 + mem['esp'] - ADR_W2; c['effw'] = 2
                elif mem.get('abs') is not None:
                    c['eff'] = mem['abs']; c['effw'] = 1
                else:
                    sz = size
                    eff = rng.randrange(0, 64 - sz + 1)
                    if rng.random() < 0.5 and sz in (2, 4): eff &= ~(sz - 1)
                    iv = rng.choice((0, 1, 2, 3, 4)) if mem['idx'] else 0
                    bv = (ADR_W1 + eff - iv * mem['scale'] - mem['disp']) & M32
                    c['reg'][REG_INDEX[mem['base']]] = bv
                    if mem['idx']: c['reg'][REG_INDEX[mem['idx']]] = iv
                    c['eff'] = eff; c['effw'] = 1
            for r, fn in force.items(): c['reg'][REG_INDEX[r]] = fn(rng)
            for p in preps: p(c, rng)
        f.prep = [prepare]
        f.mem = mem
        return f

def poke_bytes(c, w, ofs, nbytes, value):
    """Write nbytes of value (little endian) into c['m1'/'m2'] starting at ofs."""
    b = c[w]
    for i in range(nbytes): b[ofs + i] = (value >> (8 * i)) & 0xff

def read_mem(c, nbytes):
    b = c['m1'] if c['effw'] == 1 else c['m2']
    return int.from_bytes(b[c['eff']:c['eff'] + nbytes], 'little')

def write_mem(c, nbytes, v):
    w = 'm1' if c['effw'] == 1 else 'm2'
    poke_bytes(c, w, c['eff'], nbytes, v & ((1 << (8 * nbytes)) - 1))

def msk(bits): return (1 << bits) - 1

# sub-register read/write on the register array (Python side)
def getreg(c, u, bits, hi=False):
    v = c['reg'][REG_INDEX[u]]
    if bits == 32: return v
    if bits == 16: return v & 0xffff
    return (v >> 8) & 0xff if hi else v & 0xff
def setreg(c, u, bits, hi, x):
    i = REG_INDEX[u]; v = c['reg'][i]
    if bits == 32: c['reg'][i] = x & M32
    elif bits == 16: c['reg'][i] = (v & 0xffff0000) | (x & 0xffff)
    elif hi: c['reg'][i] = (v & 0xffff00ff) | ((x & 0xff) << 8)
    else: c['reg'][i] = (v & 0xffffff00) | (x & 0xff)

def near_value(rng, value, bits):
    return (value + rng.choice((0, 0, 0, 1, -1, 2))) & msk(bits)
