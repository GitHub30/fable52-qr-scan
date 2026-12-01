# fqr — 極小・ボケ・ノイズに強い高速 QR コードスキャナ

依存ライブラリなしの C++17 製 QR コード(モデル 2、バージョン 1〜40)デコーダです。
1 モジュールが 1〜1.5 px しかない極小シンボル、モジュール幅に迫るボケ、強いセンサノイズを
1 枚の画像から読むことを狙い、さらに複数フレームの融合にも対応しています。

- 共有ライブラリは strip 後 約 180 KB、外部依存は C++ 標準ライブラリのみ
- C++ API / C API / Python バインディング(ctypes)/ CLI
- 読める画像なら VGA で約 0.3 ms、12MP の写真で約 2.6 ms(1 スレッド)

## 他デコーダとの比較(抜粋)

全結果・計測条件は [docs/BENCHMARK.md](docs/BENCHMARK.md) にあります。

| 条件 | fqr | zxing-cpp | zbar | OpenCV | WeChatQRCode |
|---|---:|---:|---:|---:|---:|
| 合成:1.5 px/モジュール(正読率) | **100%** | 56% | 11% | 0% | **100%** |
| 合成:1.2 px/モジュール | **99%** | 0% | 0% | 0% | 95% |
| 合成:1.0 px/モジュール | **75%** | 0% | 0% | 0% | 4% |
| 合成:ボケ σ=2.0 px(3 px/モジュール) | **98%** | 0% | 0% | 0% | 0% |
| 合成:ノイズ σ=80(3 px/モジュール) | **99%** | 0% | 0% | 1% | 17% |
| 合成:2 px/モジュール+ボケ+ノイズ+射影 | **86%** | 0% | 0% | 0% | 0% |
| 実写 508 枚(BoofCV)読めたシンボル数 / 1232 | **722** | 628 | 338 | 339 | 515 |
| 速度:VGA・コードあり | **0.29 ms** | 0.69 ms | 14.9 ms | 26.5 ms | 9.7 ms |
| 速度:12MP 写真・コードあり | **2.6 ms** | 21.2 ms | (不読) | (不読) | (不読) |
| 速度:VGA・コードなし(`effort=2` / `effort=0`) | 63.8 / 1.8 ms | **1.0 ms** | 16.9 ms | 15.7 ms | 8.8 ms |

複数フレーム融合(2 px/モジュール、ボケ σ=1.3 px、ノイズ σ=20):
4 フレームで **98%**(同じ 4 フレームを 1 枚ずつ読む方式では fqr 40%、zxing-cpp / WeChat 0%)。

### qrscan(Opus 5.5 製)との比較

同じ課題で作られた [qrscan](https://github.com/GitHub30/opus55-qr-scan) とも実測で比べました。
極小・ボケ・複合劣化は fqr、強ノイズ・強い射影・欠損・高バージョン・Micro QR/反転対応と難画像での速度は qrscan が優位で、
実写は互角(722 対 723)です。詳細は [docs/VS_QRSCAN.md](docs/VS_QRSCAN.md)。

### DENSO WAVE との比較について

DENSO WAVE のデコードエンジンは非公開の商用製品(スキャナ内蔵/有償 SDK)で、この開発環境では入手も実行もできないため、
**計測していません**。したがって「DENSO WAVE と同等」とは言えません。上の比較は入手可能なオープンソース実装
(zxing-cpp、ZBar、OpenCV、WeChatQRCode)に対するものです。実機と比べる場合は、`bench/synth.py` で生成した画像や
BoofCV データセットを同じ条件で読ませれば、同じ表に並べられます。

### 弱いところ

- コードが写っていない画像では、`effort=2`(既定)は全探索するため VGA で約 64 ms かかります。動画では `effort=0`(約 2 ms)か `effort=1` を使ってください。
- 実写の `high_version` / `shadows` / `glare` / `pathological` カテゴリは他実装が上回ります(曲面上のシンボル、巨大バージョンの格子推定)。
- ボケは σ ≈ モジュール幅の 0.85 倍あたりが限界で、それ以上は複数フレームでも読めません。
- 未対応:マイクロ QR、rMQR、白黒反転シンボル、Shift-JIS → UTF-8 変換(漢字モードは Shift-JIS のバイト列のまま返します)。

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
for r in fqr.scan(img, effort=2, multi=False):
    print(r.version, r.ec_level, r.text, r.corners)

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

1. **検出**:画像ピラミッドを粗い順に走査。ブロック適応 2 値化+ランレングス(1:1:3:1:1、隣接ラン和で判定するのでボケによる太りに強い)でファインダパターンを探す。
   読めなければ 2〜3 倍拡大、強ボケ用のブロブ検出(暗い 3×3 モジュール核と周囲のコントラスト)、ノイズ用の平滑化へ順に切り替える。
2. **格子合わせ**:各ファインダに局所アフィン枠をテンプレート相関で当てはめ、正確な中心・モジュールベクトル・射影の第 4 点を得る。
   タイミングパターンの相関でバージョンを決め、機能パターン全体との相関を最大化するように四隅を微調整。バージョン 7 以上はアライメントパターンごとの変位メッシュで歪みを補正。
3. **ソフト値サンプリング**:各モジュールの濃淡を局所的な白黒レベルで正規化し、符号語ごとの信頼度を得る。
4. **誤り訂正**:リード・ソロモンの消失+誤り訂正。信頼度の低い符号語を消失として扱い、訂正能力を最大 2 倍近くまで使う(誤読防止のためシンドローム 3 個分の余裕を残す)。
5. **ボケ除去**:3 つのファインダパターンからボケ幅と白黒レベルを推定(ボケを考慮した較正)し、モジュール格子上で範囲制約付き最小二乗のデコンボリューション(FISTA)を行ってから復号。
6. **複数フレーム融合**:単独で読めなかったフレームも格子合わせまでは行い、正規化したモジュール値を同一シンボルごとに加算。平均でノイズを落としてからボケ除去・復号する。

## テストとベンチマークの再現

```bash
ctest --test-dir build
```

```bash
python3 tests/test_roundtrip.py && python3 tests/test_robust.py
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
| `tests/` | RS 符号のランダムテスト、全バージョン往復テスト、頑健性テスト |
