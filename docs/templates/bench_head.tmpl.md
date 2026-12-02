# ベンチマーク結果

すべて `bench/` のスクリプトで再現できます(生データは `bench/results/*.json`、
下の表は `python3 bench/make_report.py bench/results` の出力です)。
全デコーダを **同じコミット(`{{META["commit"][:10]}}`)・同じ画像・同じ実行**で計測しています({{META["date"]}})。
以前の版にあった採点の誤りと条件の不揃いは [REVIEW.md](REVIEW.md) の 4 章のとおり直しました。

## 計測条件

| 項目 | 内容 |
|---|---|
| CPU | Intel Xeon 2.3 GHz(クラウド VM、4 vCPU)。各デコーダは 1 スレッドで実行 |
| fqr | 本リポジトリ、GCC 13.3 `-O3`(x86-64 汎用、`-march` 指定なし)。`fqr` = `effort=2`(既定)、`fqr-fast` = `effort=0` |
| neonqr | <https://github.com/GitHub30/gemini4-neon-qr-scan>(コミット `89c71a0`)を記事と同じ `-O3 -march=native`(AVX2 / FMA 使用)でビルドし C API 経由で実行。モードは robust / balanced(`neonqr`)/ fast。**fqr と qrscan は汎用 x86-64 ビルドなので、速度の比較は neonqr に有利な条件**です |
| qrscan | <https://github.com/GitHub30/opus55-qr-scan>(コミット `0e7d987`)を `g++ -O3 -fno-math-errno` でビルドし C API 経由で実行。effort は thorough / normal(`qrscan`)/ fast |
| zxing-cpp | 3.2.0(Python バインディング、QR / Micro QR)。`+denoise` は `try_denoise=True` |
| zbar | libzbar 0.23.93(pyzbar 0.1.9、QR のみ) |
| opencv / opencv-aruco | OpenCV 4.11 `QRCodeDetector` / `QRCodeDetectorAruco` |
| wechat | OpenCV contrib 4.11 `WeChatQRCode`(検出 CNN+超解像 CNN モデル付き) |
| DENSO WAVE | **未計測**。デコードエンジンは非公開の商用製品で、この環境から入手・実行できません |

- **太字**は行の最良値と、それと統計的に区別できない値です(同じケース集合での McNemar 検定で p > 0.05)。
  n = 100 の行では数ポイントの差は誤差の範囲です。
- 合成画像(`bench/synth.py`):高解像度で描画 → 回転・射影 → 光学ボケ(ガウス/円形/直線)→ 画素積分 → 照明 → センサノイズ。
  ペイロードはランダムな URL 風文字列(誤り訂正 M、バージョン 2〜3、1 行だけバージョン 10)。正しい文字列で成功、異なる文字列は誤読。
  **シードは 100000 から**で、fqr の開発・調整に使ったシード(0〜59、5000〜5059)とは重なりません。
- 実写画像:[BoofCV QR Code benchmark](https://boofcv.org/index.php?title=Performance:QrCode)(536 枚・16 カテゴリ、ラベル 1232 個)。
  「デコード結果の中心が手作業ラベルの輪郭内にある」シンボルを読取成功と数えます(全デコーダ「全シンボルを探す」設定)。
  画像は EXIF の回転を**適用せず**に読み込みます(ラベルが保存画素の座標のため)。正解の文字列はないので、誤読は数えられません。
  **fqr はこの写真を見ながら調整しているので、未知の写真での差はこれより小さいと見てください。**
- qrscan リポジトリの合成スイート:同リポジトリの `bench/datasets.py` で生成した画像を同じ採点規則で評価(`bench/run_qrscan_suite.py`)。
  記事と同じシード 2026(fqr の調整中に見ている)と、未使用のシード 9001 の両方を載せます。
- neonqr リポジトリの Suite A:同リポジトリの生成器が出力した画像(各カテゴリ 20 枚)。**fqr はこの画像も見ながら調整しています。**
- 実写表とスイートの ms は 4 プロセス並列実行時の参考値、速度表は単一プロセスでの計測です。
