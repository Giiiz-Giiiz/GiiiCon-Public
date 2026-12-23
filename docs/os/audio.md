# 音声（#14）

`components/giii_audio` は、スピーカー経路（AW88298）とマイク経路（ES7210、マイク 2 本）を 1 つの service（`giii.audio`）として管理する。両者は I2S1 を共有する。

```
app ─ sample / stream ring / synth note ─▶ mixer ─▶ I2S TX ─▶ AW88298 ─▶ speaker
                                            ▲ (ducking, limit, ramp)
app ◀─ ring ◀─ capture (mic1 / mic2 / both / mono, 1..8 decimation) ◀─ I2S RX ◀─ ES7210 ◀─ mic ×2
```

## 出力

- **voice の種類**：
  - PCM stream：アプリが ring に書き込み、mixer が読む（SPSC、lock-free）。
  - メモリ上の sample：効果音や loop。
  - synth：square／saw／triangle／sine／noise と ADSR。周波数は mHz で指定する。
- **voice 数は固定しない**：負荷単位（sample／stream／synth が各 2、rate 変換が +1）を予算から割り当てる。`giii_audio_capacity()` で、あといくつ作れるかを交渉できる。上限を超えると `GIII_ERR_QUOTA` になる。
- **voice ごとの操作**：gain、fade、pan、mute、pause、fade 付き stop。
- **変換**：rate 変換は線形補間。stereo のソースは、mono スピーカーに出すときに平均する。
- **audio focus**：
  - `DUCK`：他のアプリを 25 % にする。
  - `EXCLUSIVE`：他のアプリを無音にする。
  - 切り替えは block 単位の ramp で行う。`ALARM` category は duck されない。
- **音量と保護**：
  - master volume の上に、設定で決める**上限**（`volume_limit_q15`）がある。アプリが音量を上げても上限は超えない。firmware の既定値は 26000（約 −2 dBFS）。実機でスピーカーの上限を測ってから決め直す。
  - 合算は int32 で行い、出力時に**飽和**させる（wrap-around しない）。飽和した数は `clipped` で数える。
  - **pop 対策**：出力の開始と停止で 10 ms の ramp をかける。最後のアプリ音が終わったら ramp down し、2 s 無音が続いたら amp（SPK_EN と AW88298）の電源を切る。
- **background**：background のアプリの voice は、`GIII_PERM_BACKGROUND` がなければ pause する。前面に戻ると再開する。
- **所有者の確認**：他のアプリの voice は操作できない（`GIII_ERR_DENIED`）。voice id には世代番号が入っているので、古い id は `STALE_HANDLE` になる。

## 入力（録音）

- 開くには `GIII_PERM_MICROPHONE` が必要。供給元は supervisor の権限で、supervisor がなければ常に拒否する。
- 選べる形式：
  - mode：mic 1、mic 2、両方（interleave）、mono（平均）
  - rate：hardware rate（48 kHz）を 1..8 で割った値（48k、24k、16k、12k、9.6k、8k、6k）
- 間引きは単純平均であり、本格的な anti-alias filter ではない。より良い filter は provider で追加する。
- **level meter**：mic ごとの peak と RMS（50 ms 窓）。`giii_level_dbfs100()` で dBFS に換算する。
- **timestamp**：client の最初の frame の時刻を `t0_us` に記録する。driver が落とした frame（RX DMA overflow）は `lost_frames`／`gaps` として全 client に通知し、位置がずれないようにする。app が読み遅れた分は `overrun_frames` に数える。
- **プライバシー**：録音が 1 つでもあれば indicator callback を ON にする。全部止まれば OFF にし、ADC の電源も落とす。
- **自動停止**：次のどの場合も、録音は残らない（host test で確認済み）。
  - 権限の失効（supervisor の revoke hook）
  - アプリの終了・異常終了（owner exit hook）
  - background への移行（`GIII_CAPTURE_BACKGROUND` を指定し、かつ background 権限がある場合を除く）
  - 画面消灯（`GIII_CAPTURE_SCREEN_OFF` を指定した場合を除く）
- 2 本のマイクを区別して取得できるが、**2 本あることを根拠に高精度な音源定位を保証はしない**。
- **echo cancellation の存在は仮定しない**：`formats.echo_cancel` は、echo-cancel provider が登録されたときだけ true になる。現在は登録されていない。

## 形式の照会

`giii_audio_formats()` が返すもの：

