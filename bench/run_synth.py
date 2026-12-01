"""Synthetic robustness sweeps for all decoders.

usage: run_synth.py OUT.json [cases_per_cell]
Each cell renders N random symbols (random payload, rotation, sub-pixel
position, background) with the given degradation and counts correct reads.
A result with a different payload counts as a misread.
"""
import json, os, sys, time
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
import decoders as dec_mod

SWEEPS = [
    ("module size [px/module] (blur 0.3 px, noise 4)", "module_px",
     [dict(module_px=m, blur=0.3, noise=4) for m in (3.0, 2.0, 1.5, 1.2, 1.0)]),
    ("blur sigma [px] at 3 px/module (noise 4)", "blur",
     [dict(module_px=3, blur=b, noise=4) for b in (0.5, 1.0, 1.5, 2.0, 2.4)]),
    ("noise sigma [grey levels] at 3 px/module", "noise",
     [dict(module_px=3, noise=n) for n in (20, 40, 60, 80, 110)]),
    ("perspective strength at 4 px/module (noise 4)", "tilt",
     [dict(module_px=4, tilt=t, noise=4) for t in (0.2, 0.4, 0.6)]),
    ("low contrast at 3 px/module (uneven lighting 0.6, noise 4)", "contrast",
     [dict(module_px=3, contrast=c, gradient=0.6, noise=4) for c in (0.3, 0.15, 0.08)]),
    ("combined: 2 px/module, blur 1.0, noise 15, perspective 0.25", "module_px",
     [dict(module_px=2, blur=1.0, noise=15, tilt=0.25)]),
    ("version 10 (57x57) at 2 px/module, blur 0.6, noise 8", "module_px",
     [dict(module_px=2, blur=0.6, noise=8, version=10)]),
]
_D = None


def work(job):
    global _D
    si, ci, seed = job
    if _D is None:
        _D = dec_mod.make_decoders()
    cfg = SWEEPS[si][2][ci]
    text, ver, imgs = synth.make_case(seed, **cfg)
    out = {"s": si, "c": ci, "ok": {}, "bad": {}, "ms": {}}
    for k, f in _D.items():
        t = time.perf_counter()
        r = [x[0] for x in f(imgs[0])]
        out["ms"][k] = (time.perf_counter() - t) * 1000
        out["ok"][k] = text in r
        out["bad"][k] = any(x != text for x in r)
    return out


if __name__ == "__main__":
    outp = sys.argv[1]
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 100
    jobs = [(si, ci, seed) for si, sw in enumerate(SWEEPS) for ci in range(len(sw[2])) for seed in range(n)]
    with Pool(4) as pool:
        rows = pool.map(work, jobs, chunksize=4)
    names = list(rows[0]["ok"])
    table = []
    for si, (title, key, cells) in enumerate(SWEEPS):
        print("\n" + title)
        print(f"{'':>8s} " + " ".join(f"{nm:>17s}" for nm in names))
        for ci, cfg in enumerate(cells):
            rs = [r for r in rows if r["s"] == si and r["c"] == ci]
            rate = {nm: sum(r["ok"][nm] for r in rs) / len(rs) * 100 for nm in names}
            bad = {nm: sum(r["bad"][nm] for r in rs) for nm in names}
            ms = {nm: sum(r["ms"][nm] for r in rs) / len(rs) for nm in names}
            table.append({"sweep": title, "key": key, "cfg": cfg, "rate": rate, "misread": bad, "ms": ms, "n": len(rs)})
            print(f"{cfg[key]:>8} " + " ".join(f"{rate[nm]:>16.0f}%" for nm in names))
    print("\nmisreads:", {nm: sum(t["misread"][nm] for t in table) for nm in names})
    json.dump({"names": names, "table": table}, open(outp, "w"), indent=1)
