# テーマ（#23）

テーマは、色と壁紙だけの着せ替えではない。次のものまで、パッケージ（`type: "theme"`）として配れる。

- 画面の配置（Home の一覧・格子・大きな項目）
- 行の高さと余白
- 角の丸さ
- font
- icon
- 音
- 画面の切り替えの動き

**テーマはデータだけで、何も実行しない。** schema に、script・式・コードの入口はない。動作が要る作者は、widget や shell の拡張（#25）として別に配る。

- **部品**：
  - `components/giii_theme`：schema・検査・asset の読み込み。portable。
  - `components/giii_gfx/src/image.c`：BMP。
  - `giii_shell` の style。
  - `firmware/main/shell_glue.c`：パッケージから読む。
- **確認の状況**：
  - host で、三つのサンプルテーマと、壊れたテーマ・断電を確かめた。
  - 実機での確認はまだである（`hw.theme.*`）。

## 三つのサンプル（`examples/themes`）

| | レトロ `retro` | ミニマル `minimal` | 大きな文字 `large` |
|---|---|---|---|
| Home | 格子（カートリッジの icon）、走査線の壁紙 | 区切り線の一覧 | 40 px の icon と大きな行 |
| font | 太字 12 px（Shinonome） | 内蔵 | 16 px（Shinonome） |
| 行・余白・角 | 30 / 6 / 0 | 40 / 14 / 10 | 52 / 10 / 6 |
| 音・動き | 操作音 3 種、slide 120 ms | なし | slide 200 ms |
| asset（RAM 上） | 277 KB | 0 | 147 KB |

![レトロ](themes/theme-retro.png) ![ミニマル](themes/theme-minimal.png) ![大きな文字](themes/theme-large.png)

![レトロの設定](themes/settings-retro.png) ![ミニマルの設定](themes/settings-minimal.png) ![大きな文字の設定](themes/settings-large.png)

- **入れ方**：`giii pack examples/themes/retro --out retro.giii` で作り、`giii usb install retro.giii` で USB から入れる。この経路は e2e で確かめた（`tests/tools/usb_companion_e2e.py`）。
- **公式ライブラリ（Wi-Fi）**：公式ライブラリのサンプル `dev.giiicon.samples.retro` も、schema 1 のテーマである（`tests/fixtures/index/generate.py`）。asset 付きのテーマも、同じ PR の手順で載せられる（[library/README.md](../../library/README.md)）。

## theme.json（schema 1）

正式な定義は `components/giii_theme/include/giii/theme.h` にある。editor 用の JSON Schema は `sdk/schema/theme.schema.json` にある。

```json
{
  "schema": 1,
  "colors": {"background": "#2b1a0e", "surface": "#3d2614", "text": "#ffe9c4", "subtext": "#d2b48a",
             "accent": "#ff8800", "danger": "#ff6050", "on": "#8cc63f",
             "button": "#ff8800", "button_text": "#1a0f05", "focus": "#ffb347"},
  "spacing": {"row": 30, "padding": 6},
  "corner": 0,
  "typography": {"font": "fonts/giii-12b.gft"},
  "icons": {"app": "images/app.bmp"},
  "wallpaper": "images/wallpaper.bmp",
  "sounds": {"tap": "sounds/tap.wav", "back": "sounds/back.wav", "notify": "sounds/notify.wav"},
  "animation": {"transition": "slide", "ms": 120},
  "layout": {"home": "grid", "separators": true}
}
```

| 項目 | 範囲 | 省いたとき |
|---|---|---|
| 色（10 種） | `#rrggbb` | 標準の色。背景だけを指定すると、文字は黒か白のうち読める方になる。補助の文字は、文字と背景の中間になる |
| `spacing.row` / `padding` | 28〜56 / 4〜16 px | 34 / 8。font より低い行にはならない |
| `corner` | 0〜10 px | 0 |
| font | GFT1（`giii font`）、8〜32 px、256 KB まで | 内蔵 font。font にない文字も、内蔵 font で出す |
| icon | 非圧縮 BMP、48×48 まで。`#ff00ff` は透明 | 頭文字の四角 |
| 壁紙 | 非圧縮 BMP、320×240 まで（Home の背景） | なし |
| 音 | WAV PCM 16 bit、64 KB まで | なし |
| 動き | `none` / `slide`、0〜400 ms | なし |
| `layout.home` | `list` / `grid` / `large` | `list` |

- **ファイル**：ファイルは、テーマのパッケージの中の path で書く。または `asset:<パッケージ ID>/<path>` で、**依存に書いた**asset パッケージのファイルを使う。
  - asset パッケージの hash、互換性、展開量は、導入するときに package manager（#8）が確かめる。
  - 端末は、依存に書いていない asset パッケージのファイルを読まない。
- **RAM の上限**：一つのテーマの asset は、RAM 上で合わせて 400 KB までとする（`GIII_THEME_BUDGET`）。
- **古いテーマ**：schema のない古いテーマ（`{"accent": "#rrggbb"}`、#23 より前の SDK）も読む。

### 断るもの・代わりを使うもの

| 状態 | 結果 |
|---|---|
| 未知の key（`script` など） | 断る。`unknown key theme.script (code and scripts are not part of a theme)` |
| 新しい schema（2 以上） | 断る。`schema 2 is newer than this OS reads: update the OS` |
| 読めない配色（白地に白い文字など） | 断る。`text on background has contrast 1.00; at least 4.50 is needed (unreadable)`。適用しない |
| 範囲の外（行 200 px、動き 5000 ms など） | 断る |
| `..`、絶対 path | 断る |
| 壊れた font、ない・大きすぎる・壊れた画像、壊れた音 | そのものだけを内蔵のもので代え、warning を出す。テーマ自体は使える |

