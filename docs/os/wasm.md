# WASM アプリ（#9）

OS を焼き直さずに配布できるアプリの、標準の実行形式。パッケージの manifest で `"runtime": "wasm"` と書き、`entry` に `.wasm` を指定する。

実行系は WAMR 2.4.5 の fast interpreter である。選んだ理由は [ADR-010](../adr/ADR-010-wasm-runtime.md) に書いた。

| 部品 | 場所 |
|---|---|
| runtime adapter | `components/giii_wasm`（`runtime.h`、`runtime.c`） |
| WAMR の build 設定 | `components/wamr/wamr.cmake`（host と device で共通）、`thread_shim_esp.c` |
| WAMR 本体 | `third_party/wamr`（変更していない subset） |
| C/C++ SDK | `sdk/wasm/include/giii_wasm.h`（header only） |
| Rust SDK | `sdk/rust/giii`（`no_std`） |
| sample | `examples/wasm/puzzle.c`（パズル）、`beeper.c`（センサーと音声）、`rust-beeper/`（Rust） |
| 試験用 module | `tests/fixtures/wasm`（`build.sh` で作り直す。出力は commit してある） |
| firmware 側 | `firmware/main/wasm_glue.c`（compositor、音声、カメラにつなぐ） |

## build

```
clang --target=wasm32 -O2 -nostdlib -Wl,--no-entry -Wl,--export-if-defined=giii_event \
      -Wl,--export-if-defined=giii_start -Wl,-z,stack-size=8192 -Wl,--max-memory=262144 \
      -I sdk/wasm/include app.c -o app.wasm
cd examples/wasm/rust-beeper && cargo build --release     # rustup target add wasm32-unknown-unknown
giii pack my-app/ --out my-app.giii --key me.pem         # manifest: runtime "wasm", entry "app.wasm"
```

## lifecycle

各アプリは、自分専用の instance、linear memory、exec env、handle 表、メモリの予算を持つ。

| supervisor | WASM |
|---|---|
| create | 検査 → load → instantiate（linear memory の上限は、module の max と予算の小さい方） |
| START | `giii_start()`（あれば）。0 以外を返すと、それを終了 code として止める |
| event（FOREGROUND、TICK、INPUT、SENSOR、STOP…） | `giii_event(type, a, b, handle, t_us)`。0 以外を返すと、アプリの致命的なエラーとして FAILED にする |
| interrupt | `wasm_runtime_terminate`（次の命令の検査で止まる） |
| destroy | handle（sprite、PCM、カメラ）をすべて閉じる → instance と module を解放 → 画面の layer を外す |

## 起動前の検査

- **大きさ**：module は 2 MB まで（`max_module`）。
- **import**：`giii` module の関数だけを受け付ける。名前と signature は ABI v1 と完全に一致しなければならない。
  - 関数以外の import（memory、table、global）は拒否する。
  - WASI など、ほかの module からの import も拒否する。
- **export**：`memory` と `giii_event`（`(i32,i32,i32,i32,i64)->i32`）が必須である。
- **WAMR の loader が拒否するもの**：壊れた module、この build にない機能（SIMD、threads、reference types など）。

## ABI v1（import module `giii`）

| 関数 | 内容 |
|---|---|
| `abi_version() -> i32` | 1 |
| `log(level, ptr, len)` | 256 byte まで。console に出す。開発者セッションでは `giii usb logs` にも流れる |
| `time_us() -> i64` | 単調増加する時刻 |
| `feature(ptr, len) -> i32` | 0 は使える、1 はあるが使えない、2 は機種にない。代わりの経路はアプリが選ぶ |
| `exit(code)` | その場で止める（0 は正常終了） |
| `gfx_size(which)` | 画面の幅と高さ |
| `gfx_submit(cmds, len, sprites, n) -> i32` | 描画 command の batch を 1 回で渡す（[cmd.h](../../components/giii_gfx/include/giii/gfx/cmd.h)）。sprite は handle の表で参照する |
| `sprite_create(w, h, rgb565, len) -> handle`、`sprite_destroy` | host 側の sprite。最大 256×256。メモリはアプリの予算から払う |
| `pcm_open(rate, ch) -> handle`、`pcm_write(h, ptr, frames) -> accepted`、`pcm_close` | PCM の block。1 回に 4096 frame まで |
| `cam_open(w, h, fmt, fps) -> handle`、`cam_copy(h, frame, req) -> bytes`、`cam_release`、`cam_close` | カメラの frame から、検証済みの矩形をアプリのメモリに copy する（#15） |

### 検査

