#!/usr/bin/env python3
"""Development evaluation of fqr only (uses the libfqr.so of THIS checkout: ../build or $FQR_LIB).

    dev_eval.py x [family,...]      extended synthetic families (see FAMILIES)
    dev_eval.py n [category,...]    neonqr "Suite A" images      ($NEON_SUITE_DIR)
    dev_eval.py q [category,...]    qrscan synthetic suite        ($QSUITE_PKL, pickled samples)
    dev_eval.py real [category,...] BoofCV photographs            ($BOOF_DIR)
options:  --holdout   use the held-out seeds / pickle (never tune on these)
          --effort N  (default 2)      --n N   cases per family (x only)
          --fails     list failing case ids      --only ID   run one case (use with FQR_TRACE=1)

A case counts as read when the expected payload is returned; any other returned
text is reported as MISREAD (must stay at zero).
"""
import argparse, collections, glob, json, os, pickle, sys, time
from multiprocessing import Pool

import cv2
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "python"))
import fqr
import synth

# family -> synth.make_case arguments (module_px first). Blur and motion are given in pixels.
FAMILIES = collections.OrderedDict([
    # heavy defocus: sigma = 0.85 / 1.0 / 1.15 modules at 5 px per module
    ("defocus_085", dict(module_px=5, blur=0.85 * 5, noise=3)),
    ("defocus_100", dict(module_px=5, blur=1.00 * 5, noise=3)),
    ("defocus_115", dict(module_px=5, blur=1.15 * 5, noise=3)),
    # linear motion blur of 2.0 / 2.7 modules, random direction
    ("motion_20", dict(module_px=4.5, motion=2.0 * 4.5, noise=3)),
    ("motion_27", dict(module_px=4.5, motion=2.7 * 4.5, noise=3)),
    # low contrast (about 40 grey levels) with a hard shadow / glare / inverted
    ("lowc_shadow", dict(module_px=4.5, contrast=0.16, shadow=0.5, gradient=0.5, noise=3)),
    ("lowc_glare", dict(module_px=4.5, contrast=0.2, glare=0.3, gradient=0.5, noise=3)),
    ("lowc_inv", dict(module_px=4.5, contrast=0.16, shadow=0.4, invert=True, noise=3)),
    ("shadow_full", dict(module_px=4, shadow=0.75, noise=5)),
    # tiny symbols
    ("tiny_10", dict(module_px=1.0, blur=0.3, noise=4)),
    ("tiny_11", dict(module_px=1.1, blur=0.3, noise=4)),
    # combined
    ("combo_a", dict(module_px=2, blur=1.0, noise=15, tilt=0.25)),
    ("combo_b", dict(module_px=2.8, blur=0.55 * 2.8, shadow=0.35, noise=25, tilt=0.15)),
    ("saltpepper", dict(module_px=4, saltpepper=0.14)),
    # regression guards (must stay at ~100%)
    ("g_clean3", dict(module_px=3, blur=0.3, noise=4)),
    ("g_tiny15", dict(module_px=1.5, blur=0.3, noise=4)),
    ("g_blur20", dict(module_px=3, blur=2.0, noise=4)),
    ("g_noise80", dict(module_px=3, noise=80)),
    ("g_tilt04", dict(module_px=4, tilt=0.4, noise=4)),
    ("g_v10", dict(module_px=2, blur=0.6, noise=8, version=10)),
    ("g_lowc", dict(module_px=3, contrast=0.15, gradient=0.6, noise=4)),
    # 20 grey levels under uneven lighting
    ("lowc_008", dict(module_px=3, contrast=0.08, gradient=0.6, noise=4)),
    # label on a curved surface
    ("bow_03", dict(module_px=4, bow=0.03, noise=4)),
    ("bow_04", dict(module_px=4, bow=0.04, noise=4)),
])
EFFORT = 2


def _score(texts, expected):
    exp = collections.Counter(expected)
    ok = 0
    for g in texts:
        if exp[g] > 0:
            exp[g] -= 1
            ok += 1
    return ok, sum(1 for g in texts if g not in expected)


def _run(job):
    name, cid, img, expected, multi = job
    t = time.perf_counter()
    res = fqr.scan(img, effort=EFFORT, multi=multi)
    dt = time.perf_counter() - t
    ok, bad = _score([r.text for r in res], expected)
    return name, cid, ok, len(expected), bad, dt


BASE = None   # --base: first seed of the x families (default 0, or 5000 with --holdout)


def jobs_x(sel, holdout, n):
    base = BASE if BASE is not None else (5000 if holdout else 0)
    for fam, cfg in FAMILIES.items():
        if sel and fam not in sel:
            continue
        for i in range(n):
            text, ver, imgs = synth.make_case(base + i, **cfg)
            yield fam, base + i, imgs[0], [text], False


