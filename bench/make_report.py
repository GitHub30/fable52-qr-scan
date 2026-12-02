"""Turn benchmark JSON results into Markdown tables.

usage: make_report.py RESULT_DIR > tables.md

Bold marks the best value of a row and every value that cannot be told from
it: for rates measured on the same cases, an exact McNemar test (p > 0.05).
"""
import json, math, os, statistics, sys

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


def mcnemar(a, b):
    """Exact two-sided McNemar p-value for two outcome vectors over the same cases."""
    x = sum(1 for p, q in zip(a, b) if p and not q)
    y = sum(1 for p, q in zip(a, b) if q and not p)
    n = x + y
    if n == 0:
        return 1.0
    k = min(x, y)
    return min(1.0, 2 * sum(math.comb(n, i) for i in range(k + 1)) / 2 ** n)


def bold_paired(hits, names, fmt):
    """hits: decoder -> list of bool over the same cases. Bold = best, or not distinguishable from it."""
    counts = {k: sum(hits[k]) for k in names}
    best = max(names, key=lambda k: counts[k])
    out = []
    for k in names:
        tie = counts[k] > 0 and (counts[k] == counts[best] or mcnemar(hits[best], hits[k]) > 0.05)
        out.append(("**" + fmt(k) + "**") if tie else fmt(k))
    return out


p = os.path.join(d, "meta.json")
if os.path.exists(p):
    m = json.load(open(p))
    print(f"Measured at commit `{m['commit'][:10]}` on {m['date']} ({m['cpu']}, one thread per decoder). "
          f"Versions: {m['versions']}.\n")

p = os.path.join(d, "synth.json")
if os.path.exists(p):
    j = json.load(open(p))
    names = cols(j["names"])
    print("## Synthetic degradations (correct reads, %)\n")
    last, rows, n = None, [], 0
    for t in j["table"] + [None]:
        if t is None or t["sweep"] != last:
            if rows:
                print(f"**{last}** (n = {n} per row)\n")
                print(table([""] + names, rows) + "\n")
            if t is None:
                break
            last, rows = t["sweep"], []
        n = t["n"]
        hits = {k: [c == "1" for c in t["hits"][k]] for k in names}
        rows.append([t["label"]] + bold_paired(hits, names, lambda k: f"{t['rate'][k]:.0f}"))
    print("Misreads (wrong payload returned) over all synthetic cases: " +
          ", ".join(f"{k} {sum(t['misread'][k] for t in j['table'])}" for k in names) + "\n")

p = os.path.join(d, "real.json")
if os.path.exists(p):
    j = json.load(open(p))
    rows_ = j["detection"] if isinstance(j, dict) else j
    names = cols(rows_[0]["res"])
    cats = sorted({os.path.basename(os.path.dirname(r["path"])) for r in rows_})
    print(f"## Real photographs (BoofCV QR benchmark, {len(rows_)} images, symbols read)\n")
    rows = []
    totn = 0
    for c in cats:
        rs = [r for r in rows_ if os.path.basename(os.path.dirname(r["path"])) == c]
        n = sum(r["n"] for r in rs)
        totn += n
        hits = {k: [h for r in rs for h in r["res"][k]["hit"]] for k in names}
        rows.append([f"{c} ({len(rs)} img)", n] + bold_paired(hits, names, lambda k: str(sum(hits[k]))))
    hits = {k: [h for r in rows_ for h in r["res"][k]["hit"]] for k in names}
    rows.append(["**total**", totn] + bold_paired(hits, names, lambda k: str(sum(hits[k]))))
    rows.append(["share of the labelled symbols", ""] + [f"{100 * sum(hits[k]) / totn:.1f}%" for k in names])
    rows.append(["results outside every label", ""] + [str(sum(r["res"][k]["stray"] for r in rows_)) for k in names])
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
        names = fus + cols([n for n in rs[0]["first"] if n not in fus])
        label = {n: n + ", best single frame" for n in names}
        label["fqr-multiframe"] = "fqr MultiFrameScanner (fusion)"
        label["neonqr-multiframe"] = "neonqr MultiFrameScanner (fusion)"
        rows = [[label[nm]] + [f"{sum(1 for r in rs if 0 <= r['first'][nm] < k) / len(rs) * 100:.0f}" for k in j["ks"]]
                for nm in names]
        print(f"**{cname}** (n = {len(rs)})\n")
        print(table(["decoder"] + [f"K={k}" for k in j["ks"]], rows) + "\n")
    single = j["rows"][0].get("bad", {})
    print(f"Frames with a wrong payload: fqr fusion {sum(r['mf_misread'] for r in j['rows'])}, "
          f"neonqr fusion {sum(r.get('neon_mf_misread', 0) for r in j['rows'])}" +
          "".join(f", {k} {sum(r['bad'][k] for r in j['rows'])}" for k in cols(single)) + "\n")

