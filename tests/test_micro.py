"""Micro QR round trip: M1-M4, all EC levels and modes, four rotations."""
import os, random, sys
import numpy as np, segno
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import fqr

def main():
    rnd = random.Random(3)
    ok = tot = 0
    for ver in ("M1", "M2", "M3", "M4"):
        for err in (None, "L", "M", "Q"):
            for kind in range(3):
                for rot in range(4):
                    n = rnd.randint(1, 6)
                    if kind == 0:
                        txt = "".join(rnd.choice("0123456789") for _ in range(n + 1))
                    elif kind == 1:
                        txt = "".join(rnd.choice("ABCDEFGHIJ 0123456789") for _ in range(n))
                    else:
                        txt = "".join(rnd.choice("abcdefgh") for _ in range(max(1, n // 2)))
                    try:
                        q = segno.make_micro(txt, version=ver, error=err, boost_error=False)
                    except Exception:
                        continue  # combination not representable
                    m = np.pad(np.array(q.matrix, dtype=np.uint8), 4)
                    img = (255 - 255 * np.kron(m, np.ones((4, 4), np.uint8))).astype(np.uint8)
                    img = np.ascontiguousarray(np.rot90(np.pad(img, 30, constant_values=255), rot))
                    r = fqr.scan(img)
                    tot += 1
                    good = bool(r) and r[0].text == txt and r[0].micro and f"M{r[0].version}" == q.designator[:2]
                    ok += good
                    if not good:
                        print("FAIL", q.designator, repr(txt), rot, r[:1])
    print(f"micro: {ok}/{tot} ok")
    return 0 if ok == tot else 1

if __name__ == "__main__":
    sys.exit(main())
