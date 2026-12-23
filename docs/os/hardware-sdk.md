# 外部ハードの拡張 SDK（#26）

外付けのボタン、ダイヤル（エンコーダ）、センサーなどを、アプリの開発者と利用者が足せるようにする。

- **使える機器**：公式の Unit に限らず、利用者が選んだ機器を使える。
- **OS を作り直さない**：OS を作り直す必要はない。足すものは次の 3 つで、どれもパッケージ（#8）として USB や公式カタログで配れる。
  - アプリ
  - ドライバーのパッケージ
  - 機器の設定（hardware profile）

| 部品 | 場所 |
|---|---|
| Bus Broker、hardware.json の検査、エンコーダ、論理 device registry | `components/giii_bus`（portable） |
| 端末の結び付け（Port A の I2C、GPIO、Port C の UART、BUS_EN の 5 V、入力 router、probe） | `firmware/main/bus_glue.c` |
| アプリの API | `giii.bus`、`giii.devices`（Lua）、`sdk/lua/giii.lua` |
| PC の検査 | `giii hw lint`（`build/host/giii_hw_check`）、`sdk/schema/hardware.schema.json` |

## 端子（CoreS3 Lite）

一覧に出すのは、物理的に配線できる端子だけである。SoC の一般論で、全部の端子を「使える」と出すことはしない。

| 端子 | 機能 | ピン（GPIO） | 信号 | 5 V |
|---|---|---|---|---|
| Port A（赤） | I2C（専用の controller）または GPIO | SCL 1、SDA 2 | 3.3 V | あり（BUS_EN、共有） |
| Port B（黒） | GPIO | 1 = GPIO8、2 = GPIO9 | 3.3 V | あり（共有） |
| Port C（青） | UART（RX 18、TX 17）または GPIO | 1 = GPIO18、2 = GPIO17 | 3.3 V | あり（共有） |

- **一覧にないもの**：次のものは一覧になく、どの lease からも届かない。
  - 内部の I2C bus（PMIC AXP2101、IO エキスパンダ AW9523B、タッチ、RTC、IMU、カメラの SCCB）
  - Flash、PSRAM、LCD、SD、カメラ、I2S のピン
  - 試験：`tests/host/test_lua.c` の `test_external_bus` で、通常の VM（Lua）から確かめる。
- **hardware-test の build**：GPIO9（Port B のピン 2）を計測のマーカーに使う。そのため、この build では予約になる。
- **SPI**：Port に SPI はない。だから一覧にも出さない。
- **5 V（BUS_EN）**：
  - 3 つの Port と M-Bus で共有している。必要な lease があるときだけ入れる。
  - 予算は 500 mA（設計値で、未測定。`hw.bus.power`）。
  - 予算を超える要求は、`GIII_ERR_QUOTA` で拒否する。

## Bus Broker

```lua
local h = assert(giii.bus.open("A", {i2c = {0x23}, clock = 100000, timeout = 20, power = 1}))
local data = giii.bus.i2c(h, 0x23, "\16", 2)   -- 書いてから 2 バイト読む
local g = giii.bus.open("B", {gpio = {"in_pullup", "out"}})
giii.bus.write(g, 2, true); giii.bus.read(g, 1)
local u = giii.bus.open("C", {uart = 9600}); giii.bus.send(u, "AT\r\n"); giii.bus.recv(u, 64)
```

- **lease**：lease は、次のものを持つ。manifest に `external_bus` の権限が要る。
  - 端子
  - 機能
  - I2C のアドレス（1〜8 個。全アドレスの走査はできない）
  - clock（10 k〜400 kHz）
  - timeout（〜100 ms）
  - ピン
  - 5 V の電流
- **競合**：
  - 1 つの Port は、一度に 1 つの機能だけを持つ。
  - I2C は、アドレスが重ならなければ複数のアプリで共有できる。そのとき clock は、いちばん遅いものに合わせる。
  - 同じアドレスやピンは、`GIII_ERR_BUSY` で拒否する。
