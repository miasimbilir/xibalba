"""Widescreen check: objects that appear or vanish at once inside the picture, not at its edge.

Input: folders with sprites.txt (PIT_SPRITE_LOG=sprites.txt, usually with PIT_SWEEP=6).
Usage: py -3 tools/popin.py [-v] <folder>...      (the folder name is the level number)
Depth = how many pixels of the object are already (or still) inside the left or right edge.
"""
import collections, sys

LIMIT = 14          # one step of the camera plus a walking enemy

def frames(path, level):
    out, cur = [], None
    for line in open(path, errors='replace'):
        p = line.split()
        if p[0] == 'F':
            cur = None
            if len(p) >= 7 and int(p[2]) == level:
                cur = (*map(int, (p[1], *p[3:7])), [])
                out.append(cur)
        elif cur and len(p) >= 6:
            x0, y0, w, h, x = map(int, p[:5]); cur[5].append((x0, y0, x0 + w, y0 + h, x, p[5]))
    return out

def news(a, b):
    """objects of frame b that are not in frame a, with their depth and edge"""
    _, cx, cy, l, r, objs = b
    edge_r = cx + 320 + l + r
    for o in objs:
        x0, y0, x1, y1, x, n = o
        if x1 <= cx or x0 >= edge_r or y1 <= cy + 2 or y0 >= cy + 222: continue
        if any(abs(q[4] - x) < 40 and abs(q[1] - y0) < 48 and (q[5] == n or abs(q[4] - x) < 12) for q in a[5]): continue
        d, side = min((edge_r - x0, 'right'), (x1 - cx, 'left'))
        if min(y1 - cy, cy + 224 - y0) <= LIMIT: continue          # came in from above or below
        if LIMIT < d <= 130: yield d, side, n, b[0], x, y0

def main():
    verbose = '-v' in sys.argv
    table = {k: collections.defaultdict(list) for k in ('appear', 'vanish')}
    for d in [a for a in sys.argv[1:] if a != '-v']:
        level = int(d.replace('\\', '/').rstrip('/').split('/')[-1])
        f = frames(d + '/sprites.txt', level)
        for a, b in zip(f, f[1:]):
            if b[0] != a[0] + 1 or abs(a[1] + a[3] - b[1] - b[3]) > 20 or abs(a[2] - b[2]) > 20: continue
            for k, p, q in (('appear', a, b), ('vanish', b, a)):
                for e in news(p, q): table[k][e[2], e[1]].append((*e, level))
    for k, t in table.items():
        print('%s: %d' % (k, sum(map(len, t.values()))))
        for (n, side), r in sorted(t.items(), key=lambda i: -len(i[1])):
            z = sorted(e[0] for e in r)
            print('  %-9s %-5s %4d times, depth median %3d, most %3d   levels %s' % (n, side, len(z), z[len(z) // 2], z[-1],
                  dict(sorted(collections.Counter(e[6] for e in r).items()))))
            if verbose: print('     (depth, frame, x, y, level)', [(e[0], *e[3:]) for e in r[:6]])

main()
