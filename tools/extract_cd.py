"""Extracts the ISO9660 files and the CD audio tracks from the Pitfall CloneCD image (inside a zip).
Usage: py -3 -I extract_cd.py <zip> <target_folder>"""
import zipfile, sys, struct, os, wave
zp, target = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(zp)
prefix = 'Pitfall_The_Mayan_Adventure_ISO/'
f = z.open(prefix + 'Pitfall.img')
def sec(n): f.seek(n*2352+16); return f.read(2048)
def ents(lba, size):
    d = b''.join(sec(lba+k) for k in range((size+2047)//2048)); p = 0
    while p < len(d):
        l = d[p]
        if l == 0: p = (p//2048+1)*2048; continue
        r = d[p:p+l]; nm = r[33:33+r[32]]
        if nm not in (b'\0', b'\1'):
            yield nm.decode('latin-1').split(';')[0], struct.unpack('<I', r[2:6])[0], struct.unpack('<I', r[10:14])[0], r[25] & 2
        p += l
def extract(lba, size, dest):
    os.makedirs(dest, exist_ok=True)
    for nm, e, s, isd in ents(lba, size):
        out_path = os.path.join(dest, nm)
        if isd: extract(e, s, out_path); continue
        with open(out_path, 'wb') as o:
            remaining = s; k = 0
            while remaining > 0:
                b = sec(e+k)[:min(2048, remaining)]; o.write(b); remaining -= len(b); k += 1
        print(s, out_path)
pvd = sec(16); root = pvd[156:190]
extract(struct.unpack('<I', root[2:6])[0], struct.unpack('<I', root[10:14])[0], os.path.join(target, 'disk'))
# audio tracks: INDEX 01 starts from the cue (MSF, 75 frames/s), up to the next track's INDEX 00 (else INDEX 01)
cue = z.read(prefix + 'Pitfall.cue').decode('latin-1').splitlines()
tracks = []; cur = None
for ln in cue:
    t = ln.split()
    if not t: continue
    if t[0] == 'TRACK': cur = {'no': int(t[1]), 'tur': t[2]}; tracks.append(cur)
    if t[0] == 'INDEX':
        m, s_, fr = map(int, t[2].split(':')); cur['i' + t[1].lstrip('0')] = (m*60+s_)*75+fr
total = z.getinfo(prefix + 'Pitfall.img').file_size // 2352
os.makedirs(os.path.join(target, 'cdaudio'), exist_ok=True)
for i, track in enumerate(tracks):
    if track['tur'] != 'AUDIO': continue
    start = track['i1']; end = tracks[i+1].get('i', tracks[i+1]['i1']) if i+1 < len(tracks) else total
    if i+1 < len(tracks) and 'i0' in tracks[i+1]: end = tracks[i+1]['i0']
    out_path = os.path.join(target, 'cdaudio', 'track%02d.wav' % track['no'])
    with wave.open(out_path, 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100)
        f.seek(start*2352)
        for _ in range(end-start): w.writeframes(f.read(2352))
    print('track', track['no'], (end-start)/75.0, 's')
