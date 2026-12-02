#!/usr/bin/env python3
"""Test fixtures: a fake camera video (Y4M) showing a QR code and still images (needs numpy, opencv, segno)."""
import os, sys
import numpy as np, cv2, segno

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")
os.makedirs(OUT, exist_ok=True)


def symbol(text, scale, border=4, **kw):
    m = np.array(segno.make(text, micro=False, boost_error=False, **kw).matrix, dtype=np.uint8)
    return (255 - 255 * np.kron(np.pad(m, border), np.ones((scale, scale), np.uint8))).astype(np.uint8)


def scene(text, w=640, h=480, scale=5, angle=7.0, seed=1):
    rs = np.random.RandomState(seed)
    img = np.full((h, w), 150, np.float32) + cv2.resize(rs.uniform(-30, 30, (6, 8)).astype(np.float32), (w, h), interpolation=cv2.INTER_CUBIC)
    s = symbol(text, scale)
    M = cv2.getRotationMatrix2D((s.shape[1] / 2, s.shape[0] / 2), angle, 1.0)
    M[0, 2] += (w - s.shape[1]) / 2
    M[1, 2] += (h - s.shape[0]) / 2
    warped = cv2.warpAffine(s, M, (w, h), flags=cv2.INTER_LINEAR, borderValue=0)
    mask = cv2.warpAffine(np.full_like(s, 255), M, (w, h), flags=cv2.INTER_NEAREST, borderValue=0)
    img = np.where(mask > 0, warped.astype(np.float32), img)
    img = cv2.GaussianBlur(img, (0, 0), 0.8) + rs.normal(0, 3, (h, w))
    return np.clip(img, 0, 255).astype(np.uint8)


def y4m(path, frames, fps=15):
    h, w = frames[0].shape
    with open(path, "wb") as f:
        f.write(b"YUV4MPEG2 W%d H%d F%d:1 Ip A1:1 C420jpeg\n" % (w, h, fps))
        uv = bytes([128]) * (w * h // 2)
        for fr in frames:
            f.write(b"FRAME\n" + fr.tobytes() + uv)


CAMERA_TEXT = "https://example.com/fqr-scan-e2e?camera=1"
y4m(os.path.join(OUT, "camera.y4m"), [scene(CAMERA_TEXT, seed=i, angle=7 + 0.3 * i) for i in range(8)])
blank = np.full((480, 640), 140, np.uint8)
y4m(os.path.join(OUT, "blank.y4m"), [np.clip(blank + np.random.RandomState(i).normal(0, 4, blank.shape), 0, 255).astype(np.uint8) for i in range(4)])
cv2.imwrite(os.path.join(OUT, "wifi.png"), np.pad(symbol(r"WIFI:T:WPA;S:Cafe \;Guest;P:p@ss\:word;;", 6), 30, constant_values=255))
cv2.imwrite(os.path.join(OUT, "kanji.png"), np.pad(symbol("こんにちは、世界 QR", 6), 30, constant_values=255))
two = np.full((420, 760), 255, np.uint8)
a, b = symbol("first code", 6), symbol("https://example.org/second", 6)
two[20:20 + a.shape[0], 20:20 + a.shape[1]] = a
two[20:20 + b.shape[0], 380:380 + b.shape[1]] = b
cv2.imwrite(os.path.join(OUT, "two.png"), two)
cv2.imwrite(os.path.join(OUT, "script.png"), np.pad(symbol("javascript:alert(document.domain)//<img src=x onerror=alert(1)>", 5), 30, constant_values=255))
cv2.imwrite(os.path.join(OUT, "nocode.png"), cv2.resize(np.random.RandomState(5).randint(0, 255, (60, 80), dtype=np.uint8), (640, 480)))
# one dark-on-light and one light-on-dark symbol in the same image
mixed = np.full((420, 760), 255, np.uint8)
dark = symbol("dark on light", 6)
mixed[20:20 + dark.shape[0], 20:20 + dark.shape[1]] = dark
inv = 255 - symbol("light on dark", 6)
mixed[20:20 + inv.shape[0], 380:380 + inv.shape[1]] = inv
cv2.imwrite(os.path.join(OUT, "mixed.png"), mixed)

# very small symbols (about 1.2 pixels per module) in large pictures: a 12-megapixel photo and a full-HD camera frame
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "bench"))
import synth
TINY_TEXT, _, tiny = synth.make_case(4242, module_px=1.2, blur=0.3, noise=3, canvas=(480, 360), payload="https://example.com/tiny-code")
photo = np.clip(np.full((3000, 4000), 150, np.float32) + np.random.RandomState(1).normal(0, 3, (3000, 4000)), 0, 255).astype(np.uint8)
photo[1200:1560, 2900:3380] = tiny[0]
cv2.imwrite(os.path.join(OUT, "tiny-photo.png"), photo)
frames = []
for i in range(4):
    fr = np.clip(np.full((1080, 1920), 150, np.float32) + np.random.RandomState(10 + i).normal(0, 3, (1080, 1920)), 0, 255).astype(np.uint8)
    fr[360:720, 720:1200] = tiny[0]
    frames.append(fr)
y4m(os.path.join(OUT, "tiny-camera.y4m"), frames)
print("fixtures in", OUT, sorted(os.listdir(OUT)))

# links whose target must be exactly what is shown; a small file that holds a huge picture
cv2.imwrite(os.path.join(OUT, "mailto.png"), np.pad(symbol("mailto:a@example.com?to=x@evil.example&bcc=y@evil.example&subject=Hi", 5), 30, constant_values=255))
cv2.imwrite(os.path.join(OUT, "telcode.png"), np.pad(symbol("tel:**21*0312345678#", 6), 30, constant_values=255))
cv2.imwrite(os.path.join(OUT, "otp.png"), np.pad(symbol("otpauth://totp/Example:me?secret=JBSWY3DPEHPK3PXP&issuer=Example", 5), 30, constant_values=255))
cv2.imwrite(os.path.join(OUT, "huge.png"), np.full((9000, 9000), 255, np.uint8))
