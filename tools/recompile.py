"""PITFALL.EXE -> C static translator.

Usage: py -3 tools/recompile.py <PITFALL.EXE> <output folder>
Outputs:
  chunk_NNN.c   : chunks of ~CHUNK_SIZE instructions; each is `uint32_t P_NNN(uint32_t eip)`
  tables.c    : chunk ranges, import list, image info
  untranslated.txt : instructions that could not be translated (the program stops there at run time)

Model (src/runtime/cpu.h): registers `R`, memory `M` (game address = offset), lazy flags.
Jump inside a chunk -> goto; outside the chunk -> return the target address; indirect -> local `switch`, return if not found.
Hooks (tools/hooks.py): handwritten C functions (src/hooks/) called before the instruction at a given guest address.
"""
import sys, os, hashlib, collections
sys.path.insert(0, os.path.dirname(__file__))
from codemap import build_codemap
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG

CHUNK_SIZE = 1500

h = None; B = img = None; ins = {}; addresses = []; leader_set = set(); chunks = []; chunk_of = {}
hooks = {}   # guest address -> C function name; filled by prepare() from tools/hooks.py (empty for the tests)

def in_text(a): return h.T0 <= a < h.T1

def prepare(exe):
    """Parses the PE, builds the instruction map and the leaders (when called, not when imported)."""
    global h, B, img, ins, addresses, leader_set
    h = build_codemap(exe)
    B, img = h.B, h.img
    ins = h.ins
    addresses = sorted(ins)

    # ---------------- leaders ----------------
    leader_set = set([h.entry])
    for a in addresses:
        x = ins[a]; m = x.mnemonic; end = a + x.size
        if x.operands and x.operands[0].type == X86_OP_IMM and (m.startswith('j') or m == 'call' or m.startswith('loop')):
            t = x.operands[0].imm
            if t in ins: leader_set.add(t)
        if m == 'call' or (m.startswith('j') and m != 'jmp') or m.startswith('loop'):
            if end in ins: leader_set.add(end)
    for v in h.relocs.values():
        if v in ins: leader_set.add(v)
    for t, hs in h.tables.items():
        leader_set.update(v for v in hs if v in ins)
    leader_set.update(a for a in h.root_kind if a in ins)

    # ---------------- hooks ----------------
    # The hooked instruction and the one after it become leaders (labels): the hook may continue with either.
    from hooks import HOOKS
    hooks.clear()
    for a, fn in HOOKS.items():
        if a not in ins: raise SystemExit(f'hook {fn}: 0x{a:x} is not an instruction start')
        hooks[a] = fn
        leader_set.add(a)
        end = a + ins[a].size
        if end in ins: leader_set.add(end)

# ---------------- operands ----------------
R32N = {'eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi'}
R16N = {'ax': 'eax', 'cx': 'ecx', 'dx': 'edx', 'bx': 'ebx', 'sp': 'esp', 'bp': 'ebp', 'si': 'esi', 'di': 'edi'}
R8L = {'al': 'eax', 'cl': 'ecx', 'dl': 'edx', 'bl': 'ebx'}
R8H = {'ah': 'eax', 'ch': 'ecx', 'dh': 'edx', 'bh': 'ebx'}
MASK = {1: '0xffu', 2: '0xffffu', 4: '0xffffffffu'}

class Untranslatable(Exception): pass

def rn(x, r): return x.reg_name(r)

def reg_read(n):
    if n in R32N: return f'R.{n}'
    if n in R16N: return f'(R.{R16N[n]} & 0xffffu)'
    if n in R8L: return f'(R.{R8L[n]} & 0xffu)'
    if n in R8H: return f'((R.{R8H[n]} >> 8) & 0xffu)'
    raise Untranslatable('register ' + n)

def reg_write(n, v):
    if n in R32N: return f'R.{n} = (uint32_t)({v});'
    if n in R16N: return f'SET16(R.{R16N[n]}, {v});'
    if n in R8L: return f'SETLO(R.{R8L[n]}, {v});'
    if n in R8H: return f'SETHI(R.{R8H[n]}, {v});'
    raise Untranslatable('register ' + n)

