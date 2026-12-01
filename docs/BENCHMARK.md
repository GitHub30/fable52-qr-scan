# ベンチマーク結果

すべて `bench/` のスクリプトで再現できます(結果の生データは `bench/results/*.json`、
下の表は `python3 bench/make_report.py bench/results` の出力そのままです)。

## 計測条件

| 項目 | 内容 |
|---|---|
| CPU | Intel Xeon 2.1 GHz(クラウド VM、4 vCPU)。各デコーダは 1 スレッドで実行 |
| fqr | 本リポジトリ、GCC 13.3 `-O3`(x86-64 汎用、`-march` 指定なし)。`fqr` = `effort=2`(既定)、`fqr-fast` = `effort=0` |
| zxing-cpp | 3.2.0(Python バインディング、既定設定=`try_rotate`/`try_downscale`/`try_invert` 有効、QR のみ)。`+denoise` は `try_denoise=True` |
| zbar | libzbar 0.23.93(pyzbar 0.1.9、QR のみ) |
| opencv / opencv-aruco | OpenCV 4.11 `QRCodeDetector` / `QRCodeDetectorAruco`(`detectAndDecodeMulti`) |
| wechat | OpenCV contrib 4.11 `WeChatQRCode`(検出 CNN+超解像 CNN モデル付き) |
| DENSO WAVE | **未計測**。デコードエンジンは非公開の商用製品(スキャナ内蔵/有償 SDK)で、この環境から入手・実行できないため比較していません |

- 合成画像(`bench/synth.py`):シンボルを高解像度で描画 → 回転・射影変換 → 光学ボケ(ガウス)→ 画素積分 → 照明ムラ → センサノイズ(ガウス)。
  ペイロードはランダムな URL 風文字列(誤り訂正 M、バージョン 2〜4 が中心)、回転角・サブピクセル位置・背景輝度は毎回ランダム。
  正しい文字列を返したら成功、異なる文字列を返したら誤読として計上。
