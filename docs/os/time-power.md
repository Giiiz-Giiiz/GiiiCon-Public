# 時刻・ジョブ・省電力（#18）

`components/giii_time` は 3 つの部品からなる。

- clock：時刻と、その信頼度
- jobs：background ジョブと、全員分の wake schedule
- power：wake lock、idle、電池

deep sleep 中にゲームコードは動かない。アプリは OS に起こされる（ジョブ、`GIII_EVT_JOB`）。

## 時刻の種類

| API | 性質 |
|---|---|
| `giii_clock_mono_us()` | monotonic。跳ばず、boot ごとに 0 から始まる。経過時間・timeout に使う |
| `giii_clock_wall()` | UTC の epoch 秒＋`source`（UNKNOWN／RTC／USER／NETWORK）＋誤差の上限（20 ppm を仮定した drift） |
| `giii_clock_local()` | timezone による現地時刻。固定 offset（`giii_clock_set_tz`、−12:00..+14:00）か、夏時間つきの POSIX TZ 文字列（`giii_clock_set_tz_posix`） |

- BM8563 の VL flag（発振が止まった）が立っていれば、wall time は **UNKNOWN のまま**にする。2000 年の日付を「今」として扱わない。
- RTC からの読み取りは、同じ boot 中に user／network が設定した時刻を上書きしない（`GIII_ERR_DENIED`）。
- user／network が設定した時刻は RTC に書き戻す。UNKNOWN の時刻は書かない。
- 2 s を超える変更や信頼度の変化はすべて変更イベント（`giii_time_change_t`、firmware では `GIII_EVT_TIME_CHANGED`）になる。delta と source が付く。

## 夏時間（POSIX TZ）

`giii_clock_set_tz_posix()` は `"JST-9"`、`"EST5EDT,M3.2.0,M11.1.0"`、`"CET-1CEST,M3.5.0,M10.5.0/3"`、`"<+0330>-3:30"`、`Jn`／`n` 形式の日付を受け付ける。parser（`giii_tz_parse()`、`tz.h`）は 79 byte までで、完全に正しい文字列だけを採用し、誤りには名前付きの誤り（`GIII_TZ_ERR_BAD_NAME`、`_OFFSET_RANGE`、`_NO_RULE` など。`giii_tz_err_name()`）を返す。誤りのとき timezone は変わらない。

- 夏時間の名前だけで規則がない文字列（`"EST5EDT"`）は `NO_RULE` で拒否する（既定の規則は推測しない）。offset は東向きで −12:00..+14:00。規則は毎年同じものを使い、過去の規則変更は持たない。
- `giii_tz_offset_at()` は任意の UTC 時刻の offset を返す。南半球（開始が終了より後）や、規則の時刻が年をまたぐ場合も、前後の年の切替を比べて決める。
- 現地時刻から epoch への変換（`giii_clock_local_to_epoch()`）は決定的：
  - **gap**（春に飛ばされる時刻。02:30 など）は gap の終わり（03:00）にする。順序は保たれる
  - **overlap**（秋に 2 回ある時刻。01:30 など）は 1 回目にする
  - どちらだったかは `fold`（`UNIQUE`／`GAP`／`OVERLAP`）で分かる
- 切替は変更イベントになる。`giii_time_change_t.kind == GIII_TIME_CHANGE_ZONE` で、`old_offset_s`／`new_offset_s` が付く（`delta_s` は 0）。timezone の設定変更でも同じイベントが出る。切替は `giii_clock_poll_zone()`（`giii_jobs_tick()` が呼ぶ）で検出する。
- ジョブ：`giii_job_spec_t.local = true` の EVERY（日単位の周期）は、最初の実行時刻の**現地の時刻**を保つ。02:30 の毎日ジョブは、春の飛ばされた日は 03:00 に 1 回、秋の 2 回ある時刻（01:30）のジョブは 1 回目に 1 回だけ動く。通常の EVERY は秒数で数えるので現地時刻はずれる。
- wake plan：`next_epoch_s` は上の規則で決まった時刻なので、そのまま使える。RTC の alarm（`rtc_hour`／`rtc_minute`）に渡す timezone は、今の offset ではなく起床時刻の offset（`giii_clock_tz_at(clock, plan.epoch_s, ...)`）にする。
- 限界：tzdata の名前（`America/New_York`）は解釈しない。

## sleep・電源断・電池切れで何が残るか

