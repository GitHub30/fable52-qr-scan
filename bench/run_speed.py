"""Single-threaded speed comparison (median ms per image).

usage: run_speed.py OUT.json [real_photo.jpg ...]
"""
import json, os, statistics, sys, time

import cv2
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
import decoders as dec_mod


def scene(w, h, module_px, seed=1, **kw):
    text, ver, imgs = synth.make_case(seed, module_px, canvas=(w, h), **kw)
    return text, imgs[0]


def no_code(w, h, seed=3):
    rs = np.random.RandomState(seed)
    base = cv2.resize(rs.uniform(60, 200, (h // 40 + 1, w // 40 + 1)).astype(np.float32), (w, h), interpolation=cv2.INTER_CUBIC)
    img = base + rs.normal(0, 6, (h, w))
    for _ in range(40):  # some text-like clutter
        x, y = rs.randint(0, w - 60), rs.randint(0, h - 20)
        cv2.putText(img, "".join(chr(rs.randint(65, 91)) for _ in range(8)), (x, y + 15), cv2.FONT_HERSHEY_SIMPLEX,
                    rs.uniform(0.4, 1.2), 20, 1)
    return np.clip(img, 0, 255).astype(np.uint8)


if __name__ == "__main__":
    outp = sys.argv[1]
    D = dec_mod.make_decoders()
    cases = []
    for name, (w, h, m) in {"VGA 640x480, 5 px/module": (640, 480, 5), "HD 1280x720, 6 px/module": (1280, 720, 6),
                             "FHD 1920x1080, 8 px/module": (1920, 1080, 8)}.items():
        text, img = scene(w, h, m, noise=3, blur=0.4)
        cases.append((name, img, text))
    cases.append(("VGA 640x480, no code", no_code(640, 480), None))
    cases.append(("FHD 1920x1080, no code", no_code(1920, 1080), None))
    text, img = scene(320, 240, 1.5, noise=5, blur=0.5)
    cases.append(("QVGA 320x240, 1.5 px/module (hard)", img, text))
    for p in sys.argv[2:]:
        im = cv2.imread(p, cv2.IMREAD_GRAYSCALE | cv2.IMREAD_IGNORE_ORIENTATION)
        cases.append((f"photo {im.shape[1]}x{im.shape[0]} ({os.path.basename(os.path.dirname(p))})", im, None))
    rows = []
    print(f"{'case':38s} " + " ".join(f"{k:>17s}" for k in D))
    for name, img, text in cases:
        row = {"case": name, "ms": {}, "ok": {}}
        for k, f in D.items():
            f(img)
            ts = []
            t_end = time.perf_counter() + 1.0
            while len(ts) < 5 or (time.perf_counter() < t_end and len(ts) < 200):
                t = time.perf_counter(); r = f(img); ts.append((time.perf_counter() - t) * 1000)
            row["ms"][k] = statistics.median(ts)
            row["ok"][k] = (len(r) > 0) if text is None else (text in [x[0] for x in r])
        rows.append(row)
        print(f"{name:38s} " + " ".join(f"{row['ms'][k]:>10.2f}ms {'ok' if row['ok'][k] else '--':>3s}" for k in D))
    json.dump(rows, open(outp, "w"), indent=1)
