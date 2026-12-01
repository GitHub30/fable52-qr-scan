"""Run decoders on the synthetic suite of github.com/GitHub30/opus55-qr-scan.

usage: run_qrscan_suite.py PATH_TO_opus55-qr-scan/bench OUT.json

Images come from that repository's own generator (datasets.generate, default
seed and scale); scoring is the same multiset rule as its run_bench.py:
correct = decoded strings matching an expected payload, false positive = a
decoded string that is not among the expected payloads.
"""
import collections, json, os, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import decoders as dec_mod

sys.path.insert(0, sys.argv[1])
import datasets  # the other repository's dataset generator

D = dec_mod.make_decoders(multi=True)
rows = []
tot = {k: [0, 0, 0, 0.0, 0] for k in D}   # expected, correct, fp, seconds, images
for cat in datasets.CATEGORIES:
    samples = datasets.generate(cat, seed=2026 if len(sys.argv) < 4 else int(sys.argv[3]), scale=1.0)
    agg = {k: collections.defaultdict(lambda: [0, 0, 0, 0.0, 0]) for k in D}
    for s in samples:
        for k, f in D.items():
            best = 1e9
            for _ in range(2):
                t = time.perf_counter(); out = [x[0] for x in f(s.image)]; best = min(best, time.perf_counter() - t)
            exp = collections.Counter(s.texts)
            c = fp = 0
            for g in out:
                if exp[g] > 0:
                    exp[g] -= 1; c += 1
                elif g not in s.texts:
                    fp += 1
            a = agg[k][s.level]
            a[0] += len(s.texts); a[1] += c; a[2] += fp; a[3] += best; a[4] += 1
    for k in D:
        for level, a in agg[k].items():
            rows.append({"category": cat, "level": level, "decoder": k, "expected": a[0], "correct": a[1],
                         "fp": a[2], "ms_mean": 1000 * a[3] / a[4], "images": a[4], "micro": bool(samples[0].micro)})
            for i in range(5):
                tot[k][i] += a[i]
    print(f"{cat:18s} {len(samples):4d} img  " + "  ".join(
        f"{k}: {100 * sum(a[1] for a in agg[k].values()) / max(1, sum(a[0] for a in agg[k].values())):5.1f}%" for k in D), flush=True)
print("TOTAL " + "  ".join(f"{k}: {100 * t[1] / t[0]:.1f}% fp {t[2]} {1000 * t[3] / t[4]:.2f} ms" for k, t in tot.items()))
json.dump(rows, open(sys.argv[2], "w"))
