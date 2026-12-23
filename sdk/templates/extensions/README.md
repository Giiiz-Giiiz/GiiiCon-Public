# 拡張のテンプレート（#25）

| テンプレート | extension point | 中身 |
|---|---|---|
| `widget` | `home.widget` | 1x1 の Home widget。tick で描き、tap を受ける |
| `launcher` | `launcher.provider` | 交換 Home。OS に画面・アプリを開いてもらう |
| `share-target` | `share.target`、`file.viewer` | 共有された文字・画像を受け取る app |

1. ディレクトリを写し、`manifest.json` の `id` を自分のもの（`dev.<あなた>.<名前>`）に変える。
2. `giii pack <dir> --out x.giii` で包み、`giii usb install x.giii` で入れる。
3. 設定 > 拡張機能 に出る。

決まりは `docs/os/extensions.md` に、`contributes.json` の形は `sdk/schema/contributes.schema.json` にある。
