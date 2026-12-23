# Shell（#22）

`components/giii_shell` は、普通の利用者向けの標準 shell である。初回設定、Home、Library、Catalog、詳細、Settings、quick settings、お知らせ、soft keyboard、OS の確認画面を持つ。

- shell が見せるもの・変えるものは、すべて `giii_shell_ops_t` を通る。host test では fake service、実機では `firmware/main/shell_glue.c` が本物の service（package manager #8、index #19、supervisor #5、音声 #14、PMIC #16、Wi-Fi #17、USB #20）につなぐ。
- 描画は canvas（#12）、入力は `giii_input_event_t`（#13）だけで受ける。だから、タッチだけでも controller だけでも操作できる。
- foreground のアプリがないとき、shell が画面になる（system layer、z = 10）。USB の確認 prompt（z = 100）はその上に出る。HOME（電源ボタン短押し）と緊急メニュー（長押し）は、どのアプリの上からでも shell に戻す。
- 実機での確認はまだである（`hw.shell.*`）。ここに書いた操作数は host test の測定値、応答時間は目標値である。

## OS が保つもの

標準 shell は将来交換できる。それでも、次のものは shell の theme や font、入力 profile に左右されない。

- **status bar**：時計、Wi-Fi、電池、カメラ・マイク使用中、USB 公開中の表示。
- **top bar**：左上に戻る、右上にホーム（丸いボタン、40×40 px）、その間にタイトル。左利き設定では左右を入れ替える。標準のホーム画面にはない（dock から各画面へ行け、HOME は電源ボタン）。
- **クイック設定**：status bar をタップ、ホームの dock の「クイック」、controller の START で開く。
- **確認画面・復旧画面・初回設定**：常に内蔵 font と system palette で描く。theme が読めない、壊れているときも同じである。theme の色は content 領域だけに使う。
- **破壊的操作の二段階確認**（後述）：theme や app のボタンから直接実行できない。実行は shell 内部の確認画面だけが行う。

## 画面一覧

| 画面 | 何をするか | 空・読み込み中・エラーのとき |
|---|---|---|
| 初回設定 `FIRST_RUN` | 言語 → 時計 → 操作 → Wi-Fi → SD → 完了。ネット接続とアカウントは必要ない | 時計が未設定なら「Wi-Fi につないだとき自動で合わせる」。SD なしなら「内部ストレージで使える」 |
| Home `HOME` | 最近使ったもの・お気に入りのアプリを大きなタイルで横に並べ、選んでいるものを大きく枠付きで示し、名前をその下に出す。左右のスワイプ・controller の左右で切り替え、タップで起動。下の dock（ライブラリ・ストア・お知らせ〔件数〕・クイック・設定）。テーマが list／grid／large を選んだときは従来の行の並び | 何もないとき「ライブラリからアプリを選ぶと、ここに並びます。」 |
| Library `LIBRARY` | 入っているもの。すべて／アプリ／テーマ／その他の tab と検索 | 空のとき Home と同じ案内 |
| ストア `CATALOG` | 公式 index（#19）の一覧。種類の pill と検索、パッケージは 3 列（文字拡大では 2 列）のタイル、更新ありはオレンジの点 | offline：理由と「Wi-Fi の設定」。index 取得中：「読み込み中…」 |
| 詳細 `DETAIL` | 種類、バージョン、出所、信頼水準、運営の動作確認、大きさ、権限、必要な機能。入手と起動・適用は別のボタン。削除（セーブを残す／含める）、セーブだけ削除、お気に入り | 取り消された版は「取り消された版です」を出し、入手させない |
| Settings `SETTINGS` | 画面、音、無線、電池、言語、使いやすさ、プライバシーと権限、USB、ストレージ、診断、初期化、復旧、この端末について | — |
| 画面・音・無線・電池 | 明るさ、音量・消音、機内モード・Wi-Fi 状態、電池残量・充電中 | 電池不明は「不明」。Wi-Fi の接続先とパスワードを端末で入力。接続なしでも進める |
| 使いやすさ `ACCESS` | 文字を大きく（内蔵 12 px → 東雲 16 px、約 1.33 倍）、ハイコントラスト、動きを減らす、左手で操作、コントローラだけで操作 | — |
| プライバシーと権限 `PRIVACY` / `APP_PERMS` | カメラ・マイクの使用中表示、background のアプリと停止、アプリごとの権限の取り消し、USB の公開状態、ネイティブ（サンドボックス外）の印 | 何も使っていないとき「使っていません」 |
| USB `USB` | PC との接続状態（なし／許可した PC／開発者セッション）、import ドライブ（#20）と SD 全体の公開（#21）を区別して選ぶ | — |
| ストレージ `STORAGE` | SD の有無、空き容量、バックアップの案内（PC から `giii usb backup` / `restore`）、SD カードの初期化（二段階確認。読めないカードにも使える。PC に公開中は不可） | SD なし：「なし（内部ストレージを使います）」 |
| 診断 `DIAG` | build、空き memory、handle 数などの診断文と、PC への書き出し | 秘密・写真・録音は含めないことを明示 |
| 初期化 `RESET` | 設定を初期化（セーブは残す）、すべて消去 | — |
| 復旧 `RECOVERY` | 診断、初期化 2 種、復旧モードで再起動 | — |
| クイック `QUICK` | 音量・明るさ（−／＋ とバー）、消音・機内モード（2 つ並びの大きなタイル。on でオレンジ）、電池、お知らせ | — |
| お知らせ `NOTIFY` | 通知の一覧。押すとその復旧操作へ進む | 「なし」 |
| 確認 `CONFIRM` | 破壊的操作の二段階確認 | — |
| キーボード `KEYBOARD` | 英字（QWERTY）／かな（12 キー）／記号の soft keyboard。外部 keyboard・PC 補助入力の文字もここに入る | — |
| テーマの試用 `THEME_TRY` | 試しているテーマで見本を表示。「このテーマを使う」で確定、「元に戻す」・戻る・HOME・15 秒の放置で元のテーマへ（[themes.md](themes.md)） | 読み込めないテーマは試用にならず、理由をお知らせに出す |
| 設定プロファイル `PROFILE_PLAN` / `PROFILE_TRY` / `PROFILES` | 有効にする前の計画（変わるもの・あなたの値が優先・この端末では使わないもの）、試用（入力・画面が変わるとき、15 秒で元に戻る）、有効な profile の一覧・無効化・直前の変更の undo（[settings.md](settings.md)） | 計画で変わるものがなければ「変わるものはありません」 |
| 拡張機能 `EXTENSIONS` / `CHOOSER` / `LAUNCHER_TRY` | 入っている拡張を point ごとに一覧し、有効・無効、設定ページを開く、ホーム画面として試す、標準のホーム画面に戻す。共有の送り先を選ぶ（「次からもこれを使う」）。交換 Home の試用（HOME で確定・元に戻す、15 秒で標準に戻る）（[extensions.md](extensions.md)） | 拡張がなければ「拡張機能はありません」。受け取れるアプリがなければ選択を出さずにお知らせ |

