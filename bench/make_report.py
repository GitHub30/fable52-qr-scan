"""Turn benchmark JSON results into Markdown tables.

usage: make_report.py RESULT_DIR > tables.md
"""
import json, os, statistics, sys

d = sys.argv[1]
ORDER = ["fqr", "fqr-fast", "neonqr-robust", "neonqr", "neonqr-fast", "qrscan-thorough", "qrscan", "qrscan-fast",
         "zxing-cpp", "zxing-cpp+denoise", "zbar", "opencv", "opencv-aruco", "wechat"]


def cols(names):
    return [n for n in ORDER if n in names]


def table(header, rows):
    out = ["| " + " | ".join(header) + " |", "|" + "|".join(["---"] + ["---:"] * (len(header) - 1)) + "|"]
    for r in rows:
        out.append("| " + " | ".join(str(x) for x in r) + " |")
    return "\n".join(out)


def bold_best(vals, fmt, hi=True):
    best = max(vals) if hi else min(vals)
    return [("**" + fmt(v) + "**") if v == best else fmt(v) for v in vals]


p = os.path.join(d, "synth.json")
if os.path.exists(p):
    j = json.load(open(p))
    names = cols(j["names"])
    print("## Synthetic degradations (correct reads, %)\n")
    last = None
    rows = []
    for t in j["table"] + [None]:
        if t is None or t["sweep"] != last:
            if rows:
                print(f"**{last}** (n = {n} per row)\n")
                print(table([key] + names, rows) + "\n")
            if t is None:
                break
            last, rows = t["sweep"], []
        key, n = t["key"], t["n"]
        rows.append([t["cfg"][key]] + bold_best([t["rate"][k] for k in names], lambda v: f"{v:.0f}"))
    print("Misreads (wrong payload returned) over all synthetic cases: " +
          ", ".join(f"{k} {sum(t['misread'][k] for t in j['table'])}" for k in names) + "\n")

p = os.path.join(d, "real.json")
if os.path.exists(p):
    j = json.load(open(p))
    rows_ = j["detection"] if isinstance(j, dict) else j
    names = cols(rows_[0]["res"])
    cats = sorted({os.path.basename(os.path.dirname(r["path"])) for r in rows_})
    print("## Real photographs (BoofCV QR benchmark, symbols read)\n")
    rows = []
    tot = {k: 0 for k in names}
    totn = 0
    for c in cats:
        rs = [r for r in rows_ if os.path.basename(os.path.dirname(r["path"])) == c]
        n = sum(r["n"] for r in rs)
        totn += n
        got = [sum(sum(r["res"][k]["hit"]) for r in rs) for k in names]
        for k, g in zip(names, got):
            tot[k] += g
        rows.append([f"{c} ({len(rs)} img)", n] + bold_best(got, str))
    rows.append(["**total**", totn] + bold_best([tot[k] for k in names], str))
    rows.append(["mean ms / image", ""] + bold_best([statistics.mean(r["res"][k]["ms"] for r in rows_) for k in names], lambda v: f"{v:.1f}", hi=False))
    rows.append(["median ms / image", ""] + bold_best([statistics.median(r["res"][k]["ms"] for r in rows_) for k in names], lambda v: f"{v:.1f}", hi=False))
    print(table(["category", "labelled"] + names, rows) + "\n")
    if isinstance(j, dict) and j.get("decoding"):
        dr = j["decoding"]
        print(f"Clean renders with known payload ('decoding' set, {len(dr)} images), correct: " +
              ", ".join(f"{k} {sum(r[k] for r in dr)}" for k in names) + "\n")

p = os.path.join(d, "mf.json")
if os.path.exists(p):
    j = json.load(open(p))
    print("## Multi-frame (success within the first K frames, %)\n")
    for ci, cname in enumerate(j["conditions"]):
        rs = [r for r in j["rows"] if r["cond"] == ci]
        fus = [n for n in ("fqr-multiframe", "neonqr-multiframe") if n in rs[0]["first"]]
        names = fus + [n for n in rs[0]["first"] if n not in fus]
        label = {n: n + ", best single frame" for n in names}
        label["fqr-multiframe"] = "fqr MultiFrameScanner (fusion)"
        label["neonqr-multiframe"] = "neonqr MultiFrameScanner (fusion)"
        rows = [[label[nm]] + [f"{sum(1 for r in rs if 0 <= r['first'][nm] < k) / len(rs) * 100:.0f}" for k in j["ks"]]
                for nm in names]
        print(f"**{cname}** (n = {len(rs)})\n")
        print(table(["decoder"] + [f"K={k}" for k in j["ks"]], rows) + "\n")
    print(f"Misreads by the multi-frame scanners: fqr {sum(r['mf_misread'] for r in j['rows'])}, "
          f"neonqr {sum(r.get('neon_mf_misread', 0) for r in j['rows'])}\n")

