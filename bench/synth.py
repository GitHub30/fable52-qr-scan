"""Synthetic QR test images with controlled degradations.

The symbol is rendered at high resolution, warped (rotation / perspective),
blurred by the optics, integrated over sensor pixels and corrupted by noise.
"""
import random

import cv2
import numpy as np
import segno

ALNUM = "abcdefghijklmnopqrstuvwxyz0123456789"


def random_payload(rnd, lo=12, hi=28):
    return "https://ex.jp/" + "".join(rnd.choice(ALNUM) for _ in range(rnd.randint(lo, hi)))


def qr_matrix(text, error="M", version=None):
    q = segno.make(text, error=error, version=version, micro=False, boost_error=False)
    return np.array(q.matrix, dtype=np.uint8), q.version


def render(matrix, module_px, canvas=(240, 240), blur=0.0, noise=0.0, rotation=0.0,
           tilt=0.0, contrast=1.0, gradient=0.0, offset=(0.0, 0.0), jpeg=0, seed=0,
           bg=None, ss=4, motion=0.0, motion_angle=None, shadow=0.0, glare=0.0, invert=False,
           saltpepper=0.0, defocus=0.0, bow=0.0):
    """Render a degraded view.

    module_px : module size in output pixels
    blur      : Gaussian optical blur sigma in output pixels
    noise     : Gaussian sensor noise sigma (grey levels)
    tilt      : perspective strength (0..~0.4)
    motion    : linear motion blur length in output pixels (direction motion_angle, random if None)
    shadow    : strength (0..1) of a hard-edged shadow covering part of the symbol
    glare     : strength (0..1) of a bright spot on the symbol
    invert    : light-on-dark symbol
    saltpepper: fraction of pixels replaced by black or white
    defocus   : radius in output pixels of a disk-shaped point spread function (out-of-focus lens)
    bow       : curved surface: the rows are bent into arcs, by this fraction of the symbol width
    """
    rs = np.random.RandomState(seed)
    n = matrix.shape[0]
    q = 4                                    # quiet zone
    src_px = 8
    full = np.pad(matrix, q)
    src = (255 - 255 * np.kron(full, np.ones((src_px, src_px), np.uint8))).astype(np.uint8)
    if bow:
        hh, ww = src.shape
        bx, by = np.meshgrid(np.arange(ww, dtype=np.float32), np.arange(hh, dtype=np.float32))
        bt = bx / ww * 2 - 1
        src = cv2.remap(src, bx, by + np.float32(bow * ww) * (1 - bt * bt), cv2.INTER_LINEAR,
                        borderMode=cv2.BORDER_CONSTANT, borderValue=255)
    side = (n + 2 * q)
    W, H = canvas
    # module coords -> output pixel coords
    s = module_px
    c, sn = np.cos(np.deg2rad(rotation)), np.sin(np.deg2rad(rotation))
    cx, cy = W / 2 + offset[0], H / 2 + offset[1]
    half = side / 2.0
    corners = np.array([[-half, -half], [half, -half], [half, half], [-half, half]], np.float64)
    # perspective: shrink the far edge and shear slightly
    persp = corners.copy()
    if tilt:
        t1, t2 = tilt * rs.uniform(0.5, 1.0), tilt * rs.uniform(-0.5, 0.5)
        persp[0] *= (1 - t1); persp[1] *= (1 - t1 * rs.uniform(0.3, 1.0))
        persp[2, 0] += half * t2; persp[3, 0] += half * t2
    dst = np.stack([cx + s * (c * persp[:, 0] - sn * persp[:, 1]),
                    cy + s * (sn * persp[:, 0] + c * persp[:, 1])], axis=1)
    srcq = np.array([[0, 0], [side, 0], [side, side], [0, side]], np.float32) * src_px
    Hm = cv2.getPerspectiveTransform(srcq, (dst * ss).astype(np.float32))
    bgv = rs.uniform(90, 200) if bg is None else bg
    big = cv2.warpPerspective(src, Hm, (W * ss, H * ss), flags=cv2.INTER_LINEAR,
                              borderMode=cv2.BORDER_CONSTANT, borderValue=float(bgv)).astype(np.float32)
    if blur > 0:
        big = cv2.GaussianBlur(big, (0, 0), blur * ss)
    if defocus > 0:
        R = defocus * ss
        n2 = int(np.ceil(R))
        yy, xx = np.mgrid[-n2:n2 + 1, -n2:n2 + 1]
        k = np.clip(R + 0.5 - np.hypot(xx, yy), 0, 1).astype(np.float32)   # anti-aliased disk
        big = cv2.filter2D(big, -1, k / k.sum(), borderType=cv2.BORDER_REPLICATE)
    if motion > 0:
        ang = rs.uniform(0, 180) if motion_angle is None else motion_angle
        L = max(1, int(round(motion * ss)))
        k = np.zeros((2 * L + 1, 2 * L + 1), np.float32)
        ca, sa = np.cos(np.deg2rad(ang)), np.sin(np.deg2rad(ang))
        for t in np.linspace(-L / 2.0, L / 2.0, 4 * L + 1):
            k[int(round(L + t * sa)), int(round(L + t * ca))] += 1
        big = cv2.filter2D(big, -1, k / k.sum(), borderType=cv2.BORDER_REPLICATE)
    img = cv2.resize(big, (W, H), interpolation=cv2.INTER_AREA)
    if invert:
        img = 255.0 - img
    if contrast != 1.0:
        img = 128 + (img - 128) * contrast
    if gradient:
        ang = rs.uniform(0, 2 * np.pi)
        yy, xx = np.mgrid[0:H, 0:W]
        g = ((xx - W / 2) * np.cos(ang) + (yy - H / 2) * np.sin(ang)) / max(W, H)
        img = img * (1 + gradient * g)
    if shadow > 0:      # hard-edged shadow through the symbol
        ang = rs.uniform(0, 2 * np.pi)
        off = rs.uniform(-0.25, 0.25) * side * s
        yy, xx = np.mgrid[0:H, 0:W]
        d = (xx - cx) * np.cos(ang) + (yy - cy) * np.sin(ang) - off
        img = img * (1 - shadow / (1 + np.exp(-d / 1.5)))
    if glare > 0:       # bright spot
        gx, gy = cx + rs.uniform(-0.3, 0.3) * side * s, cy + rs.uniform(-0.3, 0.3) * side * s
        yy, xx = np.mgrid[0:H, 0:W]
        rad = 0.22 * side * s
        img = img + glare * 255.0 * np.exp(-((xx - gx) ** 2 + (yy - gy) ** 2) / (2 * rad * rad))
    if noise > 0:
        img = img + rs.normal(0, noise, img.shape)
    if saltpepper > 0:
        m = rs.uniform(0, 1, img.shape)
        img = np.where(m < saltpepper / 2, 0.0, np.where(m > 1 - saltpepper / 2, 255.0, img))
    img = np.clip(img, 0, 255).astype(np.uint8)
    if jpeg:
        ok, enc = cv2.imencode(".jpg", img, [cv2.IMWRITE_JPEG_QUALITY, int(jpeg)])
        img = cv2.imdecode(enc, cv2.IMREAD_GRAYSCALE)
    return img, dst


def make_case(seed, module_px, blur=0.0, noise=0.0, tilt=0.0, error="M", version=None,
              canvas=None, contrast=1.0, gradient=0.0, jpeg=0, payload=None, frames=1, jitter=0.0, **extra):
    """One random test case (text, [images])."""
    rnd = random.Random(seed)
    text = payload or random_payload(rnd)
    m, ver = qr_matrix(text, error, version)
    side = (m.shape[0] + 8) * module_px
    if canvas is None:
        d = int(max(160, side * 1.6)) // 8 * 8
        canvas = (d, d)
    rot = rnd.uniform(0, 360)
    base = (rnd.uniform(-3, 3), rnd.uniform(-3, 3))
    bg = rnd.uniform(90, 200)
    imgs = []
    for f in range(frames):
        off = (base[0] + rnd.uniform(-jitter, jitter), base[1] + rnd.uniform(-jitter, jitter))
        r = rot + rnd.uniform(-jitter, jitter) * 0.5
        img, _ = render(m, module_px, canvas, blur, noise, r, tilt, contrast, gradient, off, jpeg,
                        seed=seed * 1000 + f, bg=bg, **extra)
        imgs.append(img)
    return text, ver, imgs