| 状況 | monotonic | RTC（BM8563） | RAM | 内部 Flash（save／job） |
|---|---|---|---|---|
| light sleep | 継続（esp_timer が補正） | 継続 | 保持 | 保持 |
| deep sleep | **リセット**（復帰は再起動） | 継続 | 消える（RTC memory を除く） | 保持 |
| PMIC で電源断 | リセット | 継続（バックアップ電源がある場合） | 消える | 保持 |
| 電池の取り外し・枯渇 | リセット | **VL が立つ → UNKNOWN** | 消える | 保持 |

この表は資料（BM8563 datasheet、ESP-IDF の sleep 説明）にもとづく設計上の想定であり、CoreS3 Lite の実機ではまだ確認していない（`hw.time.*`）。特に、RTC のバックアップ電源の有無と、BM8563 の INT が AXP2101／ESP32 のどちらに起床をかけられるかを確かめる必要がある。

## ペットの経過時間

`giii_checkpoint_take()` で checkpoint を取り、`giii_elapsed_since()` で経過時間を得る。

- 同じ boot の間は monotonic で測るので正確（`EXACT`）。この間に時計を巻き戻しても影響しない。
- 再起動をまたぐ場合は、信頼できる wall time 同士の差を使う（`WALL`）。
- 次の場合は経過時間を 0 とし、flag を立てる。どう進めるかはゲームが選ぶ。
  - `BACKWARDS`：時計が戻った
  - `RTC_LOST`：今の時刻が信頼できない
  - `NOT_SET`：checkpoint を取った時点で時刻が信頼できなかった
- 指定より長い不在には `LARGE_JUMP` が付く。上限で切る、確認する、そのまま適用する、のどれにするかはゲームが決める。
- **二重に適用しない**：新しい checkpoint は、経過時間を反映した状態と**同じ save**（世代付き save、#7）に書く。反映と保存の間で落ちても、次の起動では古い state と古い checkpoint の組が残るだけなので、二重には適用されない（host test で確認済み）。

## ジョブ

ジョブは次を持つ。

- 所有アプリ（package id）
- 起動条件
  - trigger：`AT`（wall）、`AFTER`（monotonic）、`EVERY`（wall、1 分〜1 年。それより短い polling は拒否する）、`ON_EVENT`（充電の開始・終了、network up、時刻設定、boot）
  - 条件：充電中、network、idle
- 時間窓（window）
- 実行予算（最大 10 s）
- 永続性
- wake するかどうか
- 遅れたときの方針
  - `RUN_ONCE`：遅れた分をまとめて 1 回実行し、`missed` を伝える
  - `SKIP`：時間窓を過ぎた回は捨てる
  - `CATCH_UP`：遅れた回を最大 16 回まで個別に渡す

遅れた回は**計算で求め、再生しない**。10 日放置しても、10 年放置しても、1 回の tick で終わる（host test と QEMU の `time.jobs_bounded`）。

- 時計が戻った場合、周期ジョブは「今から 1 周期後」に置き直す（戻った分を待たない）。
- wall time が UNKNOWN の間、wall 基準のジョブは推測で発火せずに保留する。
- 予算超過が 3 回、失敗が 5 回続いたジョブは停止する。停止したことは診断に残す。
- 所有者は `giii_jobs_block(app)` でアプリの background 実行を止められる。止めている間、そのアプリは実行も追加も wake もできない。
- アプリが終了すると、非永続のジョブは消える。永続のジョブは残り、owner が NONE になる。アプリの再起動時に owner を戻す。
- 永続のジョブは `giii_jobs_save()`／`_load()` で保存する（版、CRC、内容の再検証）。`AFTER` は保存時に wall time へ変換する。保存は deep sleep に入る前に OS の save へ書く。

### 1 つの wake schedule

`giii_jobs_wake_plan()` は、wake が必要な全ジョブから最も早い時刻を選ぶ。

- 同じ分に予定されたジョブは、1 回の起床でまとめて処理する（`count`）。
- BM8563 の alarm は分単位で、時刻は**切り捨て**る（遅れはしないが、最大 59 s 早く起きることはある）。
- BM8563 の alarm は hour:minute だけなので、24 時間より先の予定では途中で一度起き、計画を立て直す。
- deep sleep の timer にも同じ時刻を設定する。
- 複数アプリの予定は 1 つの計画にまとまるので、alarm を奪い合わない。

## 電源管理

