"""Builds the upscale comparison sheets in runs/upscale/ from captured frames (uses build-upscale/upscale_samples.exe).
For each frame: <name>_4x.png (regions cropped from the raw 4x output of every filter) and <name>_fit1080.png (the
same regions after the final smooth fit to a 1080p screen, as the presenter shows it); plus full-frame 1080p grids.
  py -3 tools/upscale_sheets.py"""
import os, subprocess
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build-upscale", "upscale_samples.exe")
OUT = os.path.join(ROOT, "runs", "upscale")
TMP = os.path.join(OUT, "tmp")
ALGOS = ["nearest", "mmpx", "xbr", "xbr-dp"]
LABEL = {"nearest": "nearest (current)", "scale2x": "Scale2x x2 (4x)", "mmpx": "MMPX x2 (4x)", "xbr": "xBR-lv2 (old)", "xbr-dp": "xBR dither-protected"}

# name -> (frame, [(region label, x, y, w, h) in source pixels])
FRAMES = {
    "L0_jungle": ("runs/levels/L0/cap/frame_0015386.bmp", [("Harry", 70, 115, 96, 72), ("HUD score", 0, 0, 96, 32), ("foliage", 200, 60, 96, 72)]),
    "L18_waterfall": ("runs/levels/L18/cap/frame_0015392.bmp", [("Harry + vine", 30, 55, 96, 88), ("water", 0, 140, 96, 64), ("HUD lives", 228, 0, 92, 32)]),
    "L1_foliage": ("runs/levels/L1/cap/frame_0015719.bmp", [("foliage", 0, 40, 96, 72), ("waterfall", 224, 60, 96, 72)]),
    "L10_boss": ("runs/levels/L10/cap/frame_0015393.bmp", [("boss", 110, 40, 96, 96), ("100 % text", 120, 180, 96, 44)]),
    "L16_temple": ("runs/levels/L16/cap/frame_0015384.bmp", [("stone face", 180, 40, 96, 88), ("Harry", 224, 120, 96, 80)]),
    "L20_atari": ("runs/levels/L20/cap/frame_0015388.bmp", [("Atari text", 30, 0, 96, 36), ("trees", 40, 40, 96, 64)]),
    "wide_169": ("runs/wide-work/c169/frame_0014091.bmp", []),
}

def run_tool(name, frame):
    out = subprocess.run([EXE, os.path.join(ROOT, frame), os.path.join(TMP, name), "4", "20", "1"], capture_output=True, text=True, check=True).stdout
    return out, {a: Image.open(os.path.join(TMP, f"{name}_{a}.bmp")).convert("RGB") for a in ALGOS}

def fit(img, src_w, src_h, algo, screen_h=1080):
    """final smooth fit: the view keeps the 320x224-on-4:3 pixel aspect; current = nearest x ceil factor, then linear"""
    dh = screen_h; dw = round(dh * 4 / 3 * src_w / 320)
    if algo == "nearest":
        k = max(-(-dw // src_w), -(-dh // src_h))
        img = img.resize((src_w * k, src_h * k), Image.NEAREST)
    return img.resize((dw, dh), Image.BILINEAR)

def sheet(rows, title, path):
    cw = max(sum(im.width for _, im in r[1]) + 8 * (len(r[1]) - 1) for r in rows)
    H = 30 + sum(r[1][0][1].height + 46 for r in rows)
    sh = Image.new("RGB", (cw + 16, H), (40, 40, 40)); d = ImageDraw.Draw(sh)
    d.text((8, 8), title, fill=(255, 255, 255)); y = 30
    for lab, cells in rows:
        d.text((8, y), lab, fill=(255, 220, 120)); x = 8
        for cap, im in cells:
            d.text((x, y + 16), cap, fill=(200, 200, 200)); sh.paste(im, (x, y + 30)); x += im.width + 8
        y += cells[0][1].height + 46
    sh.save(path)

def main():
    os.makedirs(TMP, exist_ok=True)
    timings = []
    for name, (frame, regions) in FRAMES.items():
        txt, imgs = run_tool(name, frame)
        timings.append(f"{name}:\n{txt}")
        sw, sh_ = imgs["nearest"].width // 4, imgs["nearest"].height // 4
        fits = {a: fit(imgs[a], sw, sh_, a) for a in ALGOS}
        if regions:
            rows4 = [(r[0], [(LABEL[a], imgs[a].crop((r[1] * 4, r[2] * 4, (r[1] + r[3]) * 4, (r[2] + r[4]) * 4))) for a in ALGOS]) for r in regions]
            sheet(rows4, f"{name}: raw 4x output (no final fit)", os.path.join(OUT, f"{name}_4x.png"))
            fx, fy = fits["nearest"].width / sw, fits["nearest"].height / sh_
            rowsf = [(r[0], [(LABEL[a], fits[a].crop((round(r[1] * fx), round(r[2] * fy), round((r[1] + r[3]) * fx), round((r[2] + r[4]) * fy)))) for a in ALGOS]) for r in regions]
            sheet(rowsf, f"{name}: after the final smooth fit to a 1080p screen ({fits['nearest'].width}x1080)", os.path.join(OUT, f"{name}_fit1080.png"))
        if name in ("L0_jungle", "wide_169", "L18_waterfall"):
            w, h = fits["nearest"].size
            g = Image.new("RGB", (w * 2, h * 2))
            for i, a in enumerate(ALGOS):
                g.paste(fits[a], ((i % 2) * w, (i // 2) * h)); ImageDraw.Draw(g).text(((i % 2) * w + 10, (i // 2) * h + 10), LABEL[a], fill=(255, 255, 0))
            g.save(os.path.join(OUT, f"{name}_full1080_grid.png"))
    with open(os.path.join(OUT, "timings.txt"), "w") as f: f.write("\n".join(timings))
    print("\n".join(timings))

if __name__ == "__main__":
    main()
