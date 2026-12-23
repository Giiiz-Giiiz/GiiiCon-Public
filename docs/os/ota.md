# OS の更新・巻き戻し・セーフモード（#28）

更新や自作の拡張で、端末を使えなくしないための仕組みである。

- **方針**：署名、鍵、Secure Boot、復旧の方針は [ADR-006](../adr/ADR-006-signing-secure-boot-recovery.md) で決めた。Flash の配分は [ADR-005](../adr/ADR-005-flash-layout.md) で決めた。
- **所有者向けの手順**：[recovery.md](recovery.md)。release の一式に `RECOVERY.md` として同梱する。
- **確認の状況**：実機での確認はまだである（`hw.ota.*`）。
  - host：更新の全段階で断電を注入した。
  - QEMU：実際の esp_ota で、使っていない slot への書き込み、読み戻し、拒否を確かめた。

## 部品

| 部品 | 役割 |
|---|---|
| `components/giii_ota`（portable） | GOS1 形式の検査、鍵の管理、更新の段階、更新記録の復元、起動の判断 |
| `firmware/main/ota_glue.c` | esp_ota と bootloader の巻き戻し、NVS（更新記録・所有者の鍵・起動失敗の回数）、健康確認、セーフモード、USB |
| `giii os`（PC） | `pack`（署名した `.gos` を作る）、`verify`、`devkey`、`release`（出荷の一式） |
| USB 管理 protocol | `OS_UPDATE`（0x17）、`OS_KEY`（0x18）。PC の `giii usb os-update` と `giii usb os-key` |

## OS image（GOS1）

アプリの image（ESP-IDF の `.bin`）の前に、224 byte の header を付ける。

- **header の中身**：
  - 対象のボード
  - version（semver）
  - security version
  - 設定の schema
  - image の長さと SHA-256
  - build id
  - 鍵 id
  - Ed25519 の署名。対象は先頭 160 byte。
- **形式の定義**：`components/giii_ota/include/giii/ota/ota.h` と `tools/src/giii_tools/ostool.py`。
- **二つの実装の一致**：PC の packer と端末の parser が同じ結果を出すことを、`tests/fixtures/ota` で確かめている。

端末は、**1 byte も書く前に**、次のものを断る。

| 断るもの | 表示する理由の例 |
|---|---|
| GOS1 でないもの | `not a GiiiCon OS image (GOS1)` |
| header の形式・長さが未知のもの | `image metadata of an unknown format (header 256, flags 0)` |
| 知らない鍵、取り消した鍵 | `signed with a key this device does not know (…)` / `signed with a revoked key (…)` |
| 署名が合わないもの（改ざん） | `the signature does not match: the image was altered` |
| 別のボード用 | `for board m5stack-core2; this device is m5stack-cores3-lite` |
| security version が下限より低いもの | `security version 1 is below 2, the newest this device ran: …` |
| 今より古い version（所有者が許可しない限り） | `version 0.0.9 is older than the running 0.1.0` |
| slot に入らない大きさ | `image of … bytes does not fit the …-byte slot` |
| 設定の schema がない metadata | `image metadata without a settings schema` |

書いた後も、さらに確かめる。

- **hash**：flash から**読み戻した**内容の hash を、署名された hash と比べる。送られた内容ではなく、flash にあるものを確かめる。
- **起動できる image か**：`esp_ota_end` が、app image として起動できる形かを確かめる。

## 更新の段階と断電

```
受信・書込（非 active slot） → 検証 → 起動 slot の切替 → 再起動
  → 試験起動（bootloader: pending verify） → 健康確認 → commit（巻き戻しを取消）
```

| 断電した場所 | 次の起動 | 記録の状態 |
|---|---|---|
| 受信中、検証中 | 元の OS。起動 slot は変わっていない | `idle`。「更新が途中で止まりました。OS は変わっていません」 |
| 起動 slot を切り替えた直後（記録の前） | 新しい OS の試験起動 | `trial`。slot の状態から復元する |
| 試験起動中（commit の前） | bootloader が元の OS を起動する | `rolled back`。「起動を確認できなかったため、…に戻しました」 |
| commit 直後（記録の前） | 新しい OS | `committed`。slot が VALID であることから復元し、下限も上げる |

この表のすべての行を host で確かめた（`tests/host/test_ota.c`）。

- **試験の方法**：bootloader と同じ規則で動く flash の模型を使う。規則は次のとおり。
  - NEW の slot を起動すると PENDING にする。
  - PENDING のまま再び起動すると INVALID にして、もう一方を起動する。
