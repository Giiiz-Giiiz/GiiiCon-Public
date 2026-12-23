# ADR-013: USB OTG のモードと、アプリからの USB 出力

- 状態: Accepted（暫定。実機での確認の後に見直す）
- 日付: 2026-10-06
- 関連 Issue: #21（#20 の経路の上に作る）

## 背景

#21 では、USB-C を PC とのファイル転送（#20）だけでなく、次の用途にも使いたい。

- 本体を PC のゲームパッド・MIDI 機器にする
- 外付けのコントローラーをつなぐ

ただし、ESP32-S3 の USB-C は次のような制約を持つ。

- **PHY**：PHY は 1 つで、USB-Serial/JTAG と OTG を同時には動かせない（ADR-008）。
- **endpoint**：OTG controller は、EP0 のほかに 6 本の endpoint を持つ。同時に使える IN endpoint は EP0 を含めて 5 本までである。
- **給電**：CoreS3 Lite は、AW9523B の USB_OTG_EN でポートに 5 V を出せる。電流の上限と、逆流防止の回路は、実機でまだ測っていない。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| すべての class を常に composite で列挙 | 切り替えが要らない | endpoint が足りない（CDC＋MSC＋HID＋MIDI で IN 5 本、計 8 本）。PC に常に入力機器として見え、つないだだけで入力が送られうる |
| アプリが class と descriptor を決める | 自由度が高い | 一般アプリが USB stack を再初期化できる抜け道になる。descriptor の誤りで列挙が壊れる |
| **OS がモードを持ち、所有者が選ぶ（採用）** | 一度に列挙するのは 2 機能まで。descriptor は起動時に検査済み。入力を送れるのは、所有者が選んだモードの中で、許可を持ち画面にあるアプリだけ | 切り替えると再列挙になり、PC 側では機器が抜き差しされたように見える |

## 決定

- **モード**：モードは CHARGE、SYNC（CDC＋MSC）、CONTROLLER（CDC＋HID）、MIDI（CDC＋MIDI）、HOST の 5 つである。1 つの状態機械（`giii/usb/otg.h`）が管理する。
- **切り替えの手順**：
  1. 今のモードの利用を止める（MSC の export、転送、アプリの lease）。
  2. stack と 5 V を設定する。
  3. 失敗したら CHARGE に落とす（何も列挙せず、5 V も出さない）。
- **descriptor の検査**：configuration descriptor は、起動時に `giii_usb_desc_check` で検査する（endpoint 数、IN の本数、周期転送の帯域、重複、長さ）。通らないモードは出さない。
- **アプリの USB 出力**：アプリは USB を設定できない。できるのは HID・MIDI の出力 lease を求めることだけで、条件は次の 3 つである。
  - `hid_output` の権限がある。
  - 画面に出ている。
  - 所有者がそのモードを選んでいる。
  lease は、画面を離れたとき、ケーブルが抜けたとき、モードが変わったときに終わる。lease がある間、status bar に「PC」を出す（theme では消せない）。
- **HOST モード**：外部から VBUS が来ているとき（PC・充電器）は、HOST に入らない。外部の機器は次のように扱う。
  - 対応する class（HID）だけを使う。
  - 予算（設計値 500 mA）を超える機器には、給電しない。
  - 不対応の class は、名前つきの `GIII_ERR_UNSUPPORTED` を返す。これは、後で provider が受け持てる形のエラーである。
- **build ごとの違い**：OTG のモードは、TinyUSB の build（release）でだけ使える。development・hardware-test は USB-Serial/JTAG を console に使うので、モードの選択はない。

## 影響

- **アプリの API**：`giii.usb`（Lua）を足す：`mode`、`open`、`close`、`pad`、`keys`、`midi`。
- **WASM**：WASM の binding はまだない。
- **HOST モード**：HOST モードの間、本体自身の 5 V がポートに出る。そのため、PMIC の VBUS 検出で PC の接続を見分けられない。この取り違えは、HOST に入る前の検査で防ぐ。実機の回路での確認は `hw.usb.otg-power` で行う。
- **まだないもの**：
  - USB MIDI の入力（外部機器から）
  - 外部の mass storage
  - SD 全体の export
  これらは、能力として公開する前に、帯域と CPU を実測する。

## 証跡

- host：`tests/host/test_usb_otg.c`（descriptor、状態機械、lease、HID の往復、MIDI、shell）
- fuzz：`tests/fuzz/fuzz_usbdesc.c`
- 実機：未実施（`hw.usb.otg-*`）
