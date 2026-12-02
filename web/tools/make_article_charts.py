"""Charts for the article about fqr (web/src/article/*.png), drawn from bench/results.
   python3 web/tools/make_article_charts.py   (needs matplotlib)"""
import json, os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib import font_manager as fm

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
OUT = os.path.join(ROOT, "web", "src", "article")
for f in ("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"):
    if os.path.exists(f): fm.fontManager.addfont(f)
plt.rcParams.update({"font.family": "Noto Sans CJK JP", "font.size": 13, "axes.edgecolor": "#c8c8c8",
                     "axes.labelcolor": "#191919", "xtick.color": "#666666", "ytick.color": "#666666",
                     "text.color": "#191919", "figure.facecolor": "#ffffff", "axes.facecolor": "#ffffff"})
TEXT2, GRID, NEUTRAL = "#666666", "#e6e6e6", "#b8bec6"
# validated categorical slots (light): fqr, neonqr, qrscan, zxing-cpp
SERIES = [("fqr", "fqr", "#257de0"), ("neonqr-robust", "neonqr", "#f47230"),
          ("qrscan-thorough", "qrscan", "#00b894"), ("zxing-cpp+denoise", "zxing-cpp", "#f2a600")]

def style(ax):
    for s in ("top", "right"): ax.spines[s].set_visible(False)
    ax.grid(axis="y", color=GRID, linewidth=1); ax.set_axisbelow(True)

def save(fig, name):
    fig.savefig(os.path.join(OUT, name), dpi=200, bbox_inches="tight", pad_inches=0.25)
    plt.close(fig); print("wrote", name)

# 1. real photographs (BoofCV): symbols read out of 1232, best setting of each library (README table)
real = [("fqr", 1160), ("qrscan", 1088), ("zxing-cpp", 1005), ("OpenCV", 726), ("neonqr", 677), ("WeChatQRCode", 520), ("ZBar", 399)]
fig, ax = plt.subplots(figsize=(9, 4.6))
names = [n for n, _ in real][::-1]; vals = [v for _, v in real][::-1]
cols = ["#257de0" if n == "fqr" else NEUTRAL for n in names]
ax.barh(names, vals, color=cols, height=0.62)
for i, v in enumerate(vals):
    ax.text(v + 12, i, f"{v}  ({v / 1232 * 100:.1f}%)", va="center", fontsize=12, color="#191919",
            fontweight="bold" if names[i] == "fqr" else "normal")
ax.set_xlim(0, 1232); ax.axvline(1232, color="#999999", linewidth=1, linestyle=(0, (3, 3)))
ax.text(1228, len(vals) - 0.35, "全 1232", ha="right", va="bottom", fontsize=11, color=TEXT2)
for s in ("top", "right"): ax.spines[s].set_visible(False)
ax.grid(axis="x", color=GRID); ax.set_axisbelow(True)
ax.set_title("実写 536 枚(BoofCV データセット)で読めた QR シンボル数", loc="left", fontsize=15, fontweight="bold", pad=12)
ax.set_xlabel("読めたシンボル数(各ライブラリの最良の設定)", color=TEXT2)
save(fig, "chart-real.png")

# 2/3. synthetic sweeps (n = 100 per point, seeds never used during development)
synth = json.load(open(os.path.join(ROOT, "bench", "results", "synth.json")))
def sweep(prefix):
    rows = [r for r in synth["table"] if r["sweep"].startswith(prefix)]
    return [float(r["label"]) for r in rows], {k: [r["rate"][k] for r in rows] for k, _, _ in SERIES}

def line_chart(prefix, title, xlabel, name, invert=False, xticks=None):
    xs, rates = sweep(prefix)
    fig, ax = plt.subplots(figsize=(9, 4.8))
    for key, label, col in SERIES:
        ax.plot(xs, rates[key], color=col, linewidth=2.4 if key == "fqr" else 2, marker="o", markersize=8,
                markeredgecolor="#ffffff", markeredgewidth=2, zorder=3 if key == "fqr" else 2, label=label)
    if invert: ax.invert_xaxis()
    ax.set_ylim(-4, 108); ax.set_yticks([0, 25, 50, 75, 100]); ax.set_yticklabels(["0%", "25%", "50%", "75%", "100%"])
    if xticks: ax.set_xticks(xticks)
    style(ax)
    ax.set_title(title, loc="left", fontsize=15, fontweight="bold", pad=12)
    ax.set_xlabel(xlabel, color=TEXT2); ax.set_ylabel("読めた割合(n = 100)", color=TEXT2)
    ax.legend(frameon=False, loc="lower left", ncol=4, bbox_to_anchor=(0, -0.26))
    # direct labels at the hardest point
    last = xs[-1]
    ys = sorted(((rates[k][-1], lab, col) for k, lab, col in SERIES), reverse=True)
    placed = []
    for y, lab, col in ys:
        yy = y
        while any(abs(yy - p) < 7 for p in placed): yy -= 7
        placed.append(yy)
        ax.annotate(f"{lab} {y:.0f}%", (last, y), xytext=(10, (yy - y) * 2.2), textcoords="offset points",
                    va="center", fontsize=11.5, color="#191919", fontweight="bold" if lab == "fqr" else "normal")
    save(fig, name)

line_chart("module size", "極小 — 1 モジュールが何ピクセルまで読めるか", "1 モジュールの大きさ [px](右ほど小さい)",
           "chart-tiny.png", invert=True, xticks=[3.0, 2.0, 1.5, 1.2, 1.0])
line_chart("Gaussian blur", "ボケ — 3 px/モジュールのシンボルをぼかしていく", "ガウスボケ σ [px](右ほど強い)",
           "chart-blur.png", xticks=[0.5, 1.0, 1.5, 2.0, 2.4])
