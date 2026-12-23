# ADR-005: Flash の配分（A/B OTA・NVS・復旧）とサイズ予算

- 状態: Accepted（暫定。実機での書込み・更新の試験を待つ）
- 日付: 2026-10-06
- 関連 Issue: #28、#2、#3（budget）、#7 ストレージ、#20 USB

## 背景

CoreS3 Lite の Flash は 16 MB である。この中に、次のものを置く必要がある。

- 更新に耐える A/B の OS slot
- bootloader の状態
- NVS
- OS の設定とパッケージ DB
- USB の import ボリューム

あわせて、SD カードに頼らない最低限の復旧を用意する必要がある。

`firmware/partitions.csv` の配分は暫定だった。実際の binary の大きさを測ってから決めることにしていた。

## 測定（2026-10-06、`giii fw build`）

| profile | app の大きさ | 内容 |
|---|---|---|
| development | 1,706,224 B | 日本語 font、WASM（WAMR）、Lua、native loader、Wi-Fi、カメラ、USB、shell、計測 |
| release | 1,510,736 B | 計測なし、size 最適化、TinyUSB |

budget（`firmware/budget.json`）は 2 MB である。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| **A/B（6 MB × 2）＋ ROM ダウンロード（採用）** | 今の 3.5 倍の余裕がある。更新中も前の OS が残る。復旧は mask ROM にあり、壊れない | 復旧の画面は OS に内蔵する（OS が起動しないときは PC が要る） |
| factory（復旧）partition ＋ A/B | OS が全部壊れても、端末だけで復旧の画面に入れる | 2 MB 以上を使う。factory 自体の更新が難しい。古い factory が、新しい設定の形式を知らない |
| A/B を 4 MB × 2 にして、storage を広げる | 設定とパッケージ DB の容量が増える | 将来の機能の余裕が減る。パッケージは SD に置くので、効果が小さい |

## 決定

`firmware/partitions.csv` を確定する（offset と大きさは変えない）。

| partition | offset | 大きさ |
|---|---|---|
| nvs | 0x9000 | 24 KB |
| otadata | 0xf000 | 8 KB |
| phy_init | 0x11000 | 4 KB |
| ota_0 | 0x20000 | 6 MB |
| ota_1 | 0x620000 | 6 MB |
| storage | 0xc20000 | 2.875 MB |
| import | 0xf00000 | 1 MB |

- **nvs**：更新の記録、所有者の OS 鍵、起動失敗の回数、PHY の較正。
- **otadata**：bootloader の slot 選択と試験状態。
- **storage**：OS の設定、信頼設定、パッケージ DB（内部 FAT）。
- **import**：USB の import ボリューム（ADR-008）。

- **budget**：app の budget は 2 MB のままにする。slot は 6 MB なので、余裕は 3 倍ある。budget を超える変更は、budget の見直しを先に要る（#3）。
- **復旧**：別の partition は置かない。次の四つで、SD とネットのない状態に対応する（ADR-006）。
  - bootloader の巻き戻し
  - 各 OS のセーフモード
  - USB の修復
  - ROM ダウンロード
- **鍵**：OS の公開鍵は app に入れる。所有者の鍵は NVS に入れる。秘密鍵は端末に置かない。

## 影響

- **NVS を消したとき**：NVS を消すと、更新の記録、所有者の鍵、security version の下限が初期化される。
  - 下限は、その OS 自身の security version まで戻る。
  - Secure Boot なしの owner-open では、これを受け入れる（ADR-006）。
- **配分を変えるとき**：配分を変える更新は、OTA ではできない。partition 表は bootloader と同じく、ROM ダウンロードで書く。だから、この表は長く保つ。

## 証跡

- **budget の検査**：`giii fw build` の budget 検査。
- **QEMU**：`ota.boot_state`、`ota.write_verify_inactive`。ota_1 に esp_ota で書き、読み戻した。
- **実機**：まだである（`hw.ota.update`）。
