"""Run decoders on the "Suite A" stress cases of github.com/GitHub30/gemini4-neon-qr-scan.

usage: run_neonqr_suite.py DATA_DIR OUT.json

DATA_DIR holds the images written by that repository's own generator
(benchmarks/bench_suite.cpp, exported to PGM) plus manifest.json. A case is
read when the payload is among the returned texts; any other text is counted
as a misread. (The original takes the first result only and stops at the first
non-empty one; the two rules give the same numbers when there are no misreads.)
Multi-frame cases (10 frames): fusion scanners get the frames in order,
single-frame decoders succeed if any frame decodes.

fqr was developed with these 20 images per category in view (they were not
held out), so its numbers here are optimistic compared with fresh images.
"""
import json, os, sys, time

import cv2

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import decoders as dec_mod
import fqr

root, outp = sys.argv[1], sys.argv[2]
man = json.load(open(os.path.join(root, "manifest.json")))
D = dec_mod.make_decoders()
nlib = os.environ.get("NEONQR_LIB", "")
rows = []
for case in man:
    frames = [cv2.imread(os.path.join(root, f), cv2.IMREAD_GRAYSCALE) for f in case["frames"]]
    truth = case["payload"]
    row = {"category": case["category"], "payload": truth, "res": {}}
    if len(frames) == 1:
        for k, f in D.items():
            best = 1e9
            for _ in range(3):
                t = time.perf_counter(); out = [x[0] for x in f(frames[0])]; best = min(best, time.perf_counter() - t)
            row["res"][k] = {"ok": truth in out, "bad": any(x != truth for x in out), "ms": best * 1000}
    else:
        for k, f in D.items():   # best single frame
            ok = bad = False
            t = time.perf_counter()
            for im in frames:
                out = [x[0] for x in f(im)]
                bad |= any(x != truth for x in out)
                if truth in out:
                    ok = True
                    break
            row["res"][k + " (best single frame)"] = {"ok": ok, "bad": bad, "ms": (time.perf_counter() - t) * 1000}
        fusers = {"fqr MultiFrameScanner": lambda: fqr.MultiFrameScanner(effort=2)}
        if nlib:
            fusers["neonqr MultiFrameScanner"] = lambda: dec_mod.NeonMultiFrame(nlib)
        for k, mk in fusers.items():
            mf = mk()
            ok = bad = False
            used = 0
            t = time.perf_counter()
            for im in frames:
                used += 1
                out = mf.feed(im)
                texts = [x.text if hasattr(x, "text") else x[0] for x in out]
                bad |= any(x != truth for x in texts)
                if truth in texts:
                    ok = True
                    break
            row["res"][k] = {"ok": ok, "bad": bad, "ms": (time.perf_counter() - t) * 1000, "frames": used}
    rows.append(row)
json.dump(rows, open(outp, "w"))
cats = []
for r in rows:
    if r["category"] not in cats:
        cats.append(r["category"])
for c in cats:
    rs = [r for r in rows if r["category"] == c]
    print(f"{c} ({len(rs)})")
    for k in rs[0]["res"]:
        ok = sum(r["res"][k]["ok"] for r in rs); bad = sum(r["res"][k]["bad"] for r in rs)
        ms = sorted(r["res"][k]["ms"] for r in rs)[len(rs) // 2]
        print(f"   {k:38s} {ok:3d}/{len(rs)}  misread {bad}  median {ms:8.2f} ms")
single = [r for r in rows if not r["category"].startswith("1") or r["category"].startswith("10")]
print("TOTAL single-frame:", {k: sum(r["res"][k]["ok"] for r in single) for k in single[0]["res"]}, "of", len(single))
