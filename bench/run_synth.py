"""Synthetic robustness sweeps for all decoders.

usage: run_synth.py OUT.json [cases_per_cell]
Each cell renders N random symbols (random payload, rotation, sub-pixel
position, background) with the given degradation and counts correct reads.
A result with a different payload counts as a misread.

The seeds start at SEED0 = 100000: the development of fqr used seeds 0..59
(and 5000..5059 as a hold-out), so none of these images was seen before.
"""
import json, os, sys, time
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
import decoders as dec_mod

SEED0 = 100000
# (title, [(row label, make_case arguments), ...])
SWEEPS = [
    ("module size [px/module] (blur 0.3 px, noise 4)",
     [(str(m), dict(module_px=m, blur=0.3, noise=4)) for m in (3.0, 2.0, 1.5, 1.2, 1.0)]),
    ("Gaussian blur sigma [px] at 3 px/module (noise 4)",
     [(str(b), dict(module_px=3, blur=b, noise=4)) for b in (0.5, 1.0, 1.5, 2.0, 2.4)]),
    ("defocus, disk radius [px] at 3 px/module (noise 4)",
     [(str(r), dict(module_px=3, defocus=r, noise=4)) for r in (2.0, 3.0, 4.0)]),
    ("motion blur length [px] at 4.5 px/module (noise 3)",
     [(str(l), dict(module_px=4.5, motion=l, noise=3)) for l in (6.0, 9.0, 12.0)]),
    ("noise sigma [grey levels] at 3 px/module",
     [(str(n), dict(module_px=3, noise=n)) for n in (20, 40, 60, 80, 110)]),
    ("perspective strength at 4 px/module (noise 4)",
     [(str(t), dict(module_px=4, tilt=t, noise=4)) for t in (0.2, 0.4, 0.6)]),
    ("curved surface: rows bent by a fraction of the symbol width, at 4 px/module (noise 4)",
     [(str(b), dict(module_px=4, bow=b, noise=4)) for b in (0.02, 0.03, 0.04)]),
    ("low contrast at 3 px/module (uneven lighting 0.6, noise 4)",
     [(str(c), dict(module_px=3, contrast=c, gradient=0.6, noise=4)) for c in (0.3, 0.15, 0.08)]),
    ("lighting at 4 to 4.5 px/module",
     [("hard shadow 0.75", dict(module_px=4, shadow=0.75, noise=5)),
      ("40 grey levels + shadow 0.5", dict(module_px=4.5, contrast=0.16, shadow=0.5, gradient=0.5, noise=3)),
      ("the same, light on dark", dict(module_px=4.5, contrast=0.16, shadow=0.4, invert=True, noise=3)),
      ("glare spot 0.3 at 50 grey levels", dict(module_px=4.5, contrast=0.2, glare=0.3, gradient=0.5, noise=3))]),
    ("combined",
     [("2 px/module, blur 1.0, noise 15, perspective 0.25", dict(module_px=2, blur=1.0, noise=15, tilt=0.25)),
      ("2.8 px/module, blur 1.5, shadow, noise 25, perspective 0.15",
       dict(module_px=2.8, blur=0.55 * 2.8, shadow=0.35, noise=25, tilt=0.15)),
      ("salt and pepper 14 % at 4 px/module", dict(module_px=4, saltpepper=0.14))]),
    ("version 10 (57x57)",
     [("2 px/module, blur 0.6, noise 8", dict(module_px=2, blur=0.6, noise=8, version=10))]),
]
_D = None


def work(job):
    global _D
    si, ci, seed = job
    if _D is None:
        _D = dec_mod.make_decoders()
    text, ver, imgs = synth.make_case(seed, **SWEEPS[si][1][ci][1])
    out = {"s": si, "c": ci, "seed": seed, "ok": {}, "bad": {}, "ms": {}}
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
    jobs = [(si, ci, SEED0 + seed) for si, sw in enumerate(SWEEPS) for ci in range(len(sw[1])) for seed in range(n)]
    with Pool(4) as pool:
        rows = pool.map(work, jobs, chunksize=4)
    names = list(rows[0]["ok"])
    table = []
    for si, (title, cells) in enumerate(SWEEPS):
        print("\n" + title)
        print(f"{'':>30s} " + " ".join(f"{nm[:13]:>13s}" for nm in names))
        for ci, (label, cfg) in enumerate(cells):
            rs = sorted((r for r in rows if r["s"] == si and r["c"] == ci), key=lambda r: r["seed"])
            rate = {nm: sum(r["ok"][nm] for r in rs) / len(rs) * 100 for nm in names}
            bad = {nm: sum(r["bad"][nm] for r in rs) for nm in names}
            ms = {nm: sum(r["ms"][nm] for r in rs) / len(rs) for nm in names}
            # per-case outcome (one character per seed) for paired comparisons
            hits = {nm: "".join("1" if r["ok"][nm] else "0" for r in rs) for nm in names}
            table.append({"sweep": title, "label": label, "cfg": cfg, "rate": rate, "misread": bad, "ms": ms,
                          "n": len(rs), "hits": hits})
            print(f"{label[:30]:>30s} " + " ".join(f"{rate[nm]:>12.0f}%" for nm in names))
    print("\nmisreads:", {nm: sum(t["misread"][nm] for t in table) for nm in names})
    json.dump({"names": names, "seed0": SEED0, "table": table}, open(outp, "w"), indent=1)
