import sys, os, cv2, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))
import fqr
im = cv2.imread(sys.argv[1], 0)
multi = len(sys.argv) > 2 and sys.argv[2] == "m"
t = time.time(); r = fqr.scan(im, effort=2, multi=multi); dt = time.time() - t
sys.stderr.write(f"=== {im.shape} {len(r)} results {dt*1000:.0f} ms {[ (x.version, x.ec_level, x.text[:20]) for x in r]}\n")