- 実写画像:[BoofCV QR Code benchmark](https://boofcv.org/index.php?title=Performance:QrCode)(`qrcodes_v3`、508 枚・16 カテゴリ)。
  `detection` セットには手作業の輪郭ラベルがあり(ペイロードの正解はなし)、「デコード結果の中心がラベル輪郭の内側にある」シンボルを読取成功として数えています。
  1 画像に複数シンボルがあるため fqr は `multi=True` で実行。
- 実写表の ms は 4 プロセス並列で計測した参考値、速度表は単一プロセスでの中央値です。

## 合成劣化画像(正読率 %)

**module size [px/module] (blur 0.3 px, noise 4)** (n = 100 per row)

| module_px | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 3.0 | **100** | **100** | **100** | **100** | **100** | 94 | 92 | **100** |
| 2.0 | **100** | 99 | 96 | 96 | 66 | 50 | 47 | **100** |
| 1.5 | **100** | 99 | 56 | 56 | 11 | 0 | 0 | **100** |
| 1.2 | **99** | 30 | 0 | 0 | 0 | 0 | 0 | 95 |
| 1.0 | **75** | 1 | 0 | 0 | 0 | 0 | 0 | 4 |

**blur sigma [px] at 3 px/module (noise 4)** (n = 100 per row)

| blur | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.5 | **100** | **100** | **100** | **100** | **100** | 90 | 91 | **100** |
| 1.0 | **100** | 98 | 98 | 98 | 99 | 38 | 32 | **100** |
| 1.5 | **100** | 0 | 0 | 0 | 0 | 0 | 0 | 96 |
| 2.0 | **98** | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| 2.4 | **95** | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

**noise sigma [grey levels] at 3 px/module** (n = 100 per row)

| noise | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 20 | **100** | 94 | **100** | **100** | 94 | 92 | 93 | **100** |
| 40 | **100** | 64 | 99 | 99 | 35 | 86 | 54 | **100** |
| 60 | **100** | 29 | 43 | 43 | 0 | 26 | 5 | 89 |
| 80 | **99** | 15 | 0 | 0 | 0 | 1 | 0 | 17 |
| 110 | **90** | 4 | 0 | 0 | 0 | 0 | 0 | 0 |

**perspective strength at 4 px/module (noise 4)** (n = 100 per row)

| tilt | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.2 | **100** | **100** | **100** | **100** | **100** | 97 | 98 | 98 |
| 0.4 | **100** | 98 | 99 | 99 | 84 | 83 | 96 | 85 |
| 0.6 | **80** | 74 | 73 | 73 | 55 | 30 | 59 | 61 |

**low contrast at 3 px/module (uneven lighting 0.6, noise 4)** (n = 100 per row)

| contrast | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0.3 | **100** | **100** | **100** | **100** | **100** | 93 | 95 | **100** |
| 0.15 | **100** | 80 | 99 | 99 | 52 | 94 | 96 | 99 |
| 0.08 | **61** | 2 | 56 | 56 | 4 | 56 | 31 | 52 |

**combined: 2 px/module, blur 1.0, noise 15, perspective 0.25** (n = 100 per row)

| module_px | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 2 | **86** | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

**version 10 (57x57) at 2 px/module, blur 0.6, noise 8** (n = 100 per row)

| module_px | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 2 | **100** | 98 | 89 | 89 | 49 | 0 | 0 | **100** |

Misreads (wrong payload returned) over all synthetic cases: fqr 0, fqr-fast 0, zxing-cpp 0, zxing-cpp+denoise 0, zbar 0, opencv 0, opencv-aruco 0, wechat 0

## 実写画像(BoofCV QR ベンチマーク、読めたシンボル数)

| category | labelled | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| blurred (45 img) | 65 | **49** | 28 | 38 | 39 | 24 | 16 | 18 | 38 |
| bright_spots (32 img) | 97 | **55** | 34 | 28 | 28 | 18 | 22 | 14 | 35 |
| brightness (28 img) | 85 | **80** | 63 | 69 | 69 | 44 | 19 | 25 | 58 |
| close (40 img) | 40 | **38** | 37 | 34 | 37 | 5 | 28 | 33 | 26 |
| curved (50 img) | 60 | **39** | 34 | 36 | 37 | 21 | 15 | 13 | 26 |
| damaged (37 img) | 43 | **23** | 17 | 11 | 13 | 11 | 3 | 7 | 21 |
| glare (50 img) | 53 | 33 | 24 | 21 | 27 | 17 | 7 | 14 | **36** |
| high_version (33 img) | 37 | 31 | 18 | 33 | **36** | 10 | 2 | 4 | 7 |
| lots (7 img) | 420 | **70** | **70** | 69 | 69 | 15 | 57 | 66 | 0 |
| monitor (17 img) | 17 | **17** | **17** | **17** | **17** | 0 | **17** | **17** | 16 |
| nominal (65 img) | 78 | **74** | 71 | 72 | 72 | 51 | 37 | 49 | 65 |
| noncompliant (16 img) | 26 | **26** | 24 | 20 | 23 | 13 | 1 | 0 | 23 |
| pathological (23 img) | 23 | 19 | 14 | 10 | 10 | 15 | 1 | 9 | **21** |
| perspective (35 img) | 35 | **22** | **22** | **22** | **22** | 15 | 13 | 19 | 16 |
| rotations (44 img) | 133 | 132 | 128 | 132 | **133** | 65 | 89 | 122 | 110 |
| shadows (14 img) | 20 | 14 | 14 | 16 | 16 | 14 | 12 | 14 | **17** |
| **total** | 1232 | **722** | 615 | 628 | 648 | 338 | 339 | 424 | 515 |
| mean ms / image |  | 54.6 | 13.9 | **9.8** | 18.4 | 158.7 | 693.6 | 540.7 | 248.0 |
| median ms / image |  | 24.2 | 6.6 | **4.8** | 8.8 | 73.5 | 159.5 | 109.5 | 37.4 |

Clean renders with known payload ('decoding' set, 26 images), correct: fqr 26, fqr-fast 26, zxing-cpp 26, zxing-cpp+denoise 26, zbar 26, opencv 23, opencv-aruco 26, wechat 26

## 複数フレーム(最初の K フレーム以内に読めた割合 %)

**blur sigma 2.4 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 78 | 94 | 98 | 100 | 100 |
| fqr, best single frame | 78 | 90 | 98 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |

**blur sigma 2.5 px at 3 px/module, noise 5** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 40 | 60 | 68 | 72 | 82 |
| fqr, best single frame | 40 | 52 | 60 | 68 | 80 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |

**noise sigma 140 at 3 px/module** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 56 | 80 | 100 | 100 | 100 |
| fqr, best single frame | 56 | 80 | 100 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |

**1.0 px/module, blur 0.3, noise 6** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 72 | 84 | 98 | 100 | 100 |
| fqr, best single frame | 72 | 84 | 98 | 100 | 100 |
| zxing-cpp, best single frame | 0 | 2 | 2 | 4 | 4 |
| wechat, best single frame | 0 | 6 | 6 | 8 | 18 |

**2 px/module, blur 1.3, noise 20** (n = 50)

| decoder | K=1 | K=2 | K=4 | K=8 | K=16 |
|---|---:|---:|---:|---:|---:|
| fqr MultiFrameScanner (fusion) | 18 | 74 | 98 | 100 | 100 |
| fqr, best single frame | 18 | 26 | 40 | 60 | 70 |
| zxing-cpp, best single frame | 0 | 0 | 0 | 0 | 0 |
| wechat, best single frame | 0 | 0 | 0 | 0 | 0 |

Misreads by the multi-frame scanner: 0

## 速度(1 画像あたりの中央値 ms、単一スレッド。`--` は読取失敗)

| image | fqr | fqr-fast | zxing-cpp | zxing-cpp+denoise | zbar | opencv | opencv-aruco | wechat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| VGA 640x480, 5 px/module | **0.29** | 0.29 | 0.69 | 1.37 | 14.93 | 26.49 | 24.73 | 9.66 |
| HD 1280x720, 6 px/module | **0.33** | 0.33 | 2.46 | 3.96 | 35.23 | 95.29 | 46.40 | 11.09 |
| FHD 1920x1080, 8 px/module | **1.10** | 1.48 | 3.88 | 6.70 | 76.33 | 134.19 | 107.61 | 16.69 |
| VGA 640x480, no code | 63.79 | 1.81 | **0.96** | 1.51 | 16.86 | 15.72 | 40.43 | 8.77 |
| FHD 1920x1080, no code | 71.27 | **5.48** | 7.79 | 14.33 | 105.51 | 60.96 | 294.21 | 1656.91 |
| QVGA 320x240, 1.5 px/module (hard) | 0.21 | **0.21** | 0.54 -- | 0.65 -- | 3.92 -- | 10.08 -- | 6.91 -- | 18.05 |
| photo 1024x576 (nominal) | 0.29 | **0.28** | 0.93 | 1.87 | 17.14 | 62.12 | 45.20 | 18.36 |
| photo 3024x4032 (close) | **2.63** | 3.05 | 21.22 | 35.76 | 355.35 -- | 402.59 -- | 816.87 | 5409.77 -- |

## 読み方と注意点

- **極小・ボケ・ノイズ**では fqr が明確に優位です。1.2 px/モジュールで 99%、ボケ σ=2.4 px(モジュール幅の 0.8 倍)で 95%、
  ノイズ σ=110 で 90% を読めており、他のデコーダはこれらの条件でほぼ 0% です(WeChat の超解像 CNN は 1.2 px まで健闘)。
- **実写**では合計 722 / 1232 シンボルで最多(zxing-cpp+denoise 648、wechat 515)。
  ただし `high_version`(31 対 zxing-cpp+denoise 36)、`shadows`(14 対 wechat 17)、`glare`(33 対 wechat 36)、`pathological`(19 対 wechat 21)は他が上回っており、
  曲面に貼られたシンボルと巨大バージョンの格子推定にまだ改善余地があります。
- **速度**は、読める画像では最速です(VGA 0.3 ms、12MP 写真 2.6 ms)。
  一方 **コードが写っていない画像**では、`effort=2` はボケ・ノイズ・極小向けの探索を全部試すため 64〜71 ms かかります
  (`effort=0` なら 1.8〜5.5 ms、zxing-cpp は 1.0〜7.8 ms)。動画では `effort=0/1` を基本にするのが適切です。
- 実写表で各デコーダが返した「ラベル輪郭の外」の結果は fqr 358 件・zxing-cpp 357 件とほぼ一致しており、
  ラベルの付いていない実在シンボルと考えられます(スコアには含めていません)。
- 合成画像の劣化モデル(ガウスボケ+ガウスノイズ)は fqr のボケ推定モデルと相性が良い条件です。
  手ぶれ(方向性ボケ)や JPEG 圧縮主体の劣化では差が縮む可能性があります。
