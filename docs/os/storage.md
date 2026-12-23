# ストレージ・セーブ・バックアップ・断電復旧（#7）

実装: `components/giii_storage`。試験: `tests/host/test_storage_*.c`（memfs による断電注入）、
QEMU（内部 FAT 上の save 往復、`storage.internal_save_roundtrip`）。

## 置き場所

| 媒体 | 用途 |
|---|---|
| 内部 Flash `storage` パーティション（FAT + wear levelling、`/sys`） | OS 設定・復旧用データ。SD なしでも使える |
| 内部 NVS | 端末固有の storage 暗号鍵と nonce counter。通常アプリには渡さず、バックアップにも入れない |
| 内部 FAT `/secrets/os` | Wi-Fi 認証の暗号化した世代 record。通常 app data と分離し、通常バックアップ／SD 公開の対象外 |
| microSD（HAL #4 が mount） | パッケージ、アセット、ユーザーデータ |

どちらの FAT も同じ論理領域を持つ:

| 領域 | パス | アプリからのアクセス |
|---|---|---|
| packages | `/packages/<id>` | 自分のパッケージを読取りのみ（不変 payload） |
| data | `/data/<id>` | 自分の private data を読み書き。セーブは `/data/<id>/.saves` |
| cache | `/cache/<id>` | 読み書き。OS がいつ消してもよい |
| media | `/media` | 直接は不可。file picker / share intent が渡す handle 経由（#22） |
| staging / backup | `/staging`, `/backup` | 不可（パッケージマネージャー・バックアップ用） |

