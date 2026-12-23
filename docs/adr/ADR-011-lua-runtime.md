# ADR-011: Lua 実行系（Lua 5.4.7、source 配布、命令予算と C stack）

- 状態: Accepted（暫定。#2 の実測で見直す）
- 日付: 2026-10-06
- 関連 Issue: #10（測定は #2 に返す）、#9 WASM、#5 supervisor

## 背景

少ないコードでゲームやツールを作れる経路がほしい。ただし、Lua を「機能の少ない SDK」にはしない。ハードウェアの機能は WASM と同じ host を通し、重い処理は bulk API や OS の service に任せる。

止まらないアプリやメモリを使い切るアプリは、WASM と同じく、OS を止めずに終わらせる必要がある。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| **Lua 5.4.7（採用）** | 小さく、保守されている。allocator と count hook を差し替えられる。integer がある | interpreter なので遅い（どれだけ遅いかは #2 で測る） |
| LuaJIT | 速い | Xtensa を対象にしていない。JIT は W^X と相性が悪い |
| Lua 5.1 / eLua | メモリが少ない | 保守が止まっている。integer がない |
| MicroPython | 利用者が多い | 大きい。予算付きで止める仕組みを別に作る必要がある |

## 決定

### 版と build

- **版**：Lua 5.4.7（`third_party/lua`、公式 repository の tag v5.4.7、改変しない）。
- **入れないもの**：`io`、`os`、`package`、`debug`、`linit.c`。
- **`lstrlib.c` の置き換え**：`components/lua/lstrlib_budget.c` を使う。pattern 照合の歩数制限だけを足したもので、足した行にはすべて印がある。印の行を除くと upstream と一致することを、test が確かめる。

### 配布形式：source だけ

- **bytecode は受け取らない**：Lua の bytecode は、検証器なしに読むと VM を壊せる（Lua の manual も、信頼しない bytecode を読まないよう書いている）。だから bytecode は、パッケージ、`require`、`load` のどこでも拒否する（mode `"t"`）。
- **compile の cache は、今は作らない**：入れるときは、次の条件を守る。
  - 置き場所：OS だけが書ける場所（アプリの領域の外）。
  - key：Lua の版、`GIII_LUA_ABI`、source の SHA-256。
  - OS 自身が `lua_dump` したものだけを読む。
  - 実機での compile 時間（`hw.lua.*`、QEMU の `lua.start` は約 50 ms）を測り、起動の SLO に効くと分かってから入れる。

### 止めること

- **命令の予算**：event 1 回ごとに VM 命令の予算を与える（既定 400 万命令、count hook で 1000 命令ごとに数える）。
  - 超えたら、hook を 1 命令ごとに切り替え、全 thread ですぐ再び raise する。アプリが `pcall` や coroutine で受けても、巻き戻るまで止まり続ける。
- **hook の効かない経路を塞ぐ**：Lua が hook を止めたまま走らせる場面があるので、次のように塞ぐ。
  - `__gc` は使わせない（`setmetatable` が拒否する）。
  - `xpcall` の handler は、エラーが巻き戻ってから呼ぶ。
  - OS が止めている間は、coroutine を close させない。
- **メモリ**：allocator が、確保するたびにアプリの supervisor の予算に計上する。Lua の stack も含む。
- **hook の見えない C の処理**：count hook は C の処理の中では動かない。そこで、次の方法で上限を付ける。
  - pattern 照合：歩数を数える。
  - 文字列と table：メモリの予算。
  - `giii.*`：入力の上限。

### C stack

- **1 段の大きさ**：Lua の C の入れ子（`pcall`、metamethod、coroutine、`require`、構文）は、ESP32-S3 で 1 段 496 B である（QEMU の hardware-test で測った）。
- **入れ子の上限**：`LUAI_MAXCCALLS` を 40 にする。host と device で同じ値である。Lua の既定の 200 段だと、約 100 KB が要る。
- **専用の stack**：device では、Lua に入るたびに専用の 32 KB の stack（内部 RAM）に切り替える（ESP-IDF の shared stack call）。OS task は 8 KB のままにする。
  - task の stack を増やさない理由：増やすと、PSRAM のない環境で app の予算が減る（QEMU で WASM の self-test が通らなくなった）。
  - 内部 RAM に置く理由：`giii.storage.save` が、この stack の上で flash に書く。PSRAM は、flash に書いている間は使えない。
- **残り**：40 段まで使っても、hardware-test では 12 KB 残る。`-Og` の development build の frame が大きくなっても余裕がある。

## 影響

- **API の互換**：host（画面、音、カメラ、ログ、feature）は WASM と共通（`giii_wasm_host_t`）。返り値、単位、エラーの番号も同じである。WASM にまだない mic、sensor、storage は、#27 で WASM にも同じ形で入れる。
- **開発の流れ**：OS を build し直さずに、`giii usb install` / `run` で入れて起動できる。同じ id で `run` をもう一度すると、hot reload になる。
- **アプリへの制限**：`__gc` が使えないので、アプリは資源の後始末を明示的に書く（`close`、`sprite_free`）。OS の handle は、アプリの終了と reload のときに、必ず回収する。
- **見直す時期**：実機での frame 時間を WASM や native と比べてから（`hw.lua.frame-time`）、命令の予算を時間に換算した値に置き換える。
