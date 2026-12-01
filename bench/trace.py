import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth, ast
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))
import fqr
cfg = eval(sys.argv[1]); seeds = [int(x) for x in sys.argv[2].split(",")]
effort = int(sys.argv[3]) if len(sys.argv) > 3 else 2
for s in seeds:
    text, ver, imgs = synth.make_case(s, **cfg)
    sys.stderr.write(f"=== seed {s} v{ver}\n"); sys.stderr.flush()
    r = fqr.scan(imgs[0], effort=effort)
    sys.stderr.write(f"=== -> {'OK' if r and r[0].text == text else 'FAIL'}\n"); sys.stderr.flush()
