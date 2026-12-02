"""Write README.md, docs/COMPARISON.md and docs/BENCHMARK.md from docs/templates and bench/results.

usage: make_docs.py

Every number in the documents is a {{python expression}} in a template, evaluated on the result
files, so the text cannot drift away from the measurements. docs/BENCHMARK.md is the head and
tail templates around the tables of make_report.py.
"""
import json, os, re, statistics, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
R = os.path.join(HERE, "results")
T = os.path.join(REPO, "docs", "templates")
J = {n: json.load(open(os.path.join(R, n + ".json")))
     for n in ("synth", "real", "mf", "speed", "suite", "suite_fresh", "neonsuite", "meta")}
LIBS = {
    'fqr': ['fqr'], 'fqr-fast': ['fqr-fast'],
    'neonqr': ['neonqr-robust', 'neonqr', 'neonqr-fast'],
    'qrscan': ['qrscan-thorough', 'qrscan', 'qrscan-fast'],
    'zxing': ['zxing-cpp', 'zxing-cpp+denoise'], 'zbar': ['zbar'],
    'opencv': ['opencv', 'opencv-aruco'], 'wechat': ['wechat'],
}

def _names(lib):
    return LIBS.get(lib, [lib])

# ---- synthetic sweeps: S(label, lib) -> best rate of the library's variants (percent, int)
def S(label, lib, sweep=None):
    rows = [t for t in J['synth']['table'] if t['label'] == label and (sweep is None or sweep in t['sweep'])]
    assert len(rows) == 1, (label, sweep, len(rows))
    return max(round(rows[0]['rate'][k]) for k in _names(lib))

def Smis(lib):
    return sum(t['misread'][k] for t in J['synth']['table'] for k in _names(lib))

def Sn():
    return sum(t['n'] for t in J['synth']['table'])

# ---- real photographs
_real = J['real']['detection'] if isinstance(J['real'], dict) else J['real']
def RT(lib, cat=None):
    def tot(k):
        return sum(sum(r['res'][k]['hit']) for r in _real if cat is None or os.path.basename(os.path.dirname(r['path'])) == cat)
    return max(tot(k) for k in _names(lib))
def Rn(cat=None):
    return sum(r['n'] for r in _real if cat is None or os.path.basename(os.path.dirname(r['path'])) == cat)
def Rimg():
    return len(_real)
def Rmed(dec):
    return statistics.median(r['res'][dec]['ms'] for r in _real)
def Rmean(dec):
    return statistics.mean(r['res'][dec]['ms'] for r in _real)

# ---- qrscan suite: Q(lib, category=None, level=None, fresh=False, nomicro=False) -> percent (float)
def Q(lib, cat=None, level=None, fresh=False, nomicro=False):
    rows = J['suite_fresh' if fresh else 'suite']
    def rate(k):
        sel = [r for r in rows if r['decoder'] == k and r['category'] != 'negative' and (cat is None or r['category'] == cat)
               and (level is None or r['level'].strip() == level) and not (nomicro and r['category'] == 'micro_qr')]
        e = sum(r['expected'] for r in sel)
        return 100.0 * sum(r['correct'] for r in sel) / e
    return max(rate(k) for k in _names(lib))
def Qms(dec, cat=None, fresh=False):
    rows = [r for r in J['suite_fresh' if fresh else 'suite'] if r['decoder'] == dec and (cat is None or r['category'] == cat)]
    return sum(r['ms_mean'] * r['images'] for r in rows) / sum(r['images'] for r in rows)
def Qfp(lib, fresh=False):
    return sum(r['fp'] for r in J['suite_fresh' if fresh else 'suite'] if r['decoder'] in _names(lib))
def Qimg(fresh=False):
    k = J['suite'][0]['decoder']
    return sum(r['images'] for r in J['suite_fresh' if fresh else 'suite'] if r['decoder'] == k)

# ---- neonqr Suite A (single-frame categories)
_ns = [r for r in J['neonsuite'] if not any(' ' in k for k in r['res'])]
def N(lib, cat=None):
    return max(sum(bool(r['res'][k]['ok']) for r in _ns if cat is None or r['category'] == cat) for k in _names(lib))
def Nn(cat=None):
    return sum(1 for r in _ns if cat is None or r['category'] == cat)
def Nmed(dec):
    return statistics.median(r['res'][dec]['ms'] for r in _ns)

# ---- multi-frame: M(condition substring, name, K) -> percent (int)
def M(cond, name, K):
    ci = [i for i, c in enumerate(J['mf']['conditions']) if cond in c]
    assert len(ci) == 1, (cond, ci)
    rs = [r for r in J['mf']['rows'] if r['cond'] == ci[0]]
    return round(100 * sum(1 for r in rs if 0 <= r['first'][name] < K) / len(rs))
def Mbad():
    rows = J['mf']['rows']
    return sum(r['mf_misread'] for r in rows) + sum(r.get('neon_mf_misread', 0) for r in rows) + sum(sum(r['bad'].values()) for r in rows)

