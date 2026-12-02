"""Regression tests for defects found by the adversarial review."""
import ctypes, os, sys
import numpy as np, segno
from segno import consts, encoder as E
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import fqr

ALNUM = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"
ERR = {"L": consts.ERROR_LEVEL_L, "M": consts.ERROR_LEVEL_M, "Q": consts.ERROR_LEVEL_Q, "H": consts.ERROR_LEVEL_H}


class Bits(list):
    """Raw data bit stream of a version 1-9 symbol."""

    def put(self, val, n):
        self.extend((val >> i) & 1 for i in reversed(range(n)))
        return self

    def alnum(self, t):
        self.put(2, 4).put(len(t), 9)
        for i in range(0, len(t) - 1, 2):
            self.put(ALNUM.index(t[i]) * 45 + ALNUM.index(t[i + 1]), 11)
        return self.put(ALNUM.index(t[-1]), 6) if len(t) % 2 else self

    def byte(self, data):
        self.put(4, 4).put(len(data), 8)
        for c in data:
            self.put(c, 8)
        return self

    def kanji(self, sjis):
        self.put(8, 4).put(len(sjis) // 2, 8)
        for i in range(0, len(sjis), 2):
            c = (sjis[i] << 8) | sjis[i + 1]
            c -= 0x8140 if c < 0xE040 else 0xC140
            self.put((c >> 8) * 0xC0 + (c & 0xFF), 13)
        return self


def raw_symbol(version, error, bits, pad="iso"):
    """Symbol matrix from raw data bits (built with segno's internals). pad: how the
    space after the terminator is filled: iso (EC/11), segno (a zero byte first),
    zero, or junk."""
    cap = consts.SYMBOL_CAPACITY[version][ERR[error]]
    b = list(bits) + [0] * min(cap - len(bits), 4)
    b += [0] * (-len(b) % 8)
    if pad == "segno":
        b += [0] * min(8, cap - len(b))
    k = 0
    while len(b) < cap:
        byte = {"zero": 0, "junk": (0x5A, 0xC3, 0x99, 0x3C)[k % 4]}.get(pad, (0xEC, 0x11)[k % 2])
        b += [(byte >> i) & 1 for i in reversed(range(8))]
        k += 1
    buff = E.make_final_message(version, ERR[error], E.Buffer(b))
    width = E.calc_matrix_size(version)
    matrix = E.make_matrix(width, width)
    E.add_finder_patterns(matrix, width, width)
    E.add_alignment_patterns(matrix, width, width)
    E.add_codewords(matrix, buff, version)
    mask, matrix = E.find_and_apply_best_mask(matrix, width, width, None)
    E.add_format_info(matrix, version, ERR[error], mask)
    E.add_version_info(matrix, version)
    return np.array(matrix, dtype=np.uint8)


def draw(m, scale=4, border=4):
    return (255 - 255 * np.kron(np.pad(m, border), np.ones((scale, scale), np.uint8))).astype(np.uint8)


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

    # 6. FNC1, Kanji and ECI: the payload bytes are exact and the text follows the segments
    r = fqr.scan(draw(raw_symbol(3, "M", Bits().put(5, 4).alnum("0104912345123459%10AB%%1"))))
    check("FNC1 in first position: % is the GS separator, %% a percent sign",
          bool(r) and r[0].fnc1 == 1 and r[0].bytes == b"0104912345123459\x1d10AB%1", repr(r))
    r = fqr.scan(draw(raw_symbol(2, "M", Bits().put(9, 4).put(37, 8).alnum("AB%C"))))
    check("FNC1 in second position", bool(r) and r[0].fnc1 == 2 and r[0].bytes == b"AB\x1dC", repr(r))
    r = fqr.scan(draw(raw_symbol(2, "M", Bits().alnum("50%"))))
    check("without FNC1 a percent sign stays", bool(r) and r[0].fnc1 == 0 and r[0].bytes == b"50%", repr(r))
    sj, u8 = "\u65e5\u672c\u8a9e".encode("shift_jis"), "\u00fc\u20ac".encode("utf-8")
    r = fqr.scan(draw(raw_symbol(3, "M", Bits().kanji(sj).byte(u8).alnum("A1"))))
    ok = bool(r) and r[0].bytes == sj + u8 + b"A1" and r[0].text == "\u65e5\u672c\u8a9e\u00fc\u20acA1"
    ok = ok and [x[0] for x in r[0].segments] == [8, 4, 2] and r[0].segments[1][2:] == (len(sj), len(u8))
    check("Kanji + UTF-8 byte + alphanumeric segments give one text", ok, repr(r))
    r = fqr.scan(draw(raw_symbol(3, "M", Bits().put(7, 4).put(9, 8).byte("\u03b1\u03b2".encode("iso8859-7")))))
    check("ECI 9 (ISO 8859-7) byte segment", bool(r) and r[0].eci == 9 and r[0].text == "\u03b1\u03b2", repr(r))
    r = fqr.scan(draw(raw_symbol(2, "M", Bits().byte("caf\u00e9 au lait".encode("latin-1")))))
    check("Latin-1 bytes without ECI are not taken for Shift-JIS", bool(r) and r[0].text == "caf\u00e9 au lait", repr(r))

    # 7. A block corrected up to its capacity (version 1-L: three errors) is only
    #    accepted with plausible padding; every padding encoders really write must pass.
    def hurt(m, n):  # one wrong module in each of the first n codewords
        m = m.copy()
        for y in (20, 14, 10)[:n]:
            m[y, 20] ^= 1
        return m
    payload = Bits().byte(b"padding")
    for pad in ("iso", "segno", "zero"):
        r = fqr.scan(draw(hurt(raw_symbol(1, "L", payload, pad), 3)))
        check(f"three errors in version 1-L, {pad} padding", bool(r) and r[0].bytes == b"padding", repr(r))
    r = fqr.scan(draw(hurt(raw_symbol(1, "L", payload, "junk"), 2)))
    check("two errors, junk after the terminator: still read", bool(r) and r[0].bytes == b"padding", repr(r))
    r = fqr.scan(draw(hurt(raw_symbol(1, "L", payload, "junk"), 3)))
    check("three errors and junk padding: refused (cannot be told from a miscorrection)", r == [], repr(r))
    # ISO 18004 keeps 3 of the 7 check codewords of version 1-L against misdecoding:
    # without pad codewords to vouch for it, a third error is not corrected
    full = Bits().byte(b"seventeen bytes!!")
    r = fqr.scan(draw(hurt(raw_symbol(1, "L", full), 2)))
    check("version 1-L without padding, two errors: read", bool(r) and r[0].bytes == b"seventeen bytes!!", repr(r))
    r = fqr.scan(draw(hurt(raw_symbol(1, "L", full), 3)))
    check("version 1-L without padding, three errors: refused", r == [], repr(r))

    # 7b. corners come in the order of the symbol, also when it is mirrored
    base = np.pad(qr("corner order", 5, border=4), 20, constant_values=255)
    c0 = fqr.scan(base)[0].corners
    r = fqr.scan(np.ascontiguousarray(base[:, ::-1]))
    w = base.shape[1]
    ok = bool(r) and r[0].mirrored and all(abs(w - x - c0[i][0]) < 2 and abs(y - c0[i][1]) < 2
                                             for i, (x, y) in enumerate(r[0].corners))
    check("mirrored symbol: corners in symbol order", ok, repr(r and r[0].corners))

    # 7c. a small copy next to a large symbol with the same payload is a symbol of its own
    big, small = qr("same payload", 10, border=4), qr("same payload", 3, border=4)
    canvas = np.full((big.shape[0] + 40, big.shape[1] + small.shape[1] + 40), 255, np.uint8)
    canvas[20:20 + big.shape[0], 20:20 + big.shape[1]] = big
    canvas[60:60 + small.shape[0], 20 + big.shape[1]:20 + big.shape[1] + small.shape[1]] = small
    r = fqr.scan(canvas, multi=True)
    check("two symbols with the same payload are both reported", len(r) == 2, repr(r))

    # 7d. Python input: 10-bit data in uint16, float 0..1 with a few overshooting pixels
    b10 = base.astype(np.uint16) * 4
    fl = base.astype(np.float32) / 255
    fl[0, 0] = 1.5
    for name, v in (("uint16 holding 10 bits", b10), ("float 0..1 with an overshooting pixel", fl)):
        r = fqr.scan(v)
        check(f"python input {name}", bool(r) and r[0].text == "corner order", repr(r))
    r = fqr.scan(base, effort=-3) + fqr.scan(base, effort=9)
    check("effort outside 0..2 is clamped", len(r) == 2 and all(x.text == "corner order" for x in r))

    # 8. Micro QR seen in a mirror and / or light on dark
    for ver, text in (("M1", "12345"), ("M2", "ABC12"), ("M3", "fqr 3"), ("M4", "micro qr m4")):
        base = np.pad(qr(text, 5, border=2, micro=True, version=ver), 25, constant_values=255)
        for mir in (False, True):
            for inv in (False, True):
                img = np.ascontiguousarray(base[:, ::-1] if mir else base)
                r = fqr.scan(255 - img if inv else img)
                ok = bool(r) and r[0].text == text and r[0].micro and r[0].mirrored == mir and r[0].inverted == inv
                check(f"Micro QR {ver} mirrored={mir} inverted={inv}", ok, repr(r))

    print("review regression tests:", "all ok" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