- 出力の rate／bit／channel
- 受け付けるソースの rate
- 録音の hardware rate と選べる rate
- マイク数
- `full_duplex`（設計上の対応）
- `full_duplex_measured`（**実機で記録するまで false**）
- `echo_cancel`

`giii_audio_check_format()` は、未対応の組合せを理由付きで返す（16 bit 以外、3 channel 以上、48 kHz を割り切れない録音 rate など）。

## Provider

decoder／resampler／VAD／effect／echo-cancel は、名前で登録する provider である。各 provider は `native`（native service として実行するか）と `realtime_safe`（I2S task で実行してよいか）を宣言する。組み込みの provider は次の 3 つ。

- `pcm-wav`：RIFF／PCM16、1–2 ch、4–96 kHz。WAVE_FORMAT_EXTENSIBLE、8 bit、整列していない data は拒否する。I2S task では実行しない。
- `resample-linear`
- `vad-energy`：RMS の閾値と hangover で判定する。

全形式を常駐で decode することはしない。圧縮形式は、必要になった provider として追加する。

## Real-time 経路

- I2S task（core 1、高優先度）の処理：
  1. `giii_audio_render()` で 256 frame を描く
  2. TX に書く
  3. RX を読む
  4. `giii_audio_capture_feed()` に渡す
- この経路が触るのは、service が持つメモリと ring だけである。SD、network、VM の GC を待たない。
- stream の供給が間に合わなかった場合は無音を出し、`underruns` に数える。待たない。
- OS task は voice の変更時に短く mutex を取る。電源の切り替え（I2C）は `giii_audio_tick()` で OS task が行い、I2S task からは行わない。
- TX と RX は `i2s_new_channel(&cfg, &tx, &rx)` で**同時に**作り、同じ clock 設定で初期化する。speaker と mic のライブラリが互いの設定を上書きする問題を、構造で避けるためである。設定は 48 kHz、16 bit、stereo slot、MCLK 256 fs。

## Codec

register の手順は M5Unified（fd40d58b、MIT）に従う（`giii/audio/codecs.h`）。

- **AW88298**（0x36、16 bit big-endian）：boost off、I2S on、rate 表（0x06）、volume。
- **ES7210**（0x40）：reset、clock、HPF、16 bit I2S、MIC1／2 の bias と gain（0x1B）、MIC3／4 は power down。

power down の値は datasheet の register map による（未確認）。AW88298 の 0x0C の意味（M5Unified では「volume」）はまだ確かめていないので、音量は digital（master と上限）で扱う。

## 試験の状況

- host：`tests/host/test_audio.c`。次を確認している。
  - ring の wrap／overrun
  - sample の完全再生と stale id
  - 24 → 48 kHz の補間と stereo の分離、pan
  - 各波形の周波数（零交差）、ADSR、pluck
  - fade／stop／mute、owner 単位の回収
  - ducking／exclusive／alarm、上限、飽和（wrap しない）
  - ramp の単調性と idle
  - 予算、stream の underrun（無音）と drain
  - 録音の mode／間引き／meter／dBFS、frame 欠落と overrun
  - 権限拒否・revoke・画面消灯・異常終了で録音が残らないこと
  - background の pause、amp の電源 sequence
  - 形式の照会と provider
  - WAV の拒否理由と全長の切り詰め
  - VAD、resampler
  - codec の register 列（I2C fake）
- fuzz：`fuzz_wav`（parse から mixer 再生まで）
- サンプル：`examples/audio_demo`（synth と voice recorder を service API だけで作る。ctest `example_audio_demo`）
- QEMU：`audio.mixer`（独立した mixer で 8 voice を描く）。`audio.i2s` は codec がないので fail になり、許容失敗に入れている。

<a id="hardware"></a>
**実機ではまだ何も試験していない。** 実機で確認が必要な項目は `tests/hardware/registry.json` の `hw.audio.*` に登録している。

- 出力と、マイク各 channel
- 録音してからの再生
- 入出力の同時動作
- 共通 clock と slot 配置（ES7210 の L／R と mic 1／2 の対応）
- 起動時の pop、音量の上限、フィードバック
- 組合せ試験（ゲーム描画＋SD 音楽、カメラ表示＋録音、通信＋PCM）での音切れ・遅延・メモリ・電力

組合せ試験は、カメラ（#15）と通信（#17）が揃ってから行う。未測定の同時動作は、対応済みとして表示しない（`full_duplex_measured = false`）。
