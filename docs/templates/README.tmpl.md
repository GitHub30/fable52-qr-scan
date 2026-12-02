# fqr — 極小・ボケ・ノイズに強い QR コードスキャナ

依存ライブラリなしの C++17 製 QR コードデコーダです(QR コード モデル 2 のバージョン 1〜40、Micro QR M1〜M4)。
1 モジュールが 1 px 前後の極小シンボル、モジュール幅に迫るボケや手ぶれ、強いセンサノイズ、影や低コントラスト、
強い遠近・曲面、ファインダパターンが 1 個隠れた汚損シンボルを 1 枚の画像から読むことを狙い、複数フレームの融合にも対応しています。

- 外部依存は C++ 標準ライブラリのみ(共有ライブラリは strip 後 約 430 KB)
- C++ API / C API / Python バインディング(ctypes)/ CLI
- 白黒反転、鏡像、1 画像内の複数シンボル、GS1(FNC1)、ECI・漢字モードの文字列化に対応
- 誤読(違う内容を返すこと)を避ける設計:消失訂正には余裕を残し、短いブロックは ISO の誤復号防止符号語とパディングで検証

## ブラウザで試す:fqr Scan

**<https://github30.github.io/fable52-qr-scan/>** — fqr を WebAssembly にした、カメラで QR コードを読み取る Web アプリ(PWA)です。
インストール不要、映像は端末の外に出ません。日本語・English・中文・한국어・Tiếng Việt に対応し、オフラインでも動きます。
実装とビルド方法は [web/README.md](web/README.md) にあります。

## 他デコーダとの比較(抜粋)

全結果と計測条件は [docs/BENCHMARK.md](docs/BENCHMARK.md)、同じ課題で作られた qrscan(Opus 5.5 製)・neonqr(Gemini 4 製)との
詳しい比較は [docs/COMPARISON.md](docs/COMPARISON.md)、自分のコードと主張を壊す側から調べた記録は [docs/REVIEW.md](docs/REVIEW.md) にあります。

各ライブラリは**いちばん良い設定の値**です(fqr は既定の `effort=2`、neonqr は robust、qrscan は thorough など)。
合成画像は n = 100 で、数ポイントの差は誤差の範囲です。太字は行の最大値。

| 条件 | fqr | neonqr | qrscan | zxing-cpp | ZBar | OpenCV | WeChatQRCode |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1.0 px/モジュール | {{row(lambda l: S('1.0', l, 'module size'))}} |
| ガウスボケ σ=2.0 px(3 px/モジュール) | {{row(lambda l: S('2.0', l, 'Gaussian'))}} |
| ピンぼけ(円形)半径 3 px(3 px/モジュール) | {{row(lambda l: S('3.0', l, 'defocus'))}} |
| 手ぶれ 12 px(4.5 px/モジュール) | {{row(lambda l: S('12.0', l))}} |
| ノイズ σ=110(3 px/モジュール) | {{row(lambda l: S('110', l))}} |
| 強い射影(強度 0.6) | {{row(lambda l: S('0.6', l))}} |
| 曲面(行が幅の 4% 反る) | {{row(lambda l: S('0.04', l))}} |
| 低コントラスト(約 20 階調+照明ムラ) | {{row(lambda l: S('0.08', l))}} |
| 約 40 階調+くっきりした影 | {{row(lambda l: S('40 grey levels + shadow 0.5', l))}} |
| 2 px/モジュール+ボケ+ノイズ+射影 | {{row(lambda l: S('2 px/module, blur 1.0, noise 15, perspective 0.25', l))}} |
| qrscan の合成スイート(未使用シード、2,005 枚)| {{row(lambda l: Q(l, fresh=True), fmt=pct)}} |
| 同、Micro QR を除く | {{row(lambda l: Q(l, fresh=True, nomicro=True), fmt=pct)}} |
| neonqr の Suite A(200 ケース)※ | {{row(lambda l: N(l))}} |
| 実写 {{Rimg()}} 枚(BoofCV)読めたシンボル / {{Rn()}} ※ | {{row(lambda l: RT(l))}} |

※ fqr はこの 2 つのデータを見ながら調整しています(未知の画像での差はこれより小さいはずです)。
合成スイープと未使用シードのスイートは、開発中に一度も使っていない画像です。

速度(1 スレッド、画像 20 枚の中央値。各ライブラリで 9 割以上読めた設定のうち最速のもの):