def jobs_n(sel, holdout, n):
    root = os.environ.get("NEON_SUITE_DIR", "")
    man = json.load(open(os.path.join(root, "manifest.json")))
    for i, case in enumerate(man):
        if len(case["frames"]) != 1 or (sel and case["category"] not in sel):
            continue
        yield case["category"], i, cv2.imread(os.path.join(root, case["frames"][0]), 0), [case["payload"]], False


def jobs_q(sel, holdout, n):
    pk = os.environ.get("QSUITE_HOLDOUT_PKL" if holdout else "QSUITE_PKL", "")
    data = pickle.load(open(pk, "rb"))
    for cat, samples in data.items():
        if sel and cat not in sel:
            continue
        for i, (img, texts, level, micro) in enumerate(samples):
            yield f"{cat}/{level}", i, img, list(texts), True


def _quads(txt):
    lines = [l.strip() for l in open(txt).read().splitlines() if l.strip() and not l.startswith("#")]
    out = []
    if "SETS" in lines:
        for l in lines[lines.index("SETS") + 1:]:
            v = [float(x) for x in l.split()]
            if len(v) >= 8:
                out.append(np.array(v[:8]).reshape(4, 2))
    else:
        pts = [[float(x) for x in l.split()] for l in lines]
        for i in range(0, len(pts) - 3, 4):
            out.append(np.array(pts[i:i + 4]))
    return out


def _run_real(path):
    # as stored: the labels are in stored-pixel coordinates, not EXIF-rotated ones
    img = cv2.imread(path, cv2.IMREAD_GRAYSCALE | cv2.IMREAD_IGNORE_ORIENTATION)
    quads = _quads(os.path.splitext(path)[0] + ".txt")
    t = time.perf_counter()
    res = fqr.scan(img, effort=EFFORT, multi=True)
    dt = time.perf_counter() - t
    hit = [False] * len(quads)
    for r in res:
        cx = sum(p[0] for p in r.corners) / 4
        cy = sum(p[1] for p in r.corners) / 4
        for i, q in enumerate(quads):
            if cv2.pointPolygonTest(q.astype(np.float32), (float(cx), float(cy)), False) >= 0:
                hit[i] = True
    cat = os.path.basename(os.path.dirname(path))
    return cat, os.path.basename(path), sum(hit), len(quads), 0, dt


def main():
    global EFFORT, BASE
    ap = argparse.ArgumentParser()
    ap.add_argument("set", choices=["x", "n", "q", "real"])
    ap.add_argument("sel", nargs="?", default="")
    ap.add_argument("--holdout", action="store_true")
    ap.add_argument("--effort", type=int, default=2)
    ap.add_argument("--n", type=int, default=40)
    ap.add_argument("--fails", action="store_true")
    ap.add_argument("--only", type=int, default=None)
    ap.add_argument("--procs", type=int, default=2)
    ap.add_argument("--base", type=int, default=None)
    a = ap.parse_args()
    EFFORT = a.effort
    BASE = a.base
    sel = [x for x in a.sel.split(",") if x]
    if a.set == "real":
        root = os.environ.get("BOOF_DIR", "")
        files = sorted(glob.glob(os.path.join(root, "detection", "*", "*.jpg")) +
                       glob.glob(os.path.join(root, "detection", "*", "*.png")))
        files = [f for f in files if not sel or os.path.basename(os.path.dirname(f)) in sel]
        with Pool(a.procs) as pool:
            rows = pool.map(_run_real, files, chunksize=2)
    else:
        jobs = list({"x": jobs_x, "n": jobs_n, "q": jobs_q}[a.set](sel, a.holdout, a.n))
        if a.only is not None:
            jobs = [j for j in jobs if j[1] == a.only]
            rows = [_run(j) for j in jobs]
        else:
            with Pool(a.procs) as pool:
                rows = pool.map(_run, jobs, chunksize=4)
    agg = collections.OrderedDict()
    for name, cid, ok, exp, bad, dt in rows:
        g = agg.setdefault(name, [0, 0, 0, 0.0, 0, []])
        g[0] += ok; g[1] += exp; g[2] += bad; g[3] += dt; g[4] += 1
        if ok < exp:
            g[5].append(cid)
    tot = [0, 0, 0, 0.0, 0]
    for name, g in agg.items():
        line = f"{name:34s} {g[0]:4d}/{g[1]:4d}  {1000 * g[3] / g[4]:8.1f} ms"
        if g[2]:
            line += f"  MISREAD {g[2]}"
        if a.fails and g[5]:
            line += f"  fails {g[5][:30]}"
        print(line)
        for i in range(5):
            tot[i] += g[i]
    print(f"TOTAL {tot[0]}/{tot[1]} = {100.0 * tot[0] / max(1, tot[1]):.1f}%  misreads {tot[2]}  "
          f"mean {1000 * tot[3] / max(1, tot[4]):.1f} ms")


if __name__ == "__main__":
    main()
