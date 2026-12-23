# ADR-010: WASM 実行系（WAMR fast interpreter と命令予算による停止）

- 状態: Accepted（暫定。#2 の実測で見直す）
- 日付: 2026-10-06
- 関連 Issue: #9（測定は #2 に返す）、#5 supervisor、#6 信頼

## 背景

OS を焼き直さずに配布できるアプリを、隔離して動かしたい。止まらないアプリ（無限ループ、再帰、巨大な `memory.grow`）は、OS の停止 SLO の範囲で止めて HOME に戻す必要がある。

AOT（Xtensa の native code）は速いが、次の点が実機で確かめられていない。

- 対象 toolchain と runtime version の組み合わせ
- 検証手段
- 強制的な中断が効くこと

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| **WAMR fast interpreter（採用）** | ESP-IDF の platform 層がある。命令の計数（instruction metering）で、どこで止めても安全。全 load と store が software で境界を検査する | AOT より遅い。どれだけ遅いかは #2 で測る |
| WAMR classic interpreter | 使うメモリが少ない | fast より遅い |
| WAMR AOT（Xtensa） | 速い | 中断は suspend flag 方式で、実機で確かめていない。生成物が toolchain の版に依存する。未検証のまま標準の配布形式にはしない |
| wasm3 | 小さく速い | 開発が止まっている。命令の計数がない |
| 自作の interpreter | 完全に制御できる | 検証の量が大きすぎる |

## 決定

- **build**：WAMR 2.4.5 の fast interpreter を使う（`components/wamr/wamr.cmake` が host と device で共通）。次のものは入れない。
  - AOT、JIT
  - WASI、libc
  - threads、SIMD、GC、reference types
  - hardware bound check（全部 software で検査する）
- **停止**：event 1 回ごとに命令の予算（既定 400 万命令）を与える。超えると trap になり、supervisor がアプリを FAILED にして shell に戻す。
  - 再帰は、WASM の stack（既定 16 KB）で止まる。
  - `memory.grow` は、予算のある allocator が断るので -1 を返す。
  - 長くかかる host call はない。重い処理は、bulk API に 1 回ずつ渡す。
- **メモリ**：WAMR が確保するものはすべて、そのアプリの supervisor の予算に計上する（`WASM_MEM_ALLOC_WITH_USAGE`）。module、instance、linear memory、grow、sprite が対象である。
- **ESP-IDF**：WAMR の `espidf_thread.c` の代わりに `components/wamr/thread_shim_esp.c` を使う。元のものは `pthread_self()` を使うが、これは pthread 以外の task では assert になる。
- **ABI**：`giii` module v1（`components/giii_wasm/include/giii/wasm/runtime.h`）。
  - import の名前と signature は完全に一致しなければならない。
  - memory、table、global の import は拒否する。
- **AOT の扱い**：AOT を採るときは、別の ADR で次のものを確定する。それまで AOT は配布形式にしない。
  - 対象の Xtensa、toolchain、WAMR の version
  - 生成物の検証方法
  - 中断の方法

## 影響

- **host test と device**：同じ `.wasm` を host test（x86_64）と device（Xtensa）の両方で動かす。
  - QEMU の boot suite では `wasm.start` と `wasm.runaway_stopped` が通る。
  - 実機でのフレーム時間、停止までの時間、メモリ、入力の遅延は `hw.wasm.*` で測る。
- **予算の見直し**：命令の予算は、実機の速度を測ってから、「停止 SLO を時間に換算した値」に置き換える。
- **性能**：fast interpreter で速度が足りなくても、ハードウェア API の種類を黙って減らすことはしない。そのときは AOT の ADR を進める。
