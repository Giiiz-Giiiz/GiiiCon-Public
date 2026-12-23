# USB OTG のモード（#21）

USB-C を、PC とのファイル転送（[usb.md](usb.md)、#20）だけでなく、次の用途にも使う。

- 本体を PC のゲームパッドにする
- 本体を MIDI 機器にする
- 外付けのコントローラーをつなぐ

構成は [ADR-013](../adr/ADR-013-usb-otg-modes.md) で決めた。

| 部品 | 場所 |
|---|---|
| モードの状態機械、endpoint の計画、descriptor の検査、HID・MIDI の符号化、lease | `components/giii_usb/src/otg.c`（portable） |
| device の各モード（TinyUSB：CDC＋MSC／HID／MIDI）、切り替え | `components/giii_usb/src/usb_esp.c` |
| host（ESP-IDF の USB Host Library、HID 1 台） | `components/giii_usb/src/usb_host_esp.c` |
| 端末との結び付け（5 V の switch、入力 router、lease、sleep の抑止） | `firmware/main/otg_glue.c` |
| 設定 > USB と status bar の表示 | `components/giii_shell` |
| アプリの API | `giii.usb`（Lua）、`sdk/lua/giii.lua` |

## モード

| モード | PC から見えるもの | 使う endpoint（EP0 以外） | 対応する相手 | 必要なもの | 消費電力 |
|---|---|---|---|---|---|
| 充電だけ `charge` | 何も見えない（pull-up なし） | 0 | 充電器・PC | — | 未測定 |
| PC とファイル `sync` | CDC（companion）＋ mass storage（import ボリューム） | IN 3・OUT 2 | Windows・macOS・Linux（[usb.md](usb.md)） | USB-C ケーブル | 未測定 |
| PC のコントローラー `controller` | CDC ＋ HID（ゲームパッド 16 ボタン・ハット・4 軸、キーボード） | IN 3・OUT 1、周期転送 16 B/ms | OS 標準の HID ドライバーで読める PC | USB-C ケーブル | 未測定 |
| MIDI 機器 `midi` | CDC ＋ USB-MIDI 1.0（cable 1 本） | IN 3・OUT 2 | OS 標準の class driver で読める PC | USB-C ケーブル | 未測定 |
| USB 機器をつなぐ `host` | （本体が host）HID ゲームパッド・キーボード 1 台 | — | HID（boot・report protocol） | OTG アダプタ（USB-C オス ⇔ USB-A メス）。hub は不可 | 外部機器へ最大 500 mA（設計値、未測定） |

- **controller の上限**：ESP32-S3 の OTG は、EP0 のほかに 6 本の endpoint を持つ。同時に使える IN は 4 本である（EP0 を含めて 5 本）。全 class を同時に列挙する組み合わせ（CDC＋MSC＋HID＋MIDI）は IN が 5 本になるので、計画の段階で拒否する（`giii_usb_plan_check`）。
- **descriptor の検査**：各モードの configuration descriptor は、起動時に `giii_usb_desc_check` で検査する。通らないモードは、設定に出さない。
- **再列挙**：モードを変えると、本体はバスから一度離れ、新しい機器として列挙し直す。このとき、bcdDevice をモードごとに変える。PC が古い descriptor を cache していても、別の機器として読み直させるためである。
- **build による違い**：これらのモードを使えるのは、OTG の build（release、TinyUSB）だけである。development・hardware-test は PHY を USB-Serial/JTAG（console）が使うので、設定 > USB にモードは出ない。

## 切り替え

```
選ぶ → 今の使い方を止める（USB ドライブの取り外し・確認・取り込み、アプリの送信）
     → stack と 5 V を設定する → 新しいモード
                         ↘ 失敗・5 秒で止まらない → 充電だけ（何も列挙せず、5 V も出さない）
```

- **止まらないとき**：
  - 止めることを拒まれたとき（PC がまだボリュームを持っている）は、今のモードのまま理由を出す。
  - 5 秒待っても止まらないときは「充電だけ」に落とす。中途半端な設定には、決してしない。
- **切り替え中**：sleep しない（`giii_usb_otg_sleep_ok`）。転送中、HOST で機器がつながっている間も同じである。
- **途中で抜いたとき**：アプリの送信 lease は終わる。HID の押下は、入力 router が neutral に戻す（#13）。
- **SD との関係**：SD は、まだ配線していない。PC に見せるのは内部 Flash の import ボリュームだけである。そのボリュームは、#20 の MSC 状態機械が排他的に持つ。そのため、同じボリュームを二者が持つことはない。

## アプリから PC へ送る（HID・MIDI）

