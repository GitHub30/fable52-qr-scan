# fqr — 極小・ボケ・ノイズに強い高速 QR コードスキャナ

依存ライブラリなしの C++17 製 QR コードデコーダです(QR コード モデル 2 のバージョン 1〜40、Micro QR M1〜M4)。
1 モジュールが 1〜1.5 px しかない極小シンボル、モジュール幅に迫るボケ、強いセンサノイズ、
ファインダパターンが 1 個隠れた汚損シンボルを 1 枚の画像から読むことを狙い、複数フレームの融合にも対応しています。

- 共有ライブラリは strip 後 約 230 KB、外部依存は C++ 標準ライブラリのみ
- C++ API / C API / Python バインディング(ctypes)/ CLI
- 白黒反転、鏡像、1 画像内の複数シンボルに対応
- 読める画像なら VGA で約 0.25 ms、12MP の写真で約 4.5 ms(1 スレッド)

## 他デコーダとの比較(抜粋)

全結果・計測条件は [docs/BENCHMARK.md](docs/BENCHMARK.md)、同じ課題で作られた qrscan との詳しい比較は
[docs/VS_QRSCAN.md](docs/VS_QRSCAN.md) にあります。

| 条件 | fqr | qrscan | zxing-cpp | ZBar | OpenCV | WeChatQRCode |
|---|---:|---:|---:|---:|---:|---:|
| 合成:1.2 px/モジュール(正読率) | **98%** | 47% | 0% | 0% | 0% | 95% |
| 合成:1.0 px/モジュール | **77%** | 2% | 0% | 0% | 0% | 4% |
| 合成:ボケ σ=2.0 px(3 px/モジュール) | **99%** | 0% | 0% | 0% | 0% | 0% |
| 合成:ノイズ σ=110(3 px/モジュール) | **100%** | 99% | 0% | 0% | 0% | 0% |
| 合成:強い射影(強度 0.6) | **99%** | 96% | 73% | 55% | 30% | 61% |
| 合成:2 px/モジュール+ボケ+ノイズ+射影 | **84%** | 0% | 0% | 0% | 0% | 0% |
| qrscan リポジトリの合成スイート 2,005 枚 | **97.4%** | 92.9% | 74.4% | 56.9% | 10.2% | 80.7% |
| 実写 508 枚(BoofCV)読めたシンボル数 / 1232 | **748** | 723 | 628 | 338 | 337 | 515 |
| 速度:VGA・コードあり | **0.24 ms** | 0.53 ms | 0.41 ms | 11.8 ms | 25.5 ms | 9.7 ms |
| 速度:12MP 写真・コードあり | **4.5 ms** | 9.0 ms | 16.3 ms | (不読) | (不読) | (不読) |
| 速度:VGA・コードなし | 49.0 ms | 14.7 ms | **0.9 ms** | 13.3 ms | 15.9 ms | 8.6 ms |
| 速度:合成スイート平均 | 8.0 ms | 1.6 ms | **0.8 ms** | 13.6 ms | 22.0 ms | 21.0 ms |

複数フレーム融合(2 px/モジュール、ボケ σ=1.3 px、ノイズ σ=20):
4 フレームで **98%**(同じ 4 フレームを 1 枚ずつ読む方式では fqr 48%、他は 0%)。
誤読(違う内容を返すこと)は全計測で 0 件でした。

### DENSO WAVE との比較について

DENSO WAVE のデコードエンジンは非公開の商用製品(スキャナ内蔵/有償 SDK)で、この開発環境では入手も実行もできないため、
**計測していません**。したがって「DENSO WAVE と同等」とは言えません。上の比較は入手可能なオープンソース実装に対するものです。
実機と比べる場合は、`bench/synth.py` で生成した画像や BoofCV データセットを同じ条件で読ませれば、同じ表に並べられます。

### 弱いところ

- **速度は「読める画像」以外で負けます。** コードが写っていない VGA 画像は `effort=2`(既定)で約 49 ms、`effort=0` でも約 8 ms かかり、
  zxing-cpp(0.9 ms)や qrscan(fast 4.2 ms)より遅いです。難しい画像を含む平均でも qrscan の方が数倍速いので、動画では `effort=0/1` を使ってください。
- 実写の `brightness` / `curved` / `shadows` / `high_version` カテゴリは他実装が少し上回ります(曲面に貼られたシンボルなど)。
- ボケは σ ≈ モジュール幅の 0.85 倍あたりが限界で、それ以上は複数フレームでも読めません。
- 未対応:rMQR、Shift-JIS → UTF-8 変換(漢字モードは Shift-JIS のバイト列のまま返します)。
  `multi=True` で通常のシンボルが見つかった画像では、白黒反転シンボルの追加探索は行いません。

## ビルド

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build -j
```

`build/libfqr.so`(共有)、`build/libfqr.a`(静的)、`build/fqr_cli` ができます。

## 使い方

C++:

```cpp
#include "fqr.h"

fqr::Options opt;          // effort: 0 高速 / 1 中間 / 2 最大(既定)、multi: 全シンボルを探す
                           // tryInvert / micro: 白黒反転・Micro QR も探す(既定で有効)
