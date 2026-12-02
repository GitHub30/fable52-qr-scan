#!/usr/bin/env python3
"""Draws the icons and the social preview image of fqr Scan into web/src/assets (needs Pillow and segno).

    python3 web/tools/make_assets.py
"""
import os
from PIL import Image, ImageDraw, ImageFont
import segno

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "src", "assets")
SITE = "https://github30.github.io/fable52-qr-scan/"
ACCENT, ACCENT2, WHITE, DARK = (10, 91, 196), (47, 140, 255), (255, 255, 255), (11, 15, 21)
os.makedirs(OUT, exist_ok=True)


def gradient(size, c0, c1):
    im = Image.new("RGB", (size, size))
    px = im.load()
    for y in range(size):
        for x in range(size):
            t = (x + y) / (2 * size - 2)
            px[x, y] = tuple(round(c0[i] + (c1[i] - c0[i]) * t) for i in range(3))
    return im


def motif(draw, x0, y0, s, colour):
    """Three finder squares and four data dots on a 18 x 18 grid of size s."""
    u = s / 18.0
    def box(cx, cy):
        draw.rounded_rectangle([x0 + cx * u, y0 + cy * u, x0 + (cx + 8) * u, y0 + (cy + 8) * u], radius=1.6 * u, outline=colour,
                               width=max(1, round(2.2 * u)))
        draw.rounded_rectangle([x0 + (cx + 2.9) * u, y0 + (cy + 2.9) * u, x0 + (cx + 5.1) * u, y0 + (cy + 5.1) * u],
                               radius=.5 * u, fill=colour)
    box(0, 0); box(10, 0); box(0, 10)
    for cx, cy in ((10, 10), (15, 10), (10, 15), (15, 15)):
        draw.rounded_rectangle([x0 + cx * u, y0 + cy * u, x0 + (cx + 3) * u, y0 + (cy + 3) * u], radius=.7 * u, fill=colour)


def icon(size, maskable=False):
    S = size * 4                                   # supersampling
    bg = gradient(S, ACCENT, ACCENT2)
    if maskable:
        im = bg
        pad = 0.24                                 # the motif stays inside the safe zone of maskable icons
    else:
        mask = Image.new("L", (S, S), 0)
        ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=round(S * 0.22), fill=255)
        im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        im.paste(bg, (0, 0), mask)
        pad = 0.2
    motif(ImageDraw.Draw(im), S * pad, S * pad, S * (1 - 2 * pad), WHITE)
    return im.resize((size, size), Image.LANCZOS)


icon(192).save(os.path.join(OUT, "icon-192.png"), optimize=True)
icon(512).save(os.path.join(OUT, "icon-512.png"), optimize=True)
icon(512, maskable=True).save(os.path.join(OUT, "icon-maskable-512.png"), optimize=True)
icon(180, maskable=True).save(os.path.join(OUT, "apple-touch-icon.png"), optimize=True)

with open(os.path.join(OUT, "icon.svg"), "w") as f:
    f.write('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64"><defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1">'
            '<stop offset="0" stop-color="#0a5bc4"/><stop offset="1" stop-color="#2f8cff"/></linearGradient></defs>'
            '<rect width="64" height="64" rx="14" fill="url(#g)"/><g fill="none" stroke="#fff" stroke-width="5">'
            '<rect x="14.500" y="14.500" width="13" height="13" rx="3"/><rect x="36.500" y="14.500" width="13" height="13" rx="3"/>'
            '<rect x="14.500" y="36.500" width="13" height="13" rx="3"/></g><g fill="#fff"><rect x="34" y="34" width="7" height="7" rx="2"/>'
            '<rect x="45" y="34" width="7" height="7" rx="2"/><rect x="34" y="45" width="7" height="7" rx="2"/>'
            '<rect x="45" y="45" width="7" height="7" rx="2"/></g></svg>\n')

# social preview (Open Graph), 1200 x 630
W, H = 1200, 630
og = Image.new("RGB", (W, H), DARK)
d = ImageDraw.Draw(og)
for y in range(H):                                   # soft diagonal glow
    for x in range(0, W, 4):
        t = max(0.0, 1 - ((x - 950) ** 2 + (y - 120) ** 2) ** 0.5 / 760)
        c = tuple(round(DARK[i] + (ACCENT[i] - DARK[i]) * 0.55 * t) for i in range(3))
        d.rectangle([x, y, x + 3, y], fill=c)
bold = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
regular = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
ic = icon(112)
og.paste(ic, (80, 84), ic)
d.text((216, 96), "fqr Scan", font=ImageFont.truetype(bold, 84), fill=WHITE)
d.text((80, 250), "QR code scanner", font=ImageFont.truetype(bold, 62), fill=WHITE)
d.text((80, 330), "in your browser", font=ImageFont.truetype(bold, 62), fill=(125, 184, 255))
for i, line in enumerate(("Reads tiny, blurry and low-light codes", "On-device WebAssembly: nothing is uploaded",
                          "Works offline, installable PWA")):
    d.ellipse([84, 446 + i * 48, 98, 460 + i * 48], fill=(61, 220, 132))
    d.text((116, 436 + i * 48), line, font=ImageFont.truetype(regular, 30), fill=(214, 223, 235))
qr = segno.make(SITE, error="m")
m = [[1 if c else 0 for c in row] for row in qr.matrix]
n = len(m)
cell = 300 // (n + 4)
side = cell * (n + 4)
x0, y0 = W - side - 90, (H - side) // 2
d.rounded_rectangle([x0 - 18, y0 - 18, x0 + side + 18, y0 + side + 18], radius=28, fill=WHITE)
for yy in range(n):
    for xx in range(n):
        if m[yy][xx]:
            d.rectangle([x0 + (xx + 2) * cell, y0 + (yy + 2) * cell, x0 + (xx + 3) * cell - 1, y0 + (yy + 3) * cell - 1], fill=DARK)
og.save(os.path.join(OUT, "og.png"), optimize=True)
print("assets written to", os.path.normpath(OUT), sorted(os.listdir(OUT)))