## 遷移図

```mermaid
stateDiagram-v2
    [*] --> FIRST_RUN: 初回
    [*] --> HOME: 2 回目以降
    FIRST_RUN --> HOME: はじめる
    HOME --> LIBRARY
    HOME --> CATALOG
    HOME --> SETTINGS
    HOME --> NOTIFY
    LIBRARY --> DETAIL
    CATALOG --> DETAIL
    LIBRARY --> KEYBOARD: 検索
    CATALOG --> KEYBOARD: 検索
    KEYBOARD --> LIBRARY: 決定
    KEYBOARD --> CATALOG: 決定
    DETAIL --> CONFIRM: 削除・セーブ削除
    SETTINGS --> DISPLAY
    SETTINGS --> SOUND
    SETTINGS --> WIRELESS
    SETTINGS --> BATTERY
    SETTINGS --> LANGUAGE
    SETTINGS --> ACCESS
    SETTINGS --> PRIVACY
    PRIVACY --> APP_PERMS
    SETTINGS --> USB
    SETTINGS --> STORAGE
    SETTINGS --> DIAG
    SETTINGS --> RESET
    SETTINGS --> RECOVERY
    SETTINGS --> ABOUT
    RESET --> CONFIRM
    RECOVERY --> CONFIRM
    RECOVERY --> DIAG
    CONFIRM --> CONFIRM: 次へ（600 ms 以上あけて）
    NOTIFY --> WIRELESS: ネット失敗
    NOTIFY --> STORAGE: SD・容量不足
    NOTIFY --> BATTERY: 電池不足
    NOTIFY --> LIBRARY: 壊れた・署名不一致
```

- top bar の「戻る」は 1 つ前の画面（stack の深さ 8）、「ホーム」は Home を開く。ホーム以外のどの画面でも同じ位置にある。
- HOME ボタン（電源ボタン）は、アプリの上からでも shell の Home に戻す。確認画面は取り消される。

## ネイティブアプリの同意（Native Trust、#11）

- **同意の手順**：カタログでネイティブのパッケージ（「ネイティブ（サンドボックス外）」と表示される）を「入手する」と、通常の同意とは別に、二段階の確認を出す。
  - 1 段目には、ネイティブのコードは OS のメモリを壊せること、権限の設定では止められないことを書く。
  - 2 段目で「実行する」を押すと、そのパッケージの identity（出所・公開鍵・id）に Native Trust を記録してから、入手する。
- **USB のとき**：USB で入れるときは、#20 の native 用の確認が同じ役目をする。
- **撤回**：アプリを削除すると、その Native Trust も消える。

## 破壊的操作の二段階確認

アプリ削除、セーブ削除、設定の初期化、すべて消去は、次の条件をすべて満たしたときだけ実行する。

1. 1 段目「本当によいですか？ 元に戻せません。」で「次へ」を押す。
2. 2 段目「最後の確認です。」で「実行する」を押す。
3. 2 段目の「実行する」は、1 段目の「次へ」と**違う位置**に出る。連打では確定しない。
4. 各段の表示から 600 ms たつまでは、押しても受け付けない。

確認画面は system palette と内蔵 font で描き、ops を直接呼べるのは確認を通った後だけである。theme や app は、確認画面を出さずに破壊的操作を起こせない。

## 通知と復旧操作

`giii_shell_notify(err, what)` は、OS のエラーを人が読める文と復旧操作に変える。

