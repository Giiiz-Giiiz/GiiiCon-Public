# ネイティブアプリ（#11）

`components/giii_native` は、ESP32-S3 の機械語で書いたアプリ（`runtime = "native-elf"`）を、OS を作り直さずにパッケージから読み込んで動かす runtime adapter である。エミュレーター、独自の DSP、画像処理など、VM（WASM #9、Lua #10）では性能や API が足りない用途のための正式な経路で、メーカー製のコードに限らない。

- **読み込み**：Espressif の [elf_loader](https://components.espressif.com/components/espressif/elf_loader/versions/1.3.3/readme) 1.3.3（`third_party/elf_loader`、Apache-2.0、改変なし）が、読み込みと再配置を行う。
- **確認の状況**：実機での確認はまだである（`hw.native.*`）。QEMU では、実際の Xtensa のコードを読み込み、実行し、解放するところまで確かめた。

## 何を約束し、何を約束しないか

| 約束すること | 約束しないこと |
|---|---|
| 読み込む前に ELF を全部検査する（下記）。合わない ELF は、理由と必要な SDK を示して断る | **隔離**。native のコードは OS と同じアドレス空間、同じ CPU で動く。OS のメモリを壊せる |
| コードとデータの大きさ、`malloc` / `calloc` / `realloc`、DMA の buffer、task の stack を、アプリの予算に計上する。終わったら全部解放する | **中断**。native のコードは途中で止められない（`interruptible = false`）。handler が戻らなければ、OS も止まる |
| 終わるときに、handle（音、カメラ、sensor、マイク、sprite）と、その裏の lease を回収する | 権限の確認だけで封じ込めること |
| task、DMA、provider の寿命を登録する。使われている間は解放しない | |
| 動作中にクラッシュしたアプリは、次の起動で無効にする | |

だから native のアプリには、通常の同意とは別に **Native Trust** が要る（下記）。VM と同じ「止まらない隔離」を合格条件にはしない。

## build：テンプレートから

```sh
cp -r sdk/native/template my-app && cd my-app
. ~/esp/esp-idf-v5.5.4/export.sh     # ESP32-S3 の toolchain
make check                            # pkg/app.elf を作り、端末と同じ検査器にかける
make package                          # app.giii（署名なし。KEY=publisher.pem で署名）
giii usb install app.giii             # 端末が Native Trust を尋ねる
giii usb run dev.example.native.template
```

- **compile の flag**：`-fPIC -shared -nostdlib -nostartfiles -e giii_native_main -mlongcalls -ffunction-sections -fdata-sections -Wl,--gc-sections -fvisibility=hidden … -lgcc`（`sdk/native/template/Makefile`）。
- **言語**：C と、global constructor を使わない C++。静的な初期化子（`.init_array`、`.ctors`）と thread-local storage は、loader が実行しないので断る。初期化は `giii_native_main` か START で行う。
- **identity card**：`GIII_NATIVE_ABI_NOTE(0)` が `.giii.abi` に書き込む。中身は ABI の major と minor、その minor の symbol 一覧の hash、expert API を使うかどうか。
- **入口**：`giii_native_main()` は `giii_native_app_t`（`on_event`）を返す。`on_event` が 0 以外を返すと、アプリは失敗として止まる。
- **事前の検査**：`build/host/giii_native_check app.elf` は、端末と同じ検査器を PC で走らせる（`make check`）。

## ABI：二つの層

- **サービス C ABI 1.x**（`sdk/native/include/giii_native.h`）：長く互換を保つ。minor の版は symbol を足すだけ。WASM、Lua と同じ値、単位、エラー番号を返す。
  - 描画：命令の batch か、自分の面（320×240 の RGB565）に直接書いて `giii_gfx_present`。
  - PCM の出力、マイク、カメラの copy、sensor、自分のセーブ
  - 予算付きの `malloc` 系、libc と libm の一部
- **expert API**（`GIII_NATIVE_EXPERT`）：OS の版に結び付く。「experimental」の権限と、note の expert フラグが要る。
  - アプリ独自の task（`giii_task_create`。`giii_task_should_stop` で止まる）
  - DMA に使える内部メモリ
  - provider（`giii_provide` / `giii_use`）

公開する symbol は `sdk/native/symbols.txt` だけである（一覧と版）。M5 や ESP-IDF の内部の symbol は export しない。elf_loader が標準で持つ libc と ESP-IDF の symbol 表は無効にし、OS の resolver が GiiiCon の表だけを引く（`firmware/main/native_glue.c`）。

`giii native symbols` は、一覧から各 minor の hash を作り、`giii_native_symbols.h` に書き出す。端末は、同じ一覧の順の表から、同じ hash を計算する。test が、一覧、header、端末の表の一致を確かめる。

## 読み込む前の検査（`giii_native_inspect`）

elf_loader は、入力を信用する。section の offset、文字列と symbol の index をそのままたどり、再配置の書き先にも範囲の検査なしで書く。だから GiiiCon は、loader が触るものを先にすべて検査する。

| 断るもの | 表示する理由の例 |
|---|---|
| Xtensa（EM 94）の ELF32 LE ET_DYN でないもの | `built for machine 62, not Xtensa (ESP32-S3)` |
| header、section、名前、link がファイルの外を指すもの | `section headers are missing or outside the file` |
| `.giii.abi` がないもの、major が違うもの | `built for native ABI 2.0; this OS has ABI 1.x (needs SDK 1.x)` |
| minor が新しすぎるもの | `needs native ABI 1.9; this OS has 1.0: update the OS` |
| symbol 一覧の hash が違うもの | `symbol list of ABI 1.0 differs from this OS's (modified or pre-release SDK)` |
| export していない symbol を使うもの | `imports printf, which native ABI 1.0 does not export` |
| expert の note なしで expert の symbol を使うもの | `imports giii_task_should_stop, an expert API symbol, without the expert note` |
| 未知の再配置（RELATIVE / GLOB_DAT / JMP_SLOT / RTLD / NONE 以外） | `unknown relocation type 1: build with the SDK template` |
| loader がコピーしない場所へ書く再配置、外を指すポインタ | `.rela.plt writes to 0x7fff0000, outside the sections the loader copies` |
| 大きすぎる section（.text 256 KB、データ合計 256 KB まで） | `data (.data .rodata .bss) is 307204 bytes; the limit is 256 KB` |
| global constructor、TLS、外に公開したデータ symbol | `.ctors: global constructors … are not run by the loader` |

各行の失敗は、`tests/fixtures/native` の実際の build（または、その build を 1 か所だけ書き換えたもの）で確かめている。

## 同意と撤回（所有者の手順）

- **入れるとき**：native のパッケージには、通常の同意とは別に Native Trust の同意が要る。
  - USB で入れるとき：端末が native 用の確認（#20）を出す。開発セッションを「native も含める」で開いたときは、その承認で代わりにする。
  - カタログから入れるとき：shell が、ネイティブの警告と二段階の確認を出す（`docs/os/shell.md`）。
  - 承認すると、trust store（#6）が、そのパッケージの identity（出所、公開鍵、id）に `native` を記録する。これがないと、runtime は読み込みを断る。
- **撤回**：
  - アプリを削除すると、Native Trust も消える。
  - 動いているアプリは、設定 > プライバシーと権限 から止められる。
- **クラッシュしたとき**：native のアプリが動いている間は、RTC のメモリに印を残しておく。その状態で端末がリセットした場合（panic、watchdog、止まらない task のための再起動）、そのアプリは次の起動で無効になる。shell は「壊れています。削除して入れ直してください」と知らせる。入れ直せば、また有効になる。

## 寿命と解放

- **task**：アプリが終わるときは `giii_task_should_stop` が真になる。500 ms 以内に戻らない task があると、動いているコードの下から解放はしない。そのアプリに印を付けたまま、OS を再起動する。次の起動で、そのアプリは無効になる。
- **provider**：誰かが使っている provider は解放しない。先に、それを使うアプリを止めてから解放する。
- **確かめた結果**：host では、load と unload を 50 回繰り返しても、メモリ、heap の block、lease が残らないことを確かめた。QEMU では、unload の後に実行可能 RAM と内部 RAM が元に戻ることを確かめた（`native.unload_clean`）。

## build の profile とメモリ保護

- **メモリ保護が邪魔をする**：ESP32-S3 のメモリ保護（`ESP_SYSTEM_MEMPROT_FEATURE`）は、RAM 上のコードの実行を禁じる。だから native のアプリを使うには、これを外す必要がある。Espressif の elf_loader の例も外している。
- **profile ごとの扱い**：
  - development と hardware-test：メモリ保護を外し、`CONFIG_GIII_NATIVE_ELF=y` にしている。
  - release：メモリ保護を保ち、native のアプリはない。`giii profiles` が、この組み合わせを強制する。
- **release を決める場所**：release で native を使うかどうかは、ADR-006（署名・Secure Boot・復旧の方針）で決める（ADR-012）。
- **置き場所**：
  - 実機では、コードを PSRAM に置く（`CONFIG_ELF_LOADER_LOAD_PSRAM`）。
  - QEMU には PSRAM がないので、内部の実行可能 RAM に置く。

## 試験の状況

- **host**（`tests/host/test_native.c`）：
  - 実際の ESP32-S3 の build 13 種を検査する。
  - header の 1 byte ずつの破損を検査する。
  - symbol の表が、SDK の一覧と hash に一致することを確かめる。
  - 代わりの loader を使い、load と unload を 50 回繰り返す（メモリ、heap、lease、crash の印が残らない）。
  - Native Trust、無効にしたアプリ、expert の権限を確かめる。
  - 失敗と `exit`
  - task が止まらないとき（再起動を要求し、解放しない）
  - provider を使っている間は解放しないこと
- **fuzz**（`tests/fuzz/fuzz_native_elf.c`）：検査器に任意の bytes を与える。手元で 60 秒、620 万件、異常はなかった。
- **QEMU**（boot suite、hardware-test）：
  - `native.refuse_bad`
  - `native.load`：検査、再配置、`giii_native_main` と START まで 10〜20 ms（QEMU、回によって違う）。実行可能 RAM を 1.9 KB 使った。アプリは `snprintf` と `giii_log` で「native hello, ABI 65536」と出力した。
  - `native.unload_clean`：残りは 0 B。
- **USB**（`tests/host/test_usb.c`）：Native Trust の承認が、install の通知（`installed`）で firmware に渡ることを確かめる。
- **shell**（`tests/host/test_shell.c`）：カタログから native のアプリを入手するとき、同意の画面が出ることを確かめる。

## 既知の制約

- 中断できない。隔離されない（上記）。
- 動的な共有 library（アプリ同士の `.so`）はない。共有するものは provider で渡す。
- C++ の global constructor、例外、RTTI は使えない（`-nostdlib`）。
- 書き換え可能な `.data` を外に公開できない（`-fvisibility=hidden`）。
- 内部 RAM、実行可能メモリ、PSRAM の実際の上限と速さは、実機で測る（`hw.native.memory`）。

## hardware

`tests/hardware/registry.json` の `hw.native.*` を参照する。
