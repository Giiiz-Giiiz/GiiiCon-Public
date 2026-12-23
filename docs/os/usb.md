# USB サイドロードと PC コンパニオン（#20）

PC から USB で、公式に登録されていないアプリ・テーマ・プロファイルを入れる。経路は 2 つある。

- **CDC 管理プロトコル**：開発者と companion（`giii usb` CLI・GUI）向けの標準の経路。
- **USB ドライブ（MSC）**：一般の利用者向け。`.giii` ファイルをドラッグ＆ドロップでコピーする。

どちらの経路でも、受け取ったパッケージは端末の package manager（#8）が検証し、commit する。

構成は [ADR-008](../adr/ADR-008-usb-transport-and-import-volume.md) で決めた。USB をコントローラー・MIDI・外付け機器に使うモードは [usb-otg.md](usb-otg.md)（#21）にある。

| 部品 | 場所 |
|---|---|
| フレームと decoder | `components/giii_usb/src/proto.c`（host と device で共通） |
| 管理 server | `components/giii_usb/src/server.c` |
| MSC 状態機械 | `components/giii_usb/src/msc.c` |
| import 検査 | `components/giii_usb/src/import.c` |
| device の経路（USB-Serial/JTAG ／ TinyUSB） | `components/giii_usb/src/usb_esp.c` |
| firmware 側（確認画面、import ボリューム） | `firmware/main/usb_glue.c` |
| PC 側 client（CLI と GUI が共用） | `tools/src/giii_tools/usbproto.py`、`usbcli.py`、`usbgui.py` |
| host simulator | `examples/usb_sim`（`build/host/giii_usb_sim`） |

## フレーム

CDC を流れるバイトは、すべてフレームに入れる。ログも LOG フレームで送る。そのため、管理の通信、転送データ、ログが、構造のない同じ stream に混ざることはない。

```
off size
0   2    SOF 0xA5 0x47
2   1    framing version (1)
3   1    kind: 1 REQ (PC→端末) / 2 RESP / 3 EVT / 4 DATA
4   2    request id (LE)
6   2    command (LE)。DATA では転送 id
8   2    payload 長 (LE)。上限は HELLO で決めた値（最大 4096。実機は受信バッファ 4 KB に余裕を残すため 1024 を返す）
10  2    CRC-16/CCITT-FALSE（byte 0..9）
12  len  payload（REQ／RESP／EVT は JSON、DATA は u32 offset + データ）
..  4    CRC-32（payload）
```

- **header の CRC**：ログの文字列などに SOF が偶然現れても、payload を待たずに偽のフレームとして捨てられる。
- **再同期**：どんな誤りでも、偽の SOF の 1 byte 後から探し直す。そのため、ごみの直後にある本物のフレームを取りこぼさない。
- **noise**：フレームの外にあるバイト（ROM の起動文字列、取りこぼした printf）は「noise」として数え、CLI が `--console` のときだけ表示する。noise を命令として解釈することはない。
- **異常な長さ**：上限を超える長さは header の時点で拒否する。

### command

| cmd | 名前 | 必要な段階 | 内容 |
|---|---|---|---|
| 0x01 | HELLO | — | `{"proto":[min,max],"max_payload":n}` → 合意した version と上限。範囲が重ならなければ `GIII_ERR_INCOMPATIBLE` と端末が対応する範囲を返す |
| 0x00 / 0x02 | PING / INFO | HELLO | INFO は、pairing の前は名前と protocol だけを返す |
| 0x03 | PAIR | HELLO | 本体で「この PC を許可しますか？」と尋ねる |
| 0x04 | DEV | PAIRED | 開発者セッション（`minutes` は 1〜60、`native` を付けるとネイティブコードも許可）。本体で許可を得る |
| 0x10 | LIST | PAIRED | `{"from":i}` → packages と `next`（ページ分け） |
| 0x20 / DATA / 0x21 | UPLOAD | PAIRED | `{"size","sha256"}` → `xfer` と `chunk`。DATA を送るごとに `{"next","done"}` が返る |
| 0x11 | INSTALL | PAIRED | `{"xfer","replace"}`。確認の段階は下の表のとおり |
| 0x12 | UNINSTALL | PAIRED | `{"id","keep_data"}` |
| 0x13 | RUN | PAIRED | `{"id"}`。検証してから起動する |
| 0x14 | LOGS | DEV | `{"on"}`。ログを LOG イベントとして送る |
| 0x15 / 0x22 | BACKUP / READ | PAIRED | backup を作り、`xfer`、`size`、`sha256` を返す。READ（`offset`）に DATA で答える |
| 0x16 | RESTORE | PAIRED | upload した backup で、アプリのデータを置き換える |
| 0x17 | OS_UPDATE | PAIRED | `size`・`sha256`・`header`（GOS1 の先頭 224 byte の hex）。確認の前に header を検査し、承認後の DATA を使っていない OS slot へ書く。終わると `restart`（[ota.md](ota.md)） |
| 0x19 | SETTINGS_EXPORT | PAIRED | 本体で確認したあと、持ち運べる設定を `profile.json` で返す（秘密・端末固有の値は含めない、[settings.md](settings.md)） |
| 0x18 | OS_KEY | PAIRED | `pub`（64 hex）・`revoke`。所有者の OS 署名鍵を追加・取り消す。本体で確認する |
| 0x06 / 0x23 | CANCEL / CLOSE | HELLO／PAIRED | 確認待ちの要求や転送を取り消す |
| 0x05 | BYE | HELLO | 段階を CHARGE に戻す |