アプリは実パスを見ない。(領域, 相対パス) を渡し、`giii_path_*` が次を拒否する: `..`、絶対パス、`\`・`:`・
制御文字・非 ASCII、空要素、末尾の `.` や空白（FAT が削って別名になる）、`con`/`nul` などの予約名、
長すぎる・深すぎるパス。名前は FAT と同じく大文字小文字を区別しない（小文字に正規化）。

## セーブスロット（`giii_save_*`）

書込みの度に新しい世代ファイル `<slot>.<gen:8hex>.sav` を作る。

```
[ magic "GSV1" | ver | gen | schema | len | payload CRC32 | header CRC32 ] [ payload ]
```

1. 空き容量を先に確認（足りなければ何も触らず `NO_SPACE`）
2. 新しい世代を排他作成 → 書込み → **fsync（ここが commit 点）** → close
3. 成功後にだけ古い世代を削る（既定で 3 世代保持。壊れた世代は数に入れない）

FAT の rename の原子性には頼らない。読出しは新しい世代から順に header と payload を検証し、最初に
検証できた世代を返す。新しい世代が壊れていて古い世代に戻った場合は `fell_back` で知らせる。ファイルは
あるのにどれも検証できない場合は `GIII_ERR_CORRUPT`（明確な復旧要求）で、壊れたデータを正常として返さない。

起動時の `giii_save_reconcile` は、書込み途中で切れたファイルを消し、完全な長さなのに CRC が合わない
ファイル（媒体破損）は `.bad` に退避して残す。世代番号は退避済みファイルも含めて再利用しない。

**断電試験**: `test_storage_save.c` は 1 回の保存に含まれる全ての操作位置で電源断を注入し（同期されて
いないデータを失う／失わない両方）、「旧世代か新世代のどちらかが読める」「成功を返した保存は必ず読める」
ことを確認する。一時的な I/O エラー、ビット化け、全世代破損、容量不足も試験している。

## スキーマ移行

セーブは schema 版を持つ。`giii_save_migrate` は最新世代を読み、アプリの変換関数で新 schema にして
**新しい世代として**書く。変換に失敗したら何も書かない。移行前の世代は残るので、更新後に不調なら
`giii_save_read_generation` で旧版に戻せる。アプリより新しい schema のセーブは `INCOMPATIBLE` で拒否し、
古い版のアプリが勝手に変換して壊すことを防ぐ。

## KV（`giii_kv_*`）

セーブスロット上の小さな key/value。変更は RAM に置き、`giii_kv_commit_if_due`（最小間隔）か、
休止前・電池低下時の `giii_kv_commit` でまとめて書く。ペットの状態を毎 tick Flash に書かない。
値が変わらない `set` は書込み対象にならない。

## バックアップ / 復元（`giii_backup_*`）

アプリの `/data/<id>` 全体を 1 ファイルにまとめる（パス・サイズ・CRC 付きエントリと全体 CRC）。

- 作成は `.part` に書いて fsync 後に rename。途中で切れたものを完成品と誤認しない。
- `giii_backup_inspect` で中身を一覧でき、UI で復元対象を確認できる。
- 復元は**全体を検証してから**、staging に展開し、`data → data.old`、`staging → data` と入れ替える。
  途中の電源断は mount 時の `giii_backup_reconcile` が「入替え完了なら .old を削除、未完了なら元に戻す」
  で修復する（全操作位置への断電注入で旧データか復元後データのどちらかになることを試験）。
- 発行者が違うバックアップは `GIII_RESTORE_ALLOW_PUBLISHER_CHANGE`（所有者の明示確認）がない限り拒否。
- バックアップ内のパスも検証するので、`../` を仕込んだバックアップは他のアプリのデータへ書けない。
- 秘密情報は内部 `/secrets/os` と NVS の別ストアにあり、バックアップに含まれない。
- USB は #20 の `BACKUP` / `RESTORE`、`giii usb backup` / `restore` を使う。通常 backup は本体の export 同意を経る。開発者 session は既存の明示許可に従う。復元は既存の検査・publisher 確認・断電復旧を使う。

## ストレージサービス（`giii.storage`）

- アプリ毎のファイル handle（supervisor の handle 表、所有者照合）。終了・障害時は `on_owner_exit` で
  全て閉じる。
- 容量: アプリの使用量（data + cache）を数え、上限（既定は空き容量のみ、`giii_storage_set_quota` で設定）
  を超える書込みは `GIII_ERR_QUOTA`。一律の固定上限は設けない。
- カード抜去 (`giii_storage_unmount`): 開いている handle は以後 `GIII_ERR_UNAVAILABLE` になり、全アプリに
  `GIII_EVT_STORAGE_CHANGED` が届く。再 mount 後も古い handle は使えない（mount epoch で区別）。

## SD・SPI2 と全体 USB export（#4 / #21）

HAL の `giii_hal_spi2_init` が SPI2 を一度だけ初期化する。LCD と SDSPI は同じ
`spi_master` の device bus lock を使う。GPIO35 は LCD transaction の pre callback で
D/C 出力へ、post callback で出力を無効にして SD MISO 入力へ戻す。
LCD command + payload / 描画 band の lease は既存の acquire/release の範囲で保つ。

`sd_glue` は `/sd` の FAT を mount し、独立した `giii.storage.sd` に接続する。
内部 OS 設定・復旧の `/sys` は切り替えない。アプリ／package の媒体は起動時に選び、
SD 抜去・USB 公開後に内部の別データへ自動 fallback しない。
SD なしの起動時は既存の内部経路で Shell と標準設定・復旧を使える。

未挿入は `UNAVAILABLE`、FAT 破損は `CORRUPT`、書込み保護は read-only として扱う。
SD を自動 format しない。カード検出 GPIO がないため bounded status poll と I/O error で抜去を検出し、
再挿入は明示した再試行で行う。read-only mount は mkdir/reconcile を行わず、write/remove/save API を拒否する。
raw CSD の書込み保護判定・抜去 timeout は firmware と実機で未検証である。

全体 export は所有者が明示して選ぶ別経路である。**全 package・全アプリの private data・写真・録音を PC へ公開する**。
内部 `/sys` と NVS の鍵は公開しない。app handle を無効化して FAT を unmount した後にだけ raw sector を MSC へ渡す。
PC の所有を終了してから再 mount し、検査・復旧を行う。同じ volume を FAT と PC が同時に所有しない。
read-only card の MSC 書込みも拒否する。#20 の小さい import volume は別のまま使う。

SD I/O の busy window は camera の `GIII_LOAD_SD` に結線する。これは負荷 offer の設計値を選ぶ配線であり、
FPS／録音欠落／SD latency を保証する測定値ではない。sector ごとの実処理は bus lock に従い、
帯域・長時間 write の調整は実機の組合せ測定後に行う。

## Picker / share の限定 handle（#22）

OS-only の `giii_storage_grant_media` は明示した `/media` 内の **一つの file** にだけ handle を発行する。
普通の `giii_storage_open(..., MEDIA, ...)` は拒否のままである。
path traversal、directory、truncate、曖昧な create を拒否する。新規 file は create+exclusive のみ。
handle は所有者とサービスを照合し、終了・抜去・export と mount epoch の変更で使えなくなる。
Shell は一覧と選択を担当し、アプリへ実 path を渡さない。通常 app data の quota に shared media の容量を混ぜない。
SDK から picker を呼ぶ binding は #27 の担当範囲であり、ここでは Shell glue callback と storage core までを提供する。

## 秘密の保存暗号化

`giii_secret_*` は OS-only で、既存 Monocypher の XChaCha20-Poly1305 を使う。
`GSE1 | nonce(24) | tag(16) | ciphertext` を既存の世代付き save に保存し、store と slot を認証対象にする。
outer CRC を再計算した改ざん、違う鍵、slot/store の差替えも認証で拒否する。
失敗時は出力・長さを消し、鍵と一時 buffer は確実に消去する。通常 save の耐断電 commit と同じ経路を使う。

firmware の Wi-Fi 保存は `/secrets/os` に分離した。旧 plaintext slot は encrypted commit 成功後に削除する。
OS の署名鍵と異なる device storage key を NVS `giii_secret` namespace に保存する。
初回 provision は RF/ADC 初期化前に SAR entropy を明示して生成し、すぐ無効にする
（[ESP-IDF の RNG 制約](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32s3/api-reference/system/random.html)）。
nonce は random prefix と monotonic counter。counter を NVS に commit **してから**使い、失敗した save でも再利用しない。
counter の欠落・overflow、鍵の異常は保存を拒否する。NVS の自動 erase はしない。
明示した設定 reset は暗号文を消し、鍵異常時はこの namespace だけを消して再起動で provision する。
USB volume 公開中の reset は拒否し、終了後に再実行する。正常鍵の reset も再起動して RAM の認証情報を消す。

ADR-006 の owner-open に合わせ eFuse / Secure Boot / Flash Encryption は有効にしない。
**NVS の鍵は hardware で保護されていない**。物理 Flash の読み出し・悪意の firmware からの保護、
古い暗号文の replay 防止を保証しない。SD 全体を暗号化する機能でもない。
秘密を含む portable backup の鍵交換・所有者の recovery key・bond 鍵の保存移行は今回の範囲外とする。
別個体へ鍵をコピーせず、鍵紛失時は明示 reset / 再入力、壊れた NVS は復旧手順へ進む。
firmware の NVS commit、entropy、migration と実際の断電は未検証である。

## 実機検証（未実施）

`tests/hardware/registry.json` の `hw.storage.*`、`hw.hal.spi2-sd`、`hw.usb.sd-export` を使う。
未挿入・破損・書込み保護・抜去・再挿入、LCD 同時描画、camera/録音の SD write、
PC から eject／ケーブル抜去／mode 切替、認証情報の再起動・断電と NVS 鍵異常を確認する。

## 未対応

- 実機の SD・SPI2/GPIO35・断電と firmware build（ESP-IDF／Docker 不在）。
- 測定に基づく SD 書込み帯域・camera/録音との scheduling。
- SDK picker binding、秘密を含む暗号化 portable backup、bond 鍵の移行、hardware による鍵保護。

## 今回の host 検証（2026-10-07）

```sh
cmake -S . -B build/host -G Ninja
cmake --build build/host
ctest --test-dir build/host --output-on-failure
uv run --project tools pytest -c tools/pyproject.toml -q
uv run --project tools ruff format --check tools tests/tools
uv run --project tools ruff check tools tests/tools
```

host は ASan/UBSan 有効で 54/54、pytest は 135/135、ruff は成功。
変更した C/C++/header は CI と同じ clang-format 18.1.8 で検査済み。
全 repository の format gate は担当外の既存 5 ファイルで失敗するため成功とは扱わない：
`components/giii_bus/{include/giii/bus.h,src/bus.c,src/hwprofile.c}`、
`components/giii_native/src/runtime.c`、`tests/host/test_bus.c`。これらは変更していない。

Mac host は固定済み WAMR の Darwin/AArch64 source を最小追加してビルドした。
必要なライセンス・hash は `licenses/ledger.json`、`third_party/wamr/VENDOR.json` に記録した。
USB e2e は `tools/.venv` の Python を使う。firmware build／実機試験は実施していない。

fuzz の実行ファイルも同じ `build/host` に置く（既存 LLVM clang を使用）。
以下のビルドと 500 回の smoke は成功。長時間 fuzz の証跡ではない。

```sh
/opt/homebrew/opt/llvm/bin/clang -g -O1 -fsanitize=fuzzer,address,undefined \
  -Icomponents/giii_storage/include -Isdk/include -Ithird_party/monocypher/src \
  tests/fuzz/fuzz_secret.c components/giii_storage/src/secret.c \
  components/giii_storage/src/save.c components/giii_storage/src/memfs.c \
  components/giii_storage/src/fs_util.c components/giii_storage/src/path.c \
  components/giii_storage/src/crc32.c third_party/monocypher/src/monocypher.c \
  -o build/host/fuzz_secret
build/host/fuzz_secret -runs=500
```
