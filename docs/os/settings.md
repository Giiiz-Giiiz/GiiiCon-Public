# 設定とプロファイル（#24）

「夜用」「省電力ペット用」「左利き操作」「大きな文字」のような設定のまとまりを、パッケージ（`type: "profile"`）として配れる。

- **適用の仕方**：設定ファイルを丸ごと写すことはしない。何がどう変わるかを先に見せて、元に戻せる形で適用する。
- **部品**：
  - `components/giii_settings`：portable な部分。登録、層、profile、計画、試用、undo、export。
  - `settings_shell.c`：shell との間をつなぐ。
  - `firmware/main/shell_glue.c`：端末と結ぶ。
- **確認の状況**：
  - host で、層、拒否、断電、export の golden、shell の操作を確かめた。
  - 実機での確認はまだである（`hw.settings.*`）。

## 設定の属性

各設定は descriptor を持つ。

| 属性 | 意味 |
|---|---|
| `type` | bool / int / enum / string / list（package id を 4 つまで） |
| `default`、`min`、`max`、`values` | 既定値と範囲 |
| `schema` | その設定の意味の版。古い版で書いた値は `migrate` で変換する |
| `exportable` | export に含めてよい（allow-list） |
| `secret` | 決して export しない。profile からは受け取らない（受け取ろうとすると profile ごと拒否） |
| `device_local` | この個体だけのもの（校正、時計、端末 ID、名前、Wi-Fi の接続先）。profile にあっても使わない |
| `restart` | 再起動の後に効く |
| `preview` | 入力や画面を使えなくしうる。適用には試用が要る |
| `package` | 値が、入っているパッケージ（theme、widget、app）を指す |
| `feature` | その設定が要る機能。例：`display` |

- **OS の設定の一覧**：`sdk/settings/os-settings.json` にある。これは `build/host/giii_settings_dump` の出力で、test が最新かどうかを確かめる。
- **主な設定**：
  - 画面：明るさ、文字の大きさ、ハイコントラスト、動き
  - 音：音量、消音
  - 入力：左手、コントローラだけ、入力の割り当て（#13）
  - 省電力：暗くするまで、画面を消すまで、スリープまで、省電力モード
  - 言語、theme（#23）
  - Home：配置、お気に入り、widget
  - 機内モード、時間帯
- **秘密と個体の値**：次のものは、`secret` または `device_local` である。
  - Wi-Fi の接続先とパスワード
  - Bluetooth の bond
  - アカウントの token
  - 端末 ID・名前
  - IMU の校正
  - 時計の補正

## 層と合成の規則

```
工場の既定値 → 有効な profile（有効にした順） → 所有者自身の変更（user） → この起動の間だけ（session）
```

- **値の決め方**：後の層が勝つ。profile 同士では、後で有効にしたものが勝つ。
- **所有者の変更**：設定画面で所有者が変えた値は、user 層に入る。だから、後から profile を有効にしても、所有者の値は変わらない。計画の画面では「あなたが選んだ値のまま（そちらが優先）」と出す。
- **list の合成**：list は `set`（置き換え）・`add`（足す）・`remove`（除く）で、下の層の値に重ねる。例：`"home.favorites": {"add": ["dev.x.y"]}`。
- **出所**：`giii_settings_get()` は、値と、それがどの層から来たかを返す。

## profile.json（schema 1）

```json
{
  "schema": 1,
  "schemas": {"display.brightness": 1},
  "settings": {
    "display.brightness": 25,
    "sound.volume": 15,
    "display.reduced_motion": true,
    "home.favorites": {"add": ["dev.giiicon.examples.pet"]},
    "shell.theme": "dev.giiicon.themes.retro",
    "app.dev.giiicon.pet.sleep_hours": 10
  }
}
```

### profile が決してできないこと

次のものは、key の名前空間で拒否する。そうした key を一つでも含む profile は、丸ごと拒否する。

- 権限を与えること（`perm.`）
- 信頼の root を変えること（`trust.`）
- security・eFuse の操作（`security.`、`efuse.`、`secure_boot`）
- 充電回路の設定（`charge.`、`charger.`）
- 初期化などの `system.`

あわせて、次のものも丸ごと拒否する。

- 秘密の値を入れた profile
- 未知の最上位 key（`script` など）を持つ profile

### 使わずに知らせるもの（計画に出す）

| 状態 | 例 |
|---|---|
| この OS にない設定 | 新しい OS 向けの key |
| この端末にない機能 | 画面のない端末での明るさ |
| 新しい schema 向け | `schemas` が端末より新しい |
| 値が範囲の外・型違い | 明るさ 99999、真偽値に文字列 |
| 入っていないパッケージ | 存在しない theme・widget |
| この端末だけの設定 | `device.name` |

- **古い profile**：schema のない古い profile（#24 より前の平らな `settings.json`：`{"brightness": 40}`）も、対応表で読む。
- **app の設定**：アプリは `settings.json`（schema 1）で、自分の設定を登録できる（`giii_settings_register_app`）。
  - key は `app.<id>.<name>` になる。
  - 標準の設定画面、export、lint で、OS の設定と同じに扱う。
  - secret にした値は、export に出ない。

## 適用：計画 → snapshot → commit（→ 試用）

