"""Regression tests for the robustness features (needs numpy, opencv, segno)."""
import os, sys
import numpy as np, cv2
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bench"))
import fqr, synth

def rate(cfg, n=20, **kw):
    ok = bad = 0
    for s in range(n):
        text, ver, imgs = synth.make_case(s, **cfg)
        r = [x.text for x in fqr.scan(imgs[0], **kw)]
        ok += text in r
        bad += any(x != text for x in r)
    return ok / n, bad

def main():
    fails = 0
    def check(name, cond, detail=""):
        nonlocal fails
        print(("ok   " if cond else "FAIL ") + name, detail)
        fails += not cond
    for name, cfg, minimum in (
        ("tiny 1.5 px/module", dict(module_px=1.5, blur=0.6, noise=5), 0.9),
        ("blur sigma 2.0 px at 3 px/module", dict(module_px=3, blur=2.0, noise=5), 0.85),
        ("noise sigma 70", dict(module_px=3, noise=70), 0.9),
        ("perspective", dict(module_px=6, tilt=0.4, noise=5), 0.9),
        ("version 10", dict(module_px=2, blur=0.6, noise=8, version=10), 0.8),
    ):
        r, bad = rate(cfg)
        check(name, r >= minimum and bad == 0, f"rate {r:.2f} misreads {bad}")
    r, bad = rate(dict(module_px=4, noise=3), effort=0)
    check("fast mode clean", r == 1.0 and bad == 0, f"rate {r:.2f}")

    # multi-frame fusion must beat single frames where single frames mostly fail
    cfg = dict(module_px=2, blur=1.3, noise=20)
    single = fused = 0
    for s in range(12):
        text, ver, imgs = synth.make_case(s, frames=6, jitter=1.5, **cfg)
        single += any(text in [x.text for x in fqr.scan(im)] for im in imgs[:1])
        mf = fqr.MultiFrameScanner()
        got = False
        for im in imgs:
            res = mf.feed(im)
            assert all(x.text == text for x in res), "multi-frame misread"
            got = got or any(x.text == text for x in res)
        fused += got
    check("multi-frame fusion", fused >= 10 and fused > single, f"single {single}/12 fused {fused}/12")

    # several symbols in one image
    canvas = np.full((300, 520), 200, np.uint8)
    texts = []
    for i in range(3):
        text, ver, imgs = synth.make_case(100 + i, module_px=3, noise=0, canvas=(160, 160))
        canvas[70:230, 10 + i * 170:170 + i * 170] = imgs[0]
        texts.append(text)
    got = sorted(x.text for x in fqr.scan(canvas, multi=True))
    check("multiple symbols", got == sorted(texts), f"{len(got)}/3")

    # no false reads on images without a symbol
    rs = np.random.RandomState(0)
    false_reads = 0
    for i in range(60):
        kind = i % 3
        if kind == 0:
            img = rs.randint(0, 256, (240, 320)).astype(np.uint8)
        elif kind == 1:
            img = (rs.rand(60, 80) > 0.5).astype(np.uint8) * 255
            img = cv2.resize(img, (320, 240), interpolation=cv2.INTER_NEAREST)
        else:
            img = np.full((240, 320), 220, np.uint8)
            for _ in range(30):
                cv2.putText(img, "QR%d" % rs.randint(1000), (rs.randint(0, 260), rs.randint(15, 235)),
                            cv2.FONT_HERSHEY_SIMPLEX, rs.uniform(0.4, 1.0), 0, 1)
        false_reads += len(fqr.scan(img))
    check("no false reads on 60 symbol-free images", false_reads == 0, f"{false_reads}")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
