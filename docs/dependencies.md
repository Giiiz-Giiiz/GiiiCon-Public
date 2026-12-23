# 依存の固定と更新

ビルドに入る依存はすべて `toolchain.lock.json` に記録し、`giii pins` が CI で検査する。

| 種類 | 固定方法 | 検査 |
|---|---|---|
| ESP-IDF | タグ＋commit SHA | `--check-env` で `$IDF_PATH` の HEAD と比較 |
| ビルドコンテナ | タグ＋digest | devcontainer・CI が同じ `image:tag@digest` を使うこと |
| ESP-IDF Component Manager | `idf_component.yml` で完全一致の版、lock に記録 | 範囲指定（`^` `~` `*`）・path/git 指定・lock 未記録を拒否。`firmware/dependencies.lock` も照合 |
| GitHub Actions | 40 桁 commit SHA | タグ参照を拒否 |
| Python ツール | `tools/uv.lock` | CI は `uv sync --locked` |
| 禁止依存 | `toolchain.lock.json` の `forbidden` | Arduino 等の名前・`#include`・`.ino` を拒否 |

## 候補の追加（M5GFX、LVGL、TinyUSB、WAMR、Lua、elf_loader）

`toolchain.lock.json` の `candidates` は #2 の ADR 待ちで、まだビルドに入っていない。採用時は:

1. ADR を `docs/adr/` に書き、互換性を確認した版の組合せを決める（すべて最新にしない）。
2. `firmware/main/idf_component.yml`（または該当コンポーネント）に完全一致の版で追加。
3. `toolchain.lock.json` の `components.managed` に `{ "version", "license" }` を追加し、
   `candidates` から外す。
4. `licenses/ledger.json` にライセンスを追加（無いと `giii sbom` が失敗する）。
5. ビルドして更新された `firmware/dependencies.lock` をコミット。
6. 3 profile のビルド・予算・再現性が CI で通ることを確認。

## WAMR の host platform subset

Mac の host 試験は Darwin platform と実際の CPU（Apple Silicon は AARCH64）を使う。
Linux / X86_64 を固定すると ARM compiler が x86 命令を拒否する。host の選択は root
`CMakeLists.txt`、firmware の ESP-IDF / XTENSA は従来どおり `components/wamr/CMakeLists.txt` にある。

`third_party/wamr/core/shared/platform/darwin/{platform_init.c,platform_internal.h}` と
`core/iwasm/common/arch/invokeNative_aarch64.s` は、既存の固定 SHA
`25bd7eb63e828e4bd242cc9b38d260b4b31c6605`（WAMR-2.4.5）から追加した未改変 source である。
既存の POSIX 部分を共用し、新しい toolchain や runtime version は追加しない。
上流の [Darwin build 設定](https://github.com/wasm-micro-runtime/wasm-micro-runtime/blob/25bd7eb63e828e4bd242cc9b38d260b4b31c6605/core/shared/platform/darwin/shared_platform.cmake)
に従う。ライセンスは `Apache-2.0 WITH LLVM-exception`、本文と attribution は既存
`third_party/wamr/LICENSE` / `ATTRIBUTIONS.md`、記録は `licenses/ledger.json` の `wamr` を使う。

## ESP-IDF の更新


1. 新しいタグの **commit** SHA を `git ls-remote --tags https://github.com/espressif/esp-idf 'vX.Y.Z*'`
   の `^{}` 行から取る（注釈付きタグなので、`^{}` の無い行は tag object の SHA）。
2. コンテナ digest を取得し、`toolchain.lock.json`・`.devcontainer/Dockerfile`・CI を同時に更新。
3. `firmware/main/idf_component.yml` の `idf` 版を合わせ、ビルドして `dependencies.lock` を更新。
4. 互換性を確認した日付・範囲を `esp_idf.verified` に書く。

## ライセンス台帳

`licenses/ledger.json` に、ビルドに含まれる第三者コンポーネント（ESP-IDF 内で `sbom.yml` を持つもの、
managed component）のライセンスを記録する。`giii fw build` が SPDX 2.3 の `sbom.spdx.json` と
`THIRD_PARTY_NOTICES.md` を成果物へ出力する。GiiiCon 本体のライセンスは未決定のため `NOASSERTION`。

## PC simulator (#27)

WAMR は固定済み WAMR-2.4.5 のまま。Mac ARM64 host 用に upstream の
`core/shared/platform/darwin/{platform_init.c,platform_internal.h}` と
`core/iwasm/common/arch/invokeNative_aarch64.s` だけを追加した（約 6 KB）。
ライセンスは既存の Apache-2.0 WITH LLVM-exception（`licenses/ledger.json`）。
GUI・エミュレーター・toolchain の新規依存はない。
