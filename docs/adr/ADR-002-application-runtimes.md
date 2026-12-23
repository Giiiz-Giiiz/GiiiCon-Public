# ADR-002: WASM / Lua / native の役割と共通サービス契約

- 状態: Accepted（暫定。三経路の実機性能比較は未実施）
- 日付: 2026-10-07
- 関連 Issue: #2、#5、#6、#9、#10、#11、#27

## 背景

ポータブルな配布、手軽な制作、高性能な処理を一つの固定ゲーム VM だけで満たそうとしない。
描画・音声・センサー等は runtime ごとに別のハードドライバーを持たず、OS の共通サービスを使う。
API の共通化と、隔離・停止の保証は別の問題である。

## 選択肢

| 選択肢 | 利点 | 欠点 | 実測／証跡 |
|---|---|---|---|
| **WASM（通常アプリ）** | portable binary、境界検査、命令予算で停止、allocator の予算計上 | interpreter の性能・host call コストの実機確認が必要 | WAMR 2.4.5 fast interpreter、`components/giii_wasm/`、ADR-010 |
| **Lua（手軽な制作）** | source 配布、小さなコード、hot reload、予算付き allocator／hook | GC、C stack、hook 外の処理を制限する必要がある。実機性能は未測定 | Lua 5.4.7、`components/giii_lua/`、ADR-011 |
| **native ELF（明示的な信頼を伴う高度な用途）** | DSP・画像処理・provider 等の機械語経路、公開 C ABI | VM と同じ隔離・安全な強制中断はない。実行メモリ保護と release 方針の制約 | elf_loader 1.3.3、`components/giii_native/`、ADR-012 |
| MicroPython／JS 等を初期から追加 | 制作言語を選べる | 依存・Flash／RAM・試験・停止保証の範囲を増やす | #2 の設計材料。runtime adapter は未実装 |
| WASM-4／TIC-80 型の固定コンソールだけ | 限定した仕様を共有できる | 色数・I/O 等の制約で GiiiCon 全体のハード API を減らすことになる | #2 の設計材料。互換実装は採用しない |

## 決定

1. 三経路を supervisor の `giii_runtime_t` に登録する。WASM を通常アプリの第一候補、
   Lua を source で始める経路、native を所有者が Native Trust を与える経路とする。
   内蔵 runtime は OS 同梱処理・試験の経路であり、外部配布の代替にしない。
2. WASM は ADR-010 の interpreter／命令予算、Lua は ADR-011 の text-only load／hook と
   C stack 制限を守る。AOT、JIT、未検証 Lua bytecode を標準配布形式にしない。
3. Lua の `giii_lua_host_t.app` は `giii_wasm_host_t` を共有する。native は公開 C ABI から同じ
   OS サービスを呼ぶ。権限、単位、所有者、予算、エラー、handle の寿命はサービス側で統一する。
   すべての runtime の binding が既に同じ範囲を実装したという主張はしない。
   mic／network／storage 等の公開範囲と不足は #27 と各 runtime 文書で追跡する。
4. native は ADR-012 の検査・Native Trust・crash guard を必要とし、止まらない task や
   使用中 provider を残したままコードを解放しない。現行 release はメモリ保護を維持し native を
   無効にする。変更は ADR-006 の復旧・保護評価と併せて決定する。
5. 新しい VM は同じ adapter／サービス契約、予算・停止・回収試験を満たして追加する。
   全 VM の常駐や、異なる VM ごとのハード実装を要求しない。

## 影響

R3/R4/R5/R7/R8/R10 の機能を減らす変更はない。WASM／Lua で性能不足なら bulk API や provider を
検討し、黙ってハード機能を削らない。native に VM と同等の隔離や停止 SLO を約束しない。
Flash 配分と RAM 予算は ADR-005 に従い、実機測定後に調整する。

同じ描画・音声・センサー処理を三経路で比較し、frame 時間の分布、入力遅延、内部 RAM／PSRAM、
GC、host call コスト、無限ループの停止・回収を測る。#2 の大量 sprite、カメラ＋表示、
音声＋SD、Wi-Fi＋描画、BLE＋音声、休止復帰、theme＋widget の行列でも確認する。
native の暴走は「安全に中断できる」合格条件にせず、再起動・次回無効化と復旧を確認する。
命令数を実時間の停止 SLO と同一視せず、測定根拠が得られてから数値を固定する。

## 証跡

- Issue #2（開発用リポジトリ、非公開）: 三経路と共通サービスの推奨、実機測定行列。
- 詳細な選定・依存・制限は [ADR-010](ADR-010-wasm-runtime.md)、[ADR-011](ADR-011-lua-runtime.md)、
  [ADR-012](ADR-012-native-elf.md)。本 ADR はそれらを置き換えない。
- 実装: `components/giii_core/include/giii/core/supervisor.h`、
  `components/giii_wasm/include/giii/wasm/runtime.h`、`components/giii_lua/include/giii/lua/runtime.h`、
  `components/giii_native/include/giii/native/runtime.h`、`firmware/main/{wasm,lua,native}_glue.c`。
- 既存 host／QEMU 試験の記録は `docs/status.md` と各 runtime 文書にある。
  今回は文書と実装の照合のみで、これらの過去試験を再実行した記録ではない。
- 実機の三経路比較は未実施。`tests/hardware/registry.json` の `hw.wasm.*`、`hw.lua.*`、
  `hw.native.*` と #2 の行列で、対象個体・LCD revision・toolchain／依存 SHA・
  条件・生ログ・再現コマンドを記録するまで暫定とする。
