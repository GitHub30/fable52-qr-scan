"""Single-threaded speed comparison.

usage: run_speed.py OUT.json

Every row is a set of images (20 seeds; 10 for the frames without a symbol),
timed in two modes:
  single : every library is asked for one symbol (fqr multi=False,
           zxingcpp.read_barcode, qrscan / neonqr max 1, OpenCV detectAndDecode)
  all    : every library is asked for all symbols (the mode of the accuracy tables)
The time of an image is the median of 5 runs; the row reports the median over
the images and the share of images that were read.
"""
import json, os, statistics, sys, time

import cv2
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
import decoders as dec_mod

SEED0 = 200000


def no_code(w, h, seed):
    rs = np.random.RandomState(seed)
    base = cv2.resize(rs.uniform(60, 200, (h // 40 + 1, w // 40 + 1)).astype(np.float32), (w, h), interpolation=cv2.INTER_CUBIC)
    img = base + rs.normal(0, 6, (h, w))
    for _ in range(40):  # some text-like clutter
        x, y = rs.randint(0, w - 60), rs.randint(0, h - 20)
        cv2.putText(img, "".join(chr(rs.randint(65, 91)) for _ in range(8)), (x, y + 15), cv2.FONT_HERSHEY_SIMPLEX,
                    rs.uniform(0.4, 1.2), 20, 1)
    return np.clip(img, 0, 255).astype(np.uint8)


def sets():
    out = []
    for name, (w, h, kw) in {
            "VGA 640x480, 5 px/module": (640, 480, dict(module_px=5, noise=3, blur=0.4)),
            "HD 1280x720, 6 px/module": (1280, 720, dict(module_px=6, noise=3, blur=0.4)),
            "FHD 1920x1080, 8 px/module": (1920, 1080, dict(module_px=8, noise=3, blur=0.4)),
            "QVGA 320x240, 1.5 px/module (hard)": (320, 240, dict(module_px=1.5, noise=5, blur=0.5)),
            "VGA 640x480, 3 px/module, blur 1.5 px (hard)": (640, 480, dict(module_px=3, noise=5, blur=1.5))}.items():
        cases = []
        for s in range(20):
            text, ver, imgs = synth.make_case(SEED0 + s, canvas=(w, h), **kw)
            cases.append((imgs[0], text))
        out.append((name, cases))
    out.append(("VGA 640x480, no symbol", [(no_code(640, 480, SEED0 + s), None) for s in range(10)]))
    out.append(("FHD 1920x1080, no symbol", [(no_code(1920, 1080, SEED0 + s), None) for s in range(10)]))
    return out


if __name__ == "__main__":
    outp = sys.argv[1]
    S = sets()
    rows = []
    for mode, multi in (("single", False), ("all", True)):
        D = dec_mod.make_decoders(multi=multi)
        print(f"--- mode: {mode}")
        print(f"{'set':46s} " + " ".join(f"{k[:13]:>13s}" for k in D))
        for name, cases in S:
            row = {"case": name, "mode": mode, "images": len(cases), "ms": {}, "read": {}}
            for k, f in D.items():
                per, ok = [], 0
                for img, text in cases:
                    f(img)
                    ts = []
                    for _ in range(5):
                        t = time.perf_counter(); r = f(img); ts.append((time.perf_counter() - t) * 1000)
                    per.append(statistics.median(ts))
                    ok += (text in [x[0] for x in r]) if text is not None else 0
                row["ms"][k] = statistics.median(per)
                row["read"][k] = ok / len(cases) if cases[0][1] is not None else None
            rows.append(row)
            print(f"{name:46s} " + " ".join(f"{row['ms'][k]:>13.2f}" for k in D))
    json.dump(rows, open(outp, "w"), indent=1)