def address_expr(x, op):
    m = op.mem; p = []
    if m.base: p.append(reg_read(rn(x, m.base)))
    if m.index:
        i = reg_read(rn(x, m.index))
        p.append(f'{i}*{m.scale}u' if m.scale != 1 else i)
    if m.disp or not p: p.append(f'0x{m.disp & 0xffffffff:x}u')
    e = ' + '.join(p)
    if m.segment and rn(x, m.segment) == 'fs': e = 'FS_BASE + ' + e
    elif m.segment and rn(x, m.segment) not in ('ds', 'ss', 'es', 'cs'): raise Untranslatable('segment')
    return f'(uint32_t)({e})'

def read_operand(x, op, ea=None):
    if op.type == X86_OP_REG: return reg_read(rn(x, op.reg))
    if op.type == X86_OP_IMM: return f'0x{op.imm & {1: 0xff, 2: 0xffff}.get(op.size, 0xffffffff):x}u'
    if op.type == X86_OP_MEM:
        a = ea or address_expr(x, op)
        return {1: f'R8({a})', 2: f'R16({a})', 4: f'R32({a})'}[op.size]
    raise Untranslatable('operand')

def write_operand(x, op, v, ea=None):
    if op.type == X86_OP_REG: return reg_write(rn(x, op.reg), v)
    if op.type == X86_OP_MEM:
        a = ea or address_expr(x, op)
        return {1: f'W8({a}, {v});', 2: f'W16({a}, {v});', 4: f'W32({a}, {v});'}[op.size]
    raise Untranslatable('write_operand')

def mem_target(x, op):
    """Compute the address once for read-modify-write."""
    if op.type == X86_OP_MEM: return [f'ad = {address_expr(x, op)};'], 'ad'
    return [], None

SCC = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t'}
JCC = {'jo': 'CC_O', 'jno': 'CC_NO', 'jb': 'CC_B', 'jae': 'CC_AE', 'je': 'CC_E', 'jne': 'CC_NE', 'jbe': 'CC_BE',
       'ja': 'CC_A', 'js': 'CC_S', 'jns': 'CC_NS', 'jp': 'CC_P', 'jnp': 'CC_NP', 'jl': 'CC_L', 'jge': 'CC_GE',
       'jle': 'CC_LE', 'jg': 'CC_G'}

def fused_condition(prefix, jcc, sz):
    """Fused condition for cmp/test + jcc (temporaries a, b, r are filled in)."""
    s = SCC[sz]; M_ = MASK[sz]; bit = sz * 8 - 1
    if prefix == 'cmp':
        return {'je': 'a == b', 'jne': 'a != b', 'jb': 'a < b', 'jae': 'a >= b', 'ja': 'a > b', 'jbe': 'a <= b',
                'jl': f'({s})a < ({s})b', 'jge': f'({s})a >= ({s})b', 'jg': f'({s})a > ({s})b', 'jle': f'({s})a <= ({s})b',
                'js': f'((r >> {bit}) & 1)', 'jns': f'!((r >> {bit}) & 1)'}.get(jcc)
    if prefix == 'test':
        return {'je': f'(r & {M_}) == 0', 'jne': f'(r & {M_}) != 0', 'js': f'((r >> {bit}) & 1)', 'jns': f'!((r >> {bit}) & 1)',
                'jl': f'((r >> {bit}) & 1)', 'jge': f'!((r >> {bit}) & 1)', 'jle': f'((r & {M_}) == 0 || ((r >> {bit}) & 1))',
                'jg': f'((r & {M_}) != 0 && !((r >> {bit}) & 1))', 'jb': '0', 'jae': '1', 'ja': f'(r & {M_}) != 0',
                'jbe': f'(r & {M_}) == 0'}.get(jcc)
    return None

def split_chunks():
    global chunks, chunk_of
    chunks = []; cur = []
    for i, a in enumerate(addresses):
        if cur and len(cur) >= CHUNK_SIZE and a in leader_set:
            chunks.append(cur); cur = []
        cur.append(a)
    if cur: chunks.append(cur)
    chunk_of = {}
    for k, p in enumerate(chunks):
        for a in p: chunk_of[a] = k
    # every chunk start and every address entered by fall-through must be in leader_set
    for p in chunks: leader_set.add(p[0])

untranslated = collections.Counter(); untranslated_example = {}

def jump_to(k, t):
    """Transfer control to t (from inside chunk k)."""
    if t in ins and chunk_of.get(t) == k and t in leader_set: return f'goto L{t:06x};'
    return f'return 0x{t:x}u;'

