"""Items seen standing still in run A (4:3) that never show up at the same place in run B (wide view).
Usage: py -3 tools/missing.py <runs A> <runs B> levels..."""
import collections, sys
from os.path import join
STILL = ('mi_', 'ob_bun', 'obztnt', 'btf', 'plz', 'hyi', 'hki', 'sti', 'mkz', 'skz', 'ski', 'tsz', 'fx_mls', 'fx_hrt', 'ob_spik', 'obfpit', 'rope', 'tpr', 'trp', 'cr', 'sc_', 'lz', 'ja')
def load(path, level):
    seen, cam = collections.Counter(), None
    for line in open(path, errors='replace'):
        p = line.split()
        if p[0] == 'F': cam = (int(p[3]), int(p[4]), int(p[5]) + int(p[6])) if len(p) >= 7 and int(p[2]) == level else None
        elif cam and len(p) > 5:
            x0, y0, w, h, x = map(int, p[:5])
            if x0 + w > cam[0] and x0 < cam[0] + 320 + cam[2] and y0 > cam[1] + 8 and y0 + h < cam[1] + 216: seen[p[5], x // 4, y0 // 4] += 1
    return seen
for l in map(int, sys.argv[3:]):
    a, b = (load(join(d, str(l), 'sprites.txt'), l) for d in sys.argv[1:3])
    def gone(p, q, n=20): return sorted({(k[0], k[1] * 4 // 16 * 16, k[2] * 4 // 16 * 16) for k, c in p.items() if c > n and k[0].startswith(STILL)
        and not any((k[0], k[1] + i, k[2] + j) in q for i in range(-8, 9) for j in range(-8, 9))})
    x, y = gone(a, b), gone(b, a)
    print('level %d: places %d / %d; only in A %d %s; only in B %d %s' % (l, len(a), len(b), len(x), x[:7], len(y), y[:3]))
