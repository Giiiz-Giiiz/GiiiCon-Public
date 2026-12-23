# センサー（#16）

`components/giii_sensor` は、CoreS3 の BMI270（加速度・角速度。BMM150 磁気センサーを aux bus の先に持つ）と LTR-553ALS（照度・近接）を、1 つの service（`giii.sensor`）として公開する。

## 値・単位・座標系

| sensor | 単位 | 備考 |
|---|---|---|
| ACCEL | m/s² | 静止して上を向いているとき z = +9.81 |
| GYRO | rad/s | |
| MAG | µT | BMM150 の trim を使う Bosch の float 補償 |
| LIGHT | lux | LTR-553 の 2 channel 式（gain 1、積分 100 ms） |
| PROXIMITY | count（0..2047）、v[1] = 飽和 | 近い・遠いは event で通知する |
| ORIENTATION | quaternion（w, x, y, z） | 交換できる fusion provider（既定は Mahony） |

- **device frame**：x は右、y は自然な横向きでの画面の上、z は画面から手前（Android と同じ向き）。chip の取り付け向きは基板ごとの axis map（`giii_sensors_axis_map`）で変換する。CoreS3 での実際の向きは実機で確かめる。
- **screen frame**：購読時に `GIII_SUB_SCREEN_FRAME` を付けると、画面の回転（#13 と同じ定義。r は時計回りの 1/4 回転の数）に合わせて x と y を回転して渡す。
- **sample の内容**：各 sample には次が付く。
  - `t_us`（取得時刻）
  - `missed`（この購読者に届かなかった数）
  - `quality`：GOOD、LOW、UNRELIABLE、UNAVAILABLE
  - flag：RAW（未校正）、SIMULATED（再生や simulator の入力）、SCREEN
- `GIII_SUB_RAW` で購読すると、校正前の値を受け取れる。独自の処理をしたいアプリ向けである。

## 購読と rate

- **rate の決め方**：アプリは希望の rate で購読する。service は sensor ごとに次のうち最大の値を、I2C の負荷と電力を考えた上限で切って sensor を動かす。
  - 全購読者の希望 rate
  - OS の機能が必要とする rate：shake／tilt の検出は加速度 50 Hz、近接 event は 10 Hz、auto-brightness は照度 2 Hz
- **配送**：各購読者には、その希望に合わせて間引いて渡す。`giii_sensors_actual_hz()` で、実際に届く rate が分かる。アプリが自分で polling することはない。
- **sensor の起動と停止**：同じ sensor を後から購読しても、初期化し直さない。購読がなくなった sensor は止める（アプリの終了時も同じ）。
- **ORIENTATION**：購読すると加速度と角速度を動かし、磁気は最大 25 Hz で動かす。磁気が新しく信頼できる値のときだけ fusion に使う。使えないとき yaw は drift するので、quality を LOW にする。
- **欠測**：時刻の間隔が 1.5 周期を超えたら欠測として数え、次の sample の `missed` で伝える。

## 品質と障害

- **異常値**：物理的にありえない値（16 g を超える加速度、約 2600 dps を超える角速度、NaN など）は捨て、アプリには渡さない。捨てた数は `dropped_abnormal` に数える。
- **磁気の quality**：
  - 地磁気の範囲（15〜100 µT）を外れたら UNRELIABLE。
  - 未校正なら LOW。CoreS3 の筐体には磁石があるので、校正しない方位は粗い。
  - 校正して範囲内なら GOOD。
  - ソフトの校正で磁石の影響を必ず取り除けるとは約束しない。正確な方位が必要なアプリは、quality を見て代わりの手段に切り替える。
- **driver の失敗**（I2C timeout など）：
  1. 購読者に UNAVAILABLE の sample を 1 回だけ送る。
  2. sensor を止める。
  3. 5 s ごとに `giii_sensors_tick` が再起動を試す。
- **event**：
  - `SHAKE`：1 g からのずれが 1.5 g を超える peak が 800 ms 以内に 3 回。cooldown は 1 s。
  - `TILT`：left／right／forward／back／level。入るのは 25°、戻るのは 15°（hysteresis）。screen frame で判定する。
  - `FACE_DOWN`／`FACE_UP`
  - `PROX_NEAR`／`PROX_FAR`：閾値は所有者が `giii_sensors_proximity_thresholds` で環境に合わせて変えられる。