```lua
-- 設定 > USB で「PC のコントローラーになる」を選んでから
assert(giii.usb.open("hid"))                  -- manifest に "hid_output" が要る
giii.usb.pad{buttons = 1, hat = 2, x = 127}   -- ゲームパッドの状態
giii.usb.keys(0x02, {0x04})                   -- Shift + a
giii.usb.midi(0x90, 60, 100)                  -- MIDI モードで、ノートオン
giii.usb.close()
```

送れるのは、次のすべてを満たすときだけである。つないだだけで、相手の PC に入力が送られることはない。

1. 所有者が設定 > USB で、そのモードを選んでいる。
2. アプリが `hid_output` の権限を持つ。
3. アプリが画面に出ている。
4. PC が本体を列挙済みである。

- **表示**：送れる間（lease がある間）は、status bar に橙の「PC」を出す。設定 > USB にも「いま、アプリが PC に入力を送っています」と出す。theme では消せない。
- **lease が終わるとき**：別のアプリが前に出たとき、ケーブルが抜けたとき、モードが変わったとき、アプリが閉じたときに終わる。それ以後の送信は `GIII_ERR_DENIED` になる。
- **アプリにできないこと**：モードの変更、stack の再初期化、descriptor の指定はできない。
- **MIDI**：送れるのは、channel message、system common（F1・F2・F3・F6）、real time である。SysEx と未定義の status は拒否する。

## 外付けの機器（HOST）

1. **給電を確かめる**：外部の VBUS（PC・充電器）が来ているときは、HOST に入らない。「抜いてから、OTG アダプタで機器をつないでください」と出す。
2. **機器を受け入れる**：機器をつなぐと、host task が enumerate する。HID であれば、report descriptor も読む。そのうえで OS が次のように判断する。
   - **HID**：入力 router の `USB_HID` 機器になる。アプリは USB を意識せずに、ボタンと軸のイベントを受け取る（#13 の再割り当てもそのまま効く）。
   - **電流**：`bMaxPower` が 500 mA（設計値）を超える機器には、給電しない。
   - **ほかの class**：「USB class 0x0E (video) has no driver on this OS」のような、名前つきの `GIII_ERR_UNSUPPORTED` を返す。対象は、audio（MIDI 入力）、mass storage、hub などである。後で provider が受け持てるよう、エラーとして区別しておく。
3. **取り違え**：HOST の間はポートに本体の 5 V が出ているので、PMIC の VBUS 検出では PC の接続を見分けられない。この取り違えは、HOST に入る前の検査で防ぐ。portable な状態機械は、検出できた場合に 5 V を即座に切る（`giii_usb_otg_vbus`）。実機の回路での確認は、`hw.usb.otg-power` で行う。

## 互換表（実機での確認待ち）

| 相手 | モード | 状態 |
|---|---|---|
| Windows 11 / macOS 14 / Ubuntu 24.04 の HID ゲームパッド | controller | 未確認（`hw.usb.otg-controller`） |
| 同じ PC の DAW・MIDI モニター | midi | 未確認（`hw.usb.otg-midi`） |
| 有線 USB ゲームパッド（XInput 以外の HID）、USB キーボード | host | 未確認（`hw.usb.otg-host`） |
| XInput 専用のコントローラー、hub、mass storage、MIDI キーボード | host | 不対応（名前つきのエラー） |

## サンプル（`examples/lua`）

| サンプル | 内容 |
|---|---|
| `usb_pad` | 画面の D-pad と ABXY・START を、PC の USB ゲームパッドとして送る |
| `usb_midi` | 8 つのパッドで、ノートを送る。画面を離れると、押していた音を止める |
| `usb_input` | 外付けのコントローラー・キーボードから来た入力を表示する（USB のコードは不要） |

## 試験の状況

- **host**（`tests/host/test_usb_otg.c`）：
  - 各モードの計画と、全 class 同時の拒否、周期帯域の上限
  - firmware と同じ形の descriptor 3 種の検査と、壊れた descriptor 5 種の拒否
  - 切り替え（待つ・拒まれる・時間切れ・stack の失敗、どれも CHARGE に落ちる）
  - HOST の取り違え・電流超過・不対応 class
  - lease（権限・画面・モード・PC の列挙・前面の交代・抜去・モード変更）
  - 自前の HID descriptor を OS の HID parser で読む往復
  - MIDI の符号化と拒否
  - 設定 > USB の操作と表示
- **Lua**（`tests/host/test_lua.c`）：`giii.usb` の binding、サンプル 3 本の実行。
- **fuzz**（`tests/fuzz/fuzz_usbdesc.c`）：descriptor と MIDI packet。手元で 60 秒、1350 万件を試した（未定義の real time byte を受け入れていた誤りを見つけて直した）。
- **firmware**：3 つの profile で build を確かめた（release は TinyUSB の HID・MIDI と host を含む）。QEMU で起動を確かめた。
- **実機**：未実施（`hw.usb.otg-*`）。

## hardware

`tests/hardware/registry.json` の `hw.usb.otg-*` を参照する。
