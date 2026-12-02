# fqr Scan — カメラで QR コードを読み取る Web アプリ

公開先:<https://github30.github.io/fable52-qr-scan/>
(日本語。English [`/en/`](https://github30.github.io/fable52-qr-scan/en/)、中文 [`/zh/`](https://github30.github.io/fable52-qr-scan/zh/)、
한국어 [`/ko/`](https://github30.github.io/fable52-qr-scan/ko/)、Tiếng Việt [`/vi/`](https://github30.github.io/fable52-qr-scan/vi/))

このリポジトリの QR デコーダ fqr を WebAssembly にして、ブラウザの中だけで動かす静的な PWA です。
サーバー側の処理はなく、映像・画像・読み取り結果はどこにも送信しません。

## できること

- **アプリ内カメラ**:背面カメラの映像を全画面で表示し、読み取れたコードの輪郭を重ねて表示。端末が対応していればライト(トーチ)、ズーム、カメラ切替。
  画面が裏に回るとカメラを解放し、戻ると再開します。
- **画像から読み取り**:ファイル選択、ドラッグ&ドロップ、クリップボードからの貼り付け。1 枚に複数のコードがあれば全部表示します。
- **結果の表示**:URL / テキスト / Wi-Fi / 連絡先 / メール / 電話 / SMS / 位置 / 予定を判別して見やすく表示。コピー、共有、履歴(端末内のみ、最大 50 件)。
- **安全側の設計**:リンクは自動では開きません。開けるのは `http(s)` だけで、開く前に接続先ドメイン(国際化ドメインは punycode)を表示します。
  `javascript:` / `data:` / アプリ起動用スキームなどは文字として表示するだけです。
- **PWA**:全画面表示のマニフェスト(言語ごと)、Service Worker によるオフライン動作、インストールボタン。
- **5 言語**(日本語・英語・中国語・韓国語・ベトナム語)をヘッダーのメニューで切替。ライト/ダーク/自動のテーマ。

## しくみ

| 部分 | 内容 |
|---|---|
| デコーダ | `src/*.cpp`(fqr 本体)を Emscripten で WebAssembly 化(`build_wasm.sh`)。SIMD 版と、SIMD 非対応ブラウザ用の版を同梱 |
| ワーカー | `src/js/worker.js`。カメラのフレームは fqr の `MultiFrameScanner`(effort 1)に通し、8 フレームに 1 回だけ全探索(effort 2)。静止画は全探索・全シンボル |
| フレームの受け渡し | `createImageBitmap(video)` をワーカーへ転送し、ワーカー内の `OffscreenCanvas` で画素を読む(非対応ブラウザではメインスレッドの canvas にフォールバック)。長辺は 1024 px、遅い端末では 800 / 640 px に自動で下げる |
| ページ | `src/template.html` + `src/i18n.json` から `build.py` が言語ごとの HTML を生成(Python 標準ライブラリのみ)。CSS とテーマ初期化スクリプトはインライン化し、CSP でハッシュ許可 |
| オフライン | `src/sw.js`。アプリシェルとデコーダをキャッシュ。新しい版は横に入り、ページ側の「更新」操作で切り替わる |

WebGPU は使っていません(前処理は WebAssembly SIMD で十分速く、対応ブラウザが限られるため)。

アプリ内カメラの構成(カメラ起動・トーチ・ズーム・切替、ワーカーでの復号、複数フレーム融合、言語別ページと PWA)は
[gemini4-neon-qr-scan](https://github.com/GitHub30/gemini4-neon-qr-scan) の `web/` を参考にしています(コードは流用していません)。

## ビルドとテスト

```bash
python3 web/build.py
```

`web/site/` に静的サイトができます(`SITE_URL` 環境変数で公開 URL を変更可能)。デコーダを作り直す場合だけ Emscripten が必要です。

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
| `src/assets/` | アイコン、OG 画像(`tools/make_assets.py` の出力) |
| `src/llms.txt`, `src/llms-full.txt` | 言語モデル向けの要約 |
| `build.py` | サイト生成(HTML、マニフェスト、sitemap.xml、robots.txt、Service Worker のキャッシュ一覧) |
| `tests/` | E2E テスト、Lighthouse 実行スクリプト、テスト用サーバー、フィクスチャ生成 |
