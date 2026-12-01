# ベンチマーク結果

すべて `bench/` のスクリプトで再現できます(生データは `bench/results/*.json`、
下の表は `python3 bench/make_report.py bench/results` の出力です)。

## 計測条件

| 項目 | 内容 |
|---|---|
| CPU | Intel Xeon 2.1 GHz(クラウド VM、4 vCPU)。各デコーダは 1 スレッドで実行 |
| fqr | 本リポジトリ、GCC 13.3 `-O3`(x86-64 汎用、`-march` 指定なし)。`fqr` = `effort=2`(既定)、`fqr-fast` = `effort=0` |
| qrscan | <https://github.com/GitHub30/opus55-qr-scan>(コミット `0e7d987`)を `g++ -O3 -fno-math-errno` でビルドし C API 経由で実行。既定設定(QR+Micro QR、反転あり)、effort は thorough / normal / fast |
| zxing-cpp | 3.2.0(Python バインディング、既定設定、QR のみ)。`+denoise` は `try_denoise=True` |
| zbar | libzbar 0.23.93(pyzbar 0.1.9、QR のみ) |
| opencv / opencv-aruco | OpenCV 4.11 `QRCodeDetector` / `QRCodeDetectorAruco` |
| wechat | OpenCV contrib 4.11 `WeChatQRCode`(検出 CNN+超解像 CNN モデル付き) |
| DENSO WAVE | **未計測**。デコードエンジンは非公開の商用製品で、この環境から入手・実行できません |

- 合成画像(`bench/synth.py`):高解像度で描画 → 回転・射影 → 光学ボケ(ガウス)→ 画素積分 → 照明ムラ → センサノイズ(ガウス)。
  ペイロードはランダムな URL 風文字列(誤り訂正 M、バージョン 2〜4 中心)。正しい文字列で成功、異なる文字列は誤読。
