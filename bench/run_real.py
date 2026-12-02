"""Evaluate decoders on the BoofCV QR benchmark images (real photographs).

usage: run_real.py DATASET_DIR OUT.json [decoder,decoder,...]

The 'detection' part has hand-labelled symbol outlines but no payloads. A
labelled symbol counts as read when a decoder returns a result whose centre
lies inside its outline.
"""
import glob, json, os, sys, time
from multiprocessing import Pool

import cv2
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decoders as dec_mod

_D = None
NAMES = None


def load_quads(txt):
    """Ground-truth symbol outlines (list of 4x2 arrays)."""
    quads = []
    try:
        lines = [l.strip() for l in open(txt).read().splitlines() if l.strip() and not l.startswith("#")]
    except OSError:
        return quads
    if "SETS" in lines:
        for l in lines[lines.index("SETS") + 1:]:
            v = [float(x) for x in l.split()]
            if len(v) >= 8:
                quads.append(np.array(v[:8]).reshape(4, 2))
    else:
        pts = [[float(x) for x in l.split()] for l in lines]
        for i in range(0, len(pts) - 3, 4):
            quads.append(np.array(pts[i:i + 4]))
    return quads


def load_gray(path):
    """Grey image as stored. OpenCV would otherwise turn the image by its EXIF
    orientation, and the labels of the data set are in stored-pixel coordinates
    (24 photographs with 437 of the 1232 labelled symbols are affected)."""
    return cv2.imread(path, cv2.IMREAD_GRAYSCALE | cv2.IMREAD_IGNORE_ORIENTATION)


def work(path):
    global _D
    if _D is None:
        _D = dec_mod.make_decoders(NAMES, multi=True)
    im = load_gray(path)
    quads = load_quads(os.path.splitext(path)[0] + ".txt")
    for q in quads:  # a label outside the image means image and labels do not belong together
        cx, cy = q.mean(axis=0)
        assert 0 <= cx < im.shape[1] and 0 <= cy < im.shape[0], (path, im.shape, q.tolist())
    out = {"path": path, "shape": im.shape, "n": len(quads), "res": {}}
    for k, f in _D.items():
        t = time.perf_counter()
        try:
            r = f(im)
        except Exception:  # decoder crash counts as a miss
            r = []
        ms = (time.perf_counter() - t) * 1000
        hit = [False] * len(quads)
        stray = 0
        for text, cx, cy in r:
            inside = [i for i, q in enumerate(quads)
                      if cv2.pointPolygonTest(q.astype(np.float32), (float(cx), float(cy)), False) >= 0]
            if inside:
                for i in inside:
                    hit[i] = True
            else:
                stray += 1
        out["res"][k] = {"hit": hit, "stray": stray, "texts": sorted({x[0] for x in r}), "ms": ms}
    return out


def work_decoding(path):
    """'decoding' part of the dataset: clean renders with known payloads."""
    global _D
    if _D is None:
        _D = dec_mod.make_decoders(NAMES, multi=True)
    im = load_gray(path)
    truth = open(os.path.splitext(path)[0] + ".txt", "rb").read().decode("utf-8", "replace")
    norm = lambda t: " ".join(t.replace("\r", "").split())
    return {k: any(norm(x[0]) == norm(truth) for x in f(im)) for k, f in _D.items()}


if __name__ == "__main__":
    root, outp = sys.argv[1], sys.argv[2]
    NAMES = sys.argv[3].split(",") if len(sys.argv) > 3 else None
    files = sorted(glob.glob(os.path.join(root, "detection", "*", "*.jpg")) +
                   glob.glob(os.path.join(root, "detection", "*", "*.png")))
    with Pool(4) as pool:
        rows = pool.map(work, files, chunksize=4)
    json.dump(rows, open(outp, "w"))
    cats = sorted({os.path.basename(os.path.dirname(r["path"])) for r in rows})
    names = list(rows[0]["res"])
    print(f"{'category':14s} {'codes':>5s} " + " ".join(f"{n:>14s}" for n in names))
    tot = {n: 0 for n in names}; totn = 0
    for c in cats:
        rs = [r for r in rows if os.path.basename(os.path.dirname(r["path"])) == c]
        n = sum(r["n"] for r in rs); totn += n
        line = f"{c:14s} {n:5d} "
        for nm in names:
            got = sum(sum(r["res"][nm]["hit"]) for r in rs)
            tot[nm] += got
            line += f"{got:14d} "
        print(line)
    print(f"{'TOTAL':14s} {totn:5d} " + " ".join(f"{tot[n]:14d}" for n in names))
    print(f"{'mean ms/img':20s} " + " ".join(f"{sum(r['res'][n]['ms'] for r in rows) / len(rows):14.1f}" for n in names))
    import statistics
    print(f"{'median ms/img':20s} " + " ".join(f"{statistics.median(r['res'][n]['ms'] for r in rows):14.1f}" for n in names))
    dfiles = sorted(glob.glob(os.path.join(root, "decoding", "*.png")))
    if dfiles:
        with Pool(4) as pool:
            drows = pool.map(work_decoding, dfiles)
        print(f"{'decoding set (' + str(len(dfiles)) + ')':20s} " + " ".join(f"{sum(r[n] for r in drows):14d}" for n in names))
        json.dump({"detection": rows, "decoding": drows}, open(outp, "w"))
