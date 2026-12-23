# パッケージ・依存解決・インストール transaction（#8）

形式の決定は [ADR-004](../adr/ADR-004-package-container.md)。実装: `components/giii_pkg`（container / manifest /
pkgmgr）、`components/giii_crypto`（SHA-256、Ed25519）、`components/giii_json`（strict parser）、
`tools/src/giii_tools/package.py`（`giii pack` / `giii verify` / `giii keygen`）。

## 作る・確かめる（PC）

```sh
uv run --project tools giii keygen --out me.pem          # 発行者鍵（ed25519:<id> を表示）
uv run --project tools giii pack examples/hello --out hello.giii --key me.pem
uv run --project tools giii verify hello.giii
```

`--key` を省くと未署名パッケージになり、端末では local instance（`local:<…>`）として扱われる。署名は自作
アプリの導入の必須条件ではない（#6）。

## 端末側の流れ

1. **有界解析**: header・manifest（≤16 KiB、重複キー禁止）・index（≤1024 エントリ、≤64 KiB）を読み、パス規則、
   エントリの連続性、重複、サイズの整合、ファイル末尾の余分なデータを検査。
2. **署名**: あれば Ed25519 を検証し、発行者鍵識別子を得る。公式導入（#19）は署名必須かつ index が固定した
   archive SHA-256 と一致すること。
3. **識別子**: 同じ ID が別の鍵で入っていれば拒否（所有者が `allow_publisher_change` を明示した場合のみ置換し、
   旧作者の `/data/<id>` は `/backup/<id>.replaced` へ退避して新作者には見せない）。同じ鍵で同じ版以下は
   `EXISTS`（`allow_downgrade` を除く）。
4. **互換性**（インストール前に説明付きで拒否）: SDK major 一致かつ `sdk.min` ≤ OS、runtime の有無、
   `required_features`、依存（ID・範囲 `min ≤ v < below`・任意で鍵）。依存はネットワークから自動取得しない。
5. **空き容量**: payload + metadata + 余裕。
6. **展開**: `/staging/<id>.<dir>` へ、各ファイルを SHA-256 で検証しながら書く → `/packages/<id>/<dir>` へ移動 →
   seal（header + manifest + index）を `<dir>.seal` に保存。
7. **commit**: 内部 Flash のパッケージ DB（セーブスロット）に新しい世代を書く。ここが唯一の commit 点。
   更新では旧版を `prev` として残し、`giii_pkgmgr_rollback` で戻せる。
8. 起動・適用の前に `giii_pkgmgr_verify`: DB が固定した seal の digest → seal が固定した各ファイルの SHA-256。
   SD カードは端末外で書き換えられるので、毎回確認する。

インストール時スクリプト（hook）は無い。theme / profile / asset は `runtime` / `entry` を持てない。

## 名前・説明・アイコン（manifest）

アプリの見せ方は manifest が持つ：`name`（言語ごと、`en` 必須）、`version`、`publisher`、`description`
（任意・言語ごと、`en` 必須、1 言語 240 バイトまで＝日本語で約 80 文字。詳細画面のバナーの下に出る。端末の言語が
日本語で `ja` があればそれ、無ければ `en`）、`icon`（下記）。ストアの索引の `summary` は、まだ入れていない
パッケージの詳細画面に出る。

```json
"description": {"en": "Tilt to fly; dodge meteors, catch stars.", "ja": "傾けて宇宙船を操縦。いん石をよけ、スターをキャッチ。"},
"icon": "images/icon.bmp"
```

## Home のアイコン

manifest の `icon`（任意）に、パッケージ内の非圧縮 BMP（16・24・32 bit、96×96 px まで、`#ff00ff` は透明）を
指定すると、Home・ライブラリ・詳細画面のタイルが、パッケージの色と頭文字の代わりにその画像になる。枠より大きい
ときは縮小し（最近傍）、枠の角丸で切る。96×96 で描き、40×40・32×32 に縮めても判別できる絵にする。

`giii lint` が形式と大きさ（説明のバイト数も）を確かめ、`giii build` が `images/` ごと（それ以外の場所でも
指定したファイルを）同梱する。端末は表示中のアイコンだけを読み、PSRAM に最大 16 個まで保持する（パッケージと導入先ごと、更新・巻き戻しで
読み直す）。読めない・大きすぎる画像はログに理由を出して頭文字の表示に戻る。テーマの `icons.app` より優先する。

## 試験

| 試験 | 内容 |
|---|---|
| `test_pkg_container` | packer の golden パッケージ（`tests/fixtures/packages/`、`golden.json`）と C 側の hash・鍵・件数が一致。全ビット位置の反転と全長さでの切り詰めを拒否 |
| `test_pkg_manifest` | 正常系と、未知 type / permission、宣言型パッケージのコード、semver、自己依存、空の範囲、重複などの拒否 |
| `test_pkgmgr` | 導入・更新・巻戻し・再起動後の DB、別発行者、互換性、依存と削除の順序、公式の固定 hash、SD 上の改ざん検出、**更新の全操作位置での電源断（SD・内部 Flash 双方）**で旧版か新版のどちらかが整合して残り、孤立ディレクトリが無いこと |
| `tests/fuzz/fuzz_{json,manifest,package}` | libFuzzer（CI で各 60 秒） |
| QEMU | 署名済み golden パッケージを内部 FAT に導入して検証（`pkg.install_verify_signed`） |

## 未対応

- 圧縮と複数ターゲット（variants）: v2。
- bundle（theme + profile + widget の一括 preview / rollback）は依存で表現できるが、一括 transaction は #23/#24 で追加。
- USB 経由の受信（#20）と公式 index からの取得（#19）は受信部分が未実装。導入 API は両経路で共通。
- 実機の SD 上での試験。