for (const fqr::Result& r : fqr::scan(gray, width, height, stride, opt))
    printf("v%d-%c %s\n", r.version, r.ecLevel, r.bytes.c_str());

// 複数フレーム:同じシンボルを撮ったフレームを順に渡す
fqr::MultiFrameScanner mf;
for (...) {
    auto results = mf.feed(gray, width, height, stride);   // 読めたら framesUsed > 1 で返る
}
```

Python(`python/fqr.py`、numpy 配列を渡す):

```python
import fqr
for r in fqr.scan(img, effort=2, multi=False, try_invert=True, micro=True):
    print(r.version, r.ec_level, r.text, r.corners, r.micro, r.inverted)

mf = fqr.MultiFrameScanner()
for frame in frames:
    results = mf.feed(frame)
```

CLI(バイナリ PGM):

```bash
./build/fqr_cli -e 2 -m image.pgm
```

C API は `include/fqr.h` の `fqr_scan` / `fqr_mf_feed` などを参照してください。
環境変数 `FQR_TRACE=1` で検出・復号の過程を stderr に出力します。

## しくみ

1. **検出**:ノイズ量を推定し、画像ピラミッドを粗い順に走査。ブロック適応 2 値化+ランレングス(1:1:3:1:1、隣接ラン和で判定するのでボケによる太りに強い)でファインダパターンを探し、
   候補が多いときはグレー画像のテンプレートで事前に選別する。読めなければ白黒反転、2〜3 倍拡大、局所平均 2 値化、強ボケ用のブロブ検出へ順に切り替える。
2. **格子合わせ**:各ファインダに局所アフィン枠をテンプレート相関で当てはめ、正確な中心・モジュールベクトルを得る。射影は辺方向の交点と、3 ファインダの外形 12 点からの最小二乗ホモグラフィの両方で推定。
   タイミングパターンの相関でバージョンを決め、機能パターン全体との相関を最大化するように四隅を微調整。バージョン 7 以上はアライメントパターンごとの変位メッシュで歪みを補正。
3. **隠れたファインダ**:3 個そろわないときは、ファインダ 2 個の枠から「辺」か「対角」かを判定して 3 個目の位置を予測し、タイミングパターンで仮説を検証する。Micro QR は 1 個のファインダから 4 回転 × 4 サイズを試す。
4. **ソフト値サンプリング**:各モジュールの濃淡を局所的な白黒レベルで正規化し、符号語ごとの信頼度を得る。
5. **誤り訂正**:リード・ソロモンの消失+誤り訂正。信頼度の低い符号語を消失として扱い、訂正能力を最大 2 倍近くまで使う(誤読防止のためシンドローム 3 個分の余裕を残す)。
6. **ボケ除去**:3 つのファインダパターンからボケ幅と白黒レベルを推定(ボケを考慮した較正)し、モジュール格子上で範囲制約付き最小二乗のデコンボリューション(FISTA)を行ってから復号。
7. **複数フレーム融合**:単独で読めなかったフレームも格子合わせまでは行い、正規化したモジュール値を同一シンボルごとに加算。平均でノイズを落としてからボケ除去・復号する。

## テストとベンチマークの再現

```bash
ctest --test-dir build
```

```bash
python3 tests/test_roundtrip.py && python3 tests/test_micro.py && python3 tests/test_robust.py
```

ベンチマークには `pip install numpy opencv-contrib-python-headless==4.11.0.86 zxing-cpp pyzbar segno` と libzbar が必要です。
実写データは <https://boofcv.org/notwiki/regression/fiducial/qrcodes_v3.zip>、WeChat の CNN モデルは
<https://github.com/WeChatCV/opencv_3rdparty/tree/wechat_qrcode>(`WECHAT_MODELS` にディレクトリを指定)から取得します。

```bash
python3 bench/run_synth.py bench/results/synth.json 100
```

```bash
python3 bench/run_real.py /path/to/qrcodes bench/results/real.json
```

```bash
python3 bench/run_multiframe.py bench/results/mf.json 50
```

```bash
python3 bench/run_speed.py bench/results/speed.json
```

qrscan も比べる場合は、そのソースを共有ライブラリにビルドして `QRSCAN_LIB` に指定し、合成スイートは次で実行します。

```bash
python3 bench/run_qrscan_suite.py /path/to/opus55-qr-scan/bench bench/results/suite.json
```

```bash
python3 bench/make_report.py bench/results
```

## 構成

| パス | 内容 |
|---|---|
| `include/fqr.h` | 公開 API(C++ / C) |
| `src/detect.cpp` | 2 値化、ファインダ検出(ランレングス/ブロブ) |
| `src/scan.cpp` | 格子合わせ、サンプリング、ボケ除去、探索戦略、複数フレーム融合 |
| `src/codec.cpp` | シンボル構造、リード・ソロモン、ビット列復号 |
| `python/fqr.py` | Python バインディング |
| `bench/` | 比較ベンチマーク一式と結果 |
| `tests/` | RS 符号のランダムテスト、全バージョン往復テスト、Micro QR テスト、頑健性テスト |