| 状況 | 文（日本語） | 押したときの復旧操作 |
|---|---|---|
| SD がない（`sd`） | SD カードが見つかりません。差し直すか、内部ストレージで続けてください。 | ストレージ画面 |
| package が壊れている（`GIII_ERR_CORRUPT`） | 〇〇 が壊れています。削除して入れ直してください。 | ライブラリ（詳細から削除・入れ直し） |
| 署名が合わない（`GIII_ERR_DENIED`） | 〇〇 の署名が合いません。入手元を確かめてください。 | ライブラリ（詳細で出所を確認） |
| 電池不足（`battery`） | 電池が少なくなっています。充電してください。 | 電池画面 |
| ネット失敗（`network`） | ネットワークに接続できませんでした。あとでもう一度試してください。 | 無線画面 |
| 容量不足（`GIII_ERR_NO_SPACE`） | 空き容量が足りません。いらないものを削除してください。 | ストレージ画面 |

内部のエラー名（`CORRUPT` など）は、画面には出さない。

## 入力

- **タッチ**：行全体が target である。行のタップ対象は高さ 44 px、戻る・ホームは 40×40 px、タイルと dock はそれ以上を基準とし、文字拡大でも 320×240 の画面を使う。キーボードだけは QWERTY を 1 画面に並べるため、キーを幅 32 px・高さ 38 px にする（入力欄はタイトル行に置く）。
- **controller**：上下（左右）で focus を動かし、A で決定、B で戻る。値の行は A で増やし X で減らす。START でクイック設定を開く。説明文や見出しなど、押せない行は飛ばす。focus は枠で示す。「コントローラだけで操作」を on にすると、常に focus を表示する。
- **soft keyboard**：入力欄はタイトル行にあり、空のあいだはタイトルを薄く表示する。4 段で、ページ送りはない。
  - 英字：QWERTY を 3 段すべて表示する。`↑` は次の 1 文字だけ大文字にする。最下段は `123`・`かな`（秘密入力では `表示／隠す`）・空白・決定。
  - かな：携帯電話式の 12 キー（あ か さ た な は ま や ら わ と 、。）。同じキーを 1 秒以内に続けて押すと あ→い→う… と同じ行で送り、間が空くか別のキーで次の文字になる。`゛゜小` は直前の文字を か→が、は→ば→ぱ、つ→っ→づ のように切り替える。
  - 記号：数字と ASCII の記号 32 種を 2 ページ（`#+=` で切替）に置く。
  - controller：左右で順に、上下で真上・真下のキーへ移る。
- **外部 keyboard・PC 補助入力**：#13 の text 契約（`GIII_IN_TEXT`）で届いた確定文字列は、keyboard 画面の入力欄に入る。かな漢字変換などの高度な入力方式は、同じ契約で確定文字列を送る provider として追加する（shell 側の変更はいらない）。

## 使いやすさ

| 設定 | 効果 |
|---|---|
| 文字を大きく | 320×240 のまま、内蔵の東雲 12 px から 16 px（約 1.33 倍）へ切り替える。ビットマップを非整数拡大しない。保存値 `scale=2` は従来どおり大きい文字を意味する |
| ハイコントラスト | 黒地に白文字、強調色を黄にする |
| 動きを減らす | 設定として保存する。今の shell には動き（animation）がない。theme engine（#23）の動きはこれに従う |
| 左手で操作 | top bar の戻る・ホームと行の操作部を左右反転する |
| コントローラだけで操作 | focus 表示を常に出す |
| 消音 | 音量を 0 にする（音量の値は残す） |

## 操作数と応答時間の目標（#2 の SLO）

#2 の SLO はまだ数値が決まっていない。そこで shell の目標を次のように置き、測定値を ADR／#2 に記録して比べる。スクリーンショットだけでは合格にしない。操作数は host test が毎回測り、上限を超えると失敗する。

| task（タッチのみ） | 上限（test が検査） | host での測定値 |
|---|---|---|
| 初回設定を終える（言語〜はじめる） | 6 | 6 |
| カタログで探す → 入手 → 起動 | 4 | 3 |
| テーマを入手 → 適用 → 元に戻す | 6 | 5 |
| アプリを削除（セーブは残す、二段階確認込み） | 5 | 4 |

| 応答時間（目標） | 値 | 確認 |
|---|---|---|
| タップから画面が変わり始めるまで | 100 ms 以内 | `hw.shell.latency`（実機） |
| HOME から shell の Home が出るまで | 300 ms 以内 | `hw.shell.latency`（実機） |
| 確認の各段の最短間隔 | 600 ms | host test で検査 |

## 受け入れ条件と test

`tests/host/test_shell.c` が fake service の上で確かめていること：

- **初見の利用者の task**（`test_first_user_task_path`）：初回設定 → offline のカタログ → 接続 → アプリ入手 → 起動 → テーマ適用 → 元に戻す → USB で入ったものが出所付きで見える → セーブを残して削除。タッチだけで行い、操作数を数える。
- **offline・SD なし**（`test_offline_without_sd_reaches_recovery_by_touch`）：英語で、設定 → 復旧 → 診断 → 書き出し、ストレージで SD なしの案内まで、タッチだけで届く。
- **読めない theme**（`test_broken_theme_keeps_system_paths`）：theme の palette が読めないとき、確認画面・復旧画面・status bar・top bar は system palette のままである。確認画面の途中でも HOME が効き、何も実行されない。
- **二段階確認**（`test_destructive_needs_two_slow_steps`）：速すぎる押下、同じ位置の連打では実行されない。
- **controller だけ・使いやすさ**（`test_controller_only_and_accessibility`）：controller だけで設定画面まで行き、文字拡大・ハイコントラスト・左利きで描画と hit test が合う。
- **検索・keyboard・外部入力**（`test_search_keyboard_and_external_text`）：soft keyboard と外部 keyboard の文字列で絞り込む。12 キーの送り（な×4＝ね）、`゛゜小`、1 秒空けて同じキー、shift 1 文字、記号 2 ページを通る。
- **SD 初期化**（`test_sd_format_requires_explicit_two_step_consent`）：二段階確認を経るまで消さない。読めない（未 mount の）カードでも実行でき、書込み禁止は理由を出し、PC に公開中は押せない。
- **メッセージ**（`test_messages_people_understand`）：通知の文に内部エラー名が出ず、押すと復旧操作へ進む。

