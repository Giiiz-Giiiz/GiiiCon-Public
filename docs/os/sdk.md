# SDK と PC simulator（#27）

公開 SDK は 0.2.1、WASM/Lua ABI は 1。OS のソースを編集せずに制作する。

## 制作から USB 起動まで

```sh
uv run --project tools giii new /tmp/my-app --template lua --id dev.example.my-app
uv run --project tools giii lint /tmp/my-app
uv run --project tools giii build /tmp/my-app
uv run --project tools giii sim /tmp/my-app --seed 42 --frames 60 --screen /tmp/my-app.ppm
uv run --project tools giii install /tmp/my-app/dist/my-app.giii --port /dev/ttyACM0
uv run --project tools giii run dev.example.my-app --port /dev/ttyACM0
uv run --project tools giii logs --port /dev/ttyACM0
```

`giii install/run/logs` は既存 `giii usb` client を使う。同じ publisher の更新は既存 USB の信頼・確認規則に従う。`giii sign package.giii --key publisher.pem --out signed.giii` は検証した package を再署名する。鍵は package に入れない。

`giii new` の template は `lua`、`wasm-c`、`wasm-rust`、`native`、`theme`、`profile`、`widget`、`i2c-driver`。theme/profile は JSON と asset だけで制作し、firmware や C compiler を要求しない。`giii theme preview`、`giii profile lint/pack`、`giii hw lint` は専用 validator を再利用する。widget/I2C driver は Lua 公開 API の例である。`giii lint` は内部 header と非公開サービス symbol への直接依存を拒否する。

WASM C は wasm32 対応 clang と wasm-ld、Rust は `wasm32-unknown-unknown` target を必要とする。既存 compiler を `GIII_WASM_CC`、linker directory を `GIII_WASM_LD_DIR` で選べる。Rust SDK は `no_std`。native の device build は ESP32-S3 toolchain と Native Trust を要する。`giii sim <native-project>` は source を PC compiler で再buildし、template の直接描画・PCM・単調時計を動かす。native source backend には sensor/storage/camera/mic provider がなく、対応しない公開関数は link error として表示する。PC での libc・ポインタと隔離限界は実機の予算・Native Trust の検査と異なる。Xtensa ELF を PC でそのまま実行することはできない。

## Simulator

host backend を一度 build する。

```sh
cmake -S . -B build/host -G Ninja
cmake --build build/host
```

`giii sim` は Lua source を device と同じ GLB1 bundle にし、WASM は同じ `.wasm` を変更せずに実際の runtime へ渡す。画面は 320×240 RGB565 canvas、`--screen` は PPM。`--audio` は int16 LE PCM 出力、storage は `--storage` directory の世代付き・断電回復可能な save slot。時計は `--step-us` 単位で進め、Lua PRNG は `--seed` で固定する。

`--replay` の各行は `t_us type a b handle`。`--sensors` の各行は `t_us sensor v0 v1 v2 v3`（service と同じ単位・座標、simulated flag）。`--mic` は int16 LE PCM 入力。`--camera` は 320×240 RGB565 の記録 frame。記録 replay の詳細は [simulator](simulator.md) を参照する。実カメラ・センサーへのアクセスを模擬入力と混同しない。実機の pin、帯域、同時動作、電力、停止 SLO は測れない。**PC の速度は実機性能を保証しない**。この注意は毎回 simulator の出力にも表示する。

`--memory` は app の VM 予算、`--fault-frame` は指定 frame の終了障害、`--profile` は runtime の event/host-call/メモリ peak 統計を表示する。これらも実機の時間測定の代わりにはならない。

API の absent/unavailable は feature discovery と負の `giii_err_t` で扱う。所有者が許可していないマイク・カメラは実機の broker が拒否する。セーブは app の slot に限定される。停止・trap 時は mic/sensor/PCM/camera handle と予算を回収する。background の許可と full-duplex の仲裁は [audio](audio.md)、[supervisor](supervisor.md)、[storage](storage.md) に従う。外部 bus は [hardware SDK](hardware-sdk.md)、native trust は [native](native.md) を参照する。

## 互換性と試験

[API 成熟度](api-maturity.md)の registry と manifest の revision 宣言を検査してから USB install を送る。旧 SDK の署名 package は `tests/fixtures/packages` に凍結し、旧 artifact の runtime 試験と不一致の拒否試験を維持する。公開 import は runtime/C/Rust の signature を `giii abi check` で照合する。既存の手書き binding もそのまま利用できる。

Mac host の検証と CI の Linux host 検証を区別する。Windows、ESP-IDF firmware build、CoreS3 Lite の実機導入・起動はこの作業では未検証。実機項目は hardware registry の `hw.sdk.*` に登録する。
