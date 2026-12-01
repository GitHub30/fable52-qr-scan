import sys, os, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth, decoders
n = int(sys.argv[1]) if len(sys.argv) > 1 else 40
D = decoders.make_decoders(["fqr"])
CFG = [dict(module_px=1.0, blur=0.3, noise=3), dict(module_px=3, blur=2.0, noise=5), dict(module_px=3, blur=2.5, noise=5),
       dict(module_px=2, blur=1.0, noise=15, tilt=0.25)]
out = []
for cfg in CFG:
    ok = 0; t = 0
    for s in range(n):
        text, ver, imgs = synth.make_case(s, **cfg)
        t0 = time.perf_counter(); r = [x[0] for x in D["fqr"](imgs[0])]; t += time.perf_counter() - t0
        ok += text in r
    out.append(f"{ok}/{n} {t / n * 1000:.1f}ms")
print("  |  ".join(out))
