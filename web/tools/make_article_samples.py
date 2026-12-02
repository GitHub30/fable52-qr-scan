"""Gallery of hard synthetic cases for the article (web/src/article/samples.png):
   each one is read by fqr; the result of zxing-cpp is shown next to it.
   python3 web/tools/make_article_samples.py"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "bench")); sys.path.insert(0, os.path.join(ROOT, "python"))
import synth, fqr, zxingcpp

CASES = [
    ("1 モジュール = 1.0 px", dict(module_px=1.0, blur=0.3, noise=4)),
    ("ガウスボケ σ = 2.0 px", dict(module_px=3.0, blur=2.0, noise=4)),
    ("ピンぼけ(円形)半径 3 px", dict(module_px=3.0, defocus=3.0, noise=4)),
    ("手ぶれ 12 px", dict(module_px=4.5, motion=12.0, noise=3)),
    ("約 40 階調+くっきりした影", dict(module_px=4.0, contrast=0.16, shadow=0.5, noise=4)),
    ("2 px/モジュール+ボケ+ノイズ+射影", dict(module_px=2.0, blur=1.0, noise=15, tilt=0.25)),
]
F = "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"
FR = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
TILE, CAP = 420, 118
cells = []
for title, cfg in CASES:
    for seed in range(100000, 100200):
        text, ver, imgs = synth.make_case(seed, **cfg)
        img = imgs[0]
        ok = any(r.text == text for r in fqr.scan(img))
        zx = any(r.text == text for r in zxingcpp.read_barcodes(img))
        if ok and not zx: break
    print(title, seed, img.shape, "fqr", ok, "zxing", zx)
    im = Image.fromarray(img).convert("L")
    s = TILE / max(im.size)
    im = im.resize((round(im.size[0] * s), round(im.size[1] * s)), Image.NEAREST if s >= 2 else Image.BILINEAR)
    cells.append((title, im, ok, zx))
cols, rows = 3, 2
W, H = cols * (TILE + 24) + 24, rows * (TILE + CAP + 24) + 24
out = Image.new("RGB", (W, H), "#ffffff"); d = ImageDraw.Draw(out)
ft, fs = ImageFont.truetype(F, 26), ImageFont.truetype(FR, 23)
for i, (title, im, ok, zx) in enumerate(cells):
    x = 24 + (i % cols) * (TILE + 24); y = 24 + (i // cols) * (TILE + CAP + 24)
    d.rectangle([x - 1, y - 1, x + TILE, y + TILE], outline="#d0d0d0")
    out.paste(im, (x + (TILE - im.size[0]) // 2, y + (TILE - im.size[1]) // 2))
    d.text((x, y + TILE + 12), title, font=ft, fill="#191919")
    d.text((x, y + TILE + 52), "fqr: " + ("読めた" if ok else "読めない"), font=fs, fill="#1f6fd1" if ok else "#666666")
    d.text((x + 190, y + TILE + 52), "zxing-cpp: " + ("読めた" if zx else "読めない"), font=fs, fill="#666666")
out.save(os.path.join(ROOT, "web", "src", "article", "samples.png"), optimize=True)
print("wrote samples.png", out.size)
