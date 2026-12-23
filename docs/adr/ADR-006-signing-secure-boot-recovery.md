# ADR-006: OS の署名・Secure Boot・復旧の方針

- 状態: Accepted（暫定。出荷鍵と eFuse は、実機の復旧試験を通るまで確定しない）
- 日付: 2026-10-06
- 関連 Issue: #28、#2、#6 信頼、#8 パッケージ、#11 ネイティブ（ADR-012）、#19 公式 index（ADR-009）、#20 USB

## 背景

GiiiCon は、所有者が改造してよい端末である。同時に、公式の更新で壊れてはならない。

ESP32-S3 の Secure Boot v2 と Flash の暗号化は、eFuse を焼く。これは**取り消せない**。

- 一度有効にすると、その鍵で署名していない bootloader と app は起動しない。
- 鍵を失うと、端末は二度と更新できない。

だから、不可逆の設定を選ぶ前に、次の三つを決めて実証する必要がある。

- 更新の信頼性
- 所有者の改造の経路
- 復旧の経路

## 選択肢

| 方針 | 内容 | 利点 | 欠点 |
|---|---|---|---|
| **development** | eFuse なし。開発用の OS 鍵（seed を公開）も信頼する | 誰でも build して書ける | 誰でも署名できる。OTA の署名は意味がない |
| **owner-open（採用：既定）** | eFuse なし。公式の鍵と、所有者が端末で追加した鍵だけを OTA で信頼する。ROM ダウンロードは常に使える | OTA の改ざんを防ぐ。所有者はいつでも自分の firmware を書ける。鍵を失っても、USB 線で戻せる | 端末に物理的に触れる人は、何でも書ける（盗難・悪意の改造は防げない） |
| hardened | Secure Boot v2 と Flash の暗号化（eFuse）。必要なら JTAG と ROM ダウンロードも無効にする | 物理的な改ざんにも耐える | 取り消せない。鍵の喪失は文鎮化を意味する。所有者のカスタム firmware は、所有者の鍵で焼いた場合だけ動く |

## 決定

### profile ごとの方針

| profile | 方針 | 強制する所 |
|---|---|---|
| development、hardware-test | development：開発用の鍵も信頼する | `CONFIG_GIII_OTA_TRUST_DEV_KEY=y` |
| release | owner-open：開発用の鍵を信頼しない。公式の鍵は `CONFIG_GIII_OTA_OFFICIAL_KEY` に入れる | `giii profiles`。開発用の鍵の信頼、または開発用の鍵を公式として設定すると、失敗にする |
| すべて | eFuse、Secure Boot、Flash の暗号化、hardware の anti-rollback を**自動では有効にしない** | `giii profiles` の `FORBIDDEN_ALL` |

- **hardened の扱い**：hardened は**選べる方針として残す**。ただし、条件がそろうまでは、build にも手順にも入れない。条件は次のとおり。
  - 所有者の鍵で焼く手順を、実機で通す。
  - 鍵を失ったときの扱いを、所有者が読める形で同梱する。
  - 復旧の試験を実機で通す（Issue の受け入れ条件）。
- **ロック後の約束**：ロックした後に、署名のない任意の firmware へ戻せるとは約束しない。

### 鍵の分離

| 鍵 | 用途 | 置き場所 |
|---|---|---|
| OS 鍵（公式） | OS の image（GOS1）だけ | 秘密鍵は、保護された release 作業の外に出さない。repo、CI のログ、開発者の端末には置かない |
| OS 鍵（所有者） | 所有者が自分の OS build に署名する | 所有者の PC。端末には公開鍵だけを、端末での確認を経て入れる |
| OS 鍵（開発用） | 開発と試験の build | seed を公開している（`giii os devkey`）。release は信頼しない |
| パッケージ・publisher 鍵（#8） | アプリ、theme、profile | 作者 |
| index の鍵（#19、ADR-009） | 公式ライブラリの metadata | root はオフライン |

- **用途ごとの検証**：形式（GOS1 と GPK1）と、検証する側の鍵束が別である。だから、ある用途の鍵で署名したものが、別の用途で通ることはない。
- **秘密鍵の扱い**：repo の試験鍵は、すべて公開の seed から作る。