- **idle**：既定は 30 s で dim、60 s で消灯、消灯の 5 s 後に light sleep。deep sleep は既定で無効。入力・予約 HOME・通知があれば active に戻る。
- **wake lock**（owner 付き。アプリ終了時に回収する）：
  - `SCREEN`：画面を保つ
  - `AWAKE`：消灯はしてよいが sleep はしない（音楽、録音、ジョブ）
  - `NO_DEEP`：light sleep まで（BLE、USB host）
  - `CRITICAL_IO`：保存・導入・USB 転送中。sleep せず、shutdown も 1 猶予分だけ待つ
- lock 保持時間を owner ごとに集計する（電池消費の目安として測れる量）。lock のせいで止めた sleep の回数を数える（`sleeps_blocked`）。
- **policy**（配布 profile #24 から選べる）：`giii_power_policy_check()` が安全範囲を強制する。範囲の例：critical 3..15 %、critical 電圧 3.2..3.6 V、dim 5..3600 s、消灯は dim より後、dim の明るさは 1 以上。範囲外の設定は拒否し、何も変えない。
- **電池**：
  - 表示するのは電圧、充電状態、VBUS、fuel gauge の推定値（`calibrated = false`）。**推定値から残り時間は出さない**。
  - low（既定 15 %）：1 回だけ警告する。hysteresis は 3 %。
  - critical（既定 5 %、または gauge が不明で電圧が 3.35 V 未満。どちらも VBUS がない場合）：
    1. `SAVE_NOW` と `BLOCK_UPDATES` をアプリに通知する（`GIII_EVT_POWER`）
    2. 猶予（20 s、`CRITICAL_IO` 中は 40 s）の後に shutdown する
  - VBUS が戻るか、余裕を持って回復すれば解除する（`ALLOW_UPDATES`）。
  - USB の抜去・接続は action（`VBUS_LOST`／`VBUS_ON`）と、ジョブの event になる。
- **診断**：起床理由（boot／input／rtc／timer／vbus／power key）の ring、ジョブごとの実行・遅延・skip・失敗・予算超過、lock 保持時間。

## Firmware 統合

boot 時の処理：

1. RTC から clock を設定する
2. 変更 listener を登録する（アプリへの通知と RTC への書き戻し）
3. 保存されたジョブを読む
4. 起床理由を記録する
5. `BOOT` event を出す

main loop（10 ms）の処理：

- 入力の配送があれば activity とする
- 5 s ごとに AXP2101 の状態を読む
- 1 s ごとに jobs の tick
- 電源 action の実行：
  - dim／消灯：backlight（DLDO1）を操作し、録音の screen-off 規則を適用する
  - 通知：アプリに送る

**sleep と critical での shutdown は `CONFIG_GIII_POWER_ACTIONS`（既定 off）のときだけ実行する。** 起床源（touch INT は IO expander 経由、BM8563 alarm、電源キー）と fuel gauge を実機で確かめるまでは、判断を log に出すだけにする。

boot 計測スイートの項目：

- `time.jobs_bounded`：pass（QEMU）
- `time.rtc_valid`：QEMU には RTC がないので fail になり、許容失敗に入れている

## 試験の状況

- host：`tests/host/test_time.c`。次を確認している。
  - civil 変換（1970〜2191 年の往復、閏年）
  - source の優先順位と変更イベント、誤差、timezone
  - 経過時間（巻戻し・大幅な進み・RTC 喪失・未設定・二重適用）
  - 遅れた回の上限、時計の変更と信頼できない時刻
  - trigger・条件・予算・失敗・quota、所有者による停止、終了と永続性
  - wake plan（同じ分の集約、切り捨て、tz、wake しないジョブ）
  - 保存の往復と全バイトの破損
  - idle／lock／sleep の判断、電池（low・critical・I/O の猶予・VBUS の復帰・電池なし）
  - RTC glue（VL、書き戻し、alarm）
- QEMU：`time.jobs_bounded`

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`tests/hardware/registry.json` の `hw.time.*`／`hw.power.*`）。

- 実測する項目：
  - BM8563 の alarm による起床経路
  - deep sleep・PMIC 電源断・電池取り外しで RTC がどう保持されるか
  - ペットの「保存→休止→RTC／ユーザーによる起床→経過時間の反映」
  - 画面表示・ゲーム・Wi-Fi・録音・休止それぞれの消費電力
- 標準の 200 mAh 電池での持続時間は、試験条件付きで記録する。**実測していない電池寿命は仕様に書かない。**
- Wi-Fi の duty cycle（#17）とセンサーの rate（#16）は、それぞれの service ができてから同じ lock／policy につなぐ。
