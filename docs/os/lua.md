# Lua アプリ（#10）

`components/giii_lua` は、Lua 5.4.7 で動くアプリの runtime adapter（`runtime = "lua"`）である。少ないコードでゲーム・ウィジェット・ツールを作るための経路で、WASM（#9）と同じ host（画面・音・カメラ・ログ）を使う。だから戻り値・単位・エラーは WASM と揃う。

- Lua 本体は `third_party/lua`（v5.4.7、MIT、改変なし）。build の設定は `components/lua/lua.cmake` で、host と device で共通。
- 実機での確認はまだである（`hw.lua.*`）。ここに書いた数値は host test と QEMU のもので、実機の性能ではない。

## パッケージ

```
examples/lua/hello_ui/
  manifest.json   "runtime": "lua", "entry": "main.lua"
  main.lua
  strings.lua     require("strings") で読める
```

- **配布するのは source**：`.lua` の text を配る。端末で compile する。bytecode（`\27Lua` で始まるもの）は、entry、`require`、`load` のどれでも拒否する（理由は ADR-011）。
- **bundle**：起動のとき、OS がパッケージの `.lua` を 1 つの bundle（`GLB1`）にまとめて、runtime に渡す（`giii_lua_bundle_dirs`）。
  - file 名は小文字の `a-z 0-9 _ - . /` だけ。64 file、16 folder、1 MB まで。
  - `.lua` 以外の file（画像など）は bundle に入れない。
  - 宣言した依存パッケージ（`dependencies`）の `.lua` も、`dep:<id>/` という名前で bundle に入る。
- **導入**：`giii pack`（署名なしなら `--key` を付けない）でパッケージを作り、`giii usb install` で入れ、`giii usb run` で起動する。OS を build し直す必要はない。

## sandbox：アプリが使えるもの

| 使える | 使えない（理由） |
|---|---|
| 基本関数（`pairs`、`pcall`、`setmetatable` など）、`load`（text だけ）、`coroutine`、`math`、`string`、`table`、`utf8` | `io`、`os`、`debug`、`package`（host のファイルや内部に届く） |
| `require`（自分の bundle の中だけ） | `dofile`、`loadfile`（ファイル） |
| `print`（ログになる）、`giii.*` | `string.dump`（bytecode を作る） |
| | metatable の `__gc`（下記） |

- **`require`**：次の 2 つだけを読む。どちらも見つからなければ、理由付きのエラーになる。
  - `require("a.b")` は、自分の bundle の `a/b.lua`。
  - `require("<依存の id>:a.b")` は、宣言した依存パッケージの `a/b.lua`。
- **読み込みの循環**：`a` → `b` → `a` のような循環は、「module cycle」のエラーになる。
- **組み込み module**：`require("giii.ui")` は、OS に組み込みの小さな UI helper（ボタン、ラベル）である。

## 止まらないコードを止める

| 起きること | 止め方 | 結果 |
|---|---|---|
| 無限ループ | event 1 回ごとに VM 命令の予算（既定 400 万命令）を与える。count hook で数え、超えると止める | FAILED（`GIII_ERR_TIMEOUT`）、shell に戻る |
| `pcall`、`xpcall`、coroutine の中に隠れたループ | 予算を超えたら、hook を 1 命令ごとに切り替え、どの thread でもすぐ再び raise する。アプリが catch しても、次の命令でまた止まる | 同上 |
| 深い再帰（Lua から Lua） | Lua の stack はアプリのメモリに取られるので、メモリの予算で止まる | FAILED（`GIII_ERR_NO_MEM`） |
| 深い入れ子（C を経由するもの：`pcall`、metamethod、coroutine、`require`、構文の入れ子） | `LUAI_MAXCCALLS` = 40。超えると「C stack overflow」のエラーになる。アプリは catch できる | OS の stack は守られる |
| メモリの枯渇 | Lua の allocator が、確保するたびにアプリの予算に計上する。超えると「not enough memory」になる | アプリだけが失敗する |
| 長い文字列の pattern（backtracking）、plain 検索（`string.find(s, p, 1, true)`） | pattern 照合と plain 検索が自分の歩数を数える（`components/lua/lstrlib_budget.c`）。100 万 + 64 × 文字列長を超えると「pattern too complex」 | エラー |
| 巨大な文字列（`string.rep`、連結） | メモリの予算で止まる | エラー |

- **hook の効かない経路を塞ぐ**：Lua は、次の場面で debug hook を止めたまま Lua のコードを走らせる。この間は命令の予算が効かないので、sandbox がこれらの経路を塞いでいる。
  - finalizer（`__gc`）：`setmetatable` が、`__gc` を持つ metatable を拒否する。
  - hook が raise したエラーに対する `xpcall` の handler：`xpcall` を作り直し、handler はエラーが巻き戻ってから（hook が効く状態で）呼ぶ。
  - OS が止めた coroutine の `__close`：OS が止めている間は、`coroutine.close` を拒否する。`coroutine.wrap` は Lua で書き直してある。