### 古い version の拒否（anti-rollback）

- **security version の下限**：image ごとに `security_version` を持つ。端末は、自分が**commit した**最高の security version を下限として NVS に持ち、それより低い image を断る。
- **security version を上げる時**：直さなければならない問題を直したときである（`firmware/os-version.json`）。
- **version の比較**：version（semver）が今より古い image も、既定では断る。所有者が明示したときは入れられる。ただし、security version の下限は変えられない。
- **下限の限界**：下限はソフトウェアの記録である。Flash を物理的に書き換えられる人には、下げられる。eFuse による hardware の anti-rollback は、hardened でだけ使う。

### 鍵の漏洩と更新

- **公式の鍵が漏れたとき**：
  1. 新しい鍵を入れた OS を、古い鍵で署名して出す。
  2. その OS は、古い鍵を取り消し済みとして持つ。
  3. 同時に security version を上げて、古い OS に戻れないようにする。
- **古い鍵だけを信頼する端末**：漏れた鍵で署名された偽の更新を受け入れうる。所有者には、USB と ROM ダウンロードで正しい OS を入れる手順を案内する（recovery.md）。
- **所有者の鍵**：所有者が USB で取り消せる（`giii usb os-key --revoke`）。
  - 取り消した鍵は記録に残る。だから、同じ鍵を再び追加することはできない。
  - 公式の鍵も、所有者が自分の端末で取り消せる。
- **鍵の更新**：上の手順と同じである。新しい鍵を信頼する OS を、今信頼されている鍵で署名して配る。

### 開発者の build

- **開発用の build**：development と hardware-test の build は、開発用の鍵を信頼する。だから、誰の build でも USB で入れ替えられる。
- **開発用の鍵で署名した image**：release の端末は、開発用の鍵で署名された image を断る。
- **所有者が自分の build を入れるには**：所有者の鍵を追加してから、それで署名する。または ROM ダウンロードで書く。

### 復旧（SD・ネット・公式 server に頼らない）

1. **bootloader の巻き戻し**（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`）：commit していない OS は、次の reset で元に戻る。
2. **セーフモード**：各 OS に内蔵している。入り方は三つある。
   - 電源ボタン
   - 起動の連続失敗
   - 設定の破損
3. **USB の管理 protocol**：OS の修復、バックアップ、パッケージの削除ができる。
4. **ESP32-S3 の ROM ダウンロード**：mask ROM にあり、上の全部が壊れても使える。eFuse で無効にしない限り、端末は文鎮にならない。

- **別の復旧 partition**：置かない（ADR-005）。

### release の一式

`giii os release` が、次のものを一組として作る。

- 工場出荷の image
- 署名した更新 image
- 書き込みの offset
- 由来（`giii-build.json`）
- SBOM と notice
- 復旧の説明書（`RECOVERY.md`）
- `SHA256SUMS`

一式は、どの release でも保存する。

## 影響

- **Native ELF の扱い**：release でのネイティブ ELF（ADR-012）は、owner-open のまま保留する。メモリ保護を外すかどうかは、hardened の判断と一緒に決める。
- **公式 OS 鍵がないとき**：公式の OS 鍵が決まるまでは、release の端末は、所有者の鍵の OTA だけを受け付ける。
- **要求の減少**：要求（#1）を減らす変更はない。

## 証跡

- **host**：`tests/host/test_ota.c`（全段階の断電、拒否）、`tests/host/test_usb.c`、`tests/tools/test_ostool.py`、`tests/tools/test_checks.py`（profile の規則）、`tests/tools/usb_companion_e2e.py`。
- **QEMU**：hardware-test の boot suite で `ota.boot_state`、`ota.refuse_other_board`、`ota.write_verify_inactive`。
- **実機**：まだである（`hw.ota.*`）。
- **再現**：
  - `./tools/check.sh`
  - `uv run --project tools giii fw qemu --profile hardware-test`
  - `uv run --project tools giii os release --profile release --out dist/`
