# Pitfall recomp - window group: generates the embedded bitmap fonts -> src/compat/window_font_data.c
# Source: Liberation Sans / Serif 2.x (SIL Open Font License 1.1). Rasterized without anti-aliasing (1 bit).
# Per the OFL, the derived bitmap fonts must not be called "Liberation" (they are the "Pitfall Dialog" fonts);
# the OFL text must ship with the distribution.
# Usage: py -3 -I tools/make_font.py [liberation_folder]
import sys, os
from PIL import Image, ImageDraw, ImageFont

FONT_DIR = sys.argv[1] if len(sys.argv) > 1 else r'C:/Program Files/Calibre2/app/resources/fonts/liberation'
OUTPUT = os.path.join(os.path.dirname(__file__), '..', 'src', 'compat', 'window_font_data.c')

# (C name, file, pixel size, description)
FONTS = [
    ('dialog11',      'LiberationSans-Regular.ttf', 11, 'dialog boxes (instead of MS Sans Serif 8)'),
    ('dialog11_bold', 'LiberationSans-Bold.ttf',    11, 'title bar'),
    ('dialog13_bold', 'LiberationSans-Bold.ttf',    13, 'dialogs using the "System" font'),
    ('sans16',        'LiberationSans-Regular.ttf', 16, 'TextOutA, sans'),
    ('serif18',       'LiberationSerif-Regular.ttf', 18, 'TextOutA, roman (FF_ROMAN, lfHeight 20)'),
]

CHARS = []
for b in range(0x20, 0x100):
    try:
        c = bytes([b]).decode('cp1252')
    except UnicodeDecodeError:
        continue
    if ord(c) >= 0x20 and c not in CHARS:
        CHARS.append(c)
for c in 'ĞğİıŞş':                      # Turkish letters (the cp1254 ones that are missing from cp1252)
    if c not in CHARS:
        CHARS.append(c)
CHARS.sort(key=ord)

def generate(font_file, size):
    f = ImageFont.truetype(os.path.join(FONT_DIR, font_file), size)
    asc, desc = f.getmetrics()
    height = asc + desc
    bits = bytearray()
    glyphs = []
    for c in CHARS:
        advance = int(round(f.getlength(c)))
        pad = 4
        im = Image.new('1', (advance + 2 * pad + size, height + 2 * pad), 0)
        d = ImageDraw.Draw(im); d.fontmode = '1'
        d.text((pad, pad), c, font=f, fill=1)
        box = im.getbbox()
        if not box:
            glyphs.append((ord(c), advance, 0, 0, 0, 0, len(bits))); continue
        x0, y0, x1, y1 = box
        w, h = x1 - x0, y1 - y0
        ofs = len(bits)
        px = im.load()
        for y in range(y0, y1):
            row = 0
            for x in range(x0, x1):
                if px[x, y]: row |= 1 << (x - x0)
            bits += row.to_bytes((w + 7) // 8, 'little')
        glyphs.append((ord(c), advance, x0 - pad, y0 - pad, w, h, ofs))
    return asc, height, glyphs, bits

with open(OUTPUT, 'w', encoding='utf-8', newline='\n') as o:
    o.write('/* Pitfall recomp - embedded bitmap fonts. GENERATED FILE: tools/make_font.py\n'
            ' * Non-anti-aliased rasterization of Liberation Sans/Serif 2.x (SIL Open Font License 1.1); the derived fonts\n'
            ' * fall under the OFL and do not carry the "Liberation" name. */\n#include "window_font.h"\n\n')
    for name, font_file, size, desc in FONTS:
        asc, height, glyphs, bits = generate(font_file, size)
        o.write(f'/* {name}: {desc} */\nstatic const uint8_t {name}_bit[] = {{\n')
        for i in range(0, len(bits), 24):
            o.write('    ' + ','.join(str(x) for x in bits[i:i + 24]) + ',\n')
        o.write('    0 };\n')
        o.write(f'static const Glyph {name}_glyph[] = {{\n')
        for g in glyphs:
            o.write('    {%d,%d,%d,%d,%d,%d,%d},\n' % g)
        o.write('};\n')
        o.write(f'const BitmapFont FONT_{name.upper()} = {{ {size}, {asc}, {height}, {len(glyphs)}, {name}_glyph, {name}_bit }};\n\n')
print('wrote:', os.path.normpath(OUTPUT), len(CHARS), 'characters')
