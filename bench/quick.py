import sys, os, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth, decoders
names = sys.argv[1].split(",") if len(sys.argv) > 1 and sys.argv[1] != "all" else None
n = int(sys.argv[2]) if len(sys.argv) > 2 else 40
D = decoders.make_decoders(names)
CFG = [dict(module_px=4), dict(module_px=2.0, blur=0.5, noise=5), dict(module_px=1.5, blur=0.6, noise=5),
       dict(module_px=1.2, blur=0.4, noise=3), dict(module_px=1.0, blur=0.3, noise=3),
       dict(module_px=3, blur=1.5, noise=5), dict(module_px=3, blur=2.0, noise=5), dict(module_px=3, blur=2.5, noise=5),
       dict(module_px=3, noise=40), dict(module_px=3, noise=70),
       dict(module_px=2, blur=1.0, noise=15, tilt=0.25), dict(module_px=6, tilt=0.4, noise=5)]
for cfg in CFG:
    res = {k: 0 for k in D}; bad = {k: 0 for k in D}; tm = {k: 0 for k in D}
    for s in range(n):
        text, ver, imgs = synth.make_case(s, **cfg)
        for k, f in D.items():
            t = time.perf_counter(); r = [x[0] for x in f(imgs[0])]; tm[k] += time.perf_counter() - t
            res[k] += text in r
            bad[k] += any(x != text for x in r)
    print(cfg, imgs[0].shape, flush=True)
    print("   ", "  ".join(f"{k}:{res[k]}/{n}{'!' + str(bad[k]) if bad[k] else ''} {tm[k] / n * 1000:.2f}ms" for k in D), flush=True)