1. **入れる**：パッケージを入れる（USB、カタログ）。入れただけでは何も変わらない。
2. **計画**：詳細で「適用する」を押すと、**計画**（dry run）を出す。計画の中身は次のとおり。
   - 変わるもの（前 → 後）
   - あなたの設定が優先されるもの
   - この端末では使わないものと、その理由
   - 試してから確定するかどうか
3. **有効にする**：snapshot をとり、新しい状態を一度に保存して commit する。保存は世代付きの save（#7）なので、断電しても古い状態か新しい状態のどちらかが残る。
4. **試用**：入力・画面の操作を失いうる変更には、試用が要る。
   - 試用になる変更：左手、コントローラだけ、入力の割り当て、theme、明るさ 20% 未満。
   - 「この設定を使う」を 15 秒以内に押すと確定する。
   - 放置、戻る、HOME、試用中の断電・再起動のどれでも、snapshot に戻る。
5. **元に戻す**：設定 > 設定プロファイルで、次のことができる。
   - 有効な profile の一覧と、その無効化。後のものが優先される。
   - 「直前の変更を元に戻す」（undo）。
6. **profile が消えたとき**：有効な profile のパッケージが消えたり壊れたりすることがある。そのときは、次の起動でその profile を外し、お知らせを出す。

- **HOME と復旧**：HOME と復旧の設定は、どの profile からも変えられない。HOME は予約入力（#13）で、復旧は OS の画面だからである。だから、本体だけで、適用前の状態へ戻せる。
- **まとめて入れるとき**：profile と theme をまとめて入れるときは、package manager が依存（theme）を先に解決する（#8）。profile の `shell.theme` は、入っている theme だけを指せる。profile の undo は theme の選択も戻す。

## export（allow-list）

`giii_settings_export()` は、次の条件をすべて満たす設定だけを `profile.json` に書く。

- `exportable` であること。
- `secret` でも `device_local` でもないこと。
- 既定値と違うこと。

```sh
giii usb settings-export mine.json --port /dev/ttyACM0   # 端末で「設定をPCに送りますか？」
giii profile lint mine.json
giii profile pack mine.json --id dev.me.my-settings --name "My settings" --out mine.giii
giii usb install mine.giii --port <もう一台>             # もう一台で、計画を見てから有効にする
```

- **含めないもの**：Wi-Fi の認証情報、token、bond key、端末 ID、校正、時計は入らない。
  - test では、それらに値を入れてから export し、出力に一字も出ないことを確かめる（`tests/fixtures/settings/export-golden.json`）。
  - 負例として、秘密を入れた profile（`secret-profile.json`）は拒否される。
- **秘密を含むバックアップ**：個人用の秘密を含むバックアップは、この経路では扱わない。別の、明示的で暗号化された経路（今後の課題）とする。

## サンプル（`examples/profiles`）

| profile | 中身 |
|---|---|
| 夜用 `night` | 明るさ 25、音量 15、動きを減らす、早めに暗く、theme レトロ（依存）。試用あり |
| 省電力ペット用 `pet` | 省電力、10 秒で暗く・20 秒で消灯・60 秒でスリープ、音量 30、機内モード |
| 左利き操作 `left-handed` | 左手で操作。試用あり |
| 大きな文字と高いコントラスト `accessibility` | 2 倍の文字、ハイコントラスト、動きなし、明るさ 90、音量 80 |

`giii profile lint examples/profiles/*` で検査し、`giii pack examples/profiles/night --out night.giii` で作る。

## 試験の状況

- **host**（`tests/host/test_settings.c`）：
  - 層と優先順位、list の合成
  - 拒否（秘密、権限・信頼・security・充電・system、未知の key、新しい schema、壊れた JSON）
  - 使わずに知らせるもの（7 種）
  - schema の移行
  - 計画（変化・同じ・所有者優先・試用の要否）
  - 試用の時間切れ・確定・undo・redo
  - **全操作位置での断電**（試用なしなら新旧のどちらか、試用ありなら必ず旧）
  - export の golden と、秘密が出ないこと
  - 個体 A → B
  - app の設定
  - 古い形式
  - サンプル 4 種の競合と undo
  - 再起動での読み直しと、消えた profile
  - **shell を通した操作**（計画 → 有効 → 試用の時間切れ・HOME・確定 → 一覧から undo・無効化）
- **pytest**（`tests/tools/test_profile_tools.py`）：registry が最新であること、サンプル、負例、値の検査。
- **e2e**：simulator の設定を export し、秘密が出ないことを確かめた。それを profile に pack して、USB で導入した。
- **fuzz**（`tests/fuzz/fuzz_profile.c`）：受け入れた profile に、秘密・保護 key・範囲外の値がないこと。手元で 30 秒、150 万件を試した。

## 既知の制約

- **端末でのメモリ**：設定の状態は、PSRAM 上で約 200 KB である。QEMU には PSRAM がないので、端末側では起動しない（log に残る）。
- **app の設定の画面**：app の設定を出す標準の画面は、まだない。登録・export・lint・profile は動く。
- **端末だけで profile を作ること**：本体の画面から、今の設定を profile として保存する機能はない。今は USB で export する。
- **公式カタログ**：公式カタログの夜用サンプル（`dev.giiicon.samples.night`）は、古い形式の `settings.json` である。古い形式の読み込みで適用できる。

## hardware

`tests/hardware/registry.json` の `hw.settings.*` を参照する。