p = os.path.join(d, "speed.json")
if os.path.exists(p):
    j = json.load(open(p))
    names = cols(j[0]["ms"])
    print("## Speed (median ms per image, single thread; `--` = not decoded)\n")
    rows = []
    for r in j:
        has_code = "no code" not in r["case"]
        cells = []
        best = min(r["ms"][k] for k in names if r["ok"][k] or not has_code)
        for k in names:
            v = f"{r['ms'][k]:.2f}"
            if has_code and not r["ok"][k]:
                v += " --"
            elif r["ms"][k] == best:
                v = f"**{v}**"
            cells.append(v)
        rows.append([r["case"]] + cells)
    print(table(["image"] + names, rows) + "\n")

p = os.path.join(d, "suite.json")
if os.path.exists(p):
    rows = json.load(open(p))
    names = cols({r["decoder"] for r in rows})
    cats = []
    for r in rows:
        if r["category"] not in cats:
            cats.append(r["category"])

    def rate(k, sel):
        e = sum(r["expected"] for r in rows if r["decoder"] == k and sel(r))
        c = sum(r["correct"] for r in rows if r["decoder"] == k and sel(r))
        return 100.0 * c / e if e else 0.0

    def ms(k, sel):
        n = sum(r["images"] for r in rows if r["decoder"] == k and sel(r))
        return sum(r["ms_mean"] * r["images"] for r in rows if r["decoder"] == k and sel(r)) / max(n, 1)

    print("## Synthetic suite of opus55-qr-scan (correct reads, %)\n")
    out = []
    for c in cats:
        sel = lambda r, c=c: r["category"] == c
        n = sum(r["images"] for r in rows if r["decoder"] == names[0] and sel(r))
        if c == "negative":
            out.append([f"negative (no symbol), mean ms", n] + bold_best([ms(k, sel) for k in names], lambda v: f"{v:.1f}", hi=False))
        else:
            out.append([c, n] + bold_best([rate(k, sel) for k in names], lambda v: f"{v:.1f}"))
    alls = lambda r: True
    out.append(["**all symbols**", sum(r["images"] for r in rows if r["decoder"] == names[0])] +
               bold_best([rate(k, alls) for k in names], lambda v: f"{v:.1f}"))
    out.append(["mean ms / image", ""] + bold_best([ms(k, alls) for k in names], lambda v: f"{v:.2f}", hi=False))
    out.append(["misreads", ""] + [str(sum(r["fp"] for r in rows if r["decoder"] == k)) for k in names])
    print(table(["category", "images"] + names, out) + "\n")
    print("**Hardest level of each category**\n")
    out = []
    for c in cats:
        if c == "negative":
            continue
        levels = []
        for r in rows:
            if r["category"] == c and r["level"] not in levels:
                levels.append(r["level"])
        worst = min(levels, key=lambda l: sum(rate(k, lambda r, c=c, l=l: r["category"] == c and r["level"] == l) for k in names))
        sel = lambda r, c=c, l=worst: r["category"] == c and r["level"] == l
        out.append([f"{c} / {worst.strip()}"] + bold_best([rate(k, sel) for k in names], lambda v: f"{v:.1f}"))
    print(table(["level"] + names, out) + "\n")

p = os.path.join(d, "neonsuite.json")
if os.path.exists(p):
    rows = json.load(open(p))
    cats = []
    for r in rows:
        if r["category"] not in cats:
            cats.append(r["category"])
    single = [c for c in cats if not any(" " in k for k in next(r for r in rows if r["category"] == c)["res"])]
    names = cols(next(r for r in rows if r["category"] == single[0])["res"])
    print("## Stress suite of gemini4-neon-qr-scan (\"Suite A\", cases read out of 20)\n")
    out = []
    tot = {k: 0 for k in names}
    for c in single:
        rs = [r for r in rows if r["category"] == c]
        got = [sum(r["res"][k]["ok"] for r in rs) for k in names]
        for k, g in zip(names, got):
            tot[k] += g
        out.append([c] + bold_best(got, str))
    n = sum(1 for r in rows if r["category"] in single)
    out.append([f"**total (of {n})**"] + bold_best([tot[k] for k in names], str))
    out.append(["median ms / image"] + bold_best(
        [statistics.median(r["res"][k]["ms"] for r in rows if r["category"] in single) for k in names],
        lambda v: f"{v:.2f}", hi=False))
    out.append(["misreads"] + [str(sum(r["res"][k]["bad"] for r in rows if r["category"] in single)) for k in names])
    print(table(["category"] + names, out) + "\n")
    for c in cats:
        if c in single:
            continue
        rs = [r for r in rows if r["category"] == c]
        keys = sorted(rs[0]["res"], key=lambda k: (0 if "MultiFrame" in k else 1, k))
        out = [[k, f"{sum(r['res'][k]['ok'] for r in rs)}/{len(rs)}", str(sum(r['res'][k]['bad'] for r in rs)),
                f"{statistics.median(r['res'][k]['ms'] for r in rs):.1f}"] for k in keys]
        print(f"**{c}** (10 frames per case)\n")
        print(table(["decoder", "cases read", "misreads", "median ms / case"], out) + "\n")
