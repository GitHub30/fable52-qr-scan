# qrscan(Opus 5.5 製)・neonqr(Gemini 4 製)との比較

同じ課題(「デンソーウェーブ級の QR コードスキャナを作る」)に対して別々に作られた 2 つのライブラリとの比較です。

| | リポジトリ | 記事 |
|---|---|---|
| qrscan | <https://github.com/GitHub30/opus55-qr-scan>(コミット `0e7d987`) | <https://qiita.com/yangon/items/25584d343d0345b95dbb> |
| neonqr(libneonqr v2) | <https://github.com/GitHub30/gemini4-neon-qr-scan>(コミット `89c71a0`) | <https://qiita.com/yangon/items/cfe8e340a2454fd040f6> |

3 つともこの環境でビルドし、**それぞれのベンチマークと実写で、全ライブラリを同じ画像・同じ実行で**計測しました。
全表と計測条件は [BENCHMARK.md](BENCHMARK.md) にあります。以下の値は各ライブラリのいちばん良い設定
(fqr `effort=2`、neonqr robust、qrscan thorough)です。

## 1. まとめ

| ベンチマーク | 画像の出どころ | fqr | neonqr | qrscan |
|---|---|---:|---:|---:|
| neonqr の Suite A(単一フレーム 200 ケース) | neonqr の生成器 ※ | {{row(lambda l: N(l), libs=('fqr','neonqr','qrscan'))}} |
| qrscan の合成スイート(シード 2026、2,005 枚) | qrscan の生成器 ※ | {{row(lambda l: Q(l), libs=('fqr','neonqr','qrscan'), fmt=pct)}} |
| 同、Micro QR を除く(neonqr は Micro QR 非対応) | | {{row(lambda l: Q(l, nomicro=True), libs=('fqr','neonqr','qrscan'), fmt=pct)}} |
| qrscan の合成スイート(シード 9001) | 同じ生成器、**未使用の画像** | {{row(lambda l: Q(l, fresh=True), libs=('fqr','neonqr','qrscan'), fmt=pct)}} |
| 同、Micro QR を除く | | {{row(lambda l: Q(l, fresh=True, nomicro=True), libs=('fqr','neonqr','qrscan'), fmt=pct)}} |
| 実写 BoofCV(ラベル {{Rn()}} 個) | 写真 ※ | {{row(lambda l: RT(l), libs=('fqr','neonqr','qrscan'))}} |
| 当方の合成スイープ:1.0 px/モジュール | **未使用の画像** | {{row(lambda l: S('1.0', l, 'module size'), libs=('fqr','neonqr','qrscan'))}} |
| 同:ガウスボケ σ=2.4 px(3 px/モジュール) | | {{row(lambda l: S('2.4', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:手ぶれ 12 px(4.5 px/モジュール) | | {{row(lambda l: S('12.0', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:低コントラスト 0.08 | | {{row(lambda l: S('0.08', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:約 40 階調+影 | | {{row(lambda l: S('40 grey levels + shadow 0.5', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:強い射影 0.6 | | {{row(lambda l: S('0.6', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:曲面 4% | | {{row(lambda l: S('0.04', l), libs=('fqr','neonqr','qrscan'))}} |
| 同:複合(2 px+ボケ+ノイズ+射影) | | {{row(lambda l: S('2 px/module, blur 1.0, noise 15, perspective 0.25', l), libs=('fqr','neonqr','qrscan'))}} |

※ fqr の調整中に見ているデータです。「未使用の画像」は開発中に一度も読ませていません。
合成スイープは n = 100 なので、数ポイントの差は誤差の範囲です([BENCHMARK.md](BENCHMARK.md) の太字が同位の目安)。

誤読は、正解の分かる全計測で 3 ライブラリとも 0 件でした。

## 2. 記事の数値は再現するか

**neonqr の記事**(Suite A、単一フレーム 200 ケース):

| | 記事 | 当方の実測 |
|---|---:|---:|
| neonqr Robust | 179 | {{sum(bool(r['res']['neonqr-robust']['ok']) for r in _ns)}} |
| neonqr Balanced | 152 | {{sum(bool(r['res']['neonqr']['ok']) for r in _ns)}} |
| qrscan Thorough | 154 | {{sum(bool(r['res']['qrscan-thorough']['ok']) for r in _ns)}} |
| qrscan Normal | 153 | {{sum(bool(r['res']['qrscan']['ok']) for r in _ns)}} |
| ZBar 0.23.93 | 56 | {{sum(bool(r['res']['zbar']['ok']) for r in _ns)}} |
| zxing-cpp | 80(2.2.1、TryHarder) | {{sum(bool(r['res']['zxing-cpp']['ok']) for r in _ns)}}(3.2.0、既定設定) |
| **fqr** | (記事にはない) | **{{N('fqr')}}** |

neonqr・qrscan・ZBar の値は記事と一致しました。カテゴリ別では、fqr は `05_Gaussian_Defocus` が {{N('fqr','05_Gaussian_Defocus')}}/20(neonqr {{N('neonqr','05_Gaussian_Defocus')}})、
`06_Motion_Blur` が {{N('fqr','06_Motion_Blur')}}(neonqr {{N('neonqr','06_Motion_Blur')}})、`10_Combined_Stress` が {{N('fqr','10_Combined_Stress')}}(neonqr {{N('neonqr','10_Combined_Stress')}})です。
各カテゴリ 20 ケースなので、この程度の差は統計的には区別できません。

記事にないこと:

- **実写**では neonqr は {{RT('neonqr')}} / {{Rn()}} で、qrscan({{RT('qrscan')}})・zxing-cpp({{RT('zxing')}})より大きく下です
  (`lots` {{RT('neonqr','lots')}}/{{Rn('lots')}}、`close` {{RT('neonqr','close')}}/{{Rn('close')}}、`monitor` {{RT('neonqr','monitor')}}/{{Rn('monitor')}})。記事も実写は未計測と明記しています。
- neonqr は Micro QR 非対応です(記事に明記)。qrscan スイートの合計はそのぶん下がるので、上の表には「Micro QR を除く」行も載せています。
- 記事の速度は `-march=native`(AVX2)ビルドの値です。当方も neonqr は同じフラグでビルドしていますが、fqr と qrscan は汎用 x86-64 ビルドです。

**qrscan の記事**:BoofCV の読取率は記事 87.6% に対し、当方の採点で {{pct(100*RT('qrscan')/Rn())}}(qrscan normal は {{sum(sum(r['res']['qrscan']['hit']) for r in _real)}} / {{Rn()}})と、ほぼ一致しました。
以前この文書で「当方の採点では 58.7%」としていたのは**当方の採点の誤り**(EXIF 回転、[REVIEW.md](REVIEW.md) 4 章)でした。
合成スイートの水準別の値も、同リポジトリの `report.md` とほぼ一致します(OpenCV のバージョン差で数行が 1〜2 枚ずれます)。

## 3. fqr が負けている・並んでいるところ

- **速度**(1 スレッド):

  | | fqr | fqr `effort=0` | neonqr | qrscan | zxing-cpp |
  |---|---:|---:|---:|---:|---:|
  | VGA・シンボル 1 個(1 個だけ要求) | {{ms(V('VGA 640x480, 5 px','single','fqr'))}} | {{ms(V('VGA 640x480, 5 px','single','fqr-fast'))}} | {{ms(V('VGA 640x480, 5 px','single','neonqr'))}} | {{ms(V('VGA 640x480, 5 px','single','qrscan'))}} | {{ms(V('VGA 640x480, 5 px','single','zxing-cpp'))}} |
  | VGA・シンボル 1 個(全部探す) | {{ms(V('VGA 640x480, 5 px','all','fqr'))}} | {{ms(V('VGA 640x480, 5 px','all','fqr-fast'))}} | {{ms(V('VGA 640x480, 5 px','all','neonqr'))}} | {{ms(V('VGA 640x480, 5 px','all','qrscan'))}} | {{ms(V('VGA 640x480, 5 px','all','zxing-cpp'))}} |
  | FHD・シンボル 1 個(1 個だけ要求) | {{ms(V('FHD 1920x1080, 8 px','single','fqr'))}} | {{ms(V('FHD 1920x1080, 8 px','single','fqr-fast'))}} | {{ms(V('FHD 1920x1080, 8 px','single','neonqr'))}} | {{ms(V('FHD 1920x1080, 8 px','single','qrscan'))}} | {{ms(V('FHD 1920x1080, 8 px','single','zxing-cpp'))}} |
  | VGA・シンボルなし | {{ms(V('VGA 640x480, no symbol','single','fqr'))}} | {{ms(V('VGA 640x480, no symbol','single','fqr-fast'))}} | {{ms(V('VGA 640x480, no symbol','single','neonqr'))}} | {{ms(V('VGA 640x480, no symbol','single','qrscan'))}} | {{ms(V('VGA 640x480, no symbol','single','zxing-cpp'))}} |
  | FHD・シンボルなし | {{ms(V('FHD 1920x1080, no symbol','single','fqr'))}} | {{ms(V('FHD 1920x1080, no symbol','single','fqr-fast'))}} | {{ms(V('FHD 1920x1080, no symbol','single','neonqr'))}} | {{ms(V('FHD 1920x1080, no symbol','single','qrscan'))}} | {{ms(V('FHD 1920x1080, no symbol','single','zxing-cpp'))}} |
  | 実写 1 枚の中央値(全部探す) | {{ms(Rmed('fqr'))}} | {{ms(Rmed('fqr-fast'))}} | {{ms(Rmed('neonqr'))}} | {{ms(Rmed('qrscan'))}} | {{ms(Rmed('zxing-cpp'))}} |
  | qrscan スイート平均 | {{ms(Qms('fqr'))}} | {{ms(Qms('fqr-fast'))}} | {{ms(Qms('neonqr'))}} | {{ms(Qms('qrscan'))}} | {{ms(Qms('zxing-cpp'))}} |

  はっきり写ったシンボル 1 個を返すだけなら同程度(FHD では fqr が最速)ですが、**探索が後段に進む画像とシンボルのない画像では、
  既定設定の fqr は neonqr・zxing-cpp よりずっと遅い**です(`effort=2` は読めるまで手法を切り替え続けるため)。
  neonqr も robust モードでは同程度かかります(VGA・シンボルなしで {{ms(V('VGA 640x480, no symbol','single','neonqr-robust'))}})。
- **実写の一部カテゴリ**:`glare` {{RT('fqr','glare')}} 対 qrscan {{RT('qrscan','glare')}}、`pathological` {{RT('fqr','pathological')}} 対 neonqr {{RT('neonqr','pathological')}}、
  `high_version` {{RT('fqr','high_version')}} 対 zxing-cpp {{RT('zxing','high_version')}}。`curved` は {{RT('fqr','curved')}} 対 qrscan {{RT('qrscan','curved')}}。
- **qrscan スイートの一部**:`curved` はシード 9001 で {{pct(Q('fqr','curved',fresh=True))}} 対 neonqr {{pct(Q('neonqr','curved',fresh=True))}}(シード 2026 では {{pct(Q('fqr','curved'))}} 対 {{pct(Q('neonqr','curved'))}})、
  `micro_qr` は {{pct(Q('fqr','micro_qr',fresh=True))}} 対 qrscan {{pct(Q('qrscan','micro_qr',fresh=True))}}、
  `damage` はシード 2026 で {{pct(Q('fqr','damage'))}} 対 neonqr {{pct(Q('neonqr','damage'))}}(シード 9001 では {{pct(Q('fqr','damage',fresh=True))}} 対 {{pct(Q('neonqr','damage',fresh=True))}})。
- **Suite A の `05_Gaussian_Defocus`**:{{N('fqr','05_Gaussian_Defocus')}} 対 neonqr {{N('neonqr','05_Gaussian_Defocus')}}(20 ケース)。

## 4. 複数フレーム

1 枚では読めないことが多い条件での、4 フレーム以内/16 フレーム以内の成功率です(50 ケース、未使用シード)。
fqr の画像スタック(位置合わせした画像の平均を読む)は、neonqr の融合に負けていたのを受けて追加したものです。

| 条件 | fqr 融合 | neonqr 融合 | fqr を 1 枚ずつ | neonqr を 1 枚ずつ |
|---|---:|---:|---:|---:|
| ボケ σ=2.8 px(3 px/モジュール)+ノイズ 8 | {{M('blur sigma 2.8','fqr-multiframe',4)}}% / {{M('blur sigma 2.8','fqr-multiframe',16)}}% | {{M('blur sigma 2.8','neonqr-multiframe',4)}}% / {{M('blur sigma 2.8','neonqr-multiframe',16)}}% | {{M('blur sigma 2.8','fqr',4)}}% / {{M('blur sigma 2.8','fqr',16)}}% | {{M('blur sigma 2.8','neonqr-robust',4)}}% / {{M('blur sigma 2.8','neonqr-robust',16)}}% |
| 2 px/モジュール、ボケ 1.6 px、ノイズ 25 | {{M('blur 1.6','fqr-multiframe',4)}}% / {{M('blur 1.6','fqr-multiframe',16)}}% | {{M('blur 1.6','neonqr-multiframe',4)}}% / {{M('blur 1.6','neonqr-multiframe',16)}}% | {{M('blur 1.6','fqr',4)}}% / {{M('blur 1.6','fqr',16)}}% | {{M('blur 1.6','neonqr-robust',4)}}% / {{M('blur 1.6','neonqr-robust',16)}}% |
| 2 px/モジュール、ボケ 1.3 px、ノイズ 20 | {{M('blur 1.3','fqr-multiframe',4)}}% / {{M('blur 1.3','fqr-multiframe',16)}}% | {{M('blur 1.3','neonqr-multiframe',4)}}% / {{M('blur 1.3','neonqr-multiframe',16)}}% | {{M('blur 1.3','fqr',4)}}% / {{M('blur 1.3','fqr',16)}}% | {{M('blur 1.3','neonqr-robust',4)}}% / {{M('blur 1.3','neonqr-robust',16)}}% |
| ノイズ σ=180(3 px/モジュール) | {{M('noise sigma 180','fqr-multiframe',4)}}% / {{M('noise sigma 180','fqr-multiframe',16)}}% | {{M('noise sigma 180','neonqr-multiframe',4)}}% / {{M('noise sigma 180','neonqr-multiframe',16)}}% | {{M('noise sigma 180','fqr',4)}}% / {{M('noise sigma 180','fqr',16)}}% | {{M('noise sigma 180','neonqr-robust',4)}}% / {{M('noise sigma 180','neonqr-robust',16)}}% |
| 0.9 px/モジュール | {{M('0.9 px','fqr-multiframe',4)}}% / {{M('0.9 px','fqr-multiframe',16)}}% | {{M('0.9 px','neonqr-multiframe',4)}}% / {{M('0.9 px','neonqr-multiframe',16)}}% | {{M('0.9 px','fqr',4)}}% / {{M('0.9 px','fqr',16)}}% | {{M('0.9 px','neonqr-robust',4)}}% / {{M('0.9 px','neonqr-robust',16)}}% |

neonqr 側の Suite A の複数フレーム 2 カテゴリ(各 12 ケース)は、fqr・neonqr とも 12/12 です。

## 5. 今回(neonqr との比較を受けて)変えたこと

最初に neonqr と並べた時点の fqr は、Suite A で 157 / 200(neonqr 179)、
極小 1.0 px・強いピンぼけ・手ぶれ・「低コントラスト+影+反転」で負けていました。

| 変更 | 効いた項目 |
|---|---|
| 画素モデル(各画素をモジュール値の線形結合として全画素から解く) | 1 px/モジュール前後の極小シンボル |
| ブラインド復元(ボケ核ごと推定) | 強いピンぼけ、手ぶれ |
| closing による白レベル推定(検出はフラットフィールド補正+局所コントラスト正規化、復号はモジュール値の影除去) | 影、低コントラスト、反転+影、実写の `bright_spots` / `shadows` |
| 潰れたファインダの検出(縦横比 3.3 倍まで)と、中心部のモーメントからの枠の初期化 | 強い遠近、実写の `perspective` |
| 行・列の「反り」2 パラメータの当てはめ | 曲面(バージョン 6 以下) |
| `multi` で、未解決のファインダが残る限り後段の手法へ進む。重い処理の上限に場所ごとの取り分 | 複数シンボルの写真(実写 +23 個)、他の物が写り込んだフレーム |
| 複数フレーム:平行移動で位置合わせした画像の平均も読む | 強いボケ+ノイズの連写 |
| 訂正能力いっぱいの復号をパディングで検証、短いブロックは ISO の誤復号防止符号語を守る、M1 はきれいなサンプルだけ | 誤読の防止 |
| FNC1(GS1)、セグメント情報、鏡像 Micro QR、四隅の順序 | 規格適合 |

各ステップは「開発用シード → 触っていないホールドアウト」の順で確認し、最後に未使用シードで全体を計測しています。
経過の詳細とレビューでの指摘は [REVIEW.md](REVIEW.md) にあります。

## 6. 注意点

- Suite A(各カテゴリ 20 枚)と BoofCV の写真は、fqr の調整中に失敗例を見ています。この 2 つでの fqr の数値は、未知の画像より良く出ているはずです。
  qrscan スイートのシード 2026 も同様で、そのために未使用のシード 9001 を併記しています(両者の差は小さく、目立った過適合は見られません)。
- neonqr と qrscan は、それぞれ自分のスイートを見ながら作られています。どのライブラリも「自分のベンチマーク」では有利です。
- 速度は neonqr だけ `-march=native`(AVX2 / FMA)ビルドです。
- DENSO WAVE のデコードエンジンは非公開で、どのライブラリも実機とは比較していません。
