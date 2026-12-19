"""Counts the instruction forms found in the game (mnemonic, operand kind/size). Usage: py -3 tests/form_stats.py"""
import sys, os, collections
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
from codemap import build_codemap
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG
h = build_codemap(os.path.join(os.path.dirname(__file__), '..', 'original/disk/ASSETS/PITFALL.EXE'))
c = collections.Counter(); sample = {}
for a, x in h.ins.items():
    t = tuple(('r' if o.type == X86_OP_REG else 'm' if o.type == X86_OP_MEM else 'i') + str(o.size) for o in x.operands)
    k = (x.mnemonic, t)
    if x.mnemonic.startswith('j') and t and t[0].startswith('i'): k = (x.mnemonic, ('rel',))
    c[k] += 1; sample.setdefault(k, x)
m = collections.Counter()
for (mn, t), n in c.items(): m[mn] += n
if __name__ == '__main__':
    for mn, n in m.most_common():
        print(f'{n:6d} {mn}: ' + ', '.join(f'{"/".join(t)}={c[(mn,t)]}' for (mm, t) in c if mm == mn))
