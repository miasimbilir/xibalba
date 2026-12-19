"""Builds the Xibalba program icon from the game's own 32x32 icon (running Harry) + an "RE" badge.

Usage: py -3 tools/make_icon.py <PITFALL.EXE> <output folder>
Outputs: xibalba.ico (16..256), logo.png (1024), sizes.png (preview on dark and light backgrounds).
The original icon is read from the player's PITFALL.EXE; nothing from the game is stored in the repository.
Same layout as the Captain Claw RE icon: medallion, gold rim, "RE" in the top-left corner."""
import io, os, struct, sys
import pefile
from PIL import Image, ImageDraw, ImageFont, ImageFilter

FONT = r'C:\Windows\Fonts\BOOKOSB.TTF'          # Bookman Old Style Bold (same as Captain Claw RE)
GREEN, DARK, GOLD = (28, 74, 38), (14, 12, 44), (242, 193, 74)

def game_icon(exe):
    pe = pefile.PE(exe)
    icons, group = {}, None
    for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        for e in t.directory.entries:
            d = e.directory.entries[0].data.struct
            data = pe.get_data(d.OffsetToData, d.Size)
            if t.id == 3: icons[e.id] = data
            if t.id == 14 and str(e.name) == 'ICON': group = data
    w, h, cc, _, planes, bits, size, iid = struct.unpack_from('<BBBBHHIH', group, 6)
    dat = icons[iid]
    ico = struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', w, h, cc, 0, planes, bits, len(dat), 22) + dat
    return Image.open(io.BytesIO(ico)).convert('RGBA')

def medallion(harry, scale, re_size, rim):
    S = 1024; t = Image.new('RGBA', (S, S)); d = ImageDraw.Draw(t)
    m = 40 if scale > 1 else 96
    d.ellipse((m, m, S - 12, S - 12), fill=GREEN, outline=DARK, width=14)
    d.ellipse((m + 16, m + 16, S - 28, S - 28), outline=GOLD, width=rim)
    n = 32 * int(22 * scale)                 # pixel art: integer upscale only (22..29 px per icon pixel)
    big = harry.resize((n, n), Image.NEAREST)
    cx = (m + S - 12) // 2
    layer = Image.new('RGBA', (S, S)); layer.alpha_composite(big, (cx - n // 2 + 24, cx - n // 2 + 40))
    mask = Image.new('L', (S, S)); ImageDraw.Draw(mask).ellipse((m + 40, m + 40, S - 52, S - 52), fill=255)
    a = layer.getchannel('A'); layer.putalpha(Image.composite(a, Image.new('L', (S, S)), mask))
    t.alpha_composite(layer)
    f = ImageFont.truetype(FONT, re_size)
    ImageDraw.Draw(t).text((24, 24), 'RE', font=f, fill='white', stroke_width=re_size // 10, stroke_fill=DARK, anchor='lt')
    return t

def main():
    exe, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    harry = game_icon(exe)
    big = medallion(harry, 1.0, 330, 34)        # 1024/32 = 24 px per icon pixel at scale 1.0
    mid = medallion(harry, 1.2, 400, 44)
    small = medallion(harry, 1.35, 470, 60)
    big.save(os.path.join(out, 'logo.png'))
    R = {n: (big if n >= 64 else mid if n >= 40 else small).resize((n, n), Image.LANCZOS) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)}
    R = {n: (i.filter(ImageFilter.UnsharpMask(.6, 60, 0)) if n <= 48 else i) for n, i in R.items()}
    R[256].save(os.path.join(out, 'xibalba.ico'), format='ICO', sizes=[(n, n) for n in R], append_images=[R[n] for n in R if n != 256])
    c = Image.new('RGB', (1000, 300), (60, 111, 148)); ImageDraw.Draw(c).rectangle((500, 0, 1000, 300), fill=(241, 238, 232))
    for s in (0, 500):
        x = s + 8
        for n in (128, 64, 48, 32, 24, 16): c.paste(R[n], (x, 20), R[n]); x += n + 14
        x = s + 8
        for n in (32, 24, 16): z = R[n].resize((n * 4, n * 4), 0); c.paste(z, (x, 160), z); x += n * 4 + 14
    c.save(os.path.join(out, 'sizes.png'))
    print('ok', sorted(Image.open(os.path.join(out, 'xibalba.ico')).ico.sizes()))

if __name__ == '__main__':
    main()