p = os.path.join(d, "speed.json")
if os.path.exists(p):
    j = json.load(open(p))
    names = cols(j[0]["ms"])
    print("## Speed (median ms per image over the set, single thread)\n")
    print("A value in parentheses is the share of the set that was read, where it is not 100 %.\n")
    for mode, title in (("single", "One symbol asked for (single-symbol call of every library)"),
                        ("all", "All symbols asked for (the mode of the accuracy tables)")):
        rows = []
        for r in j:
            if r["mode"] != mode:
                continue
            ok = [k for k in names if r["read"][k] is None or r["read"][k] >= 0.9]
            best = min(r["ms"][k] for k in ok) if ok else None
            cells = []
            for k in names:
                v = f"{r['ms'][k]:.2f}"
                if k in ok and r["ms"][k] == best:
                    v = f"**{v}**"
                if r["read"][k] is not None and r["read"][k] < 1:
                    v += f" ({100 * r['read'][k]:.0f}%)"
                cells.append(v)
            rows.append([f"{r['case']} ({r['images']} img)"] + cells)
        print(f"**{title}**\n")
        print(table(["set"] + names, rows) + "\n")

for fname, title in (("suite.json", "Synthetic suite of opus55-qr-scan, seed of its article (correct reads, %)"),
                     ("suite_fresh.json", "The same suite generated with another seed (9001), never used in development")):
    p = os.path.join(d, fname)
    if not os.path.exists(p):
        continue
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

    print(f"## {title}\n")
    out = []
    for c in cats:
        sel = lambda r, c=c: r["category"] == c
        n = sum(r["images"] for r in rows if r["decoder"] == names[0] and sel(r))
        if c == "negative":
            out.append([f"negative (no symbol), mean ms", n] + bold_best([ms(k, sel) for k in names], lambda v: f"{v:.1f}", hi=False))
        else:
            out.append([c, n] + bold_best([rate(k, sel) for k in names], lambda v: f"{v:.1f}"))
    alls = lambda r: True
    nomicro = lambda r: r["category"] != "micro_qr"
    out.append(["**all symbols**", sum(r["images"] for r in rows if r["decoder"] == names[0])] +
               bold_best([rate(k, alls) for k in names], lambda v: f"{v:.1f}"))
    out.append(["all symbols except micro_qr", sum(r["images"] for r in rows if r["decoder"] == names[0] and nomicro(r))] +
               bold_best([rate(k, nomicro) for k in names], lambda v: f"{v:.1f}"))
    out.append(["mean ms / image", ""] + bold_best([ms(k, alls) for k in names], lambda v: f"{v:.2f}", hi=False))
    out.append(["misreads", ""] + [str(sum(r["fp"] for r in rows if r["decoder"] == k)) for k in names])
    print(table(["category", "images"] + names, out) + "\n")
    if fname != "suite.json":
        continue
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
    for c in single:
        rs = [r for r in rows if r["category"] == c]
        hits = {k: [bool(r["res"][k]["ok"]) for r in rs] for k in names}
        out.append([c] + bold_paired(hits, names, lambda k: str(sum(hits[k]))))
    rs = [r for r in rows if r["category"] in single]
    hits = {k: [bool(r["res"][k]["ok"]) for r in rs] for k in names}
    out.append([f"**total (of {len(rs)})**"] + bold_paired(hits, names, lambda k: str(sum(hits[k]))))
    out.append(["median ms / image"] + bold_best(
        [statistics.median(r["res"][k]["ms"] for r in rs) for k in names], lambda v: f"{v:.2f}", hi=False))
    out.append(["misreads"] + [str(sum(r["res"][k]["bad"] for r in rs)) for k in names])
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
