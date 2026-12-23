# PC simulator (#27)

`cmake -S . -B build/host -G Ninja && cmake --build build/host --target giii_sim`
で軽量な PC backend を作る。GUI、ESP-IDF、Docker は不要。
`giii sim PROJECT`、`giii sim PROJECT/dist/pkg`、`giii sim app.giii` は、
本体と同じ Lua source bundle / WASM artifact を本体と同じ runtime で実行する。
署名済み package は署名・hash・path を検証してから一時 directory に展開する。
manifest の app ID、permissions、memory_request を使い、save は app ID ごとに分ける。

```
giii sim app.giii --frames 120 --step-us 16667 --seed 42 --screen screen.ppm --profile
giii sim PROJECT --replay events.txt --sensors sensors.txt --camera frame.rgb565 --mic mic.pcm
```

- 時計は frame ごとに `step-us` だけ進む。event replay は記録の timestamp を渡す。
  同じ seed は Lua `math.random` を同じ初期状態にする。アプリ独自の WASM PRNG は
  アプリが seed を管理する。PC の実時間は入力にしない。
- replay は timestamp 順の `t_us type a b handle` を 1 行ずつ書く。
  type は公開 event 番号（例: INPUT=65）。a/b/handle は ABI と同じ整数。
- sensor recording は `t_us sensor v0 v1 v2 v3`。sensor は accel=1、gyro=2、
  mag=3、light=4、proximity=5、orientation=6。最新の sample を返し、
  `GIII_SF_SIMULATED` を付ける。記録前の read は AGAIN。
- camera recording は 320×240 の little-endian RGB565 frame 1 枚（153600 bytes）。
  320×240 RGB565 の open/copy と frame event を提供する。mic は little-endian
  signed PCM16 の録音を順に読み、audio は PCM16 の出力を保存する。
  音声ファイルには WAV header は付かない。
- `--storage DIR` は既存の POSIX/save backend を使い、再実行しても save を残す。
  `--screen PATH` は最終 RGB565 surface を PPM（P6）で保存する。

`--memory BYTES` は manifest の app memory budget を上書きする。
`--fault-frame N` は指定 frame で supervisor fault を注入して非 0 で終了する。
`--profile` は runtime event 数、memory peak、simulated time を表示する。
Lua/WASM の停止・trap・予算不足は成功扱いにしない。

PC 速度は実機性能を保証しない。ここで frame-time、電力、入力遅延、実機の
DMA・I2S・sensor timing を評価しない。network/BLE、USB、external bus はこの backend
では未提供。実機の確認は `tests/hardware/registry.json` の項目で行う。
native は project source の PC 再ビルド経路を使い、Xtensa ELF を実行しない。
native source backend の提供 API と制限は SDK 文書を参照する。