- **転送の上限**：
  - 1 回に 64 バイトまで。
  - 1 lease につき、毎秒 200 回まで（共有の bus を、1 つのアプリで埋めない）。
  - アドレスは lease のものだけである。
- **故障**：
  - clock stretching が timeout を超えたときや、bus が詰まったときは、bus を回復させる（`GIII_ERR_TIMEOUT`）。
  - NACK・timeout が 3 回続くと、lease は「gone」になる。理由が付き、以後は `GIII_ERR_UNAVAILABLE` を返す。閉じて開き直すと戻る。
  - OS が止まることはない。
- **解放**：次のとき、lease はすべて終わる（5 V も切る）。
  - アプリの終了・クラッシュ
  - sleep
  - OS の更新
  hotplug を検出できない bus（I2C・GPIO）では、抜いた機器は次の転送の失敗か、OS の probe（2 秒ごと）でわかる。

## hardware profile（hardware.json）

profile パッケージ（`type: "profile"`、#24）に `hardware.json` を入れて配る。

```json
{"schema": 1, "ports": {
  "A": {"use": "i2c", "clock_hz": 100000, "power": true, "devices": [
    {"name": "light", "address": 35, "driver": "dev.giiicon.drivers.bh1750", "ma": 1,
     "logic_mv": 3300}]},
  "B": {"use": "gpio", "inputs": [{"button": "A", "pin": 1, "pull": "up", "active": "low"}]},
  "C": {"use": "gpio", "inputs": [{"encoder": ["RIGHT", "LEFT"], "pins": [1, 2]}]}}}
```

- **適用の前に拒否するもの**：次のものは、端末と `giii hw lint` が同じ C の検査で拒否する。
  - ない端子
  - その端子にない機能
  - 1・2 以外のピン
  - 予約のピン
  - 同じピンの二重使用
  - 同じアドレスの機器
  - 3.3 V のピンに 5 V の信号（レベル変換が要る）
  - 5 V の予算超え
  - 入っていないドライバー
  - HOME への割り当て（HOME は電源キーのものである）
  - 未知の key
  - 新しい schema
- **適用**：ライブラリの詳細で「適用する」を押し、計画を見てから有効にする（#24 と同じ流れ）。
  - **ボタン・エンコーダ**：入力 router の `GPIO` 機器になる。どのアプリも、ほかのボタンと同じに受け取る。再割り当て（#13）も効く。
  - **I2C の機器**：OS が宣言されたアドレスだけを probe し、見つかれば device registry に `port.a.light` のように載せる。
  - **保存**：選んだ profile は保存し、起動のたびに適用する。
- **自動の識別**：自動で識別できる機器は、宣言されたアドレスへの ACK で見つける。識別できない汎用の機器（ボタン・エンコーダ）は、この profile で明示する。無制限の走査はしない。

## device registry と feature

- **一覧**：次のものを、1 つの一覧（`giii.devices.list()`）にする。
  - 内蔵の機器
  - 端子の機器
  - USB の機器：#21 の HOST でつないだ HID は `input.gamepad`・`input.keyboard` になる。
  - BLE の機器：BLE の HID は、その経路がつながれば同じ一覧に入る。
- **provider**：ドライバー（`external_bus` を持つアプリ）は `giii.devices.provide("sensor.light", "BH1750", "lx")` で feature を足し、`publish` で値を出す。
  - 内蔵の `input.*` や、すでにある feature の名乗りはできない。
  - provider が終わると、その feature は消える。
- **required**：manifest の `required_features` に書いた feature がないと、supervisor はアプリを起動しない（`bus_glue_feature`）。
- **optional**：アプリが `giii.devices.find()` で探し、なければ代わりの UI を出す。

## ドライバーのパッケージ