def translate_insn(k, x, next_info):
    """Returns the C lines for one instruction. next_info: (instruction, is_leader) or None - used for fusing."""
    m = x.mnemonic; ops = x.operands; a = x.address; end = a + x.size
    L = []
    if m.startswith('lock '): m = m[5:]
    rep = 0
    if m.startswith('rep '): rep = 2; m = m[4:]
    elif m.startswith('repne '): rep = 1; m = m[6:]
    elif m.startswith('repe '): rep = 2; m = m[5:]

    def sz0(): return ops[0].size

    if m == 'mov':
        L.append(write_operand(x, ops[0], read_operand(x, ops[1])))
    elif m == 'movzx':
        L.append(write_operand(x, ops[0], read_operand(x, ops[1])))
    elif m == 'movsx':
        L.append(write_operand(x, ops[0], f'(uint32_t)(int32_t)({SCC[ops[1].size]}){read_operand(x, ops[1])}'))
    elif m == 'lea':
        L.append(write_operand(x, ops[0], address_expr(x, ops[1]).replace('FS_BASE + ', '')))
    elif m in ('push', 'pop') and ops[0].type == X86_OP_REG and rn(x, ops[0].reg) in ('es', 'ds', 'ss', 'cs', 'fs', 'gs'):
        # Flat memory on Windows: segment registers are meaningless, only the stack balance is kept
        L.append('PUSH(0x23u);' if m == 'push' else '(void)POP();')
    elif m == 'push':
        if ops[0].size == 2: L += [f't = {read_operand(x, ops[0])};', 'PUSH16(t);']
        else: L += [f't = {read_operand(x, ops[0])};', 'PUSH(t);']
    elif m == 'pop':
        if ops[0].size == 2: L += ['t = POP16();', write_operand(x, ops[0], 't')]
        else:
            # pop [esp+x]: the address is computed AFTER the pop
            L += ['t = POP();', write_operand(x, ops[0], 't')]
    elif m == 'xchg':
        b1, ea1 = mem_target(x, ops[0]); L += b1
        if ops[1].type == X86_OP_MEM: b2, ea2 = [f'ad = {address_expr(x, ops[1])};'], 'ad'; L += b2
        else: ea2 = None
        L += [f'a = {read_operand(x, ops[0], ea1)};', f'b = {read_operand(x, ops[1], ea2)};', write_operand(x, ops[0], 'b', ea1), write_operand(x, ops[1], 'a', ea2)]
    elif m == 'bswap':
        r = reg_read(rn(x, ops[0].reg))
        L.append(reg_write(rn(x, ops[0].reg), f'(({r} >> 24) | (({r} >> 8) & 0xff00u) | (({r} << 8) & 0xff0000u) | ({r} << 24))'))
    elif m == 'cdq':
        L.append('R.edx = (uint32_t)((int32_t)R.eax >> 31);')
    elif m == 'cwde':
        L.append('R.eax = (uint32_t)(int32_t)(int16_t)R.eax;')
    elif m == 'cbw':
        L.append('SET16(R.eax, (uint32_t)(int32_t)(int8_t)R.eax);')
    elif m == 'cwd':
        L.append('SET16(R.edx, ((int16_t)R.eax < 0) ? 0xffff : 0);')
    elif m in ('add', 'sub', 'cmp', 'and', 'or', 'xor', 'test'):
        sz = sz0(); M_ = MASK[sz]
        b1, ea = mem_target(x, ops[0]); L += b1
        L.append(f'a = {read_operand(x, ops[0], ea)};')
        L.append(f'b = {read_operand(x, ops[1])};')
        opc = {'add': '+', 'sub': '-', 'cmp': '-', 'and': '&', 'or': '|', 'xor': '^', 'test': '&'}[m]
        if m == 'xor' and ops[0].type == X86_OP_REG and ops[1].type == X86_OP_REG and ops[0].reg == ops[1].reg:
            L = ['a = 0; b = 0;']
        L.append(f'r = (a {opc} b) & {M_};')
        fl = {'add': 'F_ADD', 'sub': 'F_SUB', 'cmp': 'F_SUB'}.get(m, 'F_LOGIC')
        L.append(f'FSET({fl}, {sz}, a, b, r);')
        if m not in ('cmp', 'test'): L.append(write_operand(x, ops[0], 'r', ea))
    elif m in ('adc', 'sbb'):
        sz = sz0(); M_ = MASK[sz]; bit = sz * 8 - 1
        b1, ea = mem_target(x, ops[0]); L += b1
        L += [f'a = {read_operand(x, ops[0], ea)};', f'b = {read_operand(x, ops[1])};', 't = CF_();']
        if m == 'adc':
            L += [f'q = (uint64_t)a + b + t;', f'r = (uint32_t)q & {M_};',
                  f'FEFL(r, {sz}, q > {M_}, (int)((((a ^ r) & (b ^ r)) >> {bit}) & 1));']
        else:
            L += [f'r = (a - b - t) & {M_};',
                  f'FEFL(r, {sz}, (uint64_t)a < (uint64_t)b + t, (int)((((a ^ b) & (a ^ r)) >> {bit}) & 1));']
        L.append(write_operand(x, ops[0], 'r', ea))
    elif m in ('inc', 'dec'):
        sz = sz0(); M_ = MASK[sz]
        b1, ea = mem_target(x, ops[0]); L += b1
        L += ['t = CF_();', f'a = {read_operand(x, ops[0], ea)};', f'r = (a {"+" if m == "inc" else "-"} 1) & {M_};',
              f'FSET({"F_INC" if m == "inc" else "F_DEC"}, {sz}, a, 1, r); R.fcf = t;', write_operand(x, ops[0], 'r', ea)]
    elif m == 'neg':
        sz = sz0(); M_ = MASK[sz]
        b1, ea = mem_target(x, ops[0]); L += b1
        L += [f'b = {read_operand(x, ops[0], ea)};', f'r = (0u - b) & {M_};', f'FSET(F_SUB, {sz}, 0, b, r);', write_operand(x, ops[0], 'r', ea)]
    elif m == 'not':
        sz = sz0()
        b1, ea = mem_target(x, ops[0]); L += b1
        L += [write_operand(x, ops[0], f'~{read_operand(x, ops[0], ea)} & {MASK[sz]}', ea)]
    elif m in ('shl', 'sal', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr'):
        sz = sz0(); fn = {'sal': 'shl'}.get(m, m)
        b1, ea = mem_target(x, ops[0]); L += b1
        c = read_operand(x, ops[1]) if len(ops) > 1 else '1u'
        L += [f'r = op_{fn}({read_operand(x, ops[0], ea)}, {c}, {sz});', write_operand(x, ops[0], 'r', ea)]
    elif m in ('shld', 'shrd'):
        b1, ea = mem_target(x, ops[0]); L += b1
        L += [f'r = op_{m}({read_operand(x, ops[0], ea)}, {read_operand(x, ops[1])}, {read_operand(x, ops[2])});', write_operand(x, ops[0], 'r', ea)]
    elif m == 'mul':
        L.append(f'op_mul1({read_operand(x, ops[0])}, {sz0()});')
    elif m == 'imul':
        if len(ops) == 1: L.append(f'op_imul1({read_operand(x, ops[0])}, {sz0()});')
        elif len(ops) == 2: L.append(write_operand(x, ops[0], f'op_imul2({read_operand(x, ops[0])}, {read_operand(x, ops[1])}, {sz0()})'))
        else: L.append(write_operand(x, ops[0], f'op_imul2({read_operand(x, ops[1])}, {read_operand(x, ops[2])}, {sz0()})'))
    elif m == 'div':
        L.append(f'op_div1({read_operand(x, ops[0])}, {sz0()});')
    elif m == 'idiv':
        L.append(f'op_idiv1({read_operand(x, ops[0])}, {sz0()});')
    elif m in ('bt', 'bts', 'btr', 'btc'):
        sz = sz0()
        b1, ea = mem_target(x, ops[0]); L += b1
        if ops[0].type == X86_OP_MEM and ops[1].type == X86_OP_REG:
            # bit string: the signed bit offset in the register spills into memory (address += (ofs >> log2(bits)) * size)
            sh = {2: 4, 4: 5}[sz]
            L += [f't = {read_operand(x, ops[1])};', f'ad += (uint32_t)(((int32_t)({SCC[sz]})t >> {sh}) * {sz});',
                  f'a = {read_operand(x, ops[0], "ad")};', f'b = t & {sz * 8 - 1}u;', f'op_bt(a, b, {sz});']
        else:
            L += [f'a = {read_operand(x, ops[0], ea)};', f'b = {read_operand(x, ops[1])} & {sz * 8 - 1}u;', f'op_bt(a, b, {sz});']
        if m == 'bts': L.append(write_operand(x, ops[0], 'a | (1u << b)', ea))
        if m == 'btr': L.append(write_operand(x, ops[0], 'a & ~(1u << b)', ea))
        if m == 'btc': L.append(write_operand(x, ops[0], 'a ^ (1u << b)', ea))
    elif m.startswith('set'):
        cc = 'j' + m[3:]
        cc = {'jz': 'je', 'jnz': 'jne', 'jc': 'jb', 'jnc': 'jae'}.get(cc, cc)
        L.append(write_operand(x, ops[0], f'({JCC[cc]} ? 1u : 0u)'))
    elif m == 'leave':
        L += ['R.esp = R.ebp;', 'R.ebp = POP();']
    elif m == 'pushfd':
        L.append('PUSH(flags_get() | (R.df << 10) | 0x202u);')   # IF=1: always set in user mode
    elif m == 'popfd':
        L += ['t = POP();', 'flags_set(t);', 'R.df = (t >> 10) & 1;']
    elif m == 'pushal':
        L += ['t = R.esp;', 'PUSH(R.eax); PUSH(R.ecx); PUSH(R.edx); PUSH(R.ebx); PUSH(t); PUSH(R.ebp); PUSH(R.esi); PUSH(R.edi);']
    elif m == 'popal':
        L += ['R.edi = POP(); R.esi = POP(); R.ebp = POP(); (void)POP(); R.ebx = POP(); R.edx = POP(); R.ecx = POP(); R.eax = POP();']
    elif m == 'sahf':
        L.append('flags_set((flags_get() & ~0xd5u) | ((R.eax >> 8) & 0xd5u));')
    elif m == 'lahf':
        L.append('SETHI(R.eax, (flags_get() & 0xd5u) | 2u);')
    elif m == 'clc': L.append('op_stc(0);')
    elif m == 'stc': L.append('op_stc(1);')
    elif m == 'cmc': L.append('op_cmc();')
    elif m == 'cld': L.append('R.df = 0;')
    elif m == 'std': L.append('R.df = 1;')
    elif m in ('nop', 'wait', 'fwait'): pass
    elif m in ('movsb', 'movsw', 'movsd', 'stosb', 'stosw', 'stosd', 'lodsb', 'lodsw', 'lodsd', 'scasb', 'scasw', 'scasd', 'cmpsb', 'cmpsw', 'cmpsd'):
        if m == 'movsd' and len(ops) == 2 and ops[0].type == X86_OP_REG: raise Untranslatable('sse movsd')
        sz = {'b': 1, 'w': 2, 'd': 4}[m[-1]]; base_name = m[:-1]
        if base_name == 'lods' and not rep and sz == 4:
            L.append('R.eax = R32(R.esi); R.esi += R.df ? (uint32_t)-4 : 4u;')
        else:
            if base_name in ('movs', 'stos', 'lods') and rep == 1: rep = 2
            L.append(f'str_{base_name}({sz}, {rep});')
    elif m in ('in', 'insb'):
        if m != 'in': raise Untranslatable(m)
        p = read_operand(x, ops[1]); sz = ops[0].size
        L.append(write_operand(x, ops[0], f'port_in({p}, {sz})'))
    elif m == 'out':
        L.append(f'port_out({read_operand(x, ops[0])}, {read_operand(x, ops[1])}, {ops[1].size});')
    elif m in ('int', 'int1', 'int3', 'hlt', 'into', 'ud2'):
        no = ops[0].imm if ops else {'int1': 1, 'int3': 3}.get(m, 0xff)
        L.append(f'cpu_interrupt({no}u, 0x{a:x}u); return 0x{end:x}u;')
        return L, False
    elif m.startswith('f'):
        L += translate_fpu(x, m, ops)
    # ---- control transfer ----
    elif m == 'jmp':
        op = ops[0]
        if op.type == X86_OP_IMM: L.append(jump_to(k, op.imm))
        else: L += [f'eip = {read_operand(x, op)};', 'goto D;']
        return L, False
    elif m in JCC or m in ('jecxz', 'jcxz', 'loop', 'loope', 'loopne'):
        t = ops[0].imm
        if m == 'jecxz': cond = 'R.ecx == 0'
        elif m == 'loop': L.append('R.ecx--;'); cond = 'R.ecx != 0'
        elif m == 'loope': L.append('R.ecx--;'); cond = 'R.ecx != 0 && CC_E'
        elif m == 'loopne': L.append('R.ecx--;'); cond = 'R.ecx != 0 && CC_NE'
        else: cond = JCC[m]
        L.append(f'if ({cond}) {jump_to(k, t)}')
        return L, True
    elif m == 'call':
        op = ops[0]
        if op.type == X86_OP_IMM:
            L += [f'PUSH(0x{end:x}u);', jump_to(k, op.imm)]
        else:
            L += [f'eip = {read_operand(x, op)};', f'PUSH(0x{end:x}u);', 'goto D;']
        return L, False
    elif m == 'ret':
        n = ops[0].imm if ops else 0
        L += ['eip = POP();'] + ([f'R.esp += {n}u;'] if n else []) + ['goto D;']
        return L, False
    else:
        raise Untranslatable(m)
    return L, True

def translate_fpu(x, m, ops):
    L = []
    def stn(op): return int(rn(x, op.reg)[3])  # 'st(3)' -> 3
    def mem_read(op):
        a = address_expr(x, op)
        return {4: f'(double)RF32({a})', 8: f'RF64({a})', 10: f'f80_read({a})'}[op.size]
    if m == 'fld':
        op = ops[0]
        if op.type == X86_OP_REG: L.append(f'{{ double v = ST({stn(op)}); FPUSH(v); }}')
        else: L.append(f'FPUSH({mem_read(op)});')
    elif m == 'fild':
        a = address_expr(x, ops[0])
        L.append(f'FPUSH((double){ {2: f"(int16_t)R16({a})", 4: f"(int32_t)R32({a})", 8: f"(int64_t)R64({a})"}[ops[0].size] });')
    elif m in ('fst', 'fstp'):
        op = ops[0]
        if op.type == X86_OP_REG: L.append(f'ST({stn(op)}) = ST(0);')
        else:
            a = address_expr(x, op)
            L.append({4: f'op_wf32({a}, ST(0));', 8: f'WF64({a}, ST(0));', 10: f'f80_write({a}, ST(0));'}[op.size])
        if m == 'fstp': L.append('(void)FPOP();')
    elif m in ('fist', 'fistp'):
        a = address_expr(x, ops[0])
        L.append({2: f'W16({a}, (uint32_t)fpu_store_int(ST(0), 16));', 4: f'W32({a}, (uint32_t)fpu_store_int(ST(0), 32));', 8: f'W64({a}, (uint64_t)fpu_store_int(ST(0), 64));'}[ops[0].size])
        if m == 'fistp': L.append('(void)FPOP();')
    elif m == 'fxch':
        # capstone: 'fxch st(i)' gives two operands (st(0), st(i)); operand-less 'fxch' = st(1)
        i = stn(ops[-1]) if ops else 1
        L.append(f'{{ double v = ST(0); ST(0) = ST({i}); ST({i}) = v; }}')
    elif m.rstrip('p') in ('fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr'):
        base_name = m.rstrip('p') if m not in ('fsubrp', 'fdivrp') else m[:-1]
        pop = m.endswith('p') and m not in ('fsubr', 'fdivr')
        def apply_op(d, s):
            return {'fadd': f'{d} + {s}', 'fsub': f'{d} - {s}', 'fsubr': f'{s} - {d}', 'fmul': f'{d} * {s}',
                    'fdiv': f'{d} / {s}', 'fdivr': f'{s} / {d}'}[base_name]
        if not ops:
            L.append(f'ST(1) = {apply_op("ST(1)", "ST(0)")}; (void)FPOP();')
        elif len(ops) == 1 and ops[0].type == X86_OP_MEM:
            L.append(f'ST(0) = {apply_op("ST(0)", mem_read(ops[0]))};')
        elif len(ops) == 1:
            i = stn(ops[0])
            if pop: L.append(f'ST({i}) = {apply_op(f"ST({i})", "ST(0)")}; (void)FPOP();')
            else: L.append(f'ST(0) = {apply_op("ST(0)", f"ST({i})")};')
        else:
            d, s = stn(ops[0]), stn(ops[1])
            L.append(f'ST({d}) = {apply_op(f"ST({d})", f"ST({s})")};')
            if pop: L.append('(void)FPOP();')
    elif m in ('fiadd', 'fimul', 'fisub', 'fisubr', 'fidiv', 'fidivr'):
        a = address_expr(x, ops[0]); v = {2: f'(double)(int16_t)R16({a})', 4: f'(double)(int32_t)R32({a})'}[ops[0].size]
        L.append({'fiadd': f'ST(0) = ST(0) + {v};', 'fimul': f'ST(0) = ST(0) * {v};', 'fisub': f'ST(0) = ST(0) - {v};',
                  'fisubr': f'ST(0) = {v} - ST(0);', 'fidiv': f'ST(0) = ST(0) / {v};', 'fidivr': f'ST(0) = {v} / ST(0);'}[m])
    elif m in ('fcom', 'fcomp', 'fcompp', 'fucom', 'fucomp', 'fucompp'):
        if not ops: s = 'ST(1)'
        elif ops[0].type == X86_OP_REG: s = f'ST({stn(ops[0])})'
        else: s = mem_read(ops[0])
        L.append(f'fpu_compare(ST(0), {s});')
        if m.endswith('pp'): L.append('(void)FPOP(); (void)FPOP();')
        elif m.endswith('p'): L.append('(void)FPOP();')
    elif m == 'fnstsw':
        v = '(uint32_t)((R.fsw & ~0x3800u) | ((R.top & 7) << 11))'
        if ops[0].type == X86_OP_REG: L.append(reg_write(rn(x, ops[0].reg), v))
        else: L.append(f'W16({address_expr(x, ops[0])}, {v});')
    elif m == 'fnstcw': L.append(f'W16({address_expr(x, ops[0])}, R.fcw);')
    elif m == 'fldcw': L.append(f'R.fcw = R16({address_expr(x, ops[0])});')
    elif m in ('fprem', 'fprem1'): L.append(f'fpu_prem({1 if m == "fprem1" else 0});')
    elif m == 'fnstenv': L.append(f'fpu_store_env({address_expr(x, ops[0])});')
    elif m == 'fldenv': L.append(f'fpu_load_env({address_expr(x, ops[0])});')
    elif m == 'fchs': L.append('ST(0) = -ST(0);')
    elif m == 'fabs': L.append('ST(0) = fabs(ST(0));')
    elif m == 'fsqrt': L.append('ST(0) = sqrt(ST(0));')
    elif m == 'fld1': L.append('FPUSH(1.0);')
    elif m == 'fldz': L.append('FPUSH(0.0);')
    elif m == 'frndint': L.append('ST(0) = fpu_round(ST(0));')
    elif m in ('fninit', 'finit'): L.append('R.top = 0; R.fsw = 0; R.fcw = 0x37f;')
    elif m in ('fnclex', 'fclex'): L.append('R.fsw &= 0x7f00u;')
    else:
        raise Untranslatable(m)
    return L

# ---------------- code generation ----------------
def c_escape(s): return s.replace('*/', '* /').replace('\\', '/')

error_count = 0

def write_chunk(f, k, p):
    """Writes the C text of one chunk to file f (shared by generation and testing)."""
    global error_count
    skip = set()
    f.write('/* Auto-generated by tools/recompile.py - do not edit by hand. */\n#include "../src/runtime/ops.h"\n\n')
    chunk_hooks = sorted(set(hooks[a] for a in p if a in hooks))
    for fn in chunk_hooks: f.write(f'uint32_t {fn}(uint32_t eip);   /* src/hooks */\n')
    if chunk_hooks: f.write('\n')
    f.write(f'uint32_t P_{k:03d}(uint32_t eip) {{\n')
    f.write('    uint32_t ad = 0, a = 0, b = 0, r = 0, t = 0; uint64_t q = 0;\n')
    f.write('    (void)ad; (void)a; (void)b; (void)r; (void)t; (void)q;\n')
    f.write('D:\n    switch (eip) {\n')
    for a in p:
        if a in leader_set: f.write(f'    case 0x{a:x}u: goto L{a:06x};\n')
    f.write('    default: return eip;\n    }\n')
    for j, a in enumerate(p):
        x = ins[a]
        if a in leader_set: f.write(f'L{a:06x}:\n')
        f.write(f'    /* {a:06x}: {c_escape(x.mnemonic)} {c_escape(x.op_str)} */\n')
        if a in hooks:
            # 0 = run this instruction, 1 = skip it, anything else = continue at that guest address
            f.write(f'    t = {hooks[a]}(0x{a:x}u); if (t == 1u) {{ {jump_to(k, a + x.size)} }} else if (t) {{ eip = t; goto D; }}\n')
        if a in skip:
            fallthrough = True   # condition was fused with the previous instruction
        else:
            try:
                L, fallthrough = translate_insn(k, x, None)
            except Untranslatable as e:
                untranslated[x.mnemonic + ' ' + str(e)] += 1; untranslated_example.setdefault(x.mnemonic + ' ' + str(e), a); error_count += 1
                L, fallthrough = [f'untranslated(0x{a:x}u, "{c_escape(x.mnemonic + " " + x.op_str)}"); return 0x{a:x}u;'], False
            # fusing: cmp/test immediately followed by a non-leader jcc
            if x.mnemonic in ('cmp', 'test') and j + 1 < len(p) and p[j + 1] == a + x.size and p[j + 1] not in leader_set:
                y = ins[p[j + 1]]
                if y.mnemonic in JCC:
                    cond = fused_condition(x.mnemonic, y.mnemonic, x.operands[0].size)
                    if cond:
                        L = L + [f'if ({cond}) {jump_to(k, y.operands[0].imm)}  /* {y.mnemonic} */']
                        skip.add(p[j + 1])
            for line_ in L: f.write('    ' + line_ + '\n')
        # Fall-through always goes to the instruction's OWN end address: if the next decoded instruction is not that
        # (end of chunk, a gap or an overlapping bogus decode) emit an explicit jump. (0x4300e0 bug, 18.12)
        if fallthrough and (j == len(p) - 1 or p[j + 1] != a + x.size):
            f.write(f'    {jump_to(k, a + x.size)}\n')
    f.write('}\n')


def generate(exe, out):
    os.makedirs(out, exist_ok=True)
    prepare(exe); split_chunks()
    for k, p in enumerate(chunks):
        with open(os.path.join(out, f'chunk_{k:03d}.c'), 'w', encoding='utf-8', newline='\n') as f:
            write_chunk(f, k, p)
    # ---- tables.c ----
    with open(os.path.join(out, 'tables.c'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('/* Auto-generated by tools/recompile.py */\n#include "../src/runtime/tables.h"\n\n')
        for k in range(len(chunks)): f.write(f'uint32_t P_{k:03d}(uint32_t);\n')
        f.write('\nconst Chunk CHUNKS[] = {\n')
        for k, p in enumerate(chunks):
            x = ins[p[-1]]
            f.write(f'    {{0x{p[0]:x}u, 0x{p[-1] + x.size:x}u, P_{k:03d}}},\n')
        f.write('};\nconst int CHUNK_COUNT = %d;\n\n' % len(chunks))
        f.write('const Import IMPORTS[] = {\n')
        for address, (dll, name_) in sorted(h.iat.items()):
            f.write(f'    {{0x{address:x}u, "{dll}", "{name_}"}},\n')
        f.write('};\nconst int IMPORT_COUNT = %d;\n\n' % len(h.iat))
        sha = hashlib.sha256(open(exe, 'rb').read()).hexdigest()
        f.write(f'const char EXE_SHA256[] = "{sha}";\n')
        f.write(f'const uint32_t ENTRY_POINT = 0x{h.entry:x}u;\n')

    with open(os.path.join(out, 'untranslated.txt'), 'w', encoding='utf-8') as f:
        for key_, n in untranslated.most_common(): f.write(f'{n:6d} {key_}  example 0x{untranslated_example[key_]:x}\n')
    print('chunks:', len(chunks), 'instructions:', len(addresses), 'leaders:', len(leader_set), 'untranslatable:', error_count)
    for key_, n in untranslated.most_common(20): print('  ', n, key_, hex(untranslated_example[key_]))


if __name__ == "__main__":
    generate(sys.argv[1], sys.argv[2])

