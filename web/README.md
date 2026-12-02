# fqr Scan — カメラで QR コードを読み取る Web アプリ

公開先:<https://github30.github.io/fable52-qr-scan/>
(日本語。English [`/en/`](https://github30.github.io/fable52-qr-scan/en/)、中文 [`/zh/`](https://github30.github.io/fable52-qr-scan/zh/)、
한국어 [`/ko/`](https://github30.github.io/fable52-qr-scan/ko/)、Tiếng Việt [`/vi/`](https://github30.github.io/fable52-qr-scan/vi/))

このリポジトリの QR デコーダ fqr を WebAssembly にして、ブラウザの中だけで動かす静的な PWA です。
サーバー側の処理はなく、映像・画像・読み取り結果はどこにも送信しません。

## できること

- **アプリ内カメラ**:背面カメラの映像を全画面で表示し、読み取れたコードの輪郭を重ねて表示。端末とブラウザが対応していればライト(トーチ)、ズーム、カメラ切替。
  画面が裏に回るとカメラを解放し、戻ると再開します。Esc キーでも停止できます。
- **極小コード向けのカメラ機能**(いずれも端末とブラウザが対応している場合):
  高解像度の映像(設定でオンにすると 4K まで上げます。既定はオフ)、連続オートフォーカス、映像をタップした位置にフォーカス、
  カメラ切替ボタンで端末の全レンズ(広角・望遠・マクロなど)を順に選択、
  撮影ボタンでセンサーのフル解像度の写真を撮ってそのまま読み取り(`ImageCapture.takePhoto`)。
  ズームはスライダーかピンチ操作で、カメラ自体のズーム(`MediaStreamTrack` の `zoom`)を端末の上限まで使います。複数レンズの端末では、倍率を上げると OS 側で望遠レンズに切り替わります(光学ズーム)。
  カメラは参考にしたアプリと同じ条件(1280×720 を希望)で開きます。最初から 4K を要求すると、端末によってはレンズ切替のないカメラモードが選ばれ、光学ズームが効かなくなるためです。
  高解像度をオンにした場合も、開いた後で解像度を上げ、ズームの範囲が狭くなるなら元に戻します。
- **画像から読み取り**:ファイル選択、ドラッグ&ドロップ、クリップボードからの貼り付け。1 枚に複数のコードがあれば、白黒反転したものも含めて全部表示します。
- **結果の表示**:URL / テキスト / Wi-Fi / 連絡先 / メール / 電話 / SMS / 位置 / 予定を判別して見やすく表示。コピー、共有、履歴(端末内のみ、最大 50 件。Wi-Fi のパスワードと 2 要素認証の秘密は履歴に残しません)。
- **安全側の設計**:何も自動では開きません。Web リンク(`http` / `https`)は、開く前に接続先ドメイン(国際化ドメインは punycode)を表示します。
  電話・SMS・メール・位置のコードは内容を表示したうえで「アプリで開く」ボタンを出します(開く先は表示している内容だけから作ります。`*` や `#` を含むサービスコードなどにはボタンを出しません)。
  それ以外(`javascript:` / `data:` / `file:` / アプリ起動用スキームなど)と、ホスト名の前にユーザー名が付いた URL は、文字として表示するだけで開けません。
- **PWA**:全画面表示のマニフェスト(言語ごと、スクリーンショット付き)、Service Worker によるオフライン動作、インストールボタン。
- **5 言語**(日本語・英語・中国語・韓国語・ベトナム語)をヘッダーのドロップダウンメニューで切替。ライト/ダーク/自動のテーマ。

## しくみ

| 部分 | 内容 |
|---|---|
| デコーダ | `src/*.cpp`(fqr 本体)を Emscripten で WebAssembly 化(`build_wasm.sh`)。SIMD 版と、SIMD 非対応ブラウザ用の版を同梱 |
| カメラのフレーム | 全体を長辺 1024 px に縮小して fqr の `MultiFrameScanner`(effort 1)へ。遅い端末では 800 / 640 px に自動で下げる。読めないフレームが続くと 8 回に 1 回、**画面中央をカメラの解像度のまま**切り出して全探索(effort 2)する。その間のフレームも 1 枚おきに同じ中央部分を等倍で軽く探す(effort 1)。小さなコードはこれらのフレームで読める |
| 静止画 | 全探索・全シンボル。通常の向きと白黒反転の 2 回探す。4 メガピクセルを超える画像は縮小して探し、見つからなければ元の解像度のまま重なりのあるタイルに分けて探し直す |
| フレームの受け渡し | `createImageBitmap(video)` をワーカーへ転送し、ワーカー内の `OffscreenCanvas` で画素を読む(非対応ブラウザではメインスレッドの canvas にフォールバック) |
| ページ | `src/template.html` + `src/i18n.json` から `build.py` が言語ごとの HTML を生成(Python 標準ライブラリのみ)。CSS とテーマ初期化スクリプトはインライン化し、CSP でハッシュ許可 |
| オフライン | `src/sw.js`。アプリシェルと、そのブラウザが使う側のデコーダをキャッシュ。新しい版は横に入り、ページ側の「更新」操作で切り替わる |

WebGPU は使っていません(前処理は WebAssembly SIMD で足りており、対応ブラウザが限られるため)。

アプリ内カメラの構成(カメラ起動・トーチ・ズーム・切替、ワーカーでの復号、複数フレーム融合、言語別ページと PWA)は
[gemini4-neon-qr-scan](https://github.com/GitHub30/gemini4-neon-qr-scan) の `web/` を参考にしています(コードは流用していません)。

## 検索エンジン・AI 向けの対応

- 言語ごとに独立した URL(`/`, `/en/`, `/zh/`, `/ko/`, `/vi/`)、`hreflang`(`x-default` は英語)、`canonical`、OGP / Twitter Card。
- 構造化データ(JSON-LD):`WebSite`、`WebApplication`、`FAQPage`、`HowTo`。ページに見えている文言と同じ内容だけを入れています。
- `sitemap.xml`(言語の対応付き)、`robots.txt`、`llms.txt` / `llms-full.txt`(言語モデル向けの要約。対応範囲と制限、計測条件を明記)。
- 本文は JavaScript なしで読めます(特徴・使い方・FAQ は HTML に入っており、スクリプトで生成していません)。

**注意**:`robots.txt` はホスト直下(`https://github30.github.io/robots.txt`)しか読まれません。このサイトはプロジェクトページ(`/fable52-qr-scan/` 配下)なので、
ここに置いた `robots.txt` はクローラには使われず、そこから `sitemap.xml` が見つかることもありません(サイトマップは Search Console などで直接登録する必要があります)。
`llms.txt` も慣例上はホスト直下です。独自ドメインやユーザーサイト直下に置いたときにそのまま使えるように生成しています。

## 制限

- 読めるのは QR コード(モデル 2)とマイクロ QR だけです。1 次元バーコード、rMQR、Data Matrix などは対象外です。
- カメラの映像は縮小して探すので、ごく小さいコード(1 モジュールが 1〜2 画素)は画面の中央にあるときだけ読めます。
- コードが写っていないフレームの探索は、デスクトップのブラウザで 40〜100 ms(全探索のフレームは 150〜250 ms)。四角い模様だらけの画面では数倍かかります。スマートフォンではさらに遅くなります。
- ライトとズームは、ブラウザが `MediaStreamTrack` の `torch` / `zoom` に対応している場合だけ出ます(端末にライトがあっても、ブラウザが対応していなければ出ません)。
- マニフェストは全画面(`fullscreen`)を要求しますが、従うのは Android です。iOS とデスクトップでは、ブラウザの枠がない独立ウィンドウ(standalone)になります。
- CSP は `<meta>` で指定しているため、ページには効きますがワーカーには及びません(GitHub Pages では HTTP ヘッダーを設定できません)。ワーカーには通信するコードを入れておらず、デコーダの読み込み後は `fetch` などを消していますが、仕組みとして強制されているわけではありません。同じ理由で、他サイトによるフレーム埋め込み(`frame-ancestors`)も防げません。
- 履歴と設定は `localStorage` に平文で保存します。`localStorage` はオリジン単位なので、同じ `github30.github.io` の他のページからも読める場所です。
- 50 メガピクセルを超える画像は読み込みません。連続スキャン中はブラウザのメモリ使用量が数百 MB 増えます(リークではなく、頭打ちになります)。
- 実機(iOS / Android)での確認はしていません。テストは Chromium の疑似カメラで行っています。

## ビルドとテスト

```bash
python3 web/build.py
```

`web/site/` に静的サイトができます(`SITE_URL` 環境変数で公開 URL、`OUT_DIR` で出力先を変更可能)。デコーダを作り直す場合だけ Emscripten が必要です。

```bash
web/build_wasm.sh
```

ローカルで確認(GitHub Pages と同じ `/fable52-qr-scan/` 配下で配信):

```bash
node web/tests/serve.cjs 8766
```

疑似カメラ(QR コードを映した Y4M 動画)を使った E2E テスト(Playwright と Chromium が必要):

```bash
python3 web/tests/make_fixtures.py /tmp/fqr-fixtures
```

```bash
BASE_URL=http://127.0.0.1:8766/fable52-qr-scan/ node web/tests/e2e.cjs
```

Lighthouse(全言語 × モバイル/デスクトップ。`npm i lighthouse` が必要):

```bash
node web/tests/lighthouse.cjs http://127.0.0.1:8766/fable52-qr-scan/
```

マニフェスト用のスクリーンショットを撮り直す:

```bash
BASE_URL=http://127.0.0.1:8766/fable52-qr-scan/ node web/tests/screenshots.cjs
```

## 計測と確認の結果

- **E2E テスト**(`tests/e2e.cjs`、Chromium 158 と疑似カメラ):56 項目すべて成功。
  カメラでの読み取り、1.2 画素/モジュールの極小コード、画像(複数コード、白黒反転、12 メガピクセルの写真)、開けないリンクの扱い、
  履歴(2 タブ、壊れた項目)、巨大画像の拒否、テーマ、5 言語、幅 320 px、オフライン、カメラ権限の拒否、キーボード操作、コンソールエラーと CSP 違反がないこと、を確認しています。
- **Lighthouse 12.8**(`tests/lighthouse.cjs`、公開サイトとローカルの両方で計測):5 言語 × モバイル/デスクトップの 10 通りすべてで 4 項目とも 100。

| | Performance | Accessibility | Best Practices | SEO |
|---|---|---|---|---|
| モバイル(ja / en / zh / ko / vi) | 100 | 100 | 100 | 100 |
| デスクトップ(ja / en / zh / ko / vi) | 100 | 100 | 100 | 100 |

  モバイルは FCP 約 0.85 秒、LCP 約 1.1 秒、TBT 0〜20 ms、CLS 0(Lighthouse の標準の回線・CPU 絞り込み)。
  Lighthouse の点数は計測のたびに少し動くもので、また満点でも問題がないことは意味しません。
  実際、満点の状態で行ったレビューで操作性と記述の問題が見つかっています([docs/REVIEW.md](../docs/REVIEW.md) の 6 章)。

## デプロイ

`.github/workflows/pages.yml` が `web/build.py` を実行し、`web/site/` を GitHub Pages に公開します(`web/**` への push で起動)。

## 構成

| パス | 内容 |
|---|---|
| `src/template.html`, `src/styles.css`, `src/i18n.json` | ページのテンプレート、スタイル、5 言語の文言 |
| `src/js/app.js` | カメラ制御、UI、履歴、設定、Service Worker の登録 |
| `src/js/worker.js` | WebAssembly デコーダを動かすワーカー、文字コードの復号 |
| `src/js/payload.js` | 読み取り内容の分類と、開いてよいリンクの判定 |
| `src/sw.js` | Service Worker |
| `src/wasm/` | ビルド済みデコーダ(`build_wasm.sh` の出力) |
| `src/assets/` | アイコン、OG 画像(`tools/make_assets.py` の出力)、スクリーンショット(`tests/screenshots.cjs` の出力) |
| `src/llms.txt`, `src/llms-full.txt` | 言語モデル向けの要約 |
| `build.py` | サイト生成(HTML、マニフェスト、sitemap.xml、robots.txt、Service Worker のキャッシュ一覧) |
| `tests/` | E2E テスト、Lighthouse 実行スクリプト、スクリーンショット、テスト用サーバー、フィクスチャ生成 |