| 条件 | fqr | neonqr | qrscan | zxing-cpp | ZBar | OpenCV | WeChatQRCode |
|---|---:|---:|---:|---:|---:|---:|---:|
| VGA・シンボル 1 個(1 個だけ要求) | {{row(lambda l: Vbest('VGA 640x480, 5 px', 'single', l), fmt=ms, hi=False)}} |
| FHD・シンボル 1 個(1 個だけ要求) | {{row(lambda l: Vbest('FHD 1920x1080, 8 px', 'single', l), fmt=ms, hi=False)}} |
| VGA・シンボル 1 個(全部探す) | {{row(lambda l: Vbest('VGA 640x480, 5 px', 'all', l), fmt=ms, hi=False)}} |
| VGA・ボケ 1.5 px の難画像 | {{row(lambda l: Vbest('blur 1.5', 'single', l), fmt=ms, hi=False)}} |
| VGA・シンボルなし(既定設定) | {{ms(V('VGA 640x480, no symbol', 'single', 'fqr'))}} | {{ms(V('VGA 640x480, no symbol', 'single', 'neonqr'))}} | {{ms(V('VGA 640x480, no symbol', 'single', 'qrscan'))}} | **{{ms(V('VGA 640x480, no symbol', 'single', 'zxing-cpp'))}}** | {{ms(V('VGA 640x480, no symbol', 'single', 'zbar'))}} | {{ms(V('VGA 640x480, no symbol', 'single', 'opencv'))}} | {{ms(V('VGA 640x480, no symbol', 'single', 'wechat'))}} |
| 実写 1 枚あたり中央値(全部探す、既定設定) | {{ms(Rmed('fqr'))}} | {{ms(Rmed('neonqr'))}} | {{ms(Rmed('qrscan'))}} | {{ms(Rmed('zxing-cpp'))}} | {{ms(Rmed('zbar'))}} | {{ms(Rmed('opencv'))}} | {{ms(Rmed('wechat'))}} |

neonqr は記事と同じ `-march=native`(AVX2)ビルド、fqr と qrscan は汎用 x86-64 ビルドです。

複数フレーム(`MultiFrameScanner`、1 枚では読めないことが多い条件、50 ケース、未使用シード):

| 条件 | 4 フレーム以内 | 16 フレーム以内 | 同じフレームを 1 枚ずつ読む fqr(16 枚) | neonqr の融合(4 / 16) |
|---|---:|---:|---:|---:|
| ボケ σ=2.8 px(3 px/モジュール)+ノイズ 8 | {{M('blur sigma 2.8', 'fqr-multiframe', 4)}}% | {{M('blur sigma 2.8', 'fqr-multiframe', 16)}}% | {{M('blur sigma 2.8', 'fqr', 16)}}% | {{M('blur sigma 2.8', 'neonqr-multiframe', 4)}}% / {{M('blur sigma 2.8', 'neonqr-multiframe', 16)}}% |
| 2 px/モジュール、ボケ 1.6 px、ノイズ 25 | {{M('blur 1.6', 'fqr-multiframe', 4)}}% | {{M('blur 1.6', 'fqr-multiframe', 16)}}% | {{M('blur 1.6', 'fqr', 16)}}% | {{M('blur 1.6', 'neonqr-multiframe', 4)}}% / {{M('blur 1.6', 'neonqr-multiframe', 16)}}% |
| ノイズ σ=180(3 px/モジュール) | {{M('noise sigma 180', 'fqr-multiframe', 4)}}% | {{M('noise sigma 180', 'fqr-multiframe', 16)}}% | {{M('noise sigma 180', 'fqr', 16)}}% | {{M('noise sigma 180', 'neonqr-multiframe', 4)}}% / {{M('noise sigma 180', 'neonqr-multiframe', 16)}}% |

**誤読**は、正解の分かる計測すべて(合成スイープ {{Sn()}} ケース、スイート 2 種 各 2,005 枚、Suite A、複数フレーム)で、
fqr を含む全デコーダとも 0 件でした。実写は正解の文字列がないので数えていません。

### DENSO WAVE との比較について

DENSO WAVE のデコードエンジンは非公開の商用製品(スキャナ内蔵/有償 SDK)で、この開発環境では入手も実行もできないため、
**計測していません**。したがって「DENSO WAVE と同等」とは言えません。上の比較は入手可能なオープンソース実装に対するものです。
実機と比べる場合は、`bench/synth.py` で生成した画像や BoofCV データセットを同じ条件で読ませれば、同じ表に並べられます。

### 弱いところ