イベントは 4 種類ある。

- `0x80 PENDING`：本体で確認を待っている
- `0x81 LOG`
- `0x82 STATE`：本体の画面と同じ状態
- `0x83 LOG_LOST`：ring が溢れたため捨てたログの数

### 再送、タイムアウト、取り消し

- **要求の再送**：PC は、応答がなければ同じ request id で送り直す。変更を伴う command（PAIR、DEV、INSTALL、UNINSTALL、RUN、BACKUP、RESTORE、UPLOAD）は、端末が最近 8 件の id を覚えていて、同じ応答を返し直す。実行は 2 回しない。確認待ちの間は PENDING を返し直す。
- **転送**：chunk は offset を明示して送る。抜けた chunk、重複した chunk、先の chunk が来ても、端末は `next` を返すだけである。PC は `next` から送り直す。最後の chunk で全体の SHA-256 を確かめ、一致しなければ転送全体を捨てる。
- **タイムアウト**：
  - 本体での確認は 60 秒。過ぎると `GIII_ERR_TIMEOUT`。
  - 転送は、30 秒何も来なければ破棄し、途中のファイル（`/staging/usb-N.part`）も消す。
  - 開発者セッションは、期限が来ると PAIRED に戻る。
- **切断**：ケーブルを抜く、port を閉じる（DTR が落ちる）、新しい HELLO が来る、のどれかで CHARGE に戻る。このとき転送を破棄し、本体の確認画面を閉じる。

## 信頼の段階と本体での確認

| 段階 | できること |
|---|---|
| CHARGE | HELLO だけ。充電のために繋いだだけでは、何も見せない |
| HELLO | PING、INFO（名前のみ）、PAIR |
| PAIRED | 一覧、起動、転送。変更とデータの取り出しは、1 回ずつ本体で確認する |
| DEV | 署名のない VM パッケージのインストール、削除、backup、ログを、1 回ずつ尋ねずに行う |

- **ネイティブコードの扱い**：`native-elf` と extension はサンドボックスの外で動く。そのため DEV でも別の確認（`INSTALL_NATIVE`）を出す。省けるのは、セッションを `native` 付きで開き、そのとき本体で別に許可した場合だけである。
- **未署名とネイティブの同意は別物**：未署名の VM パッケージへの同意（`INSTALL_UNSIGNED`）とネイティブコードへの同意は、別の確認である。片方の許可で、もう片方は済まない。MSC の import でも同じで、`GIII_IMPORT_OK_UNSIGNED` と `GIII_IMPORT_OK_NATIVE` を別々に要求する。
- **別の作者のパッケージ**：別の publisher のパッケージを置き換えるときは、`replace` を付けたうえで本体の確認が要る。
- **確認画面**：本体の確認画面は、OS の system layer に出す（GIII_LAYER_SYSTEM）。
  - 確認中のタッチは、アプリに届かない。アプリが「許可」を押すことはできない。
  - HOME（電源ボタンの短押し）は「拒否」になる。
  - 画面がない場合は、すべて拒否する。

## 経路（Kconfig `GIII_USB_TRANSPORT`）

| profile | 経路 | console |
|---|---|---|
| development、hardware-test | USB-Serial/JTAG。CDC のみで、MSC はない | 同じ USB-C のまま。companion が繋がっている間は、ログを LOG フレームで送る（購読していなければ捨てる）。生の文字列としては流さない |
| release | USB OTG（TinyUSB）。CDC-ACM と MSC の composite | UART0 |

## USB ドライブ（MSC）と import

1. companion なしで PC に繋ぐと、3 秒後に本体が「PC に USB ドライブとして接続しますか？」と尋ねる。
2. 許可すると、MSC 状態機械が次の順に進む。

   ```
   normal → quiesce → flush/unmount → EXPORTED → 取り出し／抜去／本体で完了 → remount/check → import → normal
   ```

3. PC に見えるのは、`import` partition（1 MB の FAT）だけである。OS・パッケージ・アプリのデータは別のボリュームにあるので、PC と firmware が同じ FAT を同時に mount することは構造上ない。
4. EXPORTED の間、他の利用者は `giii_msc_acquire()` で `GIII_ERR_BUSY` と理由を受け取る。
5. 取り出した後、ファイルを次のように分ける。