USB 導入の経路そのもの（PC から送る → 確認 → 導入）は、#20 の `usb_companion_e2e`（ctest）が確かめている。

## スクリーンショット

host test が `build/host/shell-shots/*.bmp` を書き出す。`giii shots` で PNG にして、ここに置く（実機の画面ではない）。

指での操作改善の比較画像は `build/host/shell-review-before/` と
`build/host/shell-review-after/` に PNG／PPM と `index.html` を保存する。
変更後は日本語／English、通常／大きい文字の全組合せを出力し、描画時の文字領域と
タップ対象の寸法を host 試験で検査する。16 px font は既存の
`examples/themes/large/fonts/giii-16.gft`（143,696 bytes）を共用して flash に埋め込む。
由来・固定 hash・再生成手順は `examples/themes/FONTS.json` と `build-fonts.sh` にある。
以下の文書内の画像は初期実装時の保存画像であり、改善後の比較には上記の出力を使う。

```sh
cmake --build build/host && ./build/host/test_shell
uv run --project tools giii shots   # build/host/shell-shots -> docs/os/shell
```

| | | |
|---|---|---|
| ![](shell/01-first-run-language.png) 初回：言語 | ![](shell/02-first-run-clock.png) 初回：時計 | ![](shell/03-first-run-sd.png) 初回：SD |
| ![](shell/04-home-empty.png) Home（空） | ![](shell/05-catalog-offline.png) Catalog（offline） | ![](shell/06-catalog.png) Catalog |
| ![](shell/07-detail-catalog.png) 詳細 | ![](shell/08-detail-theme-applied.png) テーマ適用後 | ![](shell/09-home-recent.png) Home（最近） |
| ![](shell/10-library.png) Library | ![](shell/11-confirm-1.png) 確認 1 段目 | ![](shell/12-confirm-2.png) 確認 2 段目 |
| ![](shell/13-settings-en.png) Settings（英語） | ![](shell/14-recovery-en.png) 復旧（英語） | ![](shell/15-access-high-contrast.png) ハイコントラスト |
| ![](shell/16-access-large-text.png) 文字拡大 | ![](shell/17-access-left-handed.png) 左手 | ![](shell/18-quick.png) クイック |
| ![](shell/19-keyboard.png) keyboard（英字） | ![](shell/20-keyboard-kana.png) keyboard（かな 12 キー） | ![](shell/21-home-notifications.png) Home（お知らせあり） |
| ![](shell/22-notifications.png) お知らせ | ![](shell/23-privacy.png) プライバシー | ![](shell/24-native-consent.png) ネイティブの同意（#11） |

## firmware での配線

