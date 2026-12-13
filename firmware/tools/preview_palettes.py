import math, re, sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
src = (ROOT / "src" / "daytime.cpp").read_text(encoding="utf-8")
block = src[src.index("PAL[24][4][3]"):src.index("};", src.index("PAL[24][4][3]"))]
def num(s): return int(s, 16) if s.startswith("0x") else int(s)
body = re.sub(r"//[^\n]*", "", block.split("= {", 1)[1])
nums = [num(n) for n in re.findall(r"0x[0-9A-Fa-f]+|\d+", body)]
PAL = [[tuple(nums[h*12 + i*3: h*12 + i*3 + 3]) for i in range(4)] for h in range(24)]
NAMES = {0: "night", 5: "dawn", 7: "morning", 11: "midday", 13: "aqua", 16: "golden", 18: "sunset", 20: "violet"}

FONT = ROOT / "assets" / "fonts" / "Nunito-wght.ttf"
SIZE, OVERLAP, OPACITY, W, H = 193, 0.22, 0.88, 240, 320
font = ImageFont.truetype(str(FONT), SIZE); font.set_variation_by_axes([900])
row_h = SIZE * 0.74
angles = [6, -5, -7, 4]

def clock(hh, mm, cols):
    img = Image.new("RGB", (W, H))
    digits = f"{hh:02d}{mm:02d}"
    bb = font.getbbox("0", anchor="ls"); top, bot = bb[1], bb[3]
    base0 = (H - (row_h + bot - top)) / 2 - top
    for row in range(2):
        pair = digits[row*2:row*2+2]
        adv = [font.getlength(c) for c in pair]
        x = (W - (adv[0] + adv[1] - OVERLAP * SIZE)) / 2
        for k, ch in enumerate(pair):
            i = row*2 + k
            g = Image.new("L", (W * 2, H * 2))
            ImageDraw.Draw(g).text((x + W/2, base0 + row*row_h + H/2), ch, font=font, fill=int(255*OPACITY), anchor="ls")
            cx, cy = x + adv[k]/2 + W/2, base0 + row*row_h - 69 + H/2
            g = g.rotate(angles[i], resample=Image.BICUBIC, center=(cx, cy)).crop((W/2, H/2, W/2+W, H/2+H))
            img.paste(Image.new("RGB", (W, H), cols[i]), (0, 0), g)
            x += adv[k] - OVERLAP * SIZE
    d = ImageDraw.Draw(img)
    for cx in (105, 135):
        d.ellipse([cx-15, 145, cx+15, 175], fill=(0, 0, 0)); d.ellipse([cx-12, 148, cx+12, 172], fill=(255, 244, 228))
        d.ellipse([cx-7, 153, cx+7, 167], fill=(70, 145, 235)); d.ellipse([cx-3, 157, cx+3, 163], fill=(10, 14, 28))
    return img

S = 0.5; tw, th = int(W*S), int(H*S); lab = 22; pad = 8
sheet = Image.new("RGB", (6*(tw+pad)+pad, 4*(th+lab+pad)+pad), (24, 24, 28))
d = ImageDraw.Draw(sheet)
lf = ImageFont.truetype(str(FONT), 15); lf.set_variation_by_axes([700])
for h in range(24):
    c, r = h % 6, h // 6
    x, y = pad + c*(tw+pad), pad + r*(th+lab+pad)
    sheet.paste(clock(h, 30 if h % 2 else 0, PAL[h]).resize((tw, th), Image.LANCZOS), (x, y + lab))
    d.text((x, y + 2), f"{h:02d}:00  {NAMES.get(h, '')}", font=lf, fill=(220, 220, 220))
out = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "palettes.png"
sheet.save(out); print("saved", out)
