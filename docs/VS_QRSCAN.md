# qrscan(Opus 5.5 製)との比較

比較相手は Qiita 記事「【デンソー超え】Opus5.5が世界最高精度のQRコードスキャナーを作った」
(<https://qiita.com/yangon/items/25584d343d0345b95dbb>)の **qrscan**
(<https://github.com/GitHub30/opus55-qr-scan>、コミット `0e7d987`)です。

記事の数値をそのまま並べると条件が違ってしまうので、qrscan の C++ ソースをこの環境でビルドし
(`g++ -O3 -fno-math-errno`、記事リポジトリの setup.py と同じフラグ)、**両方のベンチマークで両方のデコーダ**を実測しました。

- qrscan は C API 経由、ライブラリ既定設定(QR+Micro QR、反転シンボル探索あり)。`qrscan` = normal、`qrscan-fast`、`qrscan-thorough` の 3 段階。
- fqr は `fqr` = `effort=2`(既定)、`fqr-fast` = `effort=0`。
- CPU は Intel Xeon 2.1 GHz、1 スレッド。生データは `bench/results/vs_qrscan/`。

## まとめ

| 観点 | 優位 | 内容 |
|---|---|---|
| 極小(1.0〜1.2 px/モジュール) | **fqr** | 1.0 px:fqr 55〜75% 対 qrscan 2〜8%。1.1〜1.2 px:83〜99% 対 47〜77% |
| ボケ | **fqr** | σ=1.5 px:100% 対 68〜92%。σ=2.0 px 以上は fqr 95〜98%、qrscan 0% |
| 低コントラスト | fqr(記事側)/ qrscan(当方側) | 記事側の最低水準は 100% 対 75〜78%、当方の最低水準は 61% 対 71〜74% |
| 複合劣化(2 px+ボケ+ノイズ+射影) | **fqr** | 86% 対 0% |
| 複数フレーム融合 | **fqr** | qrscan には機能なし |
| 強ノイズ(σ≥110) | **qrscan** | σ=110:99〜100% 対 90%、σ=140:86〜88% 対 56% |
| 強い射影 | **qrscan** | 強度 0.6:96〜97% 対 80% |
| 汚れ・欠損 | **qrscan** | 10% 欠損:77.5% 対 50% |
| 高バージョン(v30〜40) | **qrscan** | 100% 対 65% |
| 曲面 | **qrscan** | 膨らみ 3%:87.5% 対 75% |
| Micro QR・白黒反転 | **qrscan** | fqr は未対応(0%) |
| 実写(BoofCV、1232 シンボル) | 互角 | fqr 722、qrscan 723、qrscan-thorough 728 |
| 速度:読める画像 | **fqr** | VGA 0.18 ms 対 0.51 ms、12MP 写真 2.3 ms 対 9.0 ms |
| 速度:難しい画像・実写全体 | **qrscan** | 実写の中央値 4.0 ms 対 23.9 ms、記事側スイート平均 1.5 ms 対 20.8 ms |
| 速度:コードなし | 条件による | VGA は qrscan 15 ms 対 fqr 64 ms、FHD は fqr 71 ms 対 qrscan 318 ms |

総合すると、**記事側の合成スイート全体では qrscan が上**(92.9% 対 85.3%)、
**Micro QR と反転を除くと fqr が僅差で上**(94.2% 対 92.1%)、**実写は互角**です。
fqr は「極小・ボケ」に特化して強く、qrscan は対応範囲が広く難画像でも速い、という性格の違いがはっきり出ました。
「記事の実装より高性能」とは言えません。

## 記事側の合成スイート(2,005 枚)

画像は記事リポジトリの `bench/datasets.py`(既定 seed 2026)で生成し、採点規則も同じです(`bench/run_qrscan_suite.py`)。
水準ごとの qrscan と zxing-cpp の値は記事・同リポジトリの `report.md` と一致しました(例:1.25 px で 98.3%、ボケ σ=1.5 px で 90.0%)。
全体値は下表がシンボル単位の単純集計で、記事の「95.5%」とは集計方法が異なります。正読率 %、太字は行内最高。

| カテゴリ | 画像数 | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp |
|---|---:|---:|---:|---:|---:|---:|---:|
| module_size | 480 | **92.3** | 70.4 | 82.5 | 82.5 | 64.6 | 53.5 |
| blur | 200 | **100.0** | 60.0 | 92.5 | 92.0 | 89.0 | 58.0 |
| noise | 160 | **100.0** | 83.8 | **100.0** | **100.0** | **100.0** | 99.4 |
| contrast | 160 | **100.0** | 51.2 | 92.5 | 90.0 | 74.4 | 79.4 |
| perspective | 160 | 98.1 | 96.9 | **100.0** | **100.0** | **100.0** | 98.8 |
| lighting | 80 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** |
| jpeg | 120 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 99.2 |
| damage | 120 | 61.7 | 60.8 | **83.3** | **83.3** | **83.3** | 35.8 |
| curved | 120 | 91.7 | 85.8 | **95.8** | **95.8** | 85.8 | 71.7 |
| high_version | 60 | 86.7 | 71.7 | **100.0** | **100.0** | 96.7 | **100.0** |
| micro_qr | 160 | 0.0 | 0.0 | **99.4** | **99.4** | 86.9 | 64.4 |
| polarity | 60 | 50.0 | 50.0 | **100.0** | **100.0** | **100.0** | **100.0** |
| multi | 15 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 97.9 |
| hd_frame | 30 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** |
| negative(コードなし、平均 ms) | 80 | 58.2 ms | 1.0 ms | 34.2 ms | 1.5 ms | 0.7 ms | 0.8 ms |
| **全体(シンボル単位)** | 2005 | 85.3 | 70.0 | **93.2** | 92.9 | 85.4 | 74.4 |
| Micro QR・反転を除く | 1785 | **94.2** | 76.9 | 92.4 | 92.1 | 84.8 | 74.4 |
| 平均 ms / 画像 | | 20.83 | 4.89 | 3.78 | 1.51 | 0.75 | 0.79 |
| 誤読 | | 0 | 0 | 0 | 0 | 0 | 0 |

| 水準 | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp |
|---|---:|---:|---:|---:|---:|---:|
| module_size 1.00px | **55.0** | 1.7 | 8.3 | 8.3 | 1.7 | 0.0 |
| module_size 1.10px | **83.3** | 3.3 | 53.3 | 53.3 | 5.0 | 0.0 |
| module_size 1.25px | **100.0** | 61.7 | 98.3 | 98.3 | 56.7 | 0.0 |
| module_size 1.50px | **100.0** | 96.7 | **100.0** | **100.0** | 78.3 | 56.7 |
| blur sigma=1.5px | **100.0** | 0.0 | 92.5 | 90.0 | 75.0 | 0.0 |
| blur sigma=1.8px | **100.0** | 0.0 | 70.0 | 70.0 | 70.0 | 0.0 |
| contrast 31 levels | **100.0** | 22.5 | 92.5 | 85.0 | 62.5 | 75.0 |
| contrast 21 levels | **100.0** | 2.5 | 77.5 | 75.0 | 40.0 | 45.0 |
| damage 3% occluded | 82.5 | 82.5 | **90.0** | **90.0** | **90.0** | 57.5 |
| damage 10% occluded | 50.0 | 50.0 | **77.5** | **77.5** | **77.5** | 20.0 |
| curved bulge=3% | 75.0 | 57.5 | **87.5** | **87.5** | 57.5 | 17.5 |
| high_version v20-29 | 95.0 | 65.0 | **100.0** | **100.0** | **100.0** | **100.0** |
| high_version v30-40 | 65.0 | 50.0 | **100.0** | **100.0** | 90.0 | **100.0** |

## 当方のベンチマーク

計測方法は [BENCHMARK.md](BENCHMARK.md) と同じです。

### 合成劣化画像(正読率 %)

**module size [px/module] (blur 0.3 px, noise 4)** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 3.0 | **100** | **100** | **100** | **100** | **100** |
| 2.0 | **100** | 99 | **100** | **100** | 97 |
| 1.5 | **100** | 99 | **100** | **100** | 75 |
| 1.2 | **99** | 30 | 77 | 47 | 42 |
| 1.0 | **75** | 1 | 4 | 2 | 1 |

**blur sigma [px] at 3 px/module (noise 4)** (n = 100 per row)

| blur | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 0.5 | **100** | **100** | **100** | **100** | **100** |
| 1.0 | **100** | 98 | **100** | **100** | **100** |
| 1.5 | **100** | 0 | 68 | 68 | 59 |
| 2.0 | **98** | 0 | 0 | 0 | 0 |
| 2.4 | **95** | 0 | 0 | 0 | 0 |

**noise sigma [grey levels] at 3 px/module** (n = 100 per row)

| noise | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 20 | **100** | 94 | **100** | **100** | **100** |
| 40 | **100** | 64 | **100** | **100** | **100** |
| 60 | **100** | 29 | **100** | **100** | **100** |
| 80 | 99 | 15 | **100** | **100** | **100** |
| 110 | 90 | 4 | **100** | 99 | 98 |

**perspective strength at 4 px/module (noise 4)** (n = 100 per row)

| tilt | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 0.2 | **100** | **100** | **100** | **100** | **100** |
| 0.4 | **100** | 98 | **100** | **100** | **100** |
| 0.6 | 80 | 74 | **97** | 96 | 96 |

**low contrast at 3 px/module (uneven lighting 0.6, noise 4)** (n = 100 per row)

| contrast | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 0.3 | **100** | **100** | **100** | **100** | **100** |
| 0.15 | **100** | 80 | **100** | **100** | **100** |
| 0.08 | 61 | 2 | **74** | 71 | 59 |

**combined: 2 px/module, blur 1.0, noise 15, perspective 0.25** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 2 | **86** | 0 | 0 | 0 | 0 |

**version 10 (57x57) at 2 px/module, blur 0.6, noise 8** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| 2 | **100** | 98 | 98 | 96 | 90 |

Misreads (wrong payload returned) over all synthetic cases: fqr 0, fqr-fast 0, qrscan-thorough 0, qrscan 0, qrscan-fast 0

### 実写画像(BoofCV、読めたシンボル数)

| category | labelled | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|---:|
| blurred (45 img) | 65 | **49** | 28 | 46 | 46 | 38 |
| bright_spots (32 img) | 97 | 55 | 34 | **60** | 56 | 46 |
| brightness (28 img) | 85 | 80 | 63 | **82** | **82** | 57 |
| close (40 img) | 40 | **38** | 37 | 34 | 34 | 27 |
| curved (50 img) | 60 | 39 | 34 | **42** | **42** | 37 |
| damaged (37 img) | 43 | 23 | 17 | **25** | **25** | 15 |
| glare (50 img) | 53 | 33 | 24 | **37** | 36 | 26 |
| high_version (33 img) | 37 | **31** | 18 | 30 | 30 | 27 |
| lots (7 img) | 420 | **70** | **70** | **70** | **70** | 55 |
| monitor (17 img) | 17 | **17** | **17** | **17** | **17** | 12 |
| nominal (65 img) | 78 | 74 | 71 | **75** | **75** | 71 |
| noncompliant (16 img) | 26 | **26** | 24 | 23 | 23 | 19 |
| pathological (23 img) | 23 | **19** | 14 | 18 | 18 | 18 |
| perspective (35 img) | 35 | **22** | **22** | 21 | 21 | 21 |
| rotations (44 img) | 133 | **132** | 128 | **132** | **132** | 131 |
| shadows (14 img) | 20 | 14 | 14 | **16** | **16** | 15 |
| **total** | 1232 | 722 | 615 | **728** | 723 | 615 |
| mean ms / image |  | 51.7 | 13.1 | 48.2 | 23.3 | **6.4** |
| median ms / image |  | 23.9 | 6.1 | 4.3 | 4.0 | **2.5** |

Clean renders with known payload ('decoding' set, 26 images), correct: fqr 26, fqr-fast 26, qrscan-thorough 26, qrscan 26, qrscan-fast 0

### 複数フレーム(最初の K フレーム以内に読めた割合 %)

**blur sigma 2.4 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 78 | 94 | 98 | 100 | 100 |
| fqr, best single frame | 78 | 90 | 98 | 100 | 100 |
| qrscan, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

**blur sigma 2.5 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 40 | 60 | 68 | 72 | 82 |
| fqr, best single frame | 40 | 52 | 60 | 68 | 80 |
| qrscan, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

**noise sigma 140 at 3 px/module** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 56 | 80 | 100 | 100 | 100 |
| fqr, best single frame | 56 | 80 | 100 | 100 | 100 |
| qrscan, best single frame | 86 | 100 | 100 | 100 | 100 |
| qrscan-thorough, best single frame | 88 | 100 | 100 | 100 | 100 |

**1.0 px/module, blur 0.3, noise 6** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 72 | 84 | 98 | 100 | 100 |
| fqr, best single frame | 72 | 84 | 98 | 100 | 100 |
| qrscan, best single frame | 0 | 4 | 6 | 6 | 8 |
| qrscan-thorough, best single frame | 2 | 6 | 10 | 12 | 14 |

**2 px/module, blur 1.3, noise 20** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 18 | 74 | 98 | 100 | 100 |
| fqr, best single frame | 18 | 26 | 40 | 60 | 70 |
| qrscan, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

Misreads by the multi-frame scanner: 0

### 速度(1 画像あたりの中央値 ms、`--` は読取失敗)

| image | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast |
|---|---:|---:|---:|---:|---:|
| VGA 640x480, 5 px/module | **0.18** | 0.18 | 0.50 | 0.51 | 0.42 |
| HD 1280x720, 6 px/module | **0.33** | 0.35 | 1.75 | 1.74 | 1.24 |
| FHD 1920x1080, 8 px/module | 1.05 | **1.02** | 3.63 | 3.17 | 2.75 |
| VGA 640x480, no code | 63.71 | **2.04** | 46.86 | 15.02 | 4.18 |
| FHD 1920x1080, no code | 71.49 | **5.72** | 592.72 | 317.63 | 76.86 |
| QVGA 320x240, 1.5 px/module (hard) | 0.35 | 0.35 | **0.22** | 0.41 | 0.30 |
| photo 1024x576 (nominal) | **0.28** | 0.29 | 0.91 | 0.99 | 0.64 |
| photo 3024x4032 (close) | 2.26 | **2.18** | 10.97 | 9.01 | 4.56 -- |

## 注意点

- 実写の読取率は、記事では qrscan 87.6% とされていますが、当方は「手作業ラベルの輪郭内に結果の中心がある」ものだけを数える方式で、
  qrscan は 723 / 1232(58.7%)でした。採点方法と対象枚数(記事 536 枚、当方 508 枚)が違うためで、同じ方式で測った fqr との相対比較は上表のとおりです。
- `qrscan-fast` は BoofCV の `decoding` セット(クリーンな大型画像 26 枚)で 0 枚でした。当方のアダプタ起因かライブラリの挙動かは未調査です。
- 速度表の fqr の値は計測のたびに 0.18〜0.29 ms 程度の幅があります(VGA)。