- `shell_glue_start()` は USB（#20）と store（#19）の後に呼ぶ。両方の package DB と index を使うからである。
- 表示がないとき（QEMU、panel の故障）は shell を起動しない。QEMU では PSRAM もないので、320×240 の canvas を取れない。
- 入力：foreground のアプリがない間、入力の focus は OS（`GIII_OWNER_OS`）になり、`input_deliver` が shell に渡す。
- 設定は OS の save（`/data/dev.giiicon.os/.saves` の `shell` slot）に保存する。
- 「復旧モードで再起動」は RTC の no-init 領域に印を残して再起動し、起動後の shell が復旧画面を開く。この起動はセーフモードになる（[ota.md](ota.md#セーフモード)：ネイティブアプリと自動起動を読み込まない）。
- theme は `shell_glue` がパッケージの `theme.json` と asset を `giii_theme` で読み、shell に style として渡す（[themes.md](themes.md)）。セーフモードでは読み込まない。

## まだしていないこと

- 実機での確認：タッチ座標と target の大きさ、応答時間、初見の利用者による task test（`hw.shell.*`）。
- SD の有無の配線（#21）。
- Wi-Fi の接続先を端末上で入力する画面（今は PC から保存する）。
- かな漢字変換などの入力 provider。

## hardware

`tests/hardware/registry.json` の `hw.shell.*` を参照する。

## copy

画面に出る文はすべて `components/giii_shell/src/strings.h` にある。次の表はそこから作ったもので、`tests/tools/test_shell_doc.py` が一致を確かめる。

| id | 日本語 | English |
|---|---|---|
| `S_SD_EXPORT` | SD 全体を USB 公開 | Expose the whole SD card over USB |
| `S_SD_EXPORT_STOP` | SD の USB 公開を終了 | Stop SD USB sharing |
| `S_SD_EXPORT_WARN` | SD の全データを PC に公開します。写真・録音・アプリの個人データも含みます。 | The PC can access all SD data, including photos, recordings and private app data. |
| `S_SD_FORMAT` | SD カードを初期化 | Format the SD card |
| `S_SD_FORMAT_SUB` | 読めないカードも使える状態に戻せます（中身は消えます） | Also makes an unreadable card usable again (erases it) |
| `S_SD_FORMAT_WARN` | SD カードの中身をすべて消します。アプリのセーブ・写真・録音・バックアップも消えます。 | Erases everything on the SD card, including app saves, photos, recordings and backups. |
| `S_CRASHED` | 止まって再起動したため、起動しないようにしています。 | It stopped the device, so it is kept from starting. |
| `S_NATIVE_ENABLE` | もう一度有効にする | Enable it again |
| `S_NATIVE_ENABLE_WARN` | また止まると、次の起動で再び無効になります。 | If it stops the device again, it is disabled again. |
| `S_OS_UPDATING` | OS を更新中。電源を切らないでください | Updating the OS. Keep the power on |
| `S_WIDGET_ORDER` | Home での並び | Order on Home |
| `S_WIDGET_UP` | タップで 1 つ前へ | Tap to move it up |
| `S_HOME` | ホーム | Home |
| `S_BACK` | 戻る | Back |
| `S_QUICK` | クイック | Quick |
| `S_LIBRARY` | ライブラリ | Library |
| `S_CATALOG` | ストア | Store |
| `S_SETTINGS` | 設定 | Settings |
| `S_RECENT` | 最近使ったもの | Recent |
| `S_FAVORITES` | お気に入り | Favorites |
| `S_MENU` | メニュー | Menu |
| `S_NOTIFY` | お知らせ | Notifications |
| `S_HOME_EMPTY` | ライブラリからアプリを選ぶと、ここに並びます。 | Apps you open from the Library show up here. |
| `S_NOTIFY_SHORT` | お知らせ | Inbox |
| `S_NOTHING_YET` | まだ何もありません。ストアか USB で追加できます。 | Nothing here yet. Add things from the Store or over USB. |
| `S_ALL` | すべて | All |
| `S_APPS` | アプリ | Apps |
| `S_THEMES` | テーマ | Themes |
| `S_OTHERS` | その他 | Others |
| `S_SEARCH` | 検索 | Search |
| `S_LOADING` | 読み込み中… | Loading… |
| `S_OFFLINE` | オフラインです。Wi-Fi につなぐとストアを見られます。入っているアプリはそのまま使えます。 | You are offline. Connect to Wi-Fi to browse the Store. Installed apps keep working. |
| `S_WIFI_SETTINGS` | Wi-Fi の設定 | Wi-Fi settings |
| `S_TYPE` | 種類 | Type |
| `S_VERSION` | バージョン | Version |
| `S_ORIGIN` | 出所 | Source |
| `S_REVIEWED` | 運営の動作確認 | Tested by the team |
| `S_DONE` | 済み | Yes |
| `S_NOT_YET` | まだ | Not yet |
| `S_SIZE` | 大きさ | Size |
| `S_PERMS` | 権限 | Permissions |
| `S_NONE` | なし | None |
| `S_FEATURES` | 必要な機能 | Needs |
| `S_GET` | 入手する | Get |
| `S_UPDATE` | 更新する | Update |
| `S_REPLACE` | ライブラリの版に置き換える | Replace with the library's version |
| `S_OTHER_PUBLISHER` | USB などで入れた、別の作者の版が入っています。 | A copy from another author (USB) is installed. |
| `S_REPLACE_WARN` | 前の版のセーブデータは引き継がれず、別の場所に退避されます（消えません）。 | The old copy's saves are not carried over; they are set aside (not deleted). |
| `S_LAUNCH` | 起動する | Open |
| `S_APPLY` | 適用する | Apply |
| `S_REVERT` | 元のテーマに戻す | Back to the default theme |
| `S_FAV_ADD` | お気に入りに追加 | Add to favorites |
| `S_FAV_DEL` | お気に入りから外す | Remove from favorites |
| `S_REMOVE_KEEP` | 削除する（セーブは残す） | Remove (keep saves) |
| `S_REMOVE_ALL` | セーブも含めて削除 | Remove with saves |
| `S_DELETE_SAVES` | セーブだけ削除 | Delete saves only |
| `S_OFFICIAL` | 公式 | Official |
| `S_SIGNED` | 署名済み（USB） | Signed (USB) |
| `S_UNSIGNED` | 署名なし | Unsigned |
| `S_NATIVE` | ネイティブ（サンドボックス外） | Native (outside the sandbox) |
| `S_NATIVE_WARN` | ネイティブのアプリはサンドボックスの外で動きます。OS のメモリを壊すことができ、権限の設定では止められません。信頼できる作者のものだけを入れてください。 | Native apps run outside the sandbox. They can corrupt the OS's memory, and permission settings cannot contain them. Install only apps from authors you trust. |
| `S_REVOKED` | 取り消された版です | This version was withdrawn |
| `S_DISPLAY` | 画面 | Display |
| `S_SOUND` | 音 | Sound |
| `S_WIRELESS` | 無線 | Wireless |
| `S_BATTERY` | 電池 | Battery |
| `S_LANGUAGE` | 言語 / Language | Language / 言語 |
| `S_ACCESS` | 使いやすさ | Accessibility |
| `S_PRIVACY` | プライバシーと権限 | Privacy and permissions |
| `S_USB` | USB | USB |
| `S_STORAGE` | ストレージ | Storage |
| `S_DIAG` | 診断 | Diagnostics |
| `S_RESET` | 初期化 | Reset |
| `S_RECOVERY` | 復旧 | Recovery |
| `S_ABOUT` | この端末について | About |
| `S_BRIGHTNESS` | 明るさ | Brightness |
| `S_VOLUME` | 音量 | Volume |
| `S_MUTE` | 消音 | Mute |
| `S_AIRPLANE` | 機内モード | Airplane mode |
| `S_WIFI` | Wi-Fi | Wi-Fi |
| `S_WIFI_OFF` | オフ | Off |
| `S_WIFI_SEARCH` | 探しています | Searching |
| `S_WIFI_ON` | 接続中 | Connected |
| `S_WIFI_LIMITED` | 接続中（インターネットなし） | Connected (no internet) |
| `S_WIFI_HINT` | 接続先は PC から `giii usb` で保存できます。 | Save networks from a PC with `giii usb`. |
| `S_CHARGING` | 充電中 | Charging |
| `S_BATT_LOW` | 電池が少なくなっています。充電してください。 | Battery low. Please charge. |
| `S_UNKNOWN` | 不明 | Unknown |
| `S_BIG_TEXT` | 文字を大きく | Larger text |
| `S_CONTRAST` | ハイコントラスト | High contrast |
| `S_MOTION` | 動きを減らす | Reduce motion |
| `S_LEFT` | 左手で操作 | Left-handed |
| `S_CONTROLLER` | コントローラだけで操作 | Controller only |
| `S_IN_USE` | 使用中 | In use |
| `S_CAMERA` | カメラ | Camera |
| `S_MIC` | マイク | Microphone |
| `S_NOT_IN_USE` | 使っていません | Not in use |
| `S_BACKGROUND` | バックグラウンドのアプリ | Background apps |
| `S_STOP` | 停止 | Stop |
| `S_APP_PERMS` | アプリごとの権限 | Per-app permissions |
| `S_USB_DRIVE` | USB ドライブとして接続 | Connect as a USB drive |
| `S_USB_STATE` | PC との接続 | PC connection |
| `S_USB_NONE` | 接続していません | Not connected |
| `S_USB_PAIRED` | 許可した PC | Allowed PC |
| `S_USB_DEV` | 開発者セッション | Developer session |
| `S_SD` | SD カード | SD card |
| `S_SD_YES` | あり | Inserted |
| `S_SD_NO` | なし（内部ストレージを使います） | None (internal storage is used) |
| `S_FREE` | 空き | Free |
| `S_BACKUP_HINT` | セーブのバックアップと復元は、PC から `giii usb backup` / `restore` で行えます。 | Back up and restore saves from a PC with `giii usb backup` / `restore`. |
| `S_EXPORT` | PC に書き出す（USB） | Export to the PC (USB) |
| `S_DIAG_NOTE` | 秘密の情報や写真・録音は含めません。 | No secrets, photos or recordings are included. |
| `S_RESET_KEEP` | 設定を初期化（セーブは残す） | Reset settings (keep saves) |
| `S_RESET_ALL` | すべて消去（工場出荷状態） | Erase everything (factory reset) |
| `S_RECOVERY_BOOT` | 復旧モードで再起動 | Restart in recovery mode |
| `S_CONFIRM_1` | 本当によいですか？ 元に戻せません。 | Are you sure? This cannot be undone. |
| `S_CONFIRM_2` | 最後の確認です。 | Last check. |
| `S_NEXT` | 次へ | Next |
| `S_CANCEL` | やめる | Cancel |
| `S_DO_IT` | 実行する | Do it |
| `S_OK` | 決定 | OK |
| `S_WELCOME` | ようこそ | Welcome |
| `S_FR_LANG` | 言語を選んでください | Choose your language |
| `S_FR_TIME` | 時計 | Clock |
| `S_FR_TIME_SET` | 時計は合っています | The clock is set |
| `S_FR_TIME_UNSET` | 時計は Wi-Fi につないだときに自動で合わせます。 | The clock sets itself when Wi-Fi connects. |
| `S_FR_INPUT` | 操作 | Controls |
| `S_FR_INPUT_TEXT` | 画面をタップするか、A ボタンで進みます。戻るは左上、ホームは右上と電源ボタンです。 | Tap the screen or press A. Back is at the top left, HOME at the top right and on the power button. |
| `S_FR_WIFI_TEXT` | インターネットは必要ありません。あとで設定できます。 | No internet needed. You can set it up later. |
| `S_LATER` | あとで | Later |
| `S_FR_SD_YES` | SD カードを使えます。 | The SD card is ready. |
| `S_FR_SD_NO` | SD カードはありません。内部ストレージで使えます。 | No SD card. Internal storage will be used. |
| `S_FR_DONE` | 準備ができました | All set |
| `S_START` | はじめる | Start |
| `S_N_SD` | SD カードが見つかりません。差し直すか、内部ストレージで続けてください。 | The SD card is missing. Reinsert it or continue with internal storage. |
| `S_N_BROKEN` | %s が壊れています。削除して入れ直してください。 | %s is damaged. Remove it and install it again. |
| `S_N_SIGNATURE` | %s の署名が合いません。入手元を確かめてください。 | %s has a signature that does not match. Check where it came from. |
| `S_N_NETWORK` | ネットワークに接続できませんでした。あとでもう一度試してください。 | Could not reach the network. Try again later. |
| `S_N_SPACE` | 空き容量が足りません。いらないものを削除してください。 | Not enough space. Remove something you do not need. |
| `S_N_FAILED` | %s を実行できませんでした。 | %s could not run. |
| `S_N_DONE` | %s：完了しました | %s: done |
| `S_N_GETTING` | %s をダウンロードしています。終わったらお知らせします。 | Downloading %s; you will be told when it is in. |
| `S_KB_ABC` | abc | abc |
| `S_KB_KANA` | かな | kana |
| `S_KB_NUM` | 123 | 123 |
| `S_KB_SPACE` | 空白 | Space |
| `S_KB_DEL` | 削除 | Del |
| `S_SAFE` | セーフモード（アプリを起動しません） | Safe mode (no apps start) |
| `S_SYSTEM` | システム | System |
| `S_THEME_TRY` | テーマを試しています | Trying a theme |
| `S_THEME_TRY_TEXT` | 見やすければ「このテーマを使う」を押してください。%d 秒で元に戻ります。 | If it is easy to read, press \"Use this theme\". It goes back in %d s. |
| `S_THEME_KEEP` | このテーマを使う | Use this theme |
| `S_THEME_UNDO` | 元に戻す | Go back |
| `S_THEME_SAMPLE` | 見本 | Sample |
| `S_THEME_SAMPLE_ITEM` | 見本の項目 | Sample item |
| `S_THEME_REVERTED` | テーマを元に戻しました。 | The theme was put back. |
| `S_THEME_BOOT_REVERT` | 試していたテーマを確認できなかったので、元のテーマに戻しました。 | The theme on trial was not confirmed, so the previous one is back. |
| `S_THEME_BROKEN` | テーマ %s を読み込めないので、標準の表示にしました。 | Theme %s could not be loaded; the standard look is used. |
| `S_THEME` | テーマ | Theme |
| `S_THEME_PREV` | 前のテーマに戻す | Back to the previous theme |
| `S_THEME_STD` | 標準 | Standard |
| `S_PROFILES` | 設定プロファイル | Settings profiles |
| `S_PLAN_TITLE` | この設定にすると | With these settings |
| `S_PLAN_CHANGES` | 変わるもの | What changes |
| `S_PLAN_YOURS` | あなたが選んだ値のまま（そちらが優先） | Stays as you set it (yours wins) |
| `S_PLAN_SKIPPED` | この端末では使わないもの | Not used on this device |
| `S_PLAN_NONE` | 変わるものはありません | Nothing changes |
| `S_PLAN_TRIAL` | 入力や画面が変わるので、試してから確定します | Input or the screen changes: try it, then keep it |
| `S_ENABLE` | 有効にする | Enable |
| `S_PROFILE_TRY` | 設定を試しています | Trying settings |
| `S_PROFILE_TRY_TEXT` | 操作できるなら「この設定を使う」を押してください。%d 秒で元に戻ります。 | If you can still use it, press \"Keep these settings\". It goes back in %d s. |
| `S_PROFILE_KEEP` | この設定を使う | Keep these settings |
| `S_PROFILE_ACTIVE` | 有効なプロファイル（後のものが優先） | Enabled profiles (later ones win) |
| `S_PROFILE_NONE` | 有効なプロファイルはありません | No profile is enabled |
| `S_PROFILE_OFF` | 押すと無効にします | Tap to disable |
| `S_UNDO_LAST` | 直前の変更を元に戻す | Undo the last change |
| `S_PROFILE_REVERTED` | 設定を元に戻しました。 | The settings were put back. |
| `S_EXTENSIONS` | 拡張機能 | Extensions |
| `S_EP_WIDGET` | Home のウィジェット | Home widgets |
| `S_EP_LAUNCHER` | ホーム画面 | Home screens |
| `S_EP_PAGE` | 設定ページ | Settings pages |
| `S_EP_VIEWER` | ファイルを開くアプリ | File viewers |
| `S_EP_SHARE` | 共有先 | Share targets |
| `S_EP_INPUT` | 入力方法 | Input methods |
| `S_EP_JOB` | バックグラウンドの処理 | Background jobs |
| `S_EXT_NONE` | 拡張機能はありません | No extensions |
| `S_EXT_OFF_WHY` | %s（止めました：%s） | %s (turned off: %s) |
| `S_EXT_TRY` | ホーム画面として試す | Try as Home |
| `S_LAUNCHER_BUILTIN` | 標準のホーム画面に戻す | Back to the built-in Home |
| `S_LAUNCHER_TRY` | ホーム画面を試しています | Trying a Home screen |
| `S_LAUNCHER_TRY_TEXT` | 使えるなら「このホーム画面を使う」を押してください。%d 秒で標準のホーム画面に戻ります。 | If it works for you, press \"Keep this Home screen\". The built-in Home comes back in %d s. |
| `S_LAUNCHER_KEEP` | このホーム画面を使う | Keep this Home screen |
| `S_LAUNCHER_REVERTED` | 標準のホーム画面に戻しました。 | The built-in Home is back. |
| `S_WIDGETS` | ウィジェット | Widgets |
| `S_WIDGET` | ウィジェット | Widget |
| `S_CHOOSER` | 送り先を選ぶ | Choose where it goes |
| `S_CHOOSE_ALWAYS` | 次からもこれを使う | Always use this |
| `S_CHOOSE_NONE` | 受け取れるアプリがありません。 | No app can take it. |
| `S_LAUNCHER_FAILED` | ホーム画面の拡張が止まったので、標準のホーム画面に戻しました。 | The replacement Home stopped, so the built-in Home is back. |
| `S_USB_MODE` | USB の使い方 | How USB is used |
| `S_USBM_CHARGE` | 充電だけ | Charge only |
| `S_USBM_SYNC` | PC とファイルをやりとり | Files with a PC |
| `S_USBM_CONTROLLER` | PC のコントローラーになる | Be a PC controller |
| `S_USBM_MIDI` | MIDI 機器になる | Be a MIDI device |
| `S_USBM_HOST` | USB 機器をつなぐ | Connect a USB device |
| `S_USBM_CHARGE_SUB` | PC には何も見えません | The PC sees nothing |
| `S_USBM_SYNC_SUB` | アプリの導入、USB ドライブ | Install apps, USB drive |
| `S_USBM_CONTROLLER_SUB` | 許可したアプリが画面にある間だけ入力を送ります | Input goes out only while an allowed app is on screen |
| `S_USBM_MIDI_SUB` | 許可したアプリが画面にある間だけ送ります | Sends only while an allowed app is on screen |
| `S_USBM_HOST_SUB` | OTG アダプタでコントローラーなどをつなぐ。電池を使います | Controllers through an OTG adapter; uses the battery |
| `S_USB_IN_USE` | 使用中 | In use |
| `S_USB_SENDING` | いま、アプリが PC に入力を送っています | An app is sending input to the PC now |
| `S_WIFI_JOIN` | Wi-Fi に接続 | Connect to Wi-Fi |
| `S_WIFI_SCAN` | 周囲の Wi-Fi を探す | Scan nearby Wi-Fi |
| `S_WIFI_HIDDEN` | 隠しネットワークを入力 | Enter hidden network |
| `S_WIFI_OPEN` | 公開 | Open |
| `S_WIFI_LOCKED` | 鍵付き | Secured |
| `S_SHOW_PASSWORD` | 表示 | Show |
| `S_HIDE_PASSWORD` | 隠す | Hide |
| `S_WIFI_SSID` | ネットワーク名 | Network name |
| `S_WIFI_PASSWORD` | パスワード（空なら公開ネットワーク） | Password (empty for open networks) |
| `S_PICKER` | ファイルを選ぶ | Choose a file |
| `S_HARDWARE` | 周辺機器の状態 | Hardware status |
| `S_HARDWARE_NOTE` | 診断値です。配線・精度・負荷は実機試験で確認してください。 | Observations only. Verify wiring, accuracy and load on hardware. |


## Wi-Fi 入力・メディア選択・hardware-test（#22 / #4）

Wi-Fi は設定と初回設定の両方で周囲の SSID・電波強度・鍵付き／公開を一覧する。
鍵付き AP は選択後に password、公開 AP は選択で接続し、隠し SSID は手入力を残す。
スキャンは非同期で、既存の ONLINE 接続を維持し、一覧表示だけでは保存先へ自動接続しない。
password は表示を mask し、OS input router の
secret text session として扱う。成功・取消・HOME・終了で入力 buffer を消去する。
秘密入力のキーボードには「表示／隠す」の切替を置き、伏字のときも最後に入力した
UTF-8 の 1 文字だけ約 1 秒表示する。入力内容の表示は端末画面だけであり、
`giii_shell_capture` の画像保存経路では表示切替や一時表示に関係なく全文を伏字にする。
表示切替でも input router の secret session は維持し、ログ・診断には入力値を渡さない。
空 password は open AP として扱う。失敗は通知し、接続成功とは表示しない。
firmware は [storage の秘密保存](storage.md#秘密の保存暗号化) に保存し、portable profile には含めない。
初回設定では「あとで」を先に置き、offline の controller 操作でも先へ進める。

`giii_shell_pick` / `shell_glue_pick` は共有メディアを一覧し、利用者の選択後に owner-bound handle を返す。
取消は handle を発行しない。一覧は page に分け、選択時に path を再照合する。
SD 抜去・export・終了後の grant は拒否する。app API binding は SDK の作業へ引き継ぐ。

status bar は USB import／SD 公開、PC input 出力、microphone と camera indicator を service 状態から描き直す。
host ではそれぞれ単独の on/off と redraw を検査する。USB の SD 全体公開は全 private data・写真・録音を
含むことを説明し、通常の backup と区別して所有者が開始・終了する。

hardware-test profile だけで hardware の個別状態一覧を表示する。各行を押すと、タッチ座標、
RTC 時刻・valid、PMIC の percent/VBAT/VBUS、IO expander 入力、SD retry、各機器の bounded ACK を確認する。
「reported available」は実機の精度・性能・電源確認の合格を意味しない。
SD の再 mount など個別の再確認を行い、timeout・未搭載・故障を説明する。
release はこの画面を提供しない。GPIO や PMIC の raw write を普通のアプリへ公開しない。

### 実機手順（未実施）

- `hw.shell.finger-layout`: 日英・通常／16 px の各組合せで全画面を指で操作し、
  戻る・行・トグル・値調整・キーボード各ページと、長いラベルの省略／折り返しを確認する。
- `hw.shell.wifi-scan`: 初回と設定でスキャンし、公開／鍵付き／隠し SSID へ接続する。
  既存接続中の再スキャン、機内モード、timeout、再起動後の秘密保存を確認する。
- `hw.shell.wifi-entry`: touch / controller / external keyboard で SSID と password を入力し、
  mask、取消、HOME、接続失敗、再起動後の秘密保存を確認する。ログ／診断／profile に password がないことも確認する。
- `hw.shell.picker-sd-removal`: 40 件以上の media を page で選び、異なる app が handle を使えないこと、
  一覧後の抜去・export・終了で選択が拒否されること、取消後に app が戻ることを確認する。
- `hw.hal.status-screen`: hardware-test で各搭載機能の状態を観察し、SD 再確認と各 `hw.*` の手順へ進む。
  release に診断用 raw 操作がないことを確認する。
