# ADR-008: USB の経路と、PC に見せる import ボリューム

- 状態: Accepted（暫定。実機での確認の後に見直す）
- 日付: 2026-10-06
- 関連 Issue: #20（選定の場は #2）、#21（SD）、#28（Flash 配分）

## 背景

#20 では、PC から USB でアプリ・テーマ・設定を入れる経路として、次の 2 つが要る。

- 開発者と companion 向けの CDC 管理プロトコル
- 一般の利用者向けのファイルコピー（MSC）

ESP32-S3 の USB-C は 1 つの内蔵 PHY を USB-Serial/JTAG と USB-OTG で共有している。そのため、両方を同時に使うことは約束できない。また、同じ FAT ボリュームを PC と firmware が同時に mount してはならない。CoreS3 の SD は LCD と SPI2 を共有しており（ADR-003）、その SD ドライバーはまだない。

## 選択肢

### MSC で見せるもの

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| SD 全体を排他的に export | 大きなファイルを扱える | 転送中は SD を使う全アプリ・録音を止める必要がある。SD ドライバーが先に要る。OS とアプリのデータまで PC に見える |
| **内部 Flash の専用 import ボリューム（採用）** | PC に見えるのは取り込み用の 1 MB だけ。OS・パッケージ・アプリのデータとは別のボリュームなので、同時に mount されることが構造上ない。SD なしで今すぐ使える | 1 MB に入るパッケージに限られる。Flash の配分（#28）から 1 MB を取る |

### USB の経路

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| USB-Serial/JTAG のみ | console と書き込みが同じケーブルで続けられる。追加の依存がない | MSC がない |
| **Kconfig で選ぶ（採用）** | 開発では console を保ったまま CDC を使える。製品（release）では CDC と MSC の composite にできる | 2 経路を保守する。OTG 側では console を UART0 に移す |

## 決定

- **MSC の対象**：`import` partition（`firmware/partitions.csv`、FAT on wear levelling、1 MB）だけを MSC の LUN にする。
  - export は状態機械（`giii_msc_*`）で進める。
  - medium が PC に「ある」のは EXPORTED の間だけ。そのとき firmware はこのボリュームを unmount している。
  - SD 全体の export は SD ドライバー（#21）の後に再検討する。状態機械と `giii_msc_acquire()` はそのまま使える。
- **USB の経路**：`CONFIG_GIII_USB_TRANSPORT_*` で選ぶ。
  - development と hardware-test は USB-Serial/JTAG。
  - release は TinyUSB（v0.18.0 を vendor）で CDC-ACM と MSC を出す。console は UART0 に移す。
- **パッケージの置き場**：SD がない間は、内部 Flash の `storage` partition に置く。
  - そのため `storage` を 3.9 MB から 2.9 MB に縮めた。
  - 1 回の upload の上限は 2 MB にしている。
- **USB ID**：TinyUSB の CDC+MSC の試験用 ID（VID 0x303A、PID 0x4002）を使う。製品として出す前に、自前の VID と PID を割り当てる。

## 影響

- partition table が変わる。既存の開発機では `storage` を作り直すので、内部 Flash の OS データが消える。
- release ビルドに TinyUSB（MIT）が入る。static DIRAM は約 9 KB 増える。
- 実機で確かめること（`hw.usb.*`）：
  - PHY の切り替えと、OTG での enumerate
  - Windows、macOS、Linux での MSC の取り出し
  - 書き込み中に抜いたときの復旧