- **OS の stack**：device では、Lua に入るときは必ず専用の 32 KB の stack（内部 RAM、最初に使うときに確保）に切り替える（`firmware/main/lua_glue.c`）。OS task の 8 KB の stack では、Lua の C の入れ子が 1 段 約 500 B なので、足りないからである。
- **リアルタイムの音**：音声の処理は audio service の側に置く。Lua は PCM や音符（`tone`）を ring に書くだけなので、GC で止まっても遅れるのはアプリだけで、音は切れない。

## event と handler

main chunk は START のときに 1 回走る。そこで `giii.on(名前, 関数)` を登録する。

| 名前 | 引数 | いつ |
|---|---|---|
| `input` | `ev`（下記） | タッチ、ボタン、keyboard |
| `tick` | `t_us` | foreground の間、約 30 fps（device） |
| `foreground` / `background` / `suspend` / `resume` / `stop` | `a, b, handle, t_us` | lifecycle（#5） |
| `camera` | `ev, frame, value` | `ev`：1 frame、2 dropped、3 expired、4 stopped |
| `sensor` | `sub, a, b` | sensor の event（shake など） |
| `low_memory` / `storage` / `time` / `power` | `a, b, handle, t_us` | OS の通知 |
| `event` | `type, a, b, handle, t_us` | 上のどれでもない event |

`ev`（input）：`{kind = "pointer", phase = "up", code = 0, x = 20, y = 110, t_us = …}`。

- `kind` は `touch`、`pointer`、`gesture`、`button`、`axis`、`text`、`action`、`device` のどれか。
- ボタンのときは `x`、`y` の代わりに `value` が入る（1 が押した、0 が離した）。
- `code` の値は `giii.input.A`、`giii.input.UP` などで比べる。

## API（ABI v1）

失敗したときは `nil, "GIII_ERR_…", code` を返す。`code` は WASM と同じ負の `giii_err_t` である。引数の型や範囲が違うときは、Lua のエラーを raise する。WASM で bad pointer が trap になるのと同じである。

| 関数 | 返り値 | WASM（#9）で対応するもの |
|---|---|---|
| `giii.abi_version()` | 1 | `abi_version` |
| `giii.feature(name)` | 0 使える / 1 使えない状態 / 2 ない | `feature` |
| `giii.log(level, ...)`、`print(...)` | — | `log` |
| `giii.exit(code)` | 戻らない（`pcall` でも捕まらない） | `exit` |
| `giii.on(name, fn)` | — | `giii_event` の dispatch |
| `giii.time.us()`、`giii.time.ms()` | 単調時刻 | `time_us` |
| `giii.timer.after(ms, fn)`、`giii.timer.every(ms, fn)`、`giii.timer.cancel(id)` | id。最大 32 本、`every` は 10 ms 以上 | （Lua だけ） |
| `giii.gfx.size()` | `w, h` | `gfx_size` |
| `giii.gfx.rgb(r, g, b)` | RGB565 | — |
| `giii.gfx.clear(c)`、`fill`、`rect`、`line(x, y, w, h, c)`、`text(x, y, s, c [, w, h, wrap])`、`clip([x, y, w, h])`、`blit(sprite, dx, dy [, sx, sy, sw, sh, key])` | 命令を batch に積む | `gfx_submit` の命令（#12） |
| `giii.gfx.present()` | 実行した命令の数 | `gfx_submit` |
| `giii.gfx.sprite(w, h, pixels)`、`sprite_set(h, pixels)`、`sprite_free(h)` | handle（最大 256×256、RGB565 の文字列） | `sprite_create`、`sprite_destroy` |
| `giii.audio.open(rate, ch)`、`write(h, pcm)`、`tone(h, hz, ms [, vol])`、`close(h)` | 受け付けた frame の数 | `pcm_open`、`pcm_write`、`pcm_close` |
| `giii.audio.mic_open(rate [, mode])`、`mic_read(h [, max])`、`mic_close(h)` | PCM の文字列（int16 LE） | `mic_open/read/close` |
| `giii.camera.open(w, h [, fmt, fps])`、`copy(h, frame, x, y, w, h [, fmt])`、`release(h, frame)`、`close(h)` | handle、画素の文字列 | `cam_open`、`cam_copy`、`cam_release`、`cam_close` |
| `giii.sensors.open(kind [, hz])`、`read(h)`、`close(h)` | `{x, y, z, w, quality, missed, t_us}` | `sensor_open/read/close` |
| `giii.storage.save(slot, data)`、`load(slot)`、`remove(slot)` | 自分のセーブだけ（最大 64 KB） | `save_write/read/remove` |

