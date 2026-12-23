# 拡張ポイント（#25）

ホームのペット、時計、音楽の操作、別の配置のランチャー、画像 viewer、設定ページなどを、メーカーだけの機能にしない。パッケージが `contributes.json` で「何を足すか」を宣言し、OS がその目的のために、パッケージの普通の Lua app を起動する。

- **役割の分け方**：
  - theme（#23）は見た目を変える。
  - profile（#24）は設定を変える。
  - widget・extension は動作を足す。
  - まとめて配るときは、依存（#8）で束ねる。
- **部品**：
  - `components/giii_ext`：portable な部分。
    - `ext.c`：registry、intent の候補、交換 Home の試用。
    - `widgets.c`：widget host。
    - `ext_shell.c`：shell との橋渡し。
  - `firmware/main/ext_glue.c`：端末と結ぶ。
  - shell：設定 > 拡張機能、Home の widget、送り先の選択、交換 Home の試用。
- **確認の状況**：
  - host：registry、widget の実行と停止、故障、更新・削除、intent、交換 Home、shell の操作。
  - firmware：3 つの profile で build し、QEMU で起動を確かめた。QEMU には PSRAM がないので、拡張は「no memory for extensions」と log に残して動かない（OS は起動する）。
  - 実機での確認はまだである（`hw.ext.*`）。

## extension point

| point | 版 | 1 つあたりのメモリ | 描画 | 受け取らない権限 | 端末での状態 |
|---|---|---|---|---|---|
| `home.widget` | 1 | 128 KB | 1〜4 fps、Home が見えている間だけ | カメラ、マイク、background | 動く |
| `launcher.provider` | 1 | 512 KB | app と同じ | （役割で増える権限はない） | 動く |
| `settings.page` | 1 | 256 KB | app と同じ | background | 動く（設定 > 拡張機能から開く） |
| `file.viewer` | 1 | 512 KB | app と同じ | background | 動く（`giii.view`） |
| `share.target` | 1 | 512 KB | app と同じ | background | 動く（`giii.share`） |
| `input.method` | 1 | 128 KB | — | ネットワーク、Bluetooth、カメラ、マイク | 登録・一覧・無効化のみ。文字入力は内蔵キーボードのまま |
| `background.job` | 1 | 64 KB | — | カメラ、マイク | 登録・一覧・無効化のみ。定期実行（#18 のジョブ）とはまだつないでいない |

- **権限**：起動した instance の権限は、「パッケージに与えた権限」から「その point が受け取らない権限」を除いたものである（`giii_ext_allowed_perms`）。役割によって権限が増えることはない。交換 Home も system 権限を持たない。
- **メモリ**：manifest の `memory_request` が point の上限を超えるときは、上限まで下げる。
- **Home での並び**：設定 `home.widgets`（パッケージ id の列、最大 4）に挙げたパッケージの widget が、その順で先に並ぶ。挙げていない有効な widget は登録順で後に続くので、新しく入れた widget も表示される。設定 > 拡張機能の「Home での並び」で行をタップすると 1 つ前へ動き、所有者の `home.widgets` として保存される。profile から指定してもよい。
- **一つの instance**：同じパッケージの instance は、一度に一つだけ動く（supervisor の決まり）。一つのパッケージに widget を 2 つ書いても、同時に動くのは 1 つである。

## contributes.json（schema 1）

```json
{
  "schema": 1,
  "contributes": [
    {"point": "home.widget", "id": "pet", "name": {"ja": "ペット", "en": "Pet"},
     "size": "1x1", "fps": 2, "entry": "widget.lua"},
    {"point": "share.target", "id": "keep", "types": ["image/*", "text/plain"]},
    {"point": "file.viewer", "id": "bmp", "types": ["image/bmp"]},
    {"point": "launcher.provider", "id": "big", "name": {"ja": "大きなボタン", "en": "Big buttons"}}
  ]
}
```

- **形**：JSON Schema は `sdk/schema/contributes.schema.json` にある。端末の parser（`giii_ext_add_package`）も同じ決まりで検査する。
- **拒否されるもの**：
  - 未知の key や point
  - 端末より新しい `api`
  - 範囲外の `size`・`fps`・`every_s`
  - パッケージの外を指す `entry`
  - types のない viewer・share target
- **`priority`**：0〜10。同じパッケージの中で順位をつけるためのもので、所有者の選択（既定）より上には来ない。
- **handle**：各 contribution は handle（index と世代）を持つ。パッケージを更新・削除すると世代が変わる。だから、古い callback、widget、設定の項目、既定の送り先は、どれも残らない。

## Home の widget

- **大きさ**：1 マスは 96×64 px で、`1x1` か `2x1` を選ぶ。widget は自分の surface にだけ描き、shell がそれを Home に並べる。
- **動く時間**：
  - Home が画面にある間だけ動く。
  - Home を離れると `suspend` を送り、tick を止める。戻ると `resume` を送る。
  - tick は widget の fps で送る。queue が一杯なら捨てて、数を数える（`dropped_events`）。
