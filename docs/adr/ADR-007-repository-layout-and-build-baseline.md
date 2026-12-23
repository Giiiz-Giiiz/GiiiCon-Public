# ADR-007: リポジトリ構成とビルド基盤

- 状態: Accepted
- 日付: 2026-10-05
- 関連 Issue: #3（入力: #2、方針: #31）

## 背景

空のリポジトリから、誰でも同じ条件でビルド・書込み・試験できる基盤が必要。基盤・ランタイム選定
（ADR-001〜006）の完了を待たずに計測を始める（#3）。

## 決定

1. **責務でディレクトリを分ける**: `firmware/`（ESP-IDF プロジェクトのみ）、`components/giii_*`
   （ファームウェアとホストで共有する OS 部品）、`sdk/`（公開 API・schema・ABI baseline）、
   `examples/`、`tools/`、`tests/`、`docs/adr/`。Arduino スケッチは置かない（`giii pins` が拒否）。
2. **ESP-IDF v5.5.4 を固定**する。v5.5 系は CoreS3 Lite の ESP32-S3 を十分に扱え、v6.x の破壊的
   変更を基盤選定前に抱えない。M5GFX・LVGL・TinyUSB・WAMR 等は ADR-002/003 で互換組合せを確認
   してから追加する（それまでは `candidates`）。
3. **ハードは `giii_platform_t` 経由**で扱い、ESP-IDF backend と fake backend を持つ。実機なしで
   ロジックを試験でき、同じコードが実機でも動く。
4. **構成は development / hardware-test / release の 3 profile**。計測出力と GPIO marker は
   hardware-test 限定。Secure Boot・Flash 暗号化・eFuse は全 profile で無効（ADR-006 まで）。
5. **ホストツールは Python（`tools/`、uv で固定）**に集約し、CI と手元で同じコマンドを使う。
6. **アーティファクトから入力を辿れる**: ファームウェアに build id / commit / profile / board /
   toolchain lock hash を埋め込み、`giii-build.json`・SBOM・sdkconfig を一緒に保存する。
   `CONFIG_APP_REPRODUCIBLE_BUILD` で、キャッシュ無しの再ビルドと SHA-256 が一致することを CI で確認する。
7. **公開 SDK ヘッダは ABI baseline と比較**する。0.x の間は全体が Experimental（#31）で、
   破壊的変更は minor 以上の版上げと baseline 更新を同じ PR で行う。

## 影響

- パーティション表と予算（`firmware/budget.json`）は暫定。ADR-005 で実測に基づいて確定する。
- SDK アプリは現時点では C のエントリポイント（`giii_app_main`）で、ファームウェアに内蔵される。
  実行経路は ADR-002 で決まり、その時点で `runtime` の値と manifest schema（#8）を拡張する。
- GiiiCon 本体のライセンスは未決定（SBOM では `NOASSERTION`）。

## 証跡

- 2026-10-05: ESP-IDF v5.5.4（`735507283d5b2f9fb363a1901172dbd9e847945d`、xtensa esp-14.2.0_20260121）で
  3 profile のビルド、予算・ポリシー・SBOM、キャッシュ無し再ビルドのバイナリ一致を確認。
  QEMU（esp_develop_9.2.2）で hardware-test ビルドの起動と `GIIIMEAS` 出力・`giii measure parse` を確認
  （QEMU は PSRAM 非対応のため `psram.present` は fail、という期待どおりの判定）。
  **実機での起動・計測は未実施**（`tests/hardware/registry.json` の全項目が未実行）。
