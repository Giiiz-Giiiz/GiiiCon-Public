# ADR-001: ESP-IDF / FreeRTOS 上のサービス型 OS と選択的な再利用

- 状態: Accepted（暫定。CoreS3 Lite の実機比較は未実施）
- 日付: 2026-10-07
- 関連 Issue: #2、#3、#4、#5

## 背景

GiiiCon は OS を焼き直さずにアプリ・テーマ・設定を追加できる端末を目指す。
権限、資源の予算、HOME に戻る経路、更新・復旧を OS の共通サービスとして保つ必要がある。
#2 の先行 12 プロジェクトの調査は、基盤候補の動作や性能を CoreS3 Lite で証明したものではない。
本 ADR は既存実装に沿った暫定方針を記録し、実機比較の受け入れ条件を残す。

## 選択肢

| 選択肢 | 利点 | 欠点 | 実測／証跡 |
|---|---|---|---|
| Tactility 全体を流用 | ESP32 向け OS、内蔵／SD アプリ、設定の既存構成を使える | GiiiCon の権限・資源回収・共有 bus 所有・公開 SDK との適合確認と fork 保守が必要。ライセンスを本体と SDK とアプリで別に確認する必要がある | #2 の一次資料調査。CoreS3 Lite での比較ビルド・性能測定なし |
| Tactility Kernel／Modules 等を部分流用 | 必要な基盤だけを利用できる可能性がある | 対象 commit ごとの依存・ライセンスと既存サービス契約との接続を確認する必要がある | #2 の候補。取り込んだ component はない |
| **ESP-IDF / IDF FreeRTOS 上に直接構築（採用）** | HAL の bus 所有、サービス契約、runtime の停止・回収を統一できる。portable core を host の fake で試験できる | UI・アプリ管理・復旧を自分たちで維持する。実機のドライバー照合が必要 | `firmware/`、`components/giii_*`、ADR-007 の過去の build／QEMU 記録。実機未検証 |
| M5Launcher 等の firmware 切替を標準アプリモデルにする | 配布・復旧 UX を参考にできる | アプリごとに OS を焼き替えるため、常駐サービス・widget・共通権限契約に合わない | #2 の調査。比較実測なし |

## 決定

1. ESP-IDF v5.5.4 と同梱の IDF FreeRTOS を基盤にする（固定入力は
   `toolchain.lock.json`、build 方針は ADR-007）。別の FreeRTOS kernel を重ねない。
2. `components/giii_*` を OS のサービスとして置き、`firmware/main/*_glue.c` で ESP backend と接続する。
   supervisor が lifecycle・メモリ予算・handle／lease の回収を担当する。SDK は IDF や M5 の内部 API に依存させない。
3. Tactility 全体・Kernel を現時点ではリンクしない。非採用は実測で劣るという判断ではなく、
   既存の単一所有・サービス境界を維持する判断である。再利用提案は対象 SHA、依存、ライセンス、
   回収責務と host 試験を示して再評価する。
4. 再利用は部品単位で行う。既存の WAMR、Lua、elf_loader、TinyUSB、GC0308 driver の選定は
   各 ADR と `docs/dependencies.md` に従う。M5GFX は pin／register の参照に留め、
   LCD／SD／I2C の所有は ADR-003 の HAL に一本化する。

## 影響

R3/R4/R5/R7/R8/R10 を減らす決定はしない。BangleApps の配布対象、Tildagon の能力登録、
flow3r の音声、Playdate／32blit の PC 開発、Flipper の ABI 管理などの設計材料は #2 に残す。
これらのコードや互換性を採用したという意味ではない。

実機で同一の最小 smoke workload（描画・音声・入力・WASM 停止）を候補間で比較し、
ボード適合、再利用量、Flash、内部 RAM／PSRAM、API 適合、保守負担とライセンスを記録する。
SPI2/GPIO35、LCD C/E、I2S、USB PHY の競合確認と Flash 容量確認も必要である。
測定前に SLO や採用候補の優劣を数値で確定しない。#2 は実機証跡が揃うまで open とする。

## 証跡

- Issue #2（開発用リポジトリ、非公開）: 2026-10-05 の一次資料調査と比較行列。
- [Tactility 公式 repository](https://github.com/TactilityProject/Tactility): ESP32 OS、内蔵／SD アプリと設定。
  ライセンス区分は #2 の記録を参照し、取り込み時は対象版の LICENSE を再確認する。
- [ESP-IDF v5.5.4 の FreeRTOS 文書](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32s3/api-reference/system/freertos_idf.html):
  ESP32-S3 の SMP 実装。task 削除だけをアプリの安全な回収と同一視しない。
- リポジトリ: `firmware/CMakeLists.txt`、`components/giii_core/include/giii/core/supervisor.h`、
  `components/giii_platform/`、ADR-003、ADR-005、ADR-006、ADR-007。
- 今回は文書と実装の照合のみ。firmware build、Tactility 比較 build、実機測定は実施していない。
  実機記録には対象個体・LCD revision・toolchain／依存 SHA・条件・生ログ・再現コマンドを必須とする。