- **速度。** シンボルが 1 個はっきり写っている画像では速い部類ですが、それ以外では遅いです。
  シンボルのない VGA 画像は既定の `effort=2` で {{ms(V('VGA 640x480, no symbol', 'single', 'fqr'))}}(`effort=0` で {{ms(V('VGA 640x480, no symbol', 'single', 'fqr-fast'))}})かかり、
  zxing-cpp({{ms(V('VGA 640x480, no symbol', 'single', 'zxing-cpp'))}})や neonqr の既定設定({{ms(V('VGA 640x480, no symbol', 'single', 'neonqr'))}})よりずっと遅く、
  実写の中央値も {{ms(Rmed('fqr'))}} 対 qrscan {{ms(Rmed('qrscan'))}} です。動画では `effort=0/1` を使ってください(その分、難条件は読めなくなります)。
- **実写の一部カテゴリ**は他が上回るか並びます:`curved`({{RT('fqr','curved')}} 対 qrscan {{RT('qrscan','curved')}})、`glare`({{RT('fqr','glare')}} 対 {{RT('qrscan','glare')}})、
  `pathological`({{RT('fqr','pathological')}} 対 neonqr {{RT('neonqr','pathological')}})、`high_version`({{RT('fqr','high_version')}} 対 zxing-cpp {{RT('zxing','high_version')}})。
- **ボケの限界**:円形のピンぼけは、半径がモジュール幅と同じ(3 px/モジュールで半径 3 px)なら {{S('3.0','fqr','defocus')}}% 読めますが、
  1.3 倍(半径 4 px)になるとどのデコーダも 0% です。ガウスボケは σ がモジュール幅の 0.8 倍で {{S('2.4','fqr')}}%、
  0.93 倍(σ=2.8 px、ノイズ 8)では 1 枚あたり {{M('blur sigma 2.8','fqr',1)}}% です(複数フレームなら 2 枚で {{M('blur sigma 2.8','fqr-multiframe',2)}}%)。
- **Micro QR M1** は規格上、誤り検出しかありません。きれいに書き換えられた M1 は別の内容として読めてしまいます(他のデコーダも同じ)。
- 読めないシンボルや黒い点が多数写り込んだフレームでは、強くボケたシンボルの探索が後回しになり読めないことがあります。
- 未対応:rMQR。`multi=True` で通常のシンボルが見つかった画像では、白黒反転シンボルの追加探索は行いません。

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
// r.corners: シンボル基準の TL, TR, BR, BL。r.segments: セグメントごとのモードと ECI。
// r.fnc1: GS1(1)/ AIM(2)。r.mirrored / r.inverted / r.micro。

// 複数フレーム:同じ場面を撮ったフレームを順に渡す
fqr::MultiFrameScanner mf;
for (...) {
    auto results = mf.feed(gray, width, height, stride);   // 融合で読めたら framesUsed > 1
}
```

Python(`python/fqr.py`、numpy 配列を渡す):

```python
import fqr
for r in fqr.scan(img, effort=2, multi=False, try_invert=True, micro=True):
    print(r.version, r.ec_level, r.text, r.bytes, r.corners, r.segments, r.fnc1)

mf = fqr.MultiFrameScanner()
for frame in frames:
    results = mf.feed(frame)