- **断電の位置**：更新と commit の、すべての書き込み・記録・切替・commit 操作の直前で、電源を落とした。
- **確かめたこと**：どの位置で落としても、次のことが成り立つ。
  - 端末は VALID の OS で起動する。
  - その OS が新旧のどちらかを、記録が正しく示す。
  - もう一度更新できる。

## 健康確認と巻き戻し

- **健康の条件**：supervisor、内部 storage、shell が起動し、決定から 10 秒動いたこと。満たせば、試験中の OS を commit する（`esp_ota_mark_app_valid_cancel_rollback`）。
- **巻き戻し**：commit の前の reset は、何であっても元の OS へ戻す。panic、watchdog、電源断のどれでも同じである。これは bootloader が行う（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`）。
- **設定を読めない試験 OS**：commit せず、自分を無効にして元の OS へ戻る（`giii_boot_decide` の `rollback`）。
- **security version の下限**：commit したときに上げる。試験中の OS は、まだ下限を上げない。だから、巻き戻した後の元の OS が自分を入れ直せなくなることはない。

### 古い OS に戻ったときの設定とセーブ

- **世代**：設定とセーブは、世代付きの save（#7）に schema 番号と一緒に残る。
- **古い OS が読むもの**：古い OS は、**自分が読める schema のうち、最も新しい世代**を読む（`giii_save_read_compatible`）。新しい OS が書いた、新しい schema の世代は読まない。新しい世代は消さずに残す。
  - 信頼設定（#6）は、すでにこの方法で読んでいる。
- **読める世代が残っていない場合**：同意は fail closed になる（もう一度尋ねる）。アプリのセーブは、アプリの移行規則（#7）に従う。
- **新しい OS の約束**：新しい schema の書き込みは、commit の後に行う。試験起動中に古い世代を上書きしない。
- **残る世代の数**：世代は 3 つまで残す。新しい OS で 3 回以上保存した後に戻すと、古い schema の世代がもう無いことがある。そのときは上の fail closed になる。

## セーフモード

内蔵の shell だけで起動する。

- **読み込まないもの**：ネイティブアプリ、自動起動、追加の theme・shell・widget。theme、shell、widget は、#23 で作るときに `ota_glue_safe_mode()` を見る。
- **使えるもの**：VM のアプリ（WASM、Lua）は隔離されていて止められるので、所有者が手で起動できる。
- **入り方**（どれもタッチは要らない）：
  1. 電源を入れ、起動画面の間に**電源ボタンを短く押す**（何度か押してよい）。
  2. **起動に 3 回続けて失敗する**。数えるのは、panic か watchdog で、起動してから 60 秒以内に reset した場合である。
  3. **OS の設定を読めない**：内部 storage の mount に失敗した、または設定が壊れている。
  4. 設定 > 復旧 >「復旧モードで再起動」（#22）。
- **出方**：セーフモードは、その起動の間だけ続く。普通に再起動すれば、通常の起動に戻る。
- **セーフモードでできること**：
  - shell から、壊れたパッケージの削除と無効化。
  - USB からの OS 修復、バックアップ、パッケージの削除（#20）。
- **試験中の OS の扱い**：試験中の OS がセーフモードの条件を満たしても、起動失敗の回数では判断しない。試験中の OS は、bootloader が巻き戻すからである。

## USB からの OS 更新

```sh
giii os pack build/fw-development/artifacts --out os.gos     # 開発用の鍵で署名
giii usb os-update os.gos --port /dev/ttyACM0                # 端末で「OSを更新しますか？」
giii usb os-key <公開鍵 64 hex> [--revoke]                   # 所有者の OS 鍵
```

- **確認の前**：PC は header を先に送る。端末は、確認を出す**前に**、上の拒否の表を全部確かめる。
- **確認の内容**：所有者の確認には、元と先の version、security version、鍵の種類（公式／所有者／開発用）、大きさを出す。
- **送る中身と検証**：承認されると、PC は `.gos` 全体を chunk で送る。端末は、ファイル全体の SHA-256 も確かめる。
- **途中で抜けたとき**：ケーブルが抜けたり、取り消したり、時間切れになったりすると、書きかけの slot は捨てる。
- **送り終えたとき**：端末は 1.5 秒後に再起動する。新しい OS は、健康確認を通ると commit する。
- **試験の状況**：
  - `tests/host/test_usb.c`：server の経路。
  - `tests/tools/usb_companion_e2e.py`：PC tool で作った image を、simulator 上の実際の更新 core へ送る。別ボード、更新と commit、下限での拒否を確かめる。

## 鍵

| 鍵 | どこに | 誰が | 信頼する profile |
|---|---|---|---|
| 公式 OS 鍵 | 公開鍵だけを `CONFIG_GIII_OTA_OFFICIAL_KEY` に入れる。秘密鍵は保護された release 作業の外に出さない | OS の保守者 | release（設定したとき）、他の profile でも可 |
| 所有者の鍵 | 端末の NVS。USB で、端末の確認を経て追加・取り消しする | 端末の所有者 | すべて |
| 開発用の鍵 | `giii os devkey`（`components/giii_ota/include/giii/ota/dev_key.h`） | **誰でも**（seed を公開している） | development と hardware-test だけ |

- **鍵の分離**：OS の鍵は、パッケージや publisher の鍵（#8）とも、index の鍵（#19）とも分ける。
  - OS の image は、OS 鍵でしか通らない。
  - OS 鍵で署名したパッケージは、パッケージとしては通らない。
- **release の検査**：`giii profiles` は、release で次の二つを失敗にする。
  - 開発用の鍵を信頼すること（`CONFIG_GIII_OTA_TRUST_DEV_KEY`）。
  - 開発用の鍵を公式の鍵として設定すること。
- **公式の鍵がないとき**：公式の鍵が未設定の release は、所有者が追加した鍵の image だけを受け付ける。

漏洩、更新、古い version の拒否は、ADR-006 に書いた。

## Flash の配分

| partition | 大きさ | 用途 |
|---|---|---|
| nvs | 24 KB | 更新記録、所有者の OS 鍵、起動失敗の回数、PHY |
| otadata | 8 KB | bootloader の slot 選択と試験状態 |
| ota_0 / ota_1 | 6 MB × 2 | A/B の OS |
| storage | 2.9 MB | OS の設定、パッケージ DB、信頼設定（内部 FAT） |
| import | 1 MB | USB の import ボリューム（#20） |

- **実際の大きさ**（2026-10-06 の build）：
  - development の app は 1.71 MB。budget は 2 MB、slot は 6 MB。
  - 日本語 font、WASM、Lua、native loader をすべて含む。
- **復旧の partition**：別には置かない（ADR-005）。SD やネットを使わない復旧の経路は、次の二つである。
  - 各 OS が持つセーフモードと USB 修復。
  - ESP32-S3 の ROM ダウンロードモード。mask ROM にあり、書き換えられない。eFuse を焼かない限り、常に使える。

## 試験の状況

- **host**（`tests/host/test_ota.c`）：
  - 更新と commit、試験起動での巻き戻し
  - 全操作位置での断電
  - 拒否（ボード、未知の鍵、取り消した鍵、改ざん、下限、古い version、大きさ、metadata）
  - 中身の hash 違い、flash の化け、データの過不足
  - header の全 byte と bit の反転
  - 起動の判断
  - 巻き戻した後の設定の世代
  - PC tool の image
- **pytest**（`tests/tools/test_ostool.py`）：pack と parse、改ざん、鍵、開発用の鍵の header、fixture。
- **fuzz**（`tests/fuzz/fuzz_ota.c`）：
  - 入力を試験鍵で署名し直す。こうすると、署名の後の検査まで届く。
  - 受け付けた header は、slot に入り、下限以上で、同じボードであることを確かめる。
- **QEMU**（boot suite、hardware-test）：
  - `ota.boot_state`
  - `ota.refuse_other_board`
  - `ota.write_verify_inactive`：PC tool の image を、使っていない slot へ esp_ota で書き、読み戻し、hash を確かめる。中身が app image でないので、起動 slot にはならない。起動 slot が変わらないことを確かめる。
- **実機**：まだである。`tests/hardware/registry.json` の `hw.ota.*` を参照する。
  - 本物の image での更新と試験起動
  - 実際の bootloader による巻き戻し
  - 電源ボタンによるセーフモード
  - 実際の断電
  - ROM ダウンロードによる復旧

## 既知の制約

- **下限の保存場所**：security version の下限は NVS にある。flash を物理的に書き換えられる人には、下げられる。hardware の anti-rollback（eFuse）は使わない（ADR-006）。
- **セーフモードの電源ボタン**：AXP2101 の PEK の latch を読む。電源を入れたときの押下が latch されるかどうかは、実機で確かめる（`hw.ota.safe-key`）。
- **更新中の画面**：USB の確認画面と shell の通知だけである。進捗の bar はない。
- **Wi-Fi での OS 更新**：配布の host が決まってから行う（公式 index #19 と同じ経路）。

## hardware

`tests/hardware/registry.json` の `hw.ota.*` を参照する。
