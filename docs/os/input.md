# 入力（#13）

`components/giii_input` は全入力源を 1 つの router に集める。タッチパネル、本体の soft D-pad／ボタン、GPIO／IO expander の外付けボタン、USB／BLE HID、PMIC の電源キー、PC 側の文字入力がその対象になる。アプリ（とその SDK）は入力源の違いを意識せず、同じ API を使う。

```
FT6336 ─▶ giii_touch ─┬─ raw touch / pointer / gesture ─┐
                      ├─ soft D-pad / A / B ────────────┤
                      └─ 下端の予約帯 ─▶ HOME / 緊急メニュー
GPIO / IO expander ─▶ giii_gpio_input（debounce）────────┤
USB / BLE HID ─▶ giii_hid（descriptor 解析・拒否理由）─────┼─▶ giii_input_router ─▶ 受信者 1 つ
電源キー（AXP2101）─▶ 予約経路（短押し HOME、長押し緊急）──┤    （capture か focus）
PC 補助入力 / soft keyboard ─▶ text ─────────────────────┘
```

## イベント

| 種類 | 内容 | 既定で購読 |
|---|---|---|
| `TOUCH` | 接点 id ごとの down/move/up/cancel（raw） | しない（`giii_input_subscribe` で選ぶ） |
| `POINTER` | 最初の接点を pointer として扱ったもの | する |
| `GESTURE` | tap / long press / 4 方向 swipe | する |
| `BUTTON` | gamepad button、または `GIII_KEY(HID usage)` | する |
| `AXIS` | -32767..32767（trigger は 0..32767） | する |
| `TEXT` | UTF-8 片（最大 15 byte、文字境界で分割）。`SECRET` flag あり | する |
| `ACTION` | profile が定義する logical action（1 始まり）、value 1/0 または analog 値 | する |
| `DEVICE` | 接続・切断と player 番号 | する |

各イベントには入力源が観測した時刻 `t_us` が付く。router は配送時に「観測→配送」の遅延（最大・合計）を集計する。

**存在しない能力は報告しない。** FT6336 の同時接点は 2 なので `touch_points = 2` とし、3 本目の指は捨てる。pinch／rotate gesture は作らない。device の `caps` には実際に持つ button／axis だけを載せる。

ゲームは `ACTION` イベントを受けても、`giii_input_action_down()` / `giii_input_action_value()` で毎フレーム状態を読んでもよい。複数のキーが同じ action を押している間、action は最後のキーが離されるまで down のままになる（参照カウント）。

## 予約 HOME と緊急メニュー

以下はアプリ・mapping・profile・theme より**前**に処理する。アプリへ配送されることはなく、無効化もできない。

| 入力 | 動作 |
|---|---|
| 画面下端の予約帯（既定 12 px、向きに追従）から上へ 40 px 以上スワイプ | HOME |
| 予約帯を 2 秒押し続ける | 緊急メニュー |
| 電源キー短押し（AXP2101 PEK） | HOME |
| 電源キー長押し | 緊急メニュー |
| 任意の device の `GIII_BTN_HOME`（HID の guide、GPIO の HOME キー） | 離したとき HOME、2 秒保持で緊急メニュー |

