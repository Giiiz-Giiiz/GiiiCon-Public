# カメラ（#15）

`components/giii_camera` は、CoreS3 の GC0308（DVP 8 bit、0.3 MP）を、1 つの service（`giii.camera`）としてアプリに貸し出す。driver は vendor した esp32-camera v2.1.8 の一部（`third_party/esp32-camera`、Apache-2.0）。CoreS3 Lite などカメラのない機種では、service を作らない。

## 提供する mode

- **画素形式**：RGB565（little-endian。canvas（#12）と同じ）、GRAY8、YUV422（YUYV）。
- **JPEG**：GC0308 には JPEG 出力がない。そのため JPEG を指定すると、理由を付けて断る。圧縮したいときは、RGB565 で取って software で圧縮する。
- **frame size**：160×120、176×144、240×176、320×240、640×480 の 5 つ。`giii_camera_modes()` で一覧が分かる。
- **frame buffer**：PSRAM に 2〜4 枚取る。空き PSRAM の半分を超える要求は、必要な量と今使える量を示して断る（`GIII_ERR_NO_MEM`）。

### 負荷と offer 表

Wi-Fi の転送、録音、SD streaming と同時に使うと、DMA と PSRAM の帯域を取り合う。そこで「何と一緒なら、どの size と fps まで出すか」を表（offer 表）で持つ。表にない組み合わせは、開く前に `giii_camera_check()` が理由付きで断る。

| 同時に動いているもの | 上限 |
|---|---|
| なし | 640×480 10 fps、320×240 以下 15 fps |
| Wi-Fi、録音、SD のどれか 1 つ | 320×240 10 fps |
| 複数 | 160×120 15 fps |

- 表の値はすべて**設計値**（`measured = false`）である。実機で測った結果で置き換える（`hw.camera.offers`）。
- 負荷の flag は firmware が 10 ms ごとに更新する：socket が開いていれば Wi-Fi、マイクを使っていれば録音。SD は #21 で配線する。

## 権限と排他

- **権限**：`GIII_PERM_CAMERA` を持つアプリだけが開ける。
- **foreground**：開けるのは foreground のアプリだけである。background に回ると、capture を止めて `STOPPED` を送る。
- **排他**：同時に使えるのは 1 アプリだけである。他のアプリが使っているときは `GIII_ERR_BUSY` を返す。
- **indicator**：使っている間は、OS のカメラ indicator を点ける。今は log だけで、status bar への表示は #22 で行う。
- **終了と取り消し**：権限の取り消し、アプリの終了、crash のときは、supervisor の hook で capture を止め、貸している frame をすべて回収する。

## frame の貸し出し

- **copy しない**：frame は copy せず、id を付けて貸す（`GIII_CAM_EV_FRAME`）。
  - native や renderer は、`giii_camera_frame()` でその場で読める。
  - VM のアプリは、`giii_camera_copy()` で、検証済みの矩形を自分の memory に copy する。copy のとき RGB565 から GRAY8 に変換もできる。容量が足りなければ `GIII_ERR_OVERFLOW` を返す。
- **期限**：返却（`giii_camera_release()`）の期限は 500 ms である。過ぎた frame は OS が回収し、`EXPIRED` を送る。回収した frame の id は、`GIII_ERR_STALE_HANDLE` になる。
- **backpressure**：アプリが buffer を使い切っている間に来た frame は捨て、数える。次に渡せたとき、捨てた数を `DROPPED` で伝える。
- **driver 側**：capture task が esp32-camera から frame を受け取り、queue で OS task に渡す。OS task が遅れて queue が一杯のときは、その場で driver に返す。

## 画像処理

`giii_img_*`（`src/image.c`）は、host でも device でも同じ code で動く。

- **変換**：crop、nearest-neighbour の resize、90°単位の回転、gray 化
- **色の統計**：平均色、30°ごとの hue bucket、明るさ。色当てのような遊びに使う
- **保存**：24 bit の BMP 出力。codec なしで写真を保存できる
- **provider**：名前で引く処理の登録口。組み込みは `gray` だけ。顔検出などの重い処理は、native の provider として後から足せる。

## 記録と再生

- **形式**：`GCF1`（header は w、h、fmt、枚数。その後に raw frame が続く）。
- **用途**：host 試験と simulator では、録った frame を `giii_camrec_replay()` で service に流し込む。カメラがなくても、frame の流れ全体を試せる。

## Firmware 統合

- **driver**：esp32-camera は wrapper component の `components/esp32_camera` から build する。
  - sensor は GC0308 だけを有効にしている。
  - SCCB は HAL の I2C port 0 を共有する（新しい I2C driver）。
  - driver の task は core 1、受け渡し用の capture task は core 0 で動かす。
- **pin**：M5CoreS3 library（commit 625d80bd）の値を使う。
  - XCLK は module 側にあるので `-1`。
  - 実機での確認はまだしていない。
- **起動のタイミング**：boot 時には driver を起動しない。アプリが開いたときに初めて `esp_camera_init` する。閉じれば `esp_camera_deinit` する。
- **アプリへの配送**：SDK（#27）ができるまでは、仮に `GIII_EVT_USER + 2` を使う。
- **DIRAM**：camera を加えて DIRAM の残りが少なくなった。そこで、manifest parser の token、boot 計測スイートの pkgmgr、電源状態を heap に移した。hardware-test の static DIRAM は 115.5 KB／128 KB になった。

## 試験の状況

- **host**：`tests/host/test_camera.c` で次を確認している。
  - mode と offer 表、JPEG の拒否、memory の拒否
  - 権限、foreground、排他
  - 貸し出し、backpressure、期限切れの回収
  - background、取り消し、終了、sensor error による停止と回収
  - 画像処理：crop、resize、回転、gray、統計、BMP
  - 録った frame を再生して色当てゲームを動かす
- **QEMU**：起動だけ。QEMU にはカメラがないので、driver は動かない。

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`hw.camera.*`）。

- pin と SCCB の共有、GC0308 の初期化、RGB565 の byte 順
- 負荷の組み合わせごとの fps と frame 落ち（offer 表を実測値で置き換える）
- 撮影、保存、色当てのデモ（SDK #27 の後）
