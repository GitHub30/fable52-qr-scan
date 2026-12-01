"""Turn benchmark JSON results into Markdown tables.

usage: make_report.py RESULT_DIR > tables.md
"""
import json, os, statistics, sys

d = sys.argv[1]
ORDER = ["fqr", "fqr-fast", "zxing-cpp", "zxing-cpp+denoise", "zbar", "opencv", "opencv-aruco", "wechat"]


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
        names = [n for n in ["fqr-multiframe", "fqr", "zxing-cpp", "wechat"] if n in rs[0]["first"]]
        label = {"fqr-multiframe": "fqr MultiFrameScanner (fusion)", "fqr": "fqr, best single frame",
                 "zxing-cpp": "zxing-cpp, best single frame", "wechat": "wechat, best single frame"}
        rows = [[label[nm]] + [f"{sum(1 for r in rs if 0 <= r['first'][nm] < k) / len(rs) * 100:.0f}" for k in j["ks"]]
                for nm in names]
        print(f"**{cname}** (n = {len(rs)})\n")
        print(table(["decoder"] + [f"K={k}" for k in j["ks"]], rows) + "\n")
    print(f"Misreads by the multi-frame scanner: {sum(r['mf_misread'] for r in j['rows'])}\n")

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