```

`r.text` はセグメントごとに復号した文字列(漢字モードは Shift-JIS、バイトモードは ECI があればそれに従い、なければ UTF-8 → Shift-JIS / ISO 8859-1 の順に推定)、
`r.bytes` は生のバイト列です。

CLI(バイナリ PGM):

```bash
./build/fqr_cli -e 2 -m image.pgm
```

C API は `include/fqr.h` の `fqr_scan` / `fqr_mf_feed` などを参照してください。
環境変数 `FQR_TRACE=1` で検出・復号の過程を stderr に出力します。

## しくみ

1. **検出**:ノイズ量を推定し、画像ピラミッドを粗い順に走査。ブロック適応 2 値化+ランレングス(1:1:3:1:1、隣接ラン和で判定するのでボケによる太りに強い)でファインダパターンを探し、
   候補が多いときはグレー画像のテンプレートで事前に選別する。読めなければ白黒反転、コントラスト正規化、2〜3 倍拡大、局所平均 2 値化、強ボケ用のブロブ検出へ順に切り替える。
2. **影と低コントラスト**:画像のグレースケール closing で「白レベル」を求めて割る(フラットフィールド補正。closing は影の境界の段差を保つ)。
   そのうえで局所コントラストを揃えた画像で検出する。復号側でも、モジュール値の closing で影を除いてから白黒レベルを正規化する。
3. **格子合わせ**:各ファインダに局所アフィン枠をテンプレート相関で当てはめ、正確な中心・モジュールベクトルを得る。強い遠近で潰れたファインダは、中心部の 2 次モーメントから枠を初期化する。
   射影は辺方向の交点と、3 ファインダの外形 12 点からの最小二乗ホモグラフィの両方で推定。機能パターン全体との相関を最大化するように四隅を微調整。
   バージョン 7 以上はアライメントパターンごとの変位メッシュ、それ未満は行・列の「反り」2 パラメータで曲面を補正。
4. **隠れたファインダ**:3 個そろわないときは、ファインダ 2 個の枠から「辺」か「対角」かを判定して 3 個目の位置を予測し、タイミングパターンで仮説を検証する。Micro QR は 1 個のファインダから回転・鏡像・サイズを試す。
5. **ソフト値サンプリングと誤り訂正**:各モジュールの濃淡を局所的な白黒レベルで正規化し、符号語ごとの信頼度を得る。リード・ソロモンは消失+誤り訂正で、信頼度の低い符号語を消失として扱う
   (誤読防止のためシンドローム 3 個分の余裕を残す。訂正能力いっぱいの復号はパディングで検証)。
6. **ボケ除去**:3 つのファインダパターンからボケ幅と白黒レベルを推定し、モジュール格子上で範囲制約付き最小二乗のデコンボリューション(FISTA)を行ってから復号。
   ファインダの形も崩れる強いボケ・手ぶれは、ボケ核ごと推定するブラインド復元に回す。
7. **極小シンボル**:1 モジュールが 1 px 前後では、各画素を「モジュール値の線形結合(画素開口+ボケ)」とみなす画素モデルを立て、全画素からモジュール値を最小二乗で解く。
8. **複数フレーム融合**:(a) 単独で読めなかったフレームも格子合わせまでは行い、正規化したモジュール値を同一シンボルごとに加算。
   (b) 格子合わせもできないフレームは、平行移動で位置合わせして画像のまま平均し、ノイズの減った平均画像を読む。
9. **全シンボル探索**(`multi`):どのシンボルにも属さないファインダパターンが残っている間は後段の手法へ進む。重い処理の回数上限は場所ごとに取り分を残す。

## テストとベンチマークの再現

```bash
ctest --test-dir build
```

```bash
python3 tests/test_roundtrip.py && python3 tests/test_micro.py && python3 tests/test_robust.py && python3 tests/test_review.py
```

ベンチマークには `pip install numpy opencv-contrib-python-headless==4.11.0.86 zxing-cpp pyzbar segno` と libzbar が必要です。
実写データは <https://boofcv.org/notwiki/regression/fiducial/qrcodes_v3.zip>、WeChat の CNN モデルは
<https://github.com/WeChatCV/opencv_3rdparty/tree/wechat_qrcode>(`WECHAT_MODELS` にディレクトリを指定)から取得します。
qrscan / neonqr も比べる場合は、それぞれのソースを共有ライブラリにビルドして `QRSCAN_LIB` / `NEONQR_LIB` に指定します。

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
python3 bench/run_qrscan_suite.py /path/to/opus55-qr-scan/bench bench/results/suite.json
```

```bash
python3 bench/run_qrscan_suite.py /path/to/opus55-qr-scan/bench bench/results/suite_fresh.json 9001
```

```bash
python3 bench/run_neonqr_suite.py /path/to/suite_a_images bench/results/neonsuite.json
```

```bash
python3 bench/make_report.py bench/results
```

README とこの下の `docs/` の文書は、`docs/templates/` のテンプレートに結果 JSON の値を埋めて生成しています(手で数値を書き写しません)。

```bash
python3 bench/make_docs.py
```

## 構成

| パス | 内容 |
|---|---|
| `include/fqr.h` | 公開 API(C++ / C) |
| `src/detect.cpp` | 2 値化、白レベル推定・コントラスト正規化、ファインダ検出(ランレングス/ブロブ) |
| `src/scan.cpp` | 格子合わせ、サンプリング、ボケ除去、画素モデル、探索戦略、複数フレーム融合 |
| `src/codec.cpp` | シンボル構造、リード・ソロモン、ビット列復号 |
| `python/fqr.py` | Python バインディング |
| `bench/` | 比較ベンチマーク一式と結果(`bench/results/*.json`) |
| `tests/` | RS 符号のランダムテスト、全バージョン往復テスト、Micro QR テスト、頑健性テスト、レビュー指摘の回帰テスト |
| `docs/` | ベンチマーク全表、qrscan・neonqr との比較、敵対的レビューの記録 |
| `web/` | カメラで読み取る Web アプリ fqr Scan(WebAssembly、PWA、5 言語)。GitHub Pages に公開 |
