"""Multi-frame benchmark: K frames of the same symbol (hand jitter + independent noise).

Single-frame decoders succeed if ANY of the K frames decodes; fqr-multiframe
fuses the frames with fqr.MultiFrameScanner (and neonqr-multiframe with the
fusion scanner of that library, if NEONQR_LIB is set).

The first five conditions are those of the first version of this benchmark.
The last four were added, harder, before any result on them was looked at.
Seeds start at 100000 (never used during development).

usage: run_multiframe.py OUT.json [cases_per_condition]
"""
import json, os, sys, time
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
import decoders as dec_mod

CONDITIONS = [
    ("blur sigma 2.4 px at 3 px/module, noise 5", dict(module_px=3, blur=2.4, noise=5)),
    ("blur sigma 2.5 px at 3 px/module, noise 5", dict(module_px=3, blur=2.5, noise=5)),
    ("noise sigma 140 at 3 px/module", dict(module_px=3, noise=140)),
    ("1.0 px/module, blur 0.3, noise 6", dict(module_px=1.0, blur=0.3, noise=6)),
    ("2 px/module, blur 1.3, noise 20", dict(module_px=2, blur=1.3, noise=20)),
    ("blur sigma 2.8 px at 3 px/module, noise 8", dict(module_px=3, blur=2.8, noise=8)),
    ("noise sigma 180 at 3 px/module", dict(module_px=3, noise=180)),
    ("0.9 px/module, blur 0.3, noise 6", dict(module_px=0.9, blur=0.3, noise=6)),
    ("2 px/module, blur 1.6, noise 25", dict(module_px=2, blur=1.6, noise=25)),
]
SEED0 = 100000
KS = [1, 2, 4, 8, 16]
SINGLE = os.environ.get("BENCH_MF_SINGLE", "fqr,qrscan-thorough,neonqr-robust,zxing-cpp,wechat").split(",")
_D = None


def work(args):
    global _D
    ci, seed = args
    if _D is None:
        _D = dec_mod.make_decoders(SINGLE)
    import fqr
    name, cfg = CONDITIONS[ci]
    text, ver, imgs = synth.make_case(seed, frames=max(KS), jitter=1.5, **cfg)
    out = {"cond": ci, "seed": seed, "first": {}, "bad": {}}
    for k, f in _D.items():   # index of the first frame that decodes correctly (-1: none)
        first, bad = -1, 0
        for i, im in enumerate(imgs):
            r = [x[0] for x in f(im)]
            bad += any(x != text for x in r)
            if text in r:
                first = i
                break
        out["first"][k] = first
        out["bad"][k] = bad
    mf = fqr.MultiFrameScanner(effort=2)
    first, bad, t = -1, 0, 0.0
    for i, im in enumerate(imgs):
        t0 = time.perf_counter()
        r = mf.feed(im)
        t += time.perf_counter() - t0
        if any(x.text != text for x in r):
            bad += 1
        if text in [x.text for x in r]:
            first = i
            break
    out["first"]["fqr-multiframe"] = first
    out["mf_ms_per_frame"] = t / (max(first, 0) + 1 if first >= 0 else len(imgs)) * 1000
    out["mf_misread"] = bad
    nlib = os.environ.get("NEONQR_LIB", "")
    if nlib:   # the other library with a fusion scanner
        nmf = dec_mod.NeonMultiFrame(nlib)
        first, nbad = -1, 0
        for i, im in enumerate(imgs):
            r = [x[0] for x in nmf.feed(im)]
            if any(x != text for x in r):
                nbad += 1
            if text in r:
                first = i
                break
        out["first"]["neonqr-multiframe"] = first
        out["neon_mf_misread"] = nbad
    return out


if __name__ == "__main__":
    outp = sys.argv[1]
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 50
    jobs = [(ci, SEED0 + s) for ci in range(len(CONDITIONS)) for s in range(n)]
    with Pool(4) as pool:
        rows = pool.map(work, jobs, chunksize=2)
    json.dump({"conditions": [c[0] for c in CONDITIONS], "ks": KS, "n": n, "rows": rows}, open(outp, "w"))
    names = list(rows[0]["first"])
    for ci, (cname, _) in enumerate(CONDITIONS):
        print(cname)
        rs = [r for r in rows if r["cond"] == ci]
        for nm in names:
            rates = [sum(1 for r in rs if 0 <= r["first"].get(nm, -1) < k) / len(rs) * 100 for k in KS]
            print(f"  {nm:16s} " + " ".join(f"K={k}:{v:5.1f}%" for k, v in zip(KS, rates)))
    print("misreads (fqr-multiframe):", sum(r["mf_misread"] for r in rows),
          " (neonqr-multiframe):", sum(r.get("neon_mf_misread", 0) for r in rows),
          " single-frame:", {k: sum(r["bad"][k] for r in rows) for k in rows[0]["bad"]})
