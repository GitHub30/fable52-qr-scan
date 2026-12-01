import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))
import fqr
cfg = eval(sys.argv[1]); seeds = [int(x) for x in sys.argv[2].split(",")]; K = int(sys.argv[3])
for s in seeds:
    text, ver, imgs = synth.make_case(s, frames=K, jitter=1.5, **cfg)
    mf = fqr.MultiFrameScanner(effort=2); first = -1
    for i, im in enumerate(imgs):
        sys.stderr.write(f"--- frame {i}\n"); sys.stderr.flush()
        r = mf.feed(im)
        if text in [x.text for x in r]: first = i; break
    sys.stderr.write(f"=== seed {s} first {first}\n"); sys.stderr.flush()