- **pointer**：host call が受け取る pointer と長さは、すべて linear memory の範囲で検査する（overflow も含む）。範囲を外れたら、アプリはその場で trap し、FAILED になる。host が範囲の外を読み書きすることはない。
- **handle**：handle は型、持ち主、generation で検査する。偽の handle、解放済みの handle、別の型の handle（たとえば sprite を PCM として使う）は、エラーの code を返す。
- **大きさ**：大きすぎる sprite、長さの合わない buffer、多すぎる frame は `GIII_ERR_INVALID_ARG` にする。
- **非同期で戻ってくるもの**：カメラの frame はカメラ service が貸し出し、期限が来れば回収する（#15）。アプリが止まったら、その持ち主あての event は届かない。

## 中断とメモリ

- **無限ループ**：event 1 回ごとに命令の予算（既定 400 万命令。`fuel_per_event`）がある。超えると `instruction limit exceeded` で trap する。supervisor は reason `GIII_ERR_TIMEOUT` でアプリを FAILED にし、shell に戻す。
- **再帰**：WASM の stack（16 KB）が尽きると、`wasm operand stack overflow` で trap する。
- **memory.grow**：WAMR が確保するもの（module、instance、linear memory、grow、sprite）は、すべてそのアプリの supervisor の予算に計上する。予算を超える grow は -1 を返し、アプリは動き続ける。OS の heap が枯れることはない。
- **リーク**：アプリが止まると、計上したメモリは 0 に戻る（host test の `last_exit.mem_bytes == 0`）。開いたままのカメラと PCM も閉じる。
- **統計（`giii_wasm_stats`）**：開発 CLI と USB のログに渡す。
  - event の数、event ごとの最大時間、合計の実行時間
  - host call の数と時間
  - メモリの使用量と peak
  - trap の数
  - 最後の trap の内容と call stack（name section があれば関数名付き）

## 試験の状況

- **host（`tests/host/test_wasm.c`）**：supervisor は本物を使い、host の機能だけを test double にしている。
  - **起動前の拒否**：未登録の import、WASI、signature の違い、`giii_event` がない、memory の import、SIMD、壊れた module、大きすぎる module
  - **パズル**：描画が画面に届く。タッチで盤面が動く。止めると予算と handle が 0 に戻る。
  - **beeper**：IMU がないので touch に切り替える。PCM の出入りを確かめる。
  - **Rust 版 beeper**：C 版と同じ動作をする。
  - **悪意のある module**：
    - 範囲外の pointer と、範囲を越える長さ：trap する
    - 偽の handle、解放済みの handle、型違いの handle：エラーの code を返す
    - 大きすぎる sprite：拒否する
    - 巨大な grow：-1 を返す
    - 予算の枯渇：拒否される
  - **止まらない code**：無限ループ（TIMEOUT）、再帰（stack overflow と call stack）、`exit(3)`
  - **カメラ**：開いたままのカメラが、アプリの FAILED で閉じられる。
  - **boot 用の自己試験 module**：88 KB に収まる。
- **QEMU（hardware-test）**：boot suite が、同じ `selftest.wasm` を xtensa で検査し、起動して、busy loop を予算で止める（`wasm.start` と `wasm.runaway_stopped` が pass）。
  - QEMU で止めるまでに約 0.1 秒かかった。これは emulator の速さなので、実機の値ではない。

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`hw.wasm.*`）。

- パズルと beeper：フレーム時間の分布、メモリ、入力の遅延
- 命令の予算と、停止するまでの時間の関係（停止 SLO の値に合わせる）
- PSRAM 上の linear memory の速さ
- カメラ、マイク、ネットワークの lease の回収
- AOT の評価（別の ADR）

## 追加サービス

SDK 0.2.1 の ABI v1 は `mic_open/read/close`、`sensor_open/read/close`、`save_write/read/remove` を追加する。C と Rust の signature を ABI check が照合する。mic は int16 LE の sample 数（1 回 4096 まで）を返す。mode は MIC1=1、MIC2=2、BOTH=3、MONO=4。

sensor は service と同じ kind 1〜6、Hz を受け取る。read は 32-byte layout（sensor/quality/flags/reserved 各 u8、missed u32、t_us i64、v[4] f32）へ書く。値の単位・軸は [sensors](sensors.md) と同じ。サンプルがまだないと AGAIN。save slot は小文字英数字・`_`・`-` の 1〜24 字、64 KB まで。read は byte 数、write/remove は 0 または負の error。各 buffer は linear memory の範囲を検査し、unaligned 出力も安全に copy する。終了・trap で subscription と capture lease を閉じる。firmware build と実機試験は未検証。

`usb_open/close/send/mode` は既存 Lua と同じ USB lease・送信 broker、`bus_open/i2c/close` は所有者と宣言アドレスを検査する I2C broker、`device_read` は論理 device の一覧を公開する。wire layout は C/Rust SDK の型を参照する。USB は所有者のモードと本体の権限を要し、外部 bus は `external_bus` 権限が必要。終了時に lease を解放する。GPIO/UART/provider 登録は API Gap 台帳に残る。