- 実写画像:[BoofCV QR Code benchmark](https://boofcv.org/index.php?title=Performance:QrCode)(508 枚・16 カテゴリ)。
  「デコード結果の中心が手作業ラベルの輪郭内にある」シンボルを読取成功と数えます。fqr は `multi=True`。
- qrscan リポジトリの合成スイート:同リポジトリの `bench/datasets.py`(seed 2026)で生成した画像を同じ採点規則で評価(`bench/run_qrscan_suite.py`)。
  qrscan と zxing-cpp の水準別の値は、同リポジトリの `report.md` と一致することを確認済みです。
- 実写表とスイートの ms は並列実行時の参考値、速度表は単一プロセスでの中央値です。
- fqr の列はライブラリ最終版で取り直した値、他デコーダの精度は直前の同一画像での計測値です。

## 合成劣化画像(正読率 %)

**module size [px/module] (blur 0.3 px, noise 4)** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 3.0 | **100** | **100** | **100** | **100** | **100** | **100** | **100** | **100** | 94 | 92 | **100** |
| 2.0 | **100** | **100** | **100** | **100** | 97 | 96 | 96 | 66 | 50 | 47 | **100** |
| 1.5 | **100** | **100** | **100** | **100** | 75 | 56 | 56 | 11 | 0 | 0 | **100** |
| 1.2 | **98** | 89 | 77 | 47 | 42 | 0 | 0 | 0 | 0 | 0 | 95 |
| 1.0 | **77** | 48 | 4 | 2 | 1 | 0 | 0 | 0 | 0 | 0 | 4 |

**blur sigma [px] at 3 px/module (noise 4)** (n = 100 per row)

| blur | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.5 | **100** | **100** | **100** | **100** | **100** | **100** | **100** | **100** | 90 | 91 | **100** |
| 1.0 | **100** | **100** | **100** | **100** | **100** | 98 | 98 | 99 | 38 | 32 | **100** |
| 1.5 | **100** | 51 | 68 | 68 | 59 | 0 | 0 | 0 | 0 | 0 | 96 |
| 2.0 | **99** | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| 2.4 | **94** | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

**noise sigma [grey levels] at 3 px/module** (n = 100 per row)

| noise | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 20 | **100** | **100** | **100** | **100** | **100** | **100** | **100** | 94 | 92 | 93 | **100** |
| 40 | **100** | 99 | **100** | **100** | **100** | 99 | 99 | 35 | 86 | 54 | **100** |
| 60 | **100** | 98 | **100** | **100** | **100** | 43 | 43 | 0 | 26 | 5 | 89 |
| 80 | **100** | 88 | **100** | **100** | **100** | 0 | 0 | 0 | 1 | 0 | 17 |
| 110 | **100** | 65 | **100** | 99 | 98 | 0 | 0 | 0 | 0 | 0 | 0 |

**perspective strength at 4 px/module (noise 4)** (n = 100 per row)

| tilt | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.2 | **100** | **100** | **100** | **100** | **100** | **100** | **100** | **100** | 97 | 98 | 98 |
| 0.4 | **100** | 99 | **100** | **100** | **100** | 99 | 99 | 84 | 83 | 96 | 85 |
| 0.6 | **99** | 92 | 97 | 96 | 96 | 73 | 73 | 55 | 30 | 59 | 61 |

**low contrast at 3 px/module (uneven lighting 0.6, noise 4)** (n = 100 per row)

| contrast | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.3 | **100** | **100** | **100** | **100** | **100** | **100** | **100** | **100** | 93 | 95 | **100** |
| 0.15 | **100** | 52 | **100** | **100** | **100** | 99 | 99 | 52 | 94 | 96 | 99 |
| 0.08 | **82** | 0 | 74 | 71 | 59 | 56 | 56 | 4 | 56 | 31 | 52 |

**combined: 2 px/module, blur 1.0, noise 15, perspective 0.25** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2 | **84** | 4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

**version 10 (57x57) at 2 px/module, blur 0.6, noise 8** (n = 100 per row)

| module_px | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2 | **100** | 99 | 98 | 96 | 90 | 89 | 89 | 49 | 0 | 0 | **100** |

Misreads (wrong payload returned) over all synthetic cases: fqr 0, fqr-fast 0, qrscan-thorough 0, qrscan 0, qrscan-fast 0, zxing-cpp 0, zxing-cpp+denoise 0, zbar 0, opencv 0, opencv-aruco 0, wechat 0

## 実写画像(BoofCV QR ベンチマーク、読めたシンボル数)

| category | labelled | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| blurred (45 img) | 65 | **50** | **50** | 46 | 46 | 38 | 38 | 39 | 24 | 16 | 18 | 38 |
| bright_spots (32 img) | 97 | **64** | 60 | 60 | 56 | 46 | 28 | 28 | 18 | 22 | 14 | 35 |
| brightness (28 img) | 85 | 78 | 77 | **82** | **82** | 57 | 69 | 69 | 44 | 19 | 25 | 58 |
| close (40 img) | 40 | **40** | 37 | 34 | 34 | 27 | 34 | 37 | 5 | 28 | 33 | 26 |
| curved (50 img) | 60 | 39 | 38 | **42** | **42** | 37 | 36 | 37 | 21 | 15 | 13 | 26 |
| damaged (37 img) | 43 | **27** | 24 | 25 | 25 | 15 | 11 | 13 | 11 | 3 | 7 | 21 |
| glare (50 img) | 53 | **37** | 35 | **37** | 36 | 26 | 21 | 27 | 17 | 7 | 14 | 36 |
| high_version (33 img) | 37 | 33 | 25 | 30 | 30 | 27 | 33 | **36** | 10 | 2 | 4 | 7 |
| lots (7 img) | 420 | **70** | **70** | **70** | **70** | 55 | 69 | 69 | 15 | 55 | 66 | 0 |
| monitor (17 img) | 17 | **17** | **17** | **17** | **17** | 12 | **17** | **17** | 0 | **17** | **17** | 16 |
| nominal (65 img) | 78 | **75** | 74 | **75** | **75** | 71 | 72 | 72 | 51 | 37 | 49 | 65 |
| noncompliant (16 img) | 26 | **26** | **26** | 23 | 23 | 19 | 20 | 23 | 13 | 1 | 0 | 23 |
| pathological (23 img) | 23 | **22** | 18 | 18 | 18 | 18 | 10 | 10 | 15 | 1 | 9 | 21 |
| perspective (35 img) | 35 | **24** | 20 | 21 | 21 | 21 | 22 | 22 | 15 | 13 | 19 | 16 |
| rotations (44 img) | 133 | 132 | 131 | 132 | 132 | 131 | 132 | **133** | 65 | 89 | 122 | 110 |
| shadows (14 img) | 20 | 14 | 14 | 16 | 16 | 15 | 16 | 16 | 14 | 12 | 14 | **17** |
| **total** | 1232 | **748** | 716 | 728 | 723 | 615 | 628 | 648 | 338 | 337 | 424 | 515 |
| mean ms / image |  | 53.0 | 17.4 | 48.8 | 23.6 | **6.8** | 9.1 | 17.2 | 149.8 | 669.0 | 518.5 | 236.6 |
| median ms / image |  | 12.9 | 7.8 | 4.4 | 4.6 | **3.1** | 4.9 | 9.5 | 72.9 | 159.8 | 97.8 | 33.7 |

Clean renders with known payload ('decoding' set, 26 images), correct: fqr 26, fqr-fast 26, qrscan-thorough 26, qrscan 26, qrscan-fast 0, zxing-cpp 26, zxing-cpp+denoise 26, zbar 26, opencv 23, opencv-aruco 26, wechat 26

## 複数フレーム(最初の K フレーム以内に読めた割合 %)

**blur sigma 2.4 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 78 | 94 | 98 | 100 | 100 |
| fqr, best single frame | 78 | 94 | 98 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

**blur sigma 2.5 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 40 | 58 | 64 | 70 | 78 |
| fqr, best single frame | 40 | 54 | 58 | 68 | 74 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

**noise sigma 140 at 3 px/module** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 92 | 100 | 100 | 100 | 100 |
| fqr, best single frame | 92 | 100 | 100 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 88 | 100 | 100 | 100 | 100 |

**1.0 px/module, blur 0.3, noise 6** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 72 | 88 | 96 | 100 | 100 |
| fqr, best single frame | 72 | 88 | 96 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 2 | 2 | 4 | 4 |
| wechat, best single frame | 0 | 6 | 6 | 8 | 18 |
| qrscan-thorough, best single frame | 2 | 6 | 10 | 12 | 14 |

**2 px/module, blur 1.3, noise 20** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 14 | 80 | 98 | 100 | 100 |
| fqr, best single frame | 14 | 22 | 48 | 68 | 82 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |
| qrscan-thorough, best single frame | 0 | 0 | 0 | 0 | 0 |

Misreads by the multi-frame scanner: 0

## 速度(1 画像あたりの中央値 ms、単一スレッド。`--` は読取失敗)

| image | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| VGA 640x480, 5 px/module | **0.24** | 0.28 | 0.50 | 0.53 | 0.41 | 0.41 | 0.89 | 11.80 | 25.49 | 16.52 | 9.73 |
| HD 1280x720, 6 px/module | **0.51** | 0.58 | 1.69 | 1.70 | 1.19 | 2.25 | 3.98 | 35.67 | 69.74 | 44.99 | 9.92 |
| FHD 1920x1080, 8 px/module | 2.45 | **1.36** | 3.16 | 3.21 | 2.29 | 3.82 | 6.58 | 75.55 | 133.58 | 103.19 | 11.48 |
| VGA 640x480, no code | 49.02 | 8.20 | 42.94 | 14.68 | 4.19 | **0.88** | 1.50 | 13.32 | 15.86 | 27.29 | 8.55 |
| FHD 1920x1080, no code | 58.60 | 21.84 | 589.84 | 296.62 | 75.04 | **7.82** | 11.45 | 94.94 | 60.86 | 230.81 | 1565.67 |
| QVGA 320x240, 1.5 px/module (hard) | 2.53 | 0.97 | **0.23** | 0.24 | 0.24 | 0.70 -- | 0.62 -- | 3.97 -- | 10.81 -- | 7.37 -- | 17.84 |
| photo 1024x576 (nominal) | **0.41** | 0.49 | 0.84 | 0.82 | 0.61 | 0.93 | 1.93 | 17.25 | 44.37 | 30.51 | 12.38 |
| photo 3024x4032 (close) | **4.53** | 4.74 | 10.63 | 9.04 | 4.59 -- | 16.30 | 39.01 | 355.52 -- | 414.30 -- | 798.29 | 5342.82 -- |

## qrscan リポジトリの合成スイート(2,005 枚、正読率 %)

| category | images | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| module_size | 480 | **93.3** | 87.3 | 82.5 | 82.5 | 64.6 | 53.5 | 53.5 | 37.5 | 4.8 | 30.4 | 79.0 |
| blur | 200 | **100.0** | 75.5 | 92.5 | 92.0 | 89.0 | 58.0 | 58.0 | 47.5 | 2.0 | 26.5 | 80.5 |
| noise | 160 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 99.4 | 99.4 | 75.0 | 15.0 | 76.2 | **100.0** |
| contrast | 160 | **100.0** | 70.6 | 92.5 | 90.0 | 74.4 | 79.4 | 79.4 | 61.2 | 16.2 | 80.0 | 95.0 |
| perspective | 160 | **100.0** | 99.4 | **100.0** | **100.0** | **100.0** | 98.8 | 98.8 | 87.5 | 16.2 | 86.9 | 98.1 |
| lighting | 80 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 23.8 | 93.8 | **100.0** |
| jpeg | 120 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 99.2 | 99.2 | 71.7 | 0.0 | 52.5 | **100.0** |
| damage | 120 | **89.2** | 85.0 | 83.3 | 83.3 | 83.3 | 35.8 | 36.7 | 57.5 | 25.8 | 30.0 | 74.2 |
| curved | 120 | **95.8** | 91.7 | **95.8** | **95.8** | 85.8 | 71.7 | 71.7 | 60.0 | 23.3 | 28.3 | 80.8 |
| high_version | 60 | **100.0** | **100.0** | **100.0** | **100.0** | 96.7 | **100.0** | **100.0** | 93.3 | 3.3 | 13.3 | 78.3 |
| micro_qr | 160 | 98.1 | 88.8 | **99.4** | **99.4** | 86.9 | 64.4 | 64.4 | 0.0 | 0.0 | 0.0 | 0.0 |
| polarity | 60 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 50.0 | 6.7 | 50.0 | **100.0** |
| multi | 15 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 97.9 | 97.9 | 94.8 | 15.6 | 89.6 | 96.9 |
| hd_frame | 30 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 83.3 | 6.7 | 80.0 | 76.7 |
| negative (no symbol), mean ms | 80 | 36.8 | 2.6 | 36.3 | 1.6 | **0.7** | 1.0 | 2.1 | 24.9 | 29.1 | 7.8 | 11.0 |
| **all symbols** | 2005 | **97.4** | 89.8 | 93.2 | 92.9 | 85.4 | 74.4 | 74.4 | 56.9 | 10.2 | 47.1 | 80.7 |
| mean ms / image |  | 8.02 | 2.39 | 3.90 | 1.56 | **0.78** | 0.82 | 1.40 | 13.60 | 21.98 | 20.88 | 20.99 |
| misreads |  | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

**各カテゴリの最難水準**

| level | fqr | fqr-fast | qrscan-thorough | qrscan | qrscan-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| module_size / 1.00px | **58.3** | 45.0 | 8.3 | 8.3 | 1.7 | 0.0 | 0.0 | 0.0 | 0.0 | 1.7 | 3.3 |
| blur / sigma=1.8px | **100.0** | 15.0 | 70.0 | 70.0 | 70.0 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 5.0 |
| noise / sigma=30 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 97.5 | 97.5 | 22.5 | 7.5 | 62.5 | **100.0** |
| contrast / 21 levels | **100.0** | 20.0 | 77.5 | 75.0 | 40.0 | 45.0 | 45.0 | 22.5 | 12.5 | 60.0 | 82.5 |
| perspective / 0.20 | **100.0** | 97.5 | **100.0** | **100.0** | **100.0** | 95.0 | 95.0 | 75.0 | 15.0 | 82.5 | 95.0 |
| lighting / gradient=0.8 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 25.0 | 87.5 | **100.0** |
| jpeg / q=10 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 55.0 | 0.0 | 32.5 | **100.0** |
| damage / 10% occluded | **82.5** | 75.0 | 77.5 | 77.5 | 77.5 | 20.0 | 22.5 | 45.0 | 5.0 | 15.0 | 60.0 |
| curved / bulge=3% | **87.5** | 75.0 | **87.5** | **87.5** | 57.5 | 17.5 | 17.5 | 7.5 | 0.0 | 0.0 | 42.5 |
| high_version / v30-40 | **100.0** | **100.0** | **100.0** | **100.0** | 90.0 | **100.0** | **100.0** | 90.0 | 0.0 | 0.0 | 45.0 |
| micro_qr / 1.5px | **97.5** | 80.0 | **97.5** | **97.5** | 50.0 | 10.0 | 10.0 | 0.0 | 0.0 | 0.0 | 0.0 |
| polarity / inverted | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 0.0 | 0.0 | 0.0 | **100.0** |
| multi / 9 codes | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 94.4 | 94.4 | 88.9 | 22.2 | 83.3 | 94.4 |
| hd_frame / 1920x1080 | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | **100.0** | 83.3 | 6.7 | 80.0 | 76.7 |

## 読み方と注意点

- **極小・ボケ・ノイズ**:fqr は 1.0 px/モジュールで 77%、ボケ σ=2.4 px(モジュール幅の 0.8 倍)で 94%、ノイズ σ=110 で 100%。
  2.0 px 以上のボケを読めるのは fqr だけでした。
- **実写**:748 / 1232 シンボルで最多(qrscan-thorough 728、zxing-cpp+denoise 648、wechat 515)。
  ただし `brightness`(78 対 qrscan 82)、`curved`(39 対 42)、`high_version`(33 対 zxing-cpp+denoise 36)、`shadows`(14 対 wechat 17)は他が上回ります。
- **速度**:読める画像では最速級(VGA 0.24 ms、12MP 写真 4.5 ms)。
  一方、**コードが写っていない VGA 画像**は `effort=2` で 49 ms、`effort=0` でも 8 ms かかり、zxing-cpp(0.9 ms)や qrscan-fast(4.2 ms)より遅いです。
  難しい画像を含む平均でも qrscan の方が速く(合成スイート平均 8.0 ms 対 1.6 ms、実写中央値 12.9 ms 対 4.6 ms)、動画用途では `effort=0/1` が前提になります。
- 合成画像の劣化モデル(ガウスボケ+ガウスノイズ)は fqr のボケ推定モデルと相性が良い条件です。手ぶれや JPEG 主体の劣化では差が縮む可能性があります。
- 実写表で「ラベル輪郭の外」に返された結果は fqr・zxing-cpp とも約 360 件でほぼ一致しており、ラベルのない実在シンボルと考えられます(スコアには含めていません)。
