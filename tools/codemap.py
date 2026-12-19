"""Instruction-level code map for PITFALL.EXE.

Roots: the entry point + the relocation targets that point into .text.
Recursive descent; a `jmp [reg*4+T]` table is marked as data_bytes and its entries become roots.
This is the only source the translator (recompile.py) uses.

Usage (module):  from codemap import build_codemap;  h = build_codemap(exe_path)
Usage (CLI):     py -3 tools/codemap.py <PITFALL.EXE>   -> prints a summary
"""
import sys, struct, collections
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG

class CodeMap:
    pass

def build_codemap(exe):
    pe = pefile.PE(exe)
    B = pe.OPTIONAL_HEADER.ImageBase
    img = bytes(pe.get_memory_mapped_image())
    text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
    T0 = B + text.VirtualAddress; T1 = T0 + text.Misc_VirtualSize
    in_text = lambda a: T0 <= a < T1

    iat = {}
    for e in pe.DIRECTORY_ENTRY_IMPORT:
        for i in e.imports:
            iat[i.address] = (e.dll.decode().split('.')[0].upper(), i.name.decode() if i.name else f'#{i.ordinal}')

    relocs = {}   # location -> value
    for b in pe.DIRECTORY_ENTRY_BASERELOC:
        for e in b.entries:
            if e.type == 3:
                relocs[B + e.rva] = struct.unpack_from('<I', img, e.rva)[0]

    md = Cs(CS_ARCH_X86, CS_MODE_32); md.detail = True
    ins = {}            # address -> capstone instruction
    covered = {}         # byte address -> start of the instruction containing that byte
    tables = {}       # table address -> [targets]
    data_bytes = set()        # bytes inside .text that are data (jump tables)
    leaders = set()    # block starts
    errors = []
    root_kind = {}

    def read_table(t):
        h = []
        k = 0
        while True:
            a = t + 4 * k
            if a in relocs and in_text(relocs[a]) and (k == 0 or a not in ins):
                h.append(relocs[a]); k += 1
            else:
                break
        return h

    def disassemble_from(start):
        queue = [start]
        while queue:
            a = queue.pop()
            if a in ins or not in_text(a): continue
            leaders.add(a)
            while True:
                if a in ins: leaders.add(a); break
                if a in data_bytes: errors.append(('data_entry', a)); break
                o = a - B
                x = next(md.disasm(img[o:o + 16], a), None)
                if x is None: errors.append(('undecodable', a)); break
                # spills into the middle of another instruction: this path is bogus (data) - stop
                if any(covered.get(a + d, a + d) != a + d or (d and a + d in ins) for d in range(x.size)):
                    errors.append(('overlap', a)); break
                ins[a] = x
                for d in range(x.size): covered[a + d] = a
                m = x.mnemonic
                end = a + x.size
                if m == 'call':
                    op = x.operands[0]
                    if op.type == X86_OP_IMM and in_text(op.imm):
                        queue.append(op.imm)
                    leaders.add(end)  # return address
                    a = end; continue
                if m.startswith('j') or m.startswith('loop'):
                    op = x.operands[0]
                    if op.type == X86_OP_IMM:
                        queue.append(op.imm)
                        if m == 'jmp': break
                        leaders.add(end); a = end; continue
                    # indirect jump
                    if op.type == X86_OP_MEM and op.mem.scale == 4 and op.mem.base == 0 and op.mem.index != 0:
                        t = op.mem.disp & 0xffffffff
                        if t not in tables:
                            h = read_table(t); tables[t] = h
                            for k in range(len(h) * 4): data_bytes.add(t + k)
                            queue.extend(h)
                    break
                if m in ('ret', 'retf', 'hlt', 'int3', 'ud2'): break
                if m == 'call' or m == 'jmp': break
                a = end

    entry = B + pe.OPTIONAL_HEADER.AddressOfEntryPoint
    disassemble_from(entry); root_kind[entry] = 'entry'
    # Reloc roots: first those in data sections (function pointers, scripts), then immediates inside code
    tried = set()
    embedded_strings = {}
    SUSPICIOUS = {'in', 'out', 'insb', 'insw', 'insd', 'outsb', 'outsw', 'outsd', 'sti', 'cli', 'int1', 'int', 'into',
               'arpl', 'hlt', 'aaa', 'aas', 'daa', 'das', 'aam', 'aad', 'bound', 'les', 'lds', 'salc', 'iretd', 'retf',
               'lcall', 'ljmp', 'cvtdq2ps', 'loopne', 'loope', 'wait', 'pushal', 'popal', 'pushfd', 'popfd', 'sahf', 'lahf', 'enter', 'xlatb'}
    def looks_like_code(v):
        """Is a reloc root likely to be data? Decode linearly up to the first unconditional transfer; suspicious instructions or errors -> invalid."""
        a = v
        if img[v - B] == 0 and img[v - B + 1] == 0: return False      # 00 00 = 'add [eax], al' -> data
        if covered.get(v, v) != v: return False                          # the middle of a known instruction
        for _ in range(48):
            if a in ins: return True
            if a in data_bytes: return False
            if covered.get(a, a) != a: return False
            x = next(md.disasm(img[a - B:a - B + 16], a), None)
            if x is None: return False
            m = x.mnemonic
            if m in SUSPICIOUS or m.startswith('f') and False: return False
            if m in ('ret', 'jmp'): return True
            if m.startswith('j') and x.operands[0].type == X86_OP_IMM and not in_text(x.operands[0].imm): return False
            if any(covered.get(a + d, a + d) != a + d for d in range(1, x.size)): return False
            if m == 'call' and x.operands[0].type == X86_OP_IMM and not in_text(x.operands[0].imm): return False
            a += x.size
        return True
    def add_reloc_roots():
        added = 0
        for loc, v in sorted(relocs.items()):
            if not in_text(v) or v in ins or v in data_bytes or v in tried: continue
            if in_text(loc):
                # is the location inside an instruction (immediate) or a table?
                if loc in data_bytes: pass
                elif loc not in covered:
                    # A relocated pointer that is not part of any decoded instruction: a word of a pointer list
                    # (threaded-code scripts also live inside .text, e.g. 0x430585 -> 0x430669). Its target is a root.
                    pass
                else:
                    # accept it as a root only if it is the immediate or displacement of a decoded instruction
                    owner = ins.get(covered[loc])
                    if owner is None: continue
                    # must be an immediate, not a memory operand (mov [x], imm / push imm / mov r, imm / cmp [x], imm)
                    if not any(op.type == X86_OP_IMM and (op.imm & 0xffffffff) == v for op in owner.operands): continue
            # A target that is itself the location of a relocated pointer is the start of a pointer list, not code:
            # mark the list's words as data (their targets become roots through the rule above).
            if v in relocs:
                tried.add(v)
                w = v
                while w in relocs and not any(w + k in covered for k in range(4)):
                    for k in range(4): data_bytes.add(w + k)
                    w += 4
                added += 1
                continue
            # End-of-frame messages ("U00047_ok\0", "*3...") and other embedded strings are not code
            o = v - B; n = 0
            while n < 64 and 32 <= img[o + n] < 127: n += 1
            if img[o + n] == 0 and (n >= 3 or (n >= 1 and img[o] == 0x2a)) or not looks_like_code(v):
                tried.add(v); embedded_strings[v] = img[o:o + n].decode('latin-1')
                for k in range(n + 1): data_bytes.add(v + k)
                continue
            tried.add(v); disassemble_from(v); root_kind.setdefault(v, 'reloc'); added += 1
        return added
    while add_reloc_roots(): pass

    # Gap sweep: undecoded stretches of .text that are reached only through computed jumps (no reloc points at
    # their start). Accept a gap as code only with strong evidence: linear decoding from its first non-padding byte
    # must meet no suspicious instruction, and EVERY relocation inside the decoded bytes must be exactly the
    # immediate or displacement of the instruction that contains it, with at least one such relocation.
    def gap_sweep():
        added = 0
        a = T0
        while a < T1:
            if a in covered or a in data_bytes: a += 1; continue
            g = a
            while g < T1 and img[g - B] in (0x00, 0x90, 0xcc) and g not in covered: g += 1
            start, p, ok, evidence = g, g, True, 0
            for _ in range(400):
                if p >= T1 or p in covered: break
                if p in data_bytes: ok = False; break
                x = next(md.disasm(img[p - B:p - B + 16], p), None)
                if x is None or x.mnemonic in SUSPICIOUS: ok = False; break
                vals = {op.imm & 0xffffffff for op in x.operands if op.type == X86_OP_IMM} | \
                       {op.mem.disp & 0xffffffff for op in x.operands if op.type == X86_OP_MEM}
                for k in range(p, p + x.size):
                    if k in relocs:
                        if relocs[k] in vals and k + 4 <= p + x.size: evidence += 1
                        else: ok = False
                if not ok or any(p + d in covered for d in range(1, x.size)): ok = False; break
                p += x.size
                if x.mnemonic in ('ret', 'jmp'): break
            if ok and evidence and start < p and start not in covered:
                disassemble_from(start); root_kind.setdefault(start, 'gap'); added += 1
                a = start
            else:
                a = max(a + 1, p if p > a else a + 1)
        return added
    for _ in range(20):
        n = gap_sweep()
        while add_reloc_roots(): n += 1
        if not n: break

    h = CodeMap()
    h.B, h.img, h.T0, h.T1, h.iat, h.relocs = B, img, T0, T1, iat, relocs
    h.ins, h.tables, h.data_bytes, h.leaders, h.errors, h.root_kind = ins, tables, data_bytes, leaders, errors, root_kind
    h.entry = entry
    h.embedded_strings = embedded_strings
    h.pe = pe
    return h

if __name__ == '__main__':
    h = build_codemap(sys.argv[1])
    print('instructions:', len(h.ins), 'leaders:', len(h.leaders), 'tables:', len(h.tables), 'errors:', len(h.errors))
    c = collections.Counter(x.mnemonic for x in h.ins.values())
    print(sorted(c.items(), key=lambda x: -x[1]))
    for e in h.errors[:20]: print('ERROR', e[0], hex(e[1]))
    # uncovered .text ranges
    covered_set = set()
    for a, x in h.ins.items(): covered_set.update(range(a, a + x.size))
    covered_set |= h.data_bytes
    gaps = []; a = h.T0
    while a < h.T1:
        if a not in covered_set:
            b = a
            while b < h.T1 and b not in covered_set: b += 1
            if b - a >= 16:
                content = h.img[a - h.B:b - h.B]
                if content.strip(b'\x90\xcc\x00'): gaps.append((a, b - a))
            a = b
        else: a += 1
    print('uncovered (>=16 bytes, not padding):', len(gaps), sum(n for _, n in gaps), 'bytes')
    for a, n in gaps[:40]: print(' ', hex(a), n)