# ---- speed: V(case substring, mode, dec) -> ms; Vbest(case, mode, lib) -> fastest variant that reads >= 90 %
def V(case, mode, dec):
    rows = [r for r in J['speed'] if case in r['case'] and r['mode'] == mode]
    assert len(rows) == 1, (case, mode, len(rows))
    return rows[0]['ms'][dec]
def Vbest(case, mode, lib):
    rows = [r for r in J['speed'] if case in r['case'] and r['mode'] == mode]
    assert len(rows) == 1
    r = rows[0]
    ok = [k for k in _names(lib) if r['read'][k] is None or r['read'][k] >= 0.9]
    return min(r['ms'][k] for k in ok) if ok else None

def ms(v):
    if v is None:
        return '(読めず)'
    return f'{v:.2f} ms' if v < 10 else f'{v:.1f} ms' if v < 100 else f'{v:.0f} ms'
def pct(v):
    return f'{v:.1f}%'
def row(fn, libs=('fqr', 'neonqr', 'qrscan', 'zxing', 'zbar', 'opencv', 'wechat'), fmt=str, hi=True):
    """table cells for the libraries, best value(s) in bold"""
    vals = [fn(l) for l in libs]
    nums = [v for v in vals if v is not None]
    best = (max(nums) if hi else min(nums)) if nums else None
    return ' | '.join((f'**{fmt(v)}**' if (best is not None and v is not None and fmt(v) == fmt(best)) else fmt(v)) for v in vals)
META = J["meta"]


def fill(name):
    tmpl = open(os.path.join(T, name)).read()

    def sub(m):
        try:
            return str(eval(m.group(1)))
        except Exception as e:  # a placeholder that no longer matches the results
            raise SystemExit(f"{name}: placeholder {m.group(1)!r}: {e!r}")
    return re.sub(r"\{\{(.+?)\}\}", sub, tmpl)


# headings of make_report.py in the language of the documents
HEAD = {
    "## Synthetic degradations (correct reads, %)": "## 合成劣化画像(正読率 %)",
    "## Multi-frame (success within the first K frames, %)": "## 複数フレーム(最初の K フレーム以内に読めた割合 %)",
    "## Speed (median ms per image over the set, single thread)": "## 速度(画像集合での 1 画像あたり中央値 ms、単一スレッド)",
    "A value in parentheses is the share of the set that was read, where it is not 100 %.": "括弧内は、その集合のうち読めた割合(100% でない場合のみ)。太字は 9 割以上読めたものの中で最速。",
    "**One symbol asked for (single-symbol call of every library)**": "**1 個だけ要求(各ライブラリの単一シンボル用の呼び出し)**",
    "**All symbols asked for (the mode of the accuracy tables)**": "**全シンボルを要求(精度の表と同じモード)**",
    "## Synthetic suite of opus55-qr-scan, seed of its article (correct reads, %)": "## qrscan リポジトリの合成スイート:記事と同じシード 2026(正読率 %)",
    "## The same suite generated with another seed (9001), never used in development": "## 同じスイートを別シード 9001 で生成(開発中に一度も使っていない画像、正読率 %)",
    "**Hardest level of each category**": "**各カテゴリの最難水準(シード 2026)**",
    '## Stress suite of gemini4-neon-qr-scan ("Suite A", cases read out of 20)': "## neonqr リポジトリのストレススイート「Suite A」(20 ケース中の読取数)",
    "Misreads (wrong payload returned) over all synthetic cases:": "合成画像全ケースでの誤読(違う内容を返した件数):",
    "Frames with a wrong payload:": "違う内容を返したフレーム数:",
}


def tables():
    out = []
    text = subprocess.run([sys.executable, os.path.join(HERE, "make_report.py"), R], capture_output=True, text=True,
                          check=True).stdout
    for line in text.splitlines():
        for k, v in HEAD.items():
            if line.startswith(k):
                line = v + line[len(k):]
        if line.startswith("## Real photographs (BoofCV QR benchmark, "):
            n = line.split("benchmark, ")[1].split(" images")[0]
            line = f"## 実写画像(BoofCV QR ベンチマーク {n} 枚、読めたシンボル数)"
        if line.startswith("Measured at commit"):
            continue
        if line.startswith("Clean renders with known payload"):
            line = line.replace("Clean renders with known payload ('decoding' set, ", "正解文字列つきのクリーンな画像(`decoding` セット ") \
                       .replace(" images), correct:", " 枚)で正しく読めた数:")
        out.append(line)
    return "\n".join(out).strip()


if __name__ == "__main__":
    open(os.path.join(REPO, "README.md"), "w").write(fill("README.tmpl.md"))
    open(os.path.join(REPO, "docs", "COMPARISON.md"), "w").write(fill("COMPARISON.tmpl.md"))
    open(os.path.join(REPO, "docs", "BENCHMARK.md"), "w").write(
        fill("bench_head.tmpl.md").rstrip() + "\n\n" + tables() + "\n\n" + fill("bench_tail.tmpl.md").strip() + "\n")
    print("README.md, docs/COMPARISON.md and docs/BENCHMARK.md written")
