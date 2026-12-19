"""Recursively disassembles PITFALL.EXE (adapted from the DX-Ball tool) and extracts the functions and the call graph.

Usage: py -3 -I tools/function_map.py <PITFALL.EXE> <output folder>
Outputs:
  functions.txt  : for every function: address, size, callees, APIs used and embedded strings
  disasm/<address>.asm : the disassembly of every function (labelled)
"""
import sys, os, struct, collections
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone.x86 import X86_OP_IMM, X86_OP_MEM

exe, out = sys.argv[1], sys.argv[2]
os.makedirs(os.path.join(out, 'disasm'), exist_ok=True)
pe = pefile.PE(exe)
BASE = pe.OPTIONAL_HEADER.ImageBase
img = pe.get_memory_mapped_image()
text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
T0 = BASE + text.VirtualAddress
T1 = T0 + text.Misc_VirtualSize

def in_text(a): return T0 <= a < T1
def in_img(a): return BASE <= a < BASE + len(img)

# Import table: IAT address -> "DLL!function"
iat = {}
for e in pe.DIRECTORY_ENTRY_IMPORT:
    for i in e.imports:
        iat[i.address] = e.dll.decode().split('.')[0].upper() + '!' + (i.name.decode() if i.name else f'#{i.ordinal}')

def cstr(a, mx=80):
    """Returns the printable C string at address a, if there is one."""
    if not in_img(a) or in_text(a): return None
    o = a - BASE; b = img[o:o + mx + 1]
    n = b.find(b'\0')
    if n < 4: return None
    s = b[:n]
    if all(32 <= c < 127 or c in (9, 10, 13) for c in s): return s.decode()
    return None

md = Cs(CS_ARCH_X86, CS_MODE_32); md.detail = True

funcs = {}          # start -> info
queue = [BASE + pe.OPTIONAL_HEADER.AddressOfEntryPoint]
# a function-pointer table inside .data is also a root
_d = next(s for s in pe.sections if s.Name.startswith(b'.data'))
for _o in range(_d.VirtualAddress, _d.VirtualAddress + _d.SizeOfRawData - 3, 4):
    _v = struct.unpack_from('<I', img, _o)[0]
    if in_text(_v) and _v not in queue: queue.append(_v)
# Relocation records: every absolute address pointing into .text (a function pointer) is a root
if hasattr(pe, 'DIRECTORY_ENTRY_BASERELOC'):
    for _b in pe.DIRECTORY_ENTRY_BASERELOC:
        for _e in _b.entries:
            if _e.type != 3: continue
            _o = _e.rva
            if text.VirtualAddress <= _o < text.VirtualAddress + text.Misc_VirtualSize: continue  # not inside code (calls/constants), only pointers inside data
            _v = struct.unpack_from('<I', img, _o)[0]
            if in_text(_v) and _v not in queue: queue.append(_v)
seen_fn = set(queue)

def jumptable(insn, blk_insns):
    """Resolves a switch table of the form jmp dword ptr [reg*4 + table]."""
    op = insn.operands[0]
    if op.type != X86_OP_MEM or op.mem.scale != 4 or op.mem.base != 0 or not in_img(op.mem.disp) or in_text(op.mem.disp) and False:
        return []
    t = op.mem.disp; targets = []
    for k in range(256):
        o = t - BASE + 4 * k
        if o + 4 > len(img): break
        v = struct.unpack_from('<I', img, o)[0]
        if not in_text(v): break
        targets.append(v)
    return targets

STARTS = set()   # known function starts: a jump to one of them is a tail call

def far_entry(src, t):
    """A far jump target that is 16-byte aligned and preceded by ret/padding is a separate function."""
    if not in_text(t) or t % 16 or abs(t - src) < 0x100: return False
    o = t - BASE
    return img[o - 1] in (0xC3, 0x90, 0xCC) or img[o - 3] == 0xC2

def analyze(start):
    blocks = set(); todo = [start]; insns = {}
    calls = set(); apis = set(); strs = set(); datarefs = set()
    while todo:
        a = todo.pop()
        if a in insns or not in_text(a): continue
        o = a - BASE
        for insn in md.disasm(bytes(img[o:o + 0x4000]), a):
            if insn.address in insns: break
            insns[insn.address] = insn
            m = insn.mnemonic
            for op in insn.operands:
                v = op.imm if op.type == X86_OP_IMM else (op.mem.disp if op.type == X86_OP_MEM and op.mem.base == 0 else None)
                if v is None: continue
                v &= 0xffffffff
                if v in iat: apis.add(iat[v])
                else:
                    s = cstr(v)
                    if s: strs.add((v, s))
                    elif in_img(v) and not in_text(v) and v >= T1: datarefs.add(v)
                    elif op.type == X86_OP_IMM and in_text(v) and m in ('push', 'mov'):
                        calls.add(v)  # possible callback (WindowProc etc.)
            if m == 'call':
                op = insn.operands[0]
                if op.type == X86_OP_IMM and in_text(op.imm): calls.add(op.imm)
            if m == 'jmp' or (m.startswith('j') and m != 'jmp'):
                op = insn.operands[0]
                if op.type == X86_OP_IMM:
                    if (op.imm in STARTS or (m == 'jmp' and far_entry(insn.address, op.imm))) and op.imm != start:
                        calls.add(op.imm)          # tail call: do not follow
                    else:
                        todo.append(op.imm)
                elif m == 'jmp':
                    for t in jumptable(insn, insns):
                        if (t in STARTS or far_entry(insn.address, t)) and t != start: calls.add(t)
                        else: todo.append(t)
                if m == 'jmp': break
            if m in ('ret', 'retn', 'int3', 'hlt'): break
            if m == 'call' and insn.operands[0].type == X86_OP_MEM and iat.get(insn.operands[0].mem.disp, '').endswith(('ExitProcess', 'RtlUnwind_', 'TerminateProcess')):
                break
    return insns, calls, apis, strs, datarefs

