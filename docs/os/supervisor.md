# Supervisor・ライフサイクル・Service ABI・資源仲裁（#5）

実装: `components/giii_core`（ロジック）、`components/giii_runtime_builtin`（内蔵 C アプリの runtime adapter）。
試験: `tests/host/test_supervisor.c` ほか `test_core_*.c`（fake platform 上、ASan/UBSan）。

## 状態遷移

```
installed → starting → foreground ⇄ background
                         ↓   ↑          ↓
                     suspending → suspended
  (どの稼働状態からも) → stopping → stopped
  (どの稼働状態からも) → failed          stopped / failed → starting（再起動）
```

表にない遷移は `GIII_ERR_STATE` で拒否される（`giii_app_transition_allowed`）。

- **起動** `giii_sup_launch`: runtime の有無、SDK 互換（major 一致かつ `sdk_min` ≤ OS）、`GIII_PERM_SYSTEM` 要求の拒否、
  必須機能（`UNSUPPORTED` と `UNAVAILABLE` を区別）、runtime 固有の検証、メモリ交渉の順に検査し、拒否理由を
  `why` に英文で返す。メモリは `min(要求, 空き)` を割り当て、`mem_min` に満たなければ `GIII_ERR_QUOTA`
  （要求量・空き量を含む）。一律の固定上限は無い。
- **foreground は 1 つ**。別アプリを前面に出すと、`background` を宣言し `GIII_PERM_BACKGROUND` を持つアプリは
  background へ、それ以外は suspend する。
- **HOME** `giii_sup_home`: アプリのイベント処理を経由せず、必ず shell を前面にする。shell が無ければ
  `GIII_ERR_UNAVAILABLE` を返し、呼出し側（入力サービス）が内蔵の復旧 shell を起動する。
- **停止** `giii_sup_stop`: STOP イベントを送り、handler が戻れば停止確認。期限 (`stop_deadline_us`) を
  過ぎた場合、
  - runtime が `interruptible`（WASM / Lua など VM）なら `interrupt` して回収し stopped（理由 `TIMEOUT`）。
  - そうでない（native）なら **回収済みと偽らず** failed にして `request_safe_reboot` を呼ぶ。
    実行中の native コードから資源を剥がすのは安全でないため（#5「FreeRTOS タスクを削除して終了扱いにしない」）。
- **障害** `giii_sup_fault`（trap、OOM、handler のエラー）: 即座に全資源を回収して failed。

## 資源回収

停止・障害時に必ず次の順で回収する。アプリが解放し忘れた handle も型ごとに数えてログに残す
（`GIII_LC_LEAK_RECLAIMED`）。

1. 各サービスの `on_owner_exit`（タイマー、購読、音声、カメラ、ファイル、通信、外部ピン）
2. 非同期 request の取消し（provider の cancel も呼ぶ）
3. lease の解放と待機者への付与
4. 受信 intent の破棄、残った handle の失効
5. runtime の `destroy`、メモリ予算の返却、イベントキューの破棄

## Handle（公開 ABI に生ポインタを出さない）

`[type:6][generation:10][index:16]` の 32bit opaque 値。参照時に index・世代・型・所有者を照合するため、
失効済み・偽造・型違い・他アプリの handle は `GIII_ERR_STALE_HANDLE`（他アプリの handle と存在しない handle を
区別しない）になる。

## Service ABI

サービスの関数表は `giii_service_header_t { struct_size, major, minor, maturity }` で始まる。
`giii_registry_get(name, major, min_minor, min_struct_size)` は major 不一致・minor 不足・表が小さい場合に
`GIII_ERR_INCOMPATIBLE` と理由を返し、**使用前**に拒否する。`maturity` は Experimental / Stable（#31）。
サービスは `on_owner_exit` と `on_permission_revoked` を登録する。

## Lease（資源仲裁）

`giii_arbiter_*` / `giii_sup_acquire`。資源ごとに排他 (`max_holders = 1`) か共有かを登録する。

- 空いていれば付与。埋まっていれば `GIII_ERR_BUSY` と保持者を返す。`GIII_LEASE_WAIT` なら待機列に入り、
  解放時に優先度→到着順で付与され `GIII_EVT_LEASE_GRANTED` が届く。**黙って奪わない。**
- 優先度はアプリが指定できず supervisor が決める（OS/shell = SYSTEM、前面 = FOREGROUND、他 = BACKGROUND）。
  アプリの lease は常に preemptible で、より高い優先度の `GIII_LEASE_PREEMPT` だけが取り上げられる。
  取り上げられた側には `GIII_EVT_LEASE_REVOKED` が届く。

## イベントと公平性

アプリ毎に有界キュー（既定 32、うち 8 はシステム予約）。

- システムイベント（lifecycle、lease、request 完了、権限変更、intent）は予約領域を使い、**溜まった通常イベントより
  先に**配送される。洪水で落ちない。
- 通常イベントは key による coalesce（ポインタ移動など）、満杯時は最古を破棄して数える。
- tick 毎に、各アプリへ通常イベントを `events_per_round` 件まで round-robin で配る。1 つのアプリの洪水が
  他のアプリ（shell など）を飢餓にしない。遅い handler は `GIII_LC_SLOW_HANDLER` に記録する。

## 非同期 request

時間のかかる処理は request handle を即返し、完了を `GIII_EVT_REQUEST_DONE`（a = 結果、b = 値）で通知する。
全 request に期限があり、tick で `GIII_ERR_TIMEOUT` になる。取消し・所有者終了時は provider の cancel が呼ばれる。
期限後の遅れた完了は `GIII_ERR_STALE_HANDLE`。

## IPC（intent）

`giii_sup_send_intent(sender, target, action, type, data ≤ 256B, ttl)`。

- 送信者 ID と送信時点の権限は supervisor が記録し、**偽造できない**。受信側は `sender_perms` を確認して、
  権限を持たないアプリの代理実行（confused deputy）を拒否できる。intent は権限を移譲しない。
- 受信側が manifest で受け付ける action を宣言していなければ `GIII_ERR_DENIED`。
- intent handle は受信アプリが所有し、他アプリは読めない。TTL で失効する。

## 診断

`giii_sup_diag`（稼働アプリ数、handle 使用量と最大値、メモリ交渉量、破棄イベント数、foreground）と、
構造化ログ `giii_log_*`（コード + 所有者 + 整数 2 つ + 短い識別子。payload・認証情報は記録しない）。

## 未対応（この Issue で残っているもの）

- デバイス上のマルチタスク化: 現在は supervisor を 1 タスク（`app_main` の tick ループ）で回している。
  アプリ毎のタスクと、他タスクからの呼出しを queue で supervisor へ渡すポートは runtime 実装（#9/#10/#11）と一緒に行う。
- 診断 API・lifecycle イベントの SDK 公開（現 SDK は one-shot の `giii_app_main` のみ）。
- 旧 SDK の golden package による互換試験（#27）。現在は SDK 版の比較による起動前拒否まで。
- 実機での注入試験（OOM・無限ループ・切替の繰返し）は未実施。QEMU では内蔵アプリの起動〜回収
  （`sup.no_leaks_after_app`）を確認済み。