- **tap**：widget を tap すると、widget の中の座標で touch down と up を受け取る。
- **故障**：
  - 例外、メモリ超過、時間切れで止まったら、5 秒後にもう一度起動する。
  - 3 回止まったら無効にして、理由を設定 > 拡張機能に出す。
  - そのような widget がいくつあっても、OS は動き続ける。HOME、権限の表示、音を止める操作は、OS の側にある。
- **データの共有**：widget とアプリの間で状態を共有するときは、所有者が決まった save slot か intent を使う。publisher が同じだからといって、データを無条件に共有することはしない。

## 共有と viewer（intent）

```lua
giii.share("giii.share", "image/bmp", "photo")  -- 自分の save slot "photo" を送る
giii.share("giii.view", "image/bmp", "photo")   -- 開いてもらう
giii.on("intent", function(e) ... e.action, e.type, e.data, e.sender ... end)
```

1. **候補を探す**：OS は type に合う候補を探す。`image/*` は image のどれにでも合う。
2. **送り先を決める**：
   - 所有者が既定を決めていれば、そこへ送る。
   - そうでなければ「送り先を選ぶ」を出す。「次からもこれを使う」を選ぶと、それが既定になる。
   - 戻る、HOME、取り消しのどれでも、何も送らない。
3. **ファイルを渡す**：ファイル（`text/plain` 以外）は、送り手の save slot を、受け手自身の slot `inbox` に写してから渡す。受け手は送り手の他のデータを読めない。
4. **受け手の確認**：受け手が manifest か contribution で宣言していない action は、supervisor が拒否する。

## 交換 Home（launcher.provider）

1. **試す**：設定 > 拡張機能 で「ホーム画面として試す」を押すと、すぐにそのランチャーが Home になる。
2. **確定する**：HOME を押すと「このホーム画面を使う」と「元に戻す」が出る。15 秒のうちに確定しなければ、内蔵の Home に戻る。試用中の断電・再起動でも、次の起動で戻る。
3. **ランチャーができること**：設定や権限を自分で変えることはできない。OS に頼めるのは次のことだけである。
   - `giii.share("giii.shell", "screen/library" | "screen/catalog" | "screen/settings", "")`
   - `giii.share("giii.launch", "app/<id>", "")`
4. **内蔵の Home に戻るとき**：
   - **HOME**：いつでも内蔵の shell に届く。
   - **故障**：クラッシュ、メモリ超過、時間切れ、自分で終わった場合は、そのランチャーを外し、お知らせを出す。
   - **安全**：起動できない（パッケージが壊れた・消えた）ときも外す。物理の safe boot（#28）では、ランチャーも widget も読み込まない。
5. **元に戻す**：設定 > 拡張機能 の「標準のホーム画面に戻す」で、いつでも戻せる。

## SDK の互換表

| OS（SDK） | extension point の版 | Lua ABI | 入ったもの |
|---|---|---|---|
| 0.2.0 | 7 種すべて 1 | 1 | `giii.share`、`intent` イベント、`contributes.json` schema 1 |

- **新しい版**：版の大きな contribution（`"api": 2`）は、「OS を更新してください」という理由とともに拒否する。
- **今の制約**：contribution の app は Lua である。WASM の provider は今後の課題である。driver・codec・runtime のように native が要る provider は、#11 の別の信頼水準を使う。

## テンプレートとサンプル

| 種類 | 場所 |
|---|---|
| テンプレート | `sdk/templates/extensions/`：`widget`、`launcher`、`share-target` |
| ペット widget（1x1、2 fps、tap でえさ、save slot に保存） | `examples/extensions/pet` |
| 音楽 widget（2x1） | `examples/extensions/music` |
| 大きなボタンのランチャー | `examples/extensions/launcher` |
| 画像 viewer・share target（BMP を表示） | `examples/extensions/viewer` |

どれも外部の SDK（manifest、`contributes.json`、`giii.*`）だけで作ってある。`giii pack <dir>` で包める（`tests/tools/test_extensions.py` で確かめる）。

## 実機の資源の制約（CoreS3）

- **widget**：widget は 4 つまで動く。1 つあたりの surface は 12 KB（1x1）か 24 KB（2x1）で、PSRAM に置く。Lua widget は約 128 KB の予算が要る。
- **registry**：registry は 32 contribution まで、1 パッケージあたり 8 までで、約 20 KB を PSRAM に置く。
- **共有**：共有で写すファイルは 64 KB までである。
- **描画**：Home での widget の再描画は、最大で毎秒 4 回である。

## 試験の状況

- **host**（`tests/host/test_ext.c`）：
  - parse の拒否と権限
  - widget の速さ、suspend、tap
  - クラッシュ・OOM・無限ループの widget が無効になり、OS は動き続けること
  - 更新・削除の後に古い handle が残らないこと
  - intent と既定
  - 交換 Home の試用・断電・確定・取り消し・safe mode
  - shell を通した操作（Home の widget、拡張機能、送り先の選択、交換 Home の試用）
  - テンプレートを受け入れること
- **pytest**（`tests/tools/test_extensions.py`）：schema、entry があること、pack、負例。
- **fuzz**（`tests/fuzz/fuzz_ext.c`）：受け入れた contribution が、point の契約の中にあること。手元で 60 秒、270 万件を試した。

## hardware

`tests/hardware/registry.json` の `hw.ext.*` を参照する。