while queue:
    f = queue.pop()
    insns, calls, apis, strs, datarefs = analyze(f)
    funcs[f] = dict(insns=insns, calls=calls, apis=apis, strs=strs, datarefs=datarefs)
    for c in calls:
        if c not in seen_fn: seen_fn.add(c); queue.append(c)

# Unreachable code: search for the function prologue pattern (push ebp; mov ebp,esp or sub esp) and add it
covered = set()
for f in funcs.values(): covered.update(f['insns'])
raw = bytes(img[T0 - BASE:T1 - BASE])
added = True
while added:
    added = False
    for k in range(len(raw) - 3):
        a = T0 + k
        if a in covered or a in funcs: continue
        if raw[k:k + 3] == b'\x55\x8b\xec' and (k == 0 or raw[k - 1] in (0xc3, 0xcc, 0x90) or raw[k - 3] == 0xc2):
            insns, calls, apis, strs, datarefs = analyze(a)
            funcs[a] = dict(insns=insns, calls=calls, apis=apis, strs=strs, datarefs=datarefs, scanned=True)
            covered.update(insns); added = True
            for c in calls:
                if c not in funcs:
                    i2 = analyze(c); funcs[c] = dict(insns=i2[0], calls=i2[1], apis=i2[2], strs=i2[3], datarefs=i2[4]); covered.update(i2[0])

# Second pass: re-analyse now that all function starts are known (separates tail calls)
for rnd in range(4):
    STARTS = set(funcs)
    new = {}
    for f in sorted(funcs):
        insns, calls, apis, strs, datarefs = analyze(f)
        new[f] = dict(insns=insns, calls=calls, apis=apis, strs=strs, datarefs=datarefs, scanned=funcs[f].get('scanned'))
        for c in calls:
            if c not in funcs and c not in new and in_text(c):
                i2 = analyze(c); new[c] = dict(insns=i2[0], calls=i2[1], apis=i2[2], strs=i2[3], datarefs=i2[4])
    changed = set(new) != set(funcs)
    funcs = new
    if not changed: break

callers = collections.defaultdict(set)
for f, i in funcs.items():
    for c in i['calls']: callers[c].add(f)

with open(os.path.join(out, 'functions.txt'), 'w', encoding='utf-8') as fo:
    for f in sorted(funcs):
        i = funcs[f]; n = sum(x.size for x in i['insns'].values())
        fo.write(f"\n=== sub_{f:06x}  size={n}  insns={len(i['insns'])}  callers={len(callers[f])}{'  (found by scan)' if i.get('scanned') else ''}\n")
        if i['calls']: fo.write('  calls: ' + ' '.join(f'sub_{c:06x}' for c in sorted(i['calls'])) + '\n')
        if i['apis']: fo.write('  api: ' + ' '.join(sorted(i['apis'])) + '\n')
        for a, s in sorted(i['strs']): fo.write(f'  string {a:06x}: {s!r}\n')
        if i['datarefs']: fo.write('  data: ' + ' '.join(f'{d:06x}' for d in sorted(i['datarefs'])[:24]) + (' ...' if len(i['datarefs']) > 24 else '') + '\n')
        with open(os.path.join(out, 'disasm', f'sub_{f:06x}.asm'), 'w', encoding='utf-8') as fa:
            for a in sorted(i['insns']):
                x = i['insns'][a]; extra = ''
                for op in x.operands:
                    v = op.imm if op.type == X86_OP_IMM else (op.mem.disp if op.type == X86_OP_MEM and op.mem.base == 0 else None)
                    if v is None: continue
                    v &= 0xffffffff
                    if v in iat: extra += '  ; ' + iat[v]
                    elif v in funcs: extra += f'  ; sub_{v:06x}'
                    else:
                        s = cstr(v)
                        if s: extra += f'  ; {s[:60]!r}'
                fa.write(f'{a:06x}  {x.mnemonic:6s} {x.op_str}{extra}\n')

tot = sum(sum(x.size for x in i['insns'].values()) for i in funcs.values())
print(f'functions: {len(funcs)}  bytes covered: {tot} / {T1 - T0}')