| 項目 | どこに書くか |
|---|---|
| 対応機器・protocol・アドレス | ドライバーのコード（`giii.bus.open`）と、hardware profile の `devices` |
| 必要なピン・電源 | hardware profile（`port`、`power`、`ma`、`logic_mv`） |
| ABI | `runtime`：`lua`（`giii.bus`）、`native-elf`（#11 の信頼水準。Native Trust が要る） |
| 権限 | `external_bus`（端子）。常駐するなら `background` |
| 設定 | アプリの `settings.json`（#24） |

`examples/lua/bh1750` は、BH1750 照度センサーのドライバーである。

- **何も変えない**：firmware は何も変えずに、`sensor.light` を足す。
- **別のアプリが使う**：`examples/lua/light_meter` は、それを optional に使う。センサーがないときは、手で動かすスライダーで起動する。

## 配線と電気的な安全

ソフトウェアだけで、電気的な安全を保証することはできない。次のことを守る。

1. **信号は 3.3 V**：5 V の信号の機器（多くの 5 V Arduino 用モジュール）を直接つないではならない。レベル変換回路（双方向の I2C 変換など）を入れる。hardware profile では `logic_mv` で宣言でき、3.6 V を超えるものは拒否する。
2. **5 V の電流**：Port の 5 V は、全部の Port と M-Bus で共有している。モーターや多数の LED は、外部電源から給電する。GND は共通にする。
3. **I2C の pull-up**：Port A の内部 pull-up は弱い。配線が長いときや、機器が多いときは、外付けの 4.7 kΩ（3.3 V へ）を使う。
4. **ボタン**：ボタンはピンと GND の間につなぎ、`"pull": "up"`、`"active": "low"` にする。外部から 3.3 V を超える電圧をかけない。
5. **端子の競合**：同じ Port を、I2C と GPIO で同時に使うことはできない。Port B のピン 2（GPIO9）は、hardware-test の build では使えない。

## サンプル

| サンプル | 内容 |
|---|---|
| `examples/hardware/ports-input` | Port B にボタン 2 つ（A・B）、Port C にエンコーダ（LEFT・RIGHT） |
| `examples/hardware/light-sensor` | Port A の BH1750（ドライバーへの依存つき） |
| `examples/lua/bh1750` | ドライバー：照度を読み、`sensor.light` を提供する。抜くと gone になり、2 秒ごとに開き直す |
| `examples/lua/light_meter` | optional な feature を使う。センサーがなくても代わりの UI で起動する |

```sh
giii hw lint examples/hardware/ports-input
giii pack examples/hardware/ports-input --out ports-input.giii
giii usb install ports-input.giii --port /dev/ttyACM0
```

## 試験の状況

- **host**（`tests/host/test_bus.c`）：
  - 端子の一覧と予約
  - 内部の bus の名前を拒否すること
  - 走査の禁止
  - アドレス・ピン・機能の競合
  - clock の合わせ方
  - 5 V の予算と、最初・最後の lease での BUS_EN
  - 転送の上限と rate
  - clock stretching・stuck bus からの回復
  - 応答なしの 3 回で gone になること
  - 全 lease の終了
  - GPIO・UART
  - hardware.json の受け入れと、13 種の拒否
  - エンコーダ（バウンス）
  - device registry
- **VM**（`tests/host/test_lua.c`）：Lua から、次のことを確かめる。
  - 内部 bus に届かないこと
  - lease 外のアドレスに届かないこと
  - 権限なしの拒否
  - 新しいセンサーを firmware の変更なしに読み、feature として提供できること
  - 終了で lease と feature が消えること
  - サンプル 2 本が起動すること
- **pytest**（`tests/tools/test_hardware_tools.py`）：サンプルが clean であること、負例 4 種、hardware-test の予約ピン、ドライバーの確認、schema、pack。
- **fuzz**（`tests/fuzz/fuzz_hwprofile.c`）：受け入れた profile が、端子・予約ピン・電圧・予算の中にあること。手元で 60 秒、490 万件を試した。
- **firmware**：3 つの profile で build し、QEMU で起動を確かめた。
- **実機**：未実施（`hw.bus.*`）。

## hardware

`tests/hardware/registry.json` の `hw.bus.*` を参照する。