- profile の validator は HOME への binding を拒否し、"HOME is reserved" と理由を返す。validator を経ずに書き換えた profile でも、HOME は mapping より先に処理される（host test で確認済み）。
- soft control は予約帯に置けない。HOME を soft button にすることもできない。
- 予約経路が発火すると、まず現在の受信者を neutral にする（押下中のものをすべて release）。
- firmware では HOME も緊急メニューも `giii_sup_home()` で shell へ戻る。緊急メニュー本体は #22（shell）で実装する。
- native アプリが OS task を止めた場合、この経路も動かない。そのときは task watchdog → 再起動 → セーフモード（起動失敗の回数、電源ボタン）という別経路で復旧する（[ota.md](ota.md#セーフモード)）。

## focus・capture・neutral

受信者は 1 つだけで、capture owner（緊急メニュー、soft keyboard、同意ダイアログなどの system overlay）がいればそれ、いなければ focus app になる。background のアプリには何も届かない。購読していても届かない。

受信者が変わるとき（focus 変更、capture／解除、profile 変更、向き変更、player 再割当、HOME）、router は前の受信者が押下中と見ているものをすべて release する。対象は button／action／long action／axis（0 に戻す）／接点（`CANCEL`）で、`GIII_INF_SYNTHETIC` 付きで送る。切替時にまだ押されている物理キーと接点は**抑止**する。それらの release は誰にも届かず、新しい受信者は次の押下から受け取る。こうして次の状況を防ぐ。

- 裏のアプリへの入力漏れ
- 切替直前の押下が新アプリで long press／repeat になる（「アプリ起動直後の長押し」）
- 押しっぱなしの取り残し

device を切断したときも、その device が押していたものをすべて release してから `DEVICE`（UP）を送る。

host test のランダム試験（200 通り × 300 操作。押下、axis、focus、capture、切断・再接続、preview／undo、HOME を混ぜる）では、終了時に次がすべて成り立つことを確認している。

- どの受信者でも、受け取った press と release の数が一致する
- action が 1 つも down のまま残らない
- 押下表が空になっている

## Profile（再割当）

profile の選択は app ごと（package id、空は全アプリ既定）、device class ごと、vid:pid ごとに行う。最も具体的なものが優先される（app > vid:pid > class）。capture 中の overlay には、アプリの profile ではなく system 既定の profile が使われる。

- button／key → action の対応と、long press で別の action（`long_action`）を押す設定。
- auto-repeat（delay 50..2000 ms、interval 16..1000 ms）。tick が遅れても repeat は 1 回だけで、まとめ撃ちしない。
- axis：dead zone（外側を再スケール）、threshold で digital action、analog action、反転。
- debounce（GPIO adapter が使う）、画面の向き、左利き（soft control を左右反転）、指に追従する D-pad。
- `giii_input_preview_profile(…, timeout)` は profile を即時に適用し、確認されなければ timeout 後に元へ戻す。`giii_input_undo_profile()` で 1 段戻せる。設定 UI はこれで、変更の preview と undo を提供する。

共有・import 用の形式は `sdk/schema/input-profile.schema.json`（JSON Schema 2020-12）である。C の importer `giii_input_profile_from_json()` は strict に動く。

- 未知の key は拒否する（typo で設定が消えないように）
- key の重複は拒否する
- 宣言していない action を参照したら拒否する
- 理由は文字列で返す

`giii schema` は `tests/fixtures/input/` を検査する。`invalid-*` は schema で拒否され、`semantic-*` は schema を通るが importer で拒否される。それ以外は両方を通る。

## Soft controls（本体タッチ）

既定の配置は、左に D-pad、右に A/B、上に SELECT/START である。配置は画面サイズと予約帯から計算する。配置の検査項目は次のとおり。

- 画面内にあること
- 予約帯に入らないこと
- 24×24 px 以上であること
- 互いに重ならないこと
- gamepad button だけを使うこと（HOME は不可）

向きを変えて配置が合わなくなったときは、その向きの既定配置に置き換えて `GIII_ERR_INCOMPATIBLE` で知らせる（閉じ込めにならない）。D-pad は 8 方向で、22.5° の円錐の内側では主方向だけを押す。2 本指（D-pad＋A）を同時に扱える。

## 外付けコントローラー

- **GPIO／IO expander**：bit → button の表と debounce（0..100 ms）を持つ。`GIII_BTN_HOME` を割り当てれば物理 HOME キーになる。
  - `giii_gpio_input_hold_home(g, code, ms)` を使うと、割り当てたボタンの 1 つを長押しで HOME にできる。押してから `ms` たつと HOME を押したことにし（router が元のボタンを release する）、離したときに HOME になる。押してから 2 秒押し続けると緊急メニューになる。短く押したときは元のボタンのまま。
- **Pocket の操作盤**（M-Bus に挿す 8 ボタンの基板、`CONFIG_GIII_POCKET_PAD`、既定で on）：
  - ボタンは押すとピンが GND につながる。内部プルアップで読み、debounce は 20 ms。
  - 割り当て：上 GPIO6・下 GPIO10・左 GPIO18・右 GPIO8・A GPIO7・B GPIO17・START GPIO9・オプション GPIO5（`SELECT`）。
  - ケースに入れると電源ボタンが押せないので、オプションを 1 秒長押しすると HOME になる。
  - 右・START は Port B、左・B は Port C と同じピンなので、on の間は Port B・C をアプリに貸さない。
  - 画面が消えて light sleep にいる間も、ボタンを押すと起きる（GPIO wakeup）。起こすのに押したボタンは、離すまでアプリに届かない。
  - USB の確認画面が出ている間のオプション長押しは、電源キーの短押しと同じく、その確認を断る。
  - 操作盤の無い本体では、`CONFIG_GIII_POCKET_PAD` を off にして build すると Port B・C が使える。
  - hardware-test build で計測マーカー（`CONFIG_GIII_MEASURE_GPIO_MARKER`）を on にすると、そのピン（既定 GPIO9 = START）は読まない。
- **HID**：report descriptor を解析し、gamepad／joystick／keyboard の application collection だけを受け付ける。
  - 拒否するもの（理由付き）：vendor-defined、mouse（未対応）、long item、push/pop、delimiter、64 byte を超える report、入れ子の過多、不整合な collection、切り詰められた descriptor。
  - 対応する collection の隣にある consumer control などは無視する。
  - button の割当は W3C standard gamepad の順で、button 17 が guide → HOME になる。実機ごとの差は vid:pid の profile で吸収する。
  - hat は D-pad に変換する。keyboard は boot 形式の modifier／6 key に対応し、ErrorRollOver（0x01）のときは直前の key 状態を保つ。
  - USB host と BLE の transport は #17／#20 で実装する。この component は report 形式だけを扱う。
- **player**：controller（GPIO／USB／BLE）は、接続順に空いている最小の player 番号を割り当てる。本体タッチは player 0 で、`giii_input_set_player()` で変更できる。

## 文字入力

`giii_input_text_begin(owner, secret)` で session を開く。session の owner が受信者である間だけ `TEXT` が届く。

- 入力源：soft keyboard（#22）、PC 補助入力（#20、`GIII_DEV_KEYBOARD`）、HID keyboard（US 配列 → 文字）。
- secret session の `TEXT` には `GIII_INF_SECRET` が付く。`giii_input_describe()` はログ用に内容を "secret(N bytes)" へ置き換える。
- Enter／Tab／Backspace は key event のまま渡し、文字にはしない。

## Firmware 統合

`firmware/main/main.c` の 10 ms tick で次を行う。

- FT6336 を読む → `giii_touch_frame`
- 50 ms ごとに AXP2101 の PEK 状態を読む
- `giii_input_tick`
- supervisor の foreground に追従して focus を設定する

配送先は supervisor の event queue である（`GIII_EVT_INPUT`、move は接点ごとに coalesce）。router と touch の状態（約 10 KB）は heap（PSRAM 優先）に置き、static DIRAM は増やしていない。

boot 計測スイートの項目は次のとおり。

- `input.reserved_home`：独立した router で、予約 HOME と focus 切替時の neutral を確認する（QEMU で pass）。
- `input.touch`：FT6336 front end。実機がないため QEMU では fail になり、許容失敗に入れている。

## 試験の状況

- host：`tests/host/test_input.c`。対象は以上の全項目、HID descriptor の全長の切り詰めと、全位置の 1 byte 書き換え（値は間引き）、profile fixture、ランダム試験。
- サンプル：`examples/input_demo`（raw と logical の両方を使う）。ctest の `example_input_demo` で実行する。
- QEMU：起動と `input.reserved_home`。

<a id="hardware"></a>
**実機ではまだ何も試験していない。** 実機で確認が必要な項目は `tests/hardware/registry.json` の `hw.input.*` に登録している。

- FT6336 の座標系と回転。M5Unified の設定と照合する。
- AXP2101 の IRQ status 0x49 の bit 割当（bit 3 = 短押し、bit 2 = 長押し、write-1-to-clear）。M5Unified の `getPekPress` に基づくが未確認。IRQ enable（0x41）の既定値も未確認。
- 入力から画面反映までの遅延。#2 の遅延 SLO はまだ数値が決まっていないので、測定値を ADR-002／#2 に記録して比較する。
- 外部ボタン（Pocket の操作盤：8 ボタン・オプション長押しの HOME・light sleep からの復帰）、USB／BLE コントローラー。

受け入れ条件のうち、Wi-Fi 設定・ライブラリ・権限拒否・USB 導入・復旧メニューを「タッチのみで操作」できるかの確認は、各画面（#22、#20、#28）が揃ってから行う。この Issue では、それらの画面が使う予約経路・soft control・pointer／gesture・text 契約を用意した。