コントラスト比の基準は WCAG の比で、次のとおりである。

- 文字と背景・面：4.5 以上
- 補助の文字・focus・危険の色と背景：3.0 以上
- ボタンの文字とボタン：4.5 以上

## 試してから確定する（自動で元に戻る）

```
詳細「適用する」 → 試用（THEME_TRY：見本を表示、15 秒の秒読み）
  → 「このテーマを使う」 → 確定（前のテーマを undo 用に記録）
  → 「元に戻す」・戻る・HOME・15 秒の放置 → 元のテーマ
```

![試用画面（大きな文字）](themes/theme-try.png)

- **試用中の操作**：秒読みの文と「元に戻す」は、テーマに関係なく内蔵の見た目で描く。だから、どんなテーマでも戻り方は読める。
- **断電したとき**：試用中は、選択を「試用中」として保存する。試用中に電源が切れたり再起動したりすると、次の起動で元のテーマに戻る。そのときお知らせを出す（「試していたテーマを確認できなかったので…」）。
- **確定したテーマが壊れたとき**：確定したテーマが後で読めなくなることがある（更新が壊れた、asset パッケージが消えた）。そのときは標準の表示にして、お知らせを出す。
- **削除したとき**：使っているテーマを削除すると、標準の表示になる。
- **undo**：設定 > 画面 >「前のテーマに戻す」で、一つ前のテーマを試用にかける。
- **プロファイルとの関係**：設定プロファイル（#24）でまとめて変える場合の undo は、#24 で扱う。
- **セーフモード**：セーフモード（#28）では、テーマを読み込まない。選択は残すので、普通に再起動すれば戻る。
- **SD がないとき**：標準の表示と復旧用の font は、内部 Flash の firmware にある。だから、SD を抜いても、asset が壊れても、標準の shell で表示できる。

## テーマが変えられないもの

- **OS の部分**：次のものは、常に内蔵の font と配色で描く。テーマの style は content の領域だけに効く。
  - status bar（カメラ・マイク・USB の表示）
  - nav bar（戻る・HOME・クイック）
  - 二段階確認
  - 復旧画面
  - 初回設定
  - 試用中の操作
- **所有者の設定が優先されるもの**：
  - ハイコントラストを選ぶと、テーマの色・font・壁紙を使わない。
  - 動きを減らすを選ぶと、動きを使わない。
  - 文字を大きくを選ぶと、2 倍の表示になる。
  - 消音にすると、操作音を出さない。
- **テーマに触れられないもの**：テーマに渡すのは、色・寸法・画像・font・音のデータだけである。だから、テーマを適用しても、通信先、権限、信頼の root、初期化などは変わらない。test では、適用の間に、それらの操作が一度も呼ばれないことを確かめている。

## 作る人へ：PC で確かめる

firmware を build し直す必要はない。

```sh
cmake --build build/host --target giii_theme_check
uv run --project tools giii theme lint my-theme/            # schema と、端末と同じ検査
uv run --project tools giii theme preview my-theme/ --out preview/   # Home・ライブラリ・設定・画面の PNG
uv run --project tools giii pack my-theme/ --out my-theme.giii [--key publisher.pem]
giii usb install my-theme.giii
```

- **lint の中身**：lint は、`build/host/giii_theme_check` を実行する。これは端末と同じ C の検査器と shell である。だから、PC で通ったテーマは、端末でも同じに読み込まれる。
- **サンプルを作り直すとき**：
  - 画像と音は `examples/themes/generate.py` で、コードから描く。だから第三者の素材は含まない（CC0）。
  - font は `examples/themes/build-fonts.sh` で、固定した Shinonome のパッケージから作る（`FONTS.json`）。

## 試験の状況

- **host**（`tests/host/test_theme.c`）：
  - サンプル 3 種の読み込みと budget
  - 断る規則
  - 古いテーマ
  - 壊れた font と、ない画像・壊れた音の代替
  - BMP の 16/24/32 bit と上下の向き
  - 全長の切り詰め
  - 3 テーマで Home の配置が変わること（設定の項目の位置）と、status bar が同じであること
  - 試用の時間切れ・戻る・HOME
  - undo
  - 試用中の断電
  - ハイコントラスト・動きを減らす・セーフモード・削除
  - 読めなくなったテーマ
- **shell**（`tests/host/test_shell.c`）：カタログからテーマを入れ、試して、確定し、元に戻すまでの操作数（6 回以内）。
- **CLI**（`theme_check_*`）：ctest で、サンプルの検査とプレビューを確かめる。
- **pytest**（`tests/tools/test_theme_tools.py`）：
  - JSON Schema
  - lint
  - 画像と音が再現できること
  - font の由来
- **fuzz**（`tests/fuzz/fuzz_theme.c`）：theme.json と BMP。手元で 40 秒、180 万件を試した。BMP の高さが INT32_MIN の場合を見つけ、直した。
- **e2e**：3 テーマを pack して、USB の simulator に入れた。

## 既知の制約

- **配置の範囲**：配置は、Home の三つの型、行の寸法、余白、角に限る。
  - 画面ごとの component の上書き（ボタンの形を画面ごとに変えるなど）は、今は色だけである。
  - 配置の契約を広げるときは、schema の版を上げる。
- **動き**：切り替えの slide だけである。
- **音**：操作音の 3 種だけである。
- **font の形式**：font は GFT1 の bitmap だけである。TrueType は使えない。
- **実機で確かめること**：実機での描画の速さ、PSRAM の使用量、操作音の遅れ（`hw.theme.*`）。

## hardware

`tests/hardware/registry.json` の `hw.theme.*` を参照する。
