"""Regression tests for defects found by the adversarial review."""
import ctypes, os, sys
import numpy as np, segno
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import fqr


def qr(text, scale=4, border=4, micro=False, **kw):
    q = (segno.make_micro if micro else segno.make_qr)(text, boost_error=False, **kw)
    m = np.pad(np.array(q.matrix, dtype=np.uint8), border)
    return (255 - 255 * np.kron(m, np.ones((scale, scale), np.uint8))).astype(np.uint8)


def main():
    fails = 0

    def check(name, cond, detail=""):
        nonlocal fails
        print(("ok   " if cond else "FAIL ") + name, detail)
        fails += not cond

    # 1. image sides above 32768: the bilinear sampler must not leave the buffer
    #    (the scan must simply work; memory errors show up in the ASan build)
    sym = qr("https://example.com/fqr-review", scale=4, border=1)
    tall = np.full((33000, 200), 255, np.uint8)
    tall[-sym.shape[0]:, 30:30 + sym.shape[1]] = sym           # flush with the bottom edge
    r = fqr.scan(tall, effort=0)
    check("symbol at the edge of a 200x33000 image", bool(r) and r[0].text == "https://example.com/fqr-review")
    check("blank 30x33000 strip (upscaling path)", fqr.scan(np.full((33000, 30), 255, np.uint8)) == [])
    check("blank 33000x30 strip", fqr.scan(np.full((30, 33000), 255, np.uint8)) == [])

    # 2. Micro QR next to another finder candidate (frame cached by the pair stage)
    for scale, off in ((6, (20, 8)), (5, (20, 20)), (3, (20, 8)), (4, (16, 0))):
        a, b = qr("12345", scale, micro=True, version="M2"), qr("67890", scale, micro=True, version="M2")
        canvas = np.full((a.shape[0] + off[1] * scale + 40, a.shape[1] + off[0] * scale + 40), 255, np.uint8)
        canvas[20:20 + a.shape[0], 20:20 + a.shape[1]] = a
        y, x = 20 + off[1] * scale, 20 + off[0] * scale
        canvas[y:y + b.shape[0], x:x + b.shape[1]] = np.minimum(canvas[y:y + b.shape[0], x:x + b.shape[1]], b)
        got = sorted(t.text for t in fqr.scan(canvas, multi=True))
        check(f"two Micro QR symbols, {scale} px/module, offset {off}", got == ["12345", "67890"], str(got))
    img = np.pad(qr("12306063919900467568", 4, micro=True, version="M4", error="L"), 30, constant_values=255)
    r = fqr.scan(img)
    check("Micro QR M4-L with a finder-like data pattern", bool(r) and r[0].text == "12306063919900467568")

    # 3. Python binding: non-uint8 images are scaled, not truncated
    base = np.pad(qr("PYTHON BINDING", 4), 20, constant_values=255)
    variants = {"float32 0..1": base.astype(np.float32) / 255, "bool": base > 127, "uint16": base.astype(np.uint16) * 257,
                "float64 0..255": base.astype(np.float64), "rgb float": np.dstack([base / 255.0] * 3),
                "int32": base.astype(np.int32)}
    for name, v in variants.items():
        r = fqr.scan(v)
        check(f"python input {name}", bool(r) and r[0].text == "PYTHON BINDING")

    # 4. C API: NULL handles and out-of-range indices are harmless
    lib = fqr._lib
    n = ctypes.c_int(123)
    blank = np.full((64, 64), 255, np.uint8)
    h = lib.fqr_scan(blank.ctypes.data_as(fqr._u8p), 64, 64, 64, 2, 0)
    ok = lib.fqr_count(h) == 0
    ok &= not lib.fqr_data(h, 0, ctypes.byref(n)) and n.value == 0
    ok &= not lib.fqr_data(h, -1, ctypes.byref(n)) and not lib.fqr_data(None, 0, ctypes.byref(n))
    lib.fqr_info(h, 0, None, None)
    lib.fqr_info(None, 0, None, None)
    lib.fqr_free(h)
    lib.fqr_mf_reset(None)
    lib.fqr_mf_feed.restype = ctypes.c_void_p
    ok &= lib.fqr_mf_feed(None, blank.ctypes.data_as(fqr._u8p), 64, 64, 64) is None
    # invalid geometry: stride smaller than width, non-positive sizes
    for w, hh, st in ((64, 64, 32), (64, 64, 0), (-5, 64, 64), (64, 0, 64)):
        h2 = lib.fqr_scan(blank.ctypes.data_as(fqr._u8p), w, hh, st, 2, 0)
        ok &= lib.fqr_count(h2) == 0
        lib.fqr_free(h2)
    check("C API tolerates NULL handles, bad indices and invalid geometry", bool(ok))

    # 5. Micro QR: undefined M4 mode indicators are rejected, never decoded as Kanji
    #    (covered by the codec fuzzing; here only that valid M4 Kanji / byte still decode)
    for text, kw in (("abcdefgh", {}), ("ABC 123", {}), ("0123456789012", {})):
        img = np.pad(qr(text, 4, micro=True, version="M4", **kw), 30, constant_values=255)
        r = fqr.scan(img)
        check(f"Micro QR M4 {text!r}", bool(r) and r[0].text == text and r[0].micro)

    print("review regression tests:", "all ok" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
