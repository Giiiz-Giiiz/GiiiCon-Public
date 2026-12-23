# ビルドと書込み

## 前提（固定された版）

| 項目 | 版 | 固定場所 |
|---|---|---|
| ESP-IDF | v5.5.4（commit `735507283d5b…`） | `toolchain.lock.json` |
| Xtensa toolchain | esp-14.2.0_20260121 | ESP-IDF v5.5.4 の `tools/tools.json` |
| コンテナ | `espressif/idf:v5.5.4@sha256:b9f2…` | `toolchain.lock.json`、`.devcontainer/Dockerfile`、CI |
| Python ツール | `tools/uv.lock` | uv |

`uv run --project tools giii pins --check-env` で、手元の `$IDF_PATH` が固定版か確認できる。

## Linux: devcontainer（推奨）

VS Code の Dev Containers、または `devcontainer up` で `.devcontainer/` を起動する。ESP-IDF・uv・
clang-format / clang-tidy が入った状態になる。USB 書込みのため `/dev` をコンテナへ渡している。

```sh
. $IDF_PATH/export.sh
uv run --project tools giii fw build --profile development
```

## Linux / macOS / Windows: ネイティブ環境

1. ESP-IDF v5.5.4 を公式手順で導入する（[Linux/macOS](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32s3/get-started/linux-macos-setup.html)、
   [Windows](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32s3/get-started/windows-setup.html)）。
   `git clone -b v5.5.4 --recursive https://github.com/espressif/esp-idf.git` → `install.sh esp32s3`
   （Windows は `install.bat esp32s3`）。
2. [uv](https://docs.astral.sh/uv/) 0.8.17 以降を入れる。
3. ESP-IDF を export したシェルで:

```sh
uv run --project tools giii pins --check-env
uv run --project tools giii fw build --profile development
```

## ビルド構成（profile）

| profile | 用途 | 主な設定 |
|---|---|---|
| `development` | 日常の開発 | `-Og`、タスク統計 |
| `hardware-test` | 実機計測 | `GIIIMEAS` 計測出力、任意で GPIO marker（このプロファイル限定） |
| `release` | 配布候補 | サイズ最適化、計測出力はビルド不可（Kconfig＋`#error`） |

どの profile も **Secure Boot・Flash 暗号化・eFuse 書込み・本番鍵を有効にしない**（ADR-006 まで）。
`giii fw build` が生成 sdkconfig を検査し、有効になっていれば失敗する。署名は PR ジョブではなく、
ADR-006 確定後に保護された release ジョブで行う。

`giii fw build` は次を一括で行い、`build/fw-<profile>/artifacts/` にまとめる:

- `idf.py build`（`firmware/sdkconfig.defaults` ＋ `firmware/profiles/<profile>.defaults`）
- サイズ予算（`firmware/budget.json`）と profile ポリシーの検査
- SPDX SBOM（`sbom.spdx.json`）と `THIRD_PARTY_NOTICES.md`
- `giii-build.json`: git commit / dirty、profile、ボード、ESP-IDF commit、各 lock と sdkconfig の
  SHA-256、全バイナリの SHA-256

起動ログ先頭の `GiiiCon build <build_id> (<commit>) profile=… board=… idf=…` と
`giii-build.json` で、どの入力から作られたかを辿れる。

## 書込みとログ（flash）

CoreS3 Lite の USB-C は ESP32-S3 内蔵の USB-Serial/JTAG。コンソールもこのポートに出る。

```sh
cd firmware
idf.py -B ../build/fw-development -p <PORT> flash monitor
```

| OS | `<PORT>` の例 | 備考 |
|---|---|---|
| Linux | `/dev/ttyACM0` | `dialout` グループ（または udev ルール）が必要 |
| macOS | `/dev/cu.usbmodem*` | ドライバー不要 |
| Windows | `COM3` など | デバイスマネージャーで確認。ESP-IDF PowerShell / CMD から実行 |

`idf.py flash` はアプリ・パーティション表・ブートローダーだけを書き込む。`erase-flash` や
`efuse-*` コマンドは基盤スクリプトから呼ばない（NVS とセーブを消すため。必要なら手で実行する）。
書込みに失敗する場合は、本体のリセットボタン長押しでダウンロードモードに入れる。

ビルド済みアーティファクトだけで書き込む場合（ESP-IDF なし、`pip install esptool`）:

```sh
cd build/fw-development/artifacts
python -m esptool --chip esp32s3 -p <PORT> -b 460800 write_flash @flash_args
```

## ホスト（PC）ビルド

```sh
cmake -S . -B build/host -G Ninja      # ASan/UBSan 有効（-DGIII_SANITIZE=OFF で無効化）
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```
