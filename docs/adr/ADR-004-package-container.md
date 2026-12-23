# ADR-004: パッケージコンテナ・署名・識別子（v1, Experimental）

- 状態: Accepted（Experimental。Stable 化は #19 の公式 index・#27 の SDK 互換試験の後）
- 日付: 2026-10-06
- 関連 Issue: #8（入力: #6 信頼設定、#7 ストレージ）

## 背景

app / theme / profile / widget / asset / extension を同じ仕組みで配布する。端末は信頼できない入力を
小さなメモリで検証する必要がある。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| ZIP | 既存ツールで作れる | 中央ディレクトリとローカルヘッダの不一致、圧縮爆弾、多数のエンコーディング・拡張。安全な解析器が大きい |
| tar | 単純 | 長いパス・リンク・特殊ファイルの拡張が多い |
| **独自 GPK1（採用）** | 解析が有界・単純、署名対象を一意に決められる | 専用ツール（`giii pack`）が必要 |

## 決定

`.giii` = GPK1（リトルエンディアン）。

```
0   "GPK1"            magic
4   u16 version = 1
6   u16 flags = 0
8   u32 manifest_len  (<= 16 KiB)
12  u32 entry_count   (<= 1024)
16  u32 index_len
20  u32 payload_len
24  8 bytes reserved (0)
32  manifest          UTF-8 JSON（GiiiCon の strict parser で解析、重複キー禁止）
    index             entry_count 個: u16 path_len, path, u32 offset, u32 size, sha256[32]
    payload           payload_len bytes。各エントリは index 順に隙間なく並ぶ（offset = 前のエントリ末尾）
    signature (任意)  "GSG1", u16 alg = 1 (Ed25519), u16 0, pubkey[32], sig[64]
```

- ファイルは payload の直後（署名ありなら署名の直後）で終わらなければならない。余分なデータは拒否。
- パス: 小文字の相対パス（`giii_path_check_relative` 規則）。重複・`..`・絶対パス・`\`・予約名は拒否。
  ディレクトリ・リンク・特殊ファイルという概念が無い。圧縮は v1 では無い（展開量 = payload_len）。
- **署名対象**: `"GIIICON-PKG-V1\0" || SHA-256(header[32] || manifest || index)`。index が各 payload の
  サイズと SHA-256 を持つので、全内容が署名に結び付く。署名ブロック自身は署名対象に含まない（循環しない）。
- **発行者鍵の識別子**: `ed25519:` + SHA-256(pubkey) の先頭 16 byte の hex。未署名パッケージは
  `local:<…>`（#6）。パッケージの識別子 = 鍵識別子 + manifest の `id`。
- **公式カタログ**は配布 archive 全体の SHA-256 を固定する（#19）。
- 暗号: SHA-256 は自前実装（FIPS 180-4 のベクタで試験）、Ed25519 検証は vendored Monocypher 4.0.3
  （RFC 8032 ベクタで試験）。ESP-IDF の mbedTLS は Ed25519 を持たない。

## インストール transaction

`receive → 有界解析 → 署名・識別子 → 互換性・空き容量 → staging へ展開（各 payload を SHA-256 検証しながら）
→ /packages/<id>/<dir> へ移動 → パッケージ DB をセーブスロットとして commit → 有効化`。
commit 点は DB の新しい世代の fsync（#7 のセーブ方式）。どこで電源が切れても、DB が指していない
payload ディレクトリと staging は mount 時に削除され、「部分的な新旧混在」をインストール済みと表示しない。

## 影響

- インストール時スクリプト（hook）は存在しない。theme / profile / asset は `runtime`・`entry` を持てない。
- 複数ターゲット同梱（variants）と圧縮は v2 で追加する。v1 の解析器は未知の version / flags を拒否する。