- `kind` は `accel`、`gyro`、`mag`、`light`、`proximity`、`orientation` のどれか。
- `giii.camera.RGB565`、`GRAY8`、`YUV422` は、画素形式の定数である。
- **network**：WASM と同じく、まだない（#27）。

編集器の補完用に、`sdk/lua/giii.lua`（LuaLS の定義）がある。

## アプリの隔離

- **state**：アプリごとに `lua_State` が別である。global も、string の metatable も共有しない。
- **handle**：handle の表はアプリごとにある。他のアプリの handle の値を渡しても、`GIII_ERR_…` が返る。
- **storage**：`giii.storage` は、呼んだアプリの owner からそのアプリのディレクトリを決める（#7）。slot 名に path は書けない。
- **require**：他のパッケージの module は、`require` で読めない。読めるのは、宣言した依存だけである。

## hot reload（USB の開発セッション）

動いている Lua アプリと同じ id を `giii usb run` すると、2 つ目を起動せずに、その場でコードを入れ替える（`giii_lua_reload`）。手順は次のとおり。

1. 新しい bundle を検査する。compile できなければ、古いコードのまま理由を返す。
2. 古いコードが持っていたものを、すべて閉じる。音、カメラ、sensor、マイク、sprite の handle と、その裏の lease が対象である。
3. timer、handler、`lua_State` を捨てる。
4. 新しい main chunk を走らせる。アプリが foreground なら、`foreground` も送る。

例外とログは、`giii usb logs` に届く。

## 試験の状況

- **host**（`tests/host/test_lua.c`）：次のことを確かめている。
  - bundle と名前の検査、構文エラーの場所、bytecode の拒否
  - 描画、`require`、入力
  - sandbox（`io` などがないこと、`load` は text だけ、`require` の範囲、循環）
  - 上の表のすべての暴走（ループ、`pcall` / coroutine / `xpcall` の中のループ、再帰、メモリ、pattern、巨大な文字列、`table.sort` の比較関数）。止まったあとに、次のアプリが動くことも確かめる。
  - `__gc` と `__close` の経路、`exit` が捕まらないこと
  - A と B の隔離
  - API の返り値とエラー
  - timer
  - reload を 20 回繰り返して、lease とメモリが増えないこと（差 ±1 KB 以内）
  - 6 つの example（`examples/lua/*`）を device と同じ bundler で読み、入力と tick で動かすこと
- **USB**（`tests/tools/usb_companion_e2e.py`）：PC の companion から Lua パッケージを install → run（ログが届く）→ v0.2.0 を install → もう一度 run（hot reload）→ uninstall する。simulator の中で、本当に supervisor と Lua runtime が動く。
- **fuzz**（`tests/fuzz/fuzz_lua.c`）：任意の bundle または source を検査し、通ったものを起動して event を送る。手元で 60 秒、11 万件で異常はなかった。
- **QEMU**（boot suite、hardware-test profile）：数値は QEMU でのもので、実機の性能ではない。
  - `lua.start`：bundle を検査し、compile して起動する（約 50 ms）。
  - `lua.runaway_stopped`：busy loop を止める（約 0.4〜0.6 s）。
  - `lua.cstack`：200 段の `pcall` が 40 段で止まり、Lua の stack が 12 KB 残る。1 段は 496 B。

## examples

| example | 内容 |
|---|---|
| `hello_ui` | ボタンと数字。`require` と `giii.ui` を使う |
| `puzzle` | スライドパズル（タッチ、十字キー） |
| `imu` | 傾けるとボールが動く。加速度センサーがなければタッチで動く |
| `camera` | カメラの映像を sprite にして表示。frame を早く返す |
| `recorder` | マイクで録音し（5 秒まで）、再生する。レベルメーターつき |
| `widget` | 時計のウィジェット。shell がウィジェットを載せられるようになるまで（#22 / #23）、全画面のアプリとして動く。今は起動してからの時間を表示する |

## hardware

`tests/hardware/registry.json` の `hw.lua.*` で、次のことを確かめる。

- 実機での frame 時間の分布。GC の時間と host call を含める。同じ内容の WASM（puzzle）や native と比べて、開発者がどれを使うか選べる表にする。
- 命令の予算と実時間の対応（停止 SLO、#2）
- reload を繰り返したときの、lease とメモリ（実機の heap）
- examples がタッチ、IMU、カメラ、マイクで動くこと

## まだしていないこと

- network の API（#27）。WASM と同時に入れる。
- compile 結果の cache（ADR-011）。端末での compile 時間を測ってから決める。
- 端末のテキスト入力を `input` で受け取ること。今は supervisor の event が文字列を運ばない（#27）。
- ウィジェットを shell の Home に載せること（#22 / #23）。