| ファイル | 扱い |
|---|---|
| `._*`、`.DS_Store`、`.Trashes`、`Thumbs.db` など OS の補助ファイル | 無視する |
| `.part`、`.tmp`、`.crdownload`、size 0 | 未完了として、そのまま残す |
| `.giii` 以外 | 対象外 |
| `.giii` | 構造、hash、署名、manifest を検査する。壊れたものは CORRUPT。取り出さずに抜いた場合は未完了扱いにして、コピーし直してもらう |

   - 検査に通ったものは、必要な同意を 1 つずつ確認してからインストールする。
   - コピーは package manager の staging に取り、その copy を検証し直してインストールする。
   - 成功したファイルは `done/` に移す。package manager が拒否したファイルは `rejected/` に移し、理由を `.txt` に書く。publisher の変更や容量不足のように、後で解決できる拒否のときは、ファイルをそのまま残す。
6. mount できないボリュームは FAILED になる。本体から再試行するか、初期化（`giii_msc_recover`）する。
7. 初回の起動では、空の FAT を作る。

import 画面と最低限のフォントは、firmware に組み込まれている（SD には依存しない）。

## PC コンパニオン

- **CLI**：Windows、macOS、Linux で同じ Python の client を使う。ブラウザーの API には依存しない。実機につなぐには pyserial が要る（`uv sync --project tools --extra hw`）。

```
giii usb --port /dev/ttyACM0 info          # Windows: --port COM5、macOS: --port /dev/cu.usbmodem1101
giii usb --port COM5 install my-app.giii
giii usb --port COM5 list
giii usb --port COM5 --dev logs            # 開発者セッションを開いて、ログを流す
giii usb --port COM5 backup dev.example.app app.gbk
giii usb gui                               # 簡単な GUI（Tk）
giii usb --sim "build/host/giii_usb_sim --root /tmp/dev" install app.giii   # simulator
```

- **GUI**（`giii usb gui`）：port を選び、接続し（本体が許可を尋ねる）、`.giii` を選んでインストールする。削除、起動、backup、restore もできる。
- **ドラッグ＆ドロップ**：一般の利用者がドラッグ＆ドロップで入れる経路は、USB ドライブ（MSC）である。

## 試験の状況

- **host**：
  - `tests/host/test_usb.c` で次を確認している。
    - フレーム：ログの混入、偽の SOF、CRC の誤り、長すぎる長さ、1 byte ずつの入力、ごみの嵐
    - 信頼の段階：pairing の拒否と許可、切断と新しい HELLO で段階が戻る
    - 転送：chunk の欠落、重複、先行、SHA の不一致
    - 確認の種類：未署名、署名付き、ネイティブ
    - 再送の重複排除
    - 開発者セッション：期限切れと、ネイティブの別同意
    - ログ：LOG フレームと LOG_LOST
    - backup と restore の往復
    - タイムアウト：確認、転送の放置
    - 取り消しと、切断による後片付け
    - 容量と大きさの上限、ボリュームが使えないときの拒否
    - MSC 状態機械：拒否、待ち、取り出し、取り出さない抜去、充電のみ、本体で完了、FAILED と初期化、quiesce のタイムアウト
    - import：補助ファイル、未完了、破損、未署名とネイティブの別同意、done/ と rejected/
  - `tests/tools/usb_companion_e2e.py`（ctest の `usb_companion_e2e`）：Python の companion と C の server（simulator）を次の点で突き合わせている。
    - pairing
    - インストール、一覧、起動
    - ログ
    - backup と restore
    - 削除
    - 4 回に 1 回書き込みを失う経路でも、1 回だけインストールされること
    - 拒否
  - `tests/tools/test_usbproto.py`：CRC の値が C 側と一致すること。
- **fuzz**：`tests/fuzz/fuzz_usbproto.c` は、任意のフレーム列と答えを server に入れる。90 秒・約 100 万回で、crash も sanitizer の報告もなかった。
- **GUI**：xvfb 上で simulator に接続し、一覧が出ることを確認した。人が操作しての確認はまだである。
- **firmware**：development、hardware-test、release（TinyUSB）の 3 profile が予算内で build できる。QEMU の起動で `companion protocol on USB-Serial/JTAG` の行が出ることを確認した。

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`hw.usb.*`）。

- USB-Serial/JTAG での companion の接続と、console との共存
- OTG（release）での enumerate、Windows・macOS・Linux それぞれでの CDC と MSC
- MSC の取り出し、コピー中の抜去、端末の再起動、容量不足、壊れたボリュームからの復旧
- 本体の確認画面のタッチ座標と、HOME による拒否
