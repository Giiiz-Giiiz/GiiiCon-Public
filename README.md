# GiiiCon OS

M5Stack CoreS3 Lite を、アプリやゲームを入れ替えて遊べる携帯機にする OS です。
アプリは Lua・WASM・ネイティブ（ELF）で書け、USB か Wi-Fi のライブラリから入れられます。

このリポジトリは、非公開の開発用リポジトリから書き出した公開版です。文書やコードのコメントにある
`#28` のような番号は、開発用リポジトリの Issue 番号で、ここの Issue とは対応しません。

> **プレビュー版です。** 機能はひととおり入っていますが、実機で確かめたのは一部だけです
> （起動、Shell、USB でのアプリ導入、Lua アプリの実行、Wi-Fi ライブラリからの導入と更新）。
> 各機能の状態は [docs/status.md](docs/status.md) にあります。

## できること

- **Shell**：初回設定（言語・時計・Wi-Fi・SD）、Home（最近使ったもの・お気に入り）、ライブラリ、ストア、
  設定、クイック設定。日本語と英語、文字の大きさ 2 段階、ハイコントラスト、コントローラーだけでの操作
- **アプリ**：Lua 5.4・WASM（WAMR）・ネイティブ ELF。権限の確認、メモリの予算、落ちても OS は止まらない
- **入れ方**：
  - USB：PC の `giii install`。本体の画面で「許可」を押すまで何も変わらない
  - Wi-Fi：公式ライブラリ [giii's mods](https://github.com/Giiiz-Giiiz/giii-s-mods) から、本体の「ストア」で入れる・更新する
- **アプリの見た目**：manifest の `icon`（96×96 の BMP）と `description`（説明文）が、Home・ライブラリ・
  詳細画面に出る
- **ハードウェア**：画面・タッチ・IMU・カメラ・マイク・スピーカー・SD・Wi-Fi・BLE・USB OTG・Grove 端子
- **テーマと設定プロファイル**：色・角・フォント・アイコン・壁紙・操作音を変えるテーマ。設定のまとまりを
  切り替えるプロファイル
- **OS の更新と復旧**：署名付きの更新 image、失敗したら前の OS に戻る、セーフモード

## 本体に入れる

ビルド済みの一式は [Releases](https://github.com/Giiiz-Giiiz/GiiiCon-Public/releases) に置きます。
まだ公開していない間は、下の「OS を build する」の手順で自分で build してください。
`profile` は、ふだん使うなら **development** を選んでください（release は配布候補で、今は開発用の鍵で
署名した更新を受け付けません）。

**初めて入れる**（本体の中身を全部書き換えます。内部の設定・アプリ・セーブは消え、SD カードは残ります）：

```sh
pip install esptool
esptool --chip esp32s3 write_flash 0x0 giiicon-<版>-development-factory.bin
```

書き込めないときは、側面のリセットボタンを長押しして（約 3 秒）ダウンロードモードに入れます。

**すでに GiiiCon が入っている**（アプリとセーブはそのまま）：

```sh
uv run --project tools giii usb os-update giiicon-<版>-development.gos --port <ポート>
```

macOS のポートは `/dev/cu.usbmodem*`、Linux は `/dev/ttyACM0`、Windows は `COM3` などです。
困ったときの手順は、一式に入っている `RECOVERY.md`（[docs/os/recovery.md](docs/os/recovery.md)）にあります。

## アプリを入れる

**Wi-Fi（ストア）**：本体を Wi-Fi につなぎ、Home の「ストア」を開きます。並んでいるのは、公式ライブラリに
載っていて、署名を確かめられたものだけです。入れたアプリに新しい版が出ると、ライブラリの詳細画面に
「更新する」が出ます。

**USB**：自分で作ったものや、ライブラリにないものはこちらで入れます。

```sh
uv run --project tools giii install my-app.giii --port <ポート>
```

## アプリを作る

```sh
uv run --project tools giii new my-game --template lua   # lua / wasm-c / wasm-rust / native / theme ...
uv run --project tools giii build my-game                 # my-game/dist/my-game.giii
uv run --project tools giii sim my-game/dist/pkg          # PC の simulator で動かす
uv run --project tools giii install my-game/dist/my-game.giii --port <ポート>
```

- manifest（`manifest.json`）には、名前・版・説明・アイコン・権限・必要な機能を書きます（[docs/os/packages.md](docs/os/packages.md)）
- 公式ライブラリに載せる手順は [library/README.md](library/README.md) にあります
- 例：傾けて遊ぶゲーム [Dodge-Dodge-and-Catch](https://github.com/Giiiz-Giiiz/giii-s-mod_Dodge-Dodge-and-Catch)

## OS を build する

```sh
# 実機なし：ホストの単体テスト（fake backend、ASan/UBSan）
cmake -S . -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host

# 依存固定・schema・ABI の検査、CI と同じ一式
uv run --project tools giii pins && uv run --project tools giii schema && uv run --project tools giii abi check
./tools/check.sh

# ファームウェア（ESP-IDF v5.5.4 を export 済み）と書き込み
uv run --project tools giii fw build --profile development
cd firmware && idf.py -B ../build/fw-development -p <ポート> flash
```

詳しくは [docs/build.md](docs/build.md)、[docs/testing.md](docs/testing.md)、
[docs/measurement.md](docs/measurement.md)、[docs/dependencies.md](docs/dependencies.md) を見てください。

## リポジトリ構成

| パス | 内容 |
|---|---|
| `firmware/` | ESP-IDF プロジェクト（`main/` の結線、パーティション表、`profiles/` の構成別 sdkconfig、`budget.json`、`os-version.json`） |
| `components/giii_*` | OS の部品（ファームウェアとホストで共有）。Shell・パッケージ・ランタイム・HAL・描画・音声・通信など |
| `sdk/` | 公開 SDK（ヘッダ、Lua/WASM/Rust binding、テンプレート）、ABI ベースライン、JSON schema |
| `library/` | 公式ライブラリに載せるもの（`packages/<id>/package.json`）と、信頼の起点 `root/1.gix` |
| `tools/` | ホストツール `giii`（Python、uv で依存固定） |
| `tests/` | `host/` C 単体テスト、`tools/` ツールのテスト、`fuzz/`、`hardware/` 実機試験台帳 |
| `docs/` | `os/` 各機能の説明、`adr/` 設計判断、`security/`、`hw/` |

## ライセンス

GiiiCon 本体のライセンスは未決定です。第三者の部品は `licenses/ledger.json` と、
build ごとに作る `THIRD_PARTY_NOTICES.md`・SPDX SBOM を見てください。