## auto-brightness

同じ照度 sample から、OS の自動輝度とアプリの照度利用の両方をまかなう。

- 曲線は対数で、5 lux から 2000 lux を backlight 20 から 255 に対応させる。
- 平滑化した上で、3 段階以上の変化があったときだけ反映する。
- 画面が active のときだけ backlight を動かす。

照度の換算を実機で確かめるまで、firmware の既定は off にしている。

## 校正

- **wizard**（`giii_wizard_*`）：
  - gyro：静止を判定して bias を求める。動いたら最初からやり直す。
  - accel：6 面それぞれの平均から offset と scale を求める。同じ面を 2 回測らず、「次の面へ」と案内する。
  - mag：8 つの octant をすべて通るまで回してもらい、hard-iron の中心と軸ごとの scale を求める。半径が地磁気の範囲を外れたら quality を LOW にする。
- **校正 record**：
  - 個体 ID（eFuse MAC）、作成時刻、版を持ち、CRC 付きで保存する。
  - 別の個体の record は `GIII_ERR_INCOMPATIBLE` として読まない。
  - ありえない scale（0.5..2 の外）は適用しない。
- **共有 profile との関係**：校正値は `device_specific` で、共有 profile（#24）には `giii_calib_exportable(…, false)` が示すとおり既定では含めない。

## 記録と再生、simulator

`giii_sensor_rec_append()` は、driver から入った sample（chip 軸の値）を 26 B ずつ記録する。`giii_sensor_replay()` はそれを時刻をずらして service に流し込み、SIMULATED として扱う。こうしてホストでアプリの処理を再現できる（host test で shake の再現を確認済み）。PC の simulator（#27）も同じ入口を使う。

## Bosch のマイクロコード

BMI270 は起動時に 8 KB の設定マイクロコードを読み込む必要がある。

- Bosch Sensortec の BMI270_SensorAPI v2.113.0（`41129fc`、BSD-3-Clause）を `third_party/bosch_bmi270` に**改変せず**置いた。hash は `giii pins` が確認する。
- build 時に `bmi270_blob.cmake` が `bmi270_config_file[]` だけを取り出す。Bosch の driver code 自体は compile しない。
- ledger に記載済み。

## Firmware 統合

- boot 時に BMI270 の初期化（マイクロコード、INTERNAL_STATUS の確認）、BMM150（aux の manual mode、trim の読み出し）、LTR-553 を行う。
- 10 ms の OS loop で、動いている sensor だけを読む。そのため加速度と角速度は 100 Hz が上限になる。FIFO を読むようにすれば上げられる。
- 読み出しに失敗すると fault を出し、再試行する。
- アプリへの配送は、SDK（#27）ができるまで `GIII_EVT_SENSOR` を仮に使う。
- boot 計測スイートの `sensor.imu`：QEMU には sensor がないので fail になり、許容失敗に入れている。

## 試験の状況

- host：`tests/host/test_sensor.c`。次を確認している。
  - BMI270：ID、マイクロコードの転送と結果、ODR と電源 bit、scale、aux
  - BMM150：補償の性質と overflow
  - LTR-553：ID、lux 式、近接の飽和
  - rate の集約、間引き、欠測、購読の停止
  - axis map、校正、raw、screen frame、異常値の破棄、磁気の quality と方位
  - 障害の通知と再試行
  - shake／tilt（hysteresis）／face、近接、auto-brightness
  - 姿勢の推定（1 rad/s の回転が 1 s で yaw 約 1 rad）
  - 3 種の wizard、校正 record（別個体、破損、export）
  - 記録と再生
- QEMU：起動と、sensor がないときの扱い。

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`hw.sensor.*`）。

- 軸の向き（axis map）、BMI270 の初期化手順、aux 経由の BMM150、LTR-553 の lux
- 磁石があるときとないときの方位の精度
- 傾けて操作するゲーム、shake、近接、auto-brightness のデモ（SDK #27 の後）
