"""Round-trip test: every version / EC level, clean renders at several scales and rotations."""
import os, sys, random
import numpy as np, segno, cv2
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import fqr

def render(text, version, error, scale, border=4):
    q = segno.make(text, version=version, error=error, micro=False, boost_error=False)
    m = np.array(q.matrix, dtype=np.uint8)
    m = np.pad(m, border)
    img = (255 - 255 * np.kron(m, np.ones((scale, scale), dtype=np.uint8))).astype(np.uint8)
    return img

def main():
    rnd = random.Random(1)
    fails = 0; total = 0
    caps = {}
    for version in range(1, 41):
        for error in "LMQH":
            # fill roughly half of the capacity with random bytes
            n = max(1, int(((version * 4 + 17) ** 2) / 8 * {"L": 0.5, "M": 0.4, "Q": 0.3, "H": 0.2}[error]) - 12)
            data = bytes(rnd.randrange(32, 127) for _ in range(n)).decode()
            for scale, rot in ((3, 0), (4, 90), (2, 0)):
                try:
                    img = render(data, version, error, scale)
                except Exception:
                    data = data[: len(data) // 2]
                    img = render(data, version, error, scale)
                img = np.ascontiguousarray(np.rot90(img, rot // 90))
                total += 1
                r = fqr.scan(img)
                if not r or r[0].bytes != data.encode() or r[0].version != version or r[0].ec_level != error:
                    fails += 1
                    print("FAIL", version, error, scale, rot, r[:1])
    # other modes
    for text, kw in (("0123456789012345678901234567890", {}), ("HELLO WORLD $%*+-./:", {}),
                     ("こんにちは世界", {"encoding": "utf-8"}), ("漢字モード", {"mode": "kanji"})):
        q = segno.make(text, micro=False, **kw)
        m = np.pad(np.array(q.matrix, dtype=np.uint8), 4)
        img = (255 - 255 * np.kron(m, np.ones((4, 4), dtype=np.uint8))).astype(np.uint8)
        r = fqr.scan(img)
        total += 1
        if not r or r[0].text != text:
            fails += 1
            print("FAIL mode", text, r[:1])
    # mirrored symbol
    img = np.ascontiguousarray(render("mirrored symbol test", 3, "M", 4)[:, ::-1])
    r = fqr.scan(img); total += 1
    if not r or r[0].bytes != b"mirrored symbol test" or not r[0].mirrored:
        fails += 1; print("FAIL mirror", r[:1])
    print(f"roundtrip: {total - fails}/{total} ok")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
