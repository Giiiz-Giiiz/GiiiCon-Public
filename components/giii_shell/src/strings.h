/* Shell copy, Japanese and English (#22). The design document lists every string. */
#pragma once

#define GIII_SHELL_STRINGS(X)                                                                                                 \
    X(S_SD_EXPORT, "SD 全体を USB 公開", "Expose the whole SD card over USB")                                                 \
    X(S_SD_EXPORT_STOP, "SD の USB 公開を終了", "Stop SD USB sharing")                                                        \
    X(S_SD_EXPORT_WARN,                                                                                                       \
      "SD の全データを PC に公開します。写真・録音・アプリの個人データも含みます。",                                          \
      "The PC can access all SD data, including photos, recordings and private app data.")                                    \
    X(S_SD_FORMAT, "SD カードを初期化", "Format the SD card")                                                                 \
    X(S_SD_FORMAT_SUB, "読めないカードも使える状態に戻せます（中身は消えます）",                                              \
      "Also makes an unreadable card usable again (erases it)")                                                               \
    X(S_SD_FORMAT_WARN,                                                                                                       \
      "SD カードの中身をすべて消します。アプリのセーブ・写真・録音・バックアップも消えます。",                                \
      "Erases everything on the SD card, including app saves, photos, recordings and backups.")                               \
    X(S_CRASHED, "止まって再起動したため、起動しないようにしています。",                                                      \
      "It stopped the device, so it is kept from starting.")                                                                  \
    X(S_NATIVE_ENABLE, "もう一度有効にする", "Enable it again")                                                               \
    X(S_NATIVE_ENABLE_WARN, "また止まると、次の起動で再び無効になります。",                                                   \
      "If it stops the device again, it is disabled again.")                                                                  \
    X(S_OS_UPDATING, "OS を更新中。電源を切らないでください",                                                                 \
      "Updating the OS. Keep the power on")                                                                                   \
    X(S_WIDGET_ORDER, "Home での並び", "Order on Home")                                                                       \
    X(S_WIDGET_UP, "タップで 1 つ前へ", "Tap to move it up")                                                                  \
    X(S_WIFI_JOIN, "Wi-Fi に接続", "Connect to Wi-Fi")                                                                        \
    X(S_WIFI_SCAN, "周囲の Wi-Fi を探す", "Scan nearby Wi-Fi")                                                                \
    X(S_WIFI_HIDDEN, "隠しネットワークを入力", "Enter hidden network")                                                        \
    X(S_WIFI_OPEN, "公開", "Open")                                                                                            \
    X(S_WIFI_LOCKED, "鍵付き", "Secured")                                                                                     \
    X(S_SHOW_PASSWORD, "表示", "Show")                                                                                        \
    X(S_HIDE_PASSWORD, "隠す", "Hide")                                                                                        \
    X(S_WIFI_SSID, "ネットワーク名", "Network name")                                                                          \
    X(S_WIFI_PASSWORD, "パスワード（空なら公開ネットワーク）",                                                                \
      "Password (empty for open networks)")                                                                                   \
    X(S_PICKER, "ファイルを選ぶ", "Choose a file")                                                                            \
    X(S_HARDWARE, "周辺機器の状態", "Hardware status")                                                                        \
    X(S_HARDWARE_NOTE, "診断値です。配線・精度・負荷は実機試験で確認してください。",                                          \
      "Observations only. Verify wiring, accuracy and load on hardware.")                                                     \
    X(S_HOME, "ホーム", "Home")                                                                                               \
    X(S_BACK, "戻る", "Back")                                                                                                 \
    X(S_QUICK, "クイック", "Quick")                                                                                           \
    X(S_LIBRARY, "ライブラリ", "Library")                                                                                     \
    X(S_CATALOG, "ストア", "Store")                                                                                           \
    X(S_SETTINGS, "設定", "Settings")                                                                                         \
    X(S_RECENT, "最近使ったもの", "Recent")                                                                                   \
    X(S_FAVORITES, "お気に入り", "Favorites")                                                                                 \
    X(S_MENU, "メニュー", "Menu")                                                                                             \
    X(S_NOTIFY, "お知らせ", "Notifications")                                                                                  \
    X(S_NOTIFY_SHORT, "お知らせ", "Inbox")                                                                                    \
    X(S_HOME_EMPTY, "ライブラリからアプリを選ぶと、ここに並びます。",                                                         \
      "Apps you open from the Library show up here.")                                                                         \
    X(S_NOTHING_YET, "まだ何もありません。ストアか USB で追加できます。",                                                     \
      "Nothing here yet. Add things from the Store or over USB.")                                                             \
    X(S_ALL, "すべて", "All")                                                                                                 \
    X(S_APPS, "アプリ", "Apps")                                                                                               \
    X(S_THEMES, "テーマ", "Themes")                                                                                           \
    X(S_OTHERS, "その他", "Others")                                                                                           \
    X(S_SEARCH, "検索", "Search")                                                                                             \
    X(S_LOADING, "読み込み中…", "Loading…")                                                                                   \
    X(S_OFFLINE,                                                                                                              \
      "オフラインです。Wi-Fi "                                                                                        \
      "につなぐとストアを見られます。入っているアプリはそのまま使えます。",                                                   \
      "You are offline. Connect to Wi-Fi to browse the Store. Installed apps keep working.")                                  \
    X(S_WIFI_SETTINGS, "Wi-Fi の設定", "Wi-Fi settings")                                                                      \
    X(S_TYPE, "種類", "Type")                                                                                                 \
    X(S_VERSION, "バージョン", "Version")                                                                                     \
    X(S_ORIGIN, "出所", "Source")                                                                                             \
    X(S_REVIEWED, "運営の動作確認", "Tested by the team")                                                                     \
    X(S_DONE, "済み", "Yes")                                                                                                  \
    X(S_NOT_YET, "まだ", "Not yet")                                                                                           \
    X(S_SIZE, "大きさ", "Size")                                                                                               \
    X(S_PERMS, "権限", "Permissions")                                                                                         \
    X(S_NONE, "なし", "None")                                                                                                 \
    X(S_FEATURES, "必要な機能", "Needs")                                                                                      \
    X(S_GET, "入手する", "Get")                                                                                               \
    X(S_UPDATE, "更新する", "Update")                                                                                         \
    X(S_REPLACE, "ライブラリの版に置き換える", "Replace with the library's version")                                          \
    X(S_OTHER_PUBLISHER, "USB などで入れた、別の作者の版が入っています。",                                                    \
      "A copy from another author (USB) is installed.")                                                                       \
    X(S_REPLACE_WARN,                                                                                                         \
      "前の版のセーブデータは引き継がれず、別の場所に退避されます（消えません）。",                                           \
      "The old copy's saves are not carried over; they are set aside (not deleted).")                                         \
    X(S_LAUNCH, "起動する", "Open")                                                                                           \
    X(S_APPLY, "適用する", "Apply")                                                                                           \
    X(S_REVERT, "元のテーマに戻す", "Back to the default theme")                                                              \
    X(S_FAV_ADD, "お気に入りに追加", "Add to favorites")                                                                      \
    X(S_FAV_DEL, "お気に入りから外す", "Remove from favorites")                                                               \
    X(S_REMOVE_KEEP, "削除する（セーブは残す）", "Remove (keep saves)")                                                       \
    X(S_REMOVE_ALL, "セーブも含めて削除", "Remove with saves")                                                                \
    X(S_DELETE_SAVES, "セーブだけ削除", "Delete saves only")                                                                  \
    X(S_OFFICIAL, "公式", "Official")                                                                                         \
    X(S_SIGNED, "署名済み（USB）", "Signed (USB)")                                                                            \
    X(S_UNSIGNED, "署名なし", "Unsigned")                                                                                     \
    X(S_NATIVE, "ネイティブ（サンドボックス外）", "Native (outside the sandbox)")                                             \
    X(S_NATIVE_WARN,                                                                                                          \
      "ネイティブのアプリはサンドボックスの外で動きます。OS のメモリを壊すことができ、" \
      "権限の設定では止められません。信頼できる作者のものだけを入れてください。",                                             \
      "Native apps run outside the sandbox. They can corrupt the OS's memory, and permission "                                \
      "settings cannot contain them. Install only apps from authors you trust.")                                              \
    X(S_REVOKED, "取り消された版です", "This version was withdrawn")                                                          \
    X(S_DISPLAY, "画面", "Display")                                                                                           \
    X(S_SOUND, "音", "Sound")                                                                                                 \
    X(S_WIRELESS, "無線", "Wireless")                                                                                         \
    X(S_BATTERY, "電池", "Battery")                                                                                           \
    X(S_LANGUAGE, "言語 / Language", "Language / 言語")                                                                       \
    X(S_ACCESS, "使いやすさ", "Accessibility")                                                                                \
    X(S_PRIVACY, "プライバシーと権限", "Privacy and permissions")                                                             \
    X(S_USB, "USB", "USB")                                                                                                    \
    X(S_STORAGE, "ストレージ", "Storage")                                                                                     \
    X(S_DIAG, "診断", "Diagnostics")                                                                                          \
    X(S_RESET, "初期化", "Reset")                                                                                             \
    X(S_RECOVERY, "復旧", "Recovery")                                                                                         \
    X(S_ABOUT, "この端末について", "About")                                                                                   \
    X(S_BRIGHTNESS, "明るさ", "Brightness")                                                                                   \
    X(S_VOLUME, "音量", "Volume")                                                                                             \
    X(S_MUTE, "消音", "Mute")                                                                                                 \
    X(S_AIRPLANE, "機内モード", "Airplane mode")                                                                              \
    X(S_WIFI, "Wi-Fi", "Wi-Fi")                                                                                               \
    X(S_WIFI_OFF, "オフ", "Off")                                                                                              \
    X(S_WIFI_SEARCH, "探しています", "Searching")                                                                             \
    X(S_WIFI_ON, "接続中", "Connected")                                                                                       \
    X(S_WIFI_LIMITED, "接続中（インターネットなし）", "Connected (no internet)")                                              \
    X(S_WIFI_HINT, "接続先は PC から `giii usb` で保存できます。",                                                            \
      "Save networks from a PC with `giii usb`.")                                                                             \
    X(S_CHARGING, "充電中", "Charging")                                                                                       \
    X(S_BATT_LOW, "電池が少なくなっています。充電してください。", "Battery low. Please charge.")                              \
    X(S_UNKNOWN, "不明", "Unknown")                                                                                           \
    X(S_BIG_TEXT, "文字を大きく", "Larger text")                                                                              \
    X(S_CONTRAST, "ハイコントラスト", "High contrast")                                                                        \
    X(S_MOTION, "動きを減らす", "Reduce motion")                                                                              \
    X(S_LEFT, "左手で操作", "Left-handed")                                                                                    \
    X(S_CONTROLLER, "コントローラだけで操作", "Controller only")                                                              \
    X(S_IN_USE, "使用中", "In use")                                                                                           \
    X(S_CAMERA, "カメラ", "Camera")                                                                                           \
    X(S_MIC, "マイク", "Microphone")                                                                                          \
    X(S_NOT_IN_USE, "使っていません", "Not in use")                                                                           \
    X(S_BACKGROUND, "バックグラウンドのアプリ", "Background apps")                                                            \
    X(S_STOP, "停止", "Stop")                                                                                                 \
    X(S_APP_PERMS, "アプリごとの権限", "Per-app permissions")                                                                 \
    X(S_USB_DRIVE, "USB ドライブとして接続", "Connect as a USB drive")                                                        \
    X(S_USB_STATE, "PC との接続", "PC connection")                                                                            \
    X(S_USB_NONE, "接続していません", "Not connected")                                                                        \
    X(S_USB_PAIRED, "許可した PC", "Allowed PC")                                                                              \
    X(S_USB_DEV, "開発者セッション", "Developer session")                                                                     \
    X(S_SD, "SD カード", "SD card")                                                                                           \
    X(S_SD_YES, "あり", "Inserted")                                                                                           \
    X(S_SD_NO, "なし（内部ストレージを使います）", "None (internal storage is used)")                                         \
    X(S_FREE, "空き", "Free")                                                                                                 \
    X(S_BACKUP_HINT,                                                                                                          \
      "セーブのバックアップと復元は、PC から `giii usb backup` / `restore` で行えます。",                                     \
      "Back up and restore saves from a PC with `giii usb backup` / `restore`.")                                              \
    X(S_EXPORT, "PC に書き出す（USB）", "Export to the PC (USB)")                                                             \
    X(S_DIAG_NOTE, "秘密の情報や写真・録音は含めません。",                                                                    \
      "No secrets, photos or recordings are included.")                                                                       \
    X(S_RESET_KEEP, "設定を初期化（セーブは残す）", "Reset settings (keep saves)")                                            \
    X(S_RESET_ALL, "すべて消去（工場出荷状態）", "Erase everything (factory reset)")                                          \
    X(S_RECOVERY_BOOT, "復旧モードで再起動", "Restart in recovery mode")                                                      \
    X(S_CONFIRM_1, "本当によいですか？ 元に戻せません。", "Are you sure? This cannot be undone.")                             \
    X(S_CONFIRM_2, "最後の確認です。", "Last check.")                                                                         \
    X(S_NEXT, "次へ", "Next")                                                                                                 \
    X(S_CANCEL, "やめる", "Cancel")                                                                                           \
    X(S_DO_IT, "実行する", "Do it")                                                                                           \
    X(S_OK, "決定", "OK")                                                                                                     \
    X(S_WELCOME, "ようこそ", "Welcome")                                                                                       \
    X(S_FR_LANG, "言語を選んでください", "Choose your language")                                                              \
    X(S_FR_TIME, "時計", "Clock")                                                                                             \
    X(S_FR_TIME_SET, "時計は合っています", "The clock is set")                                                                \
    X(S_FR_TIME_UNSET, "時計は Wi-Fi につないだときに自動で合わせます。",                                                     \
      "The clock sets itself when Wi-Fi connects.")                                                                           \
    X(S_FR_INPUT, "操作", "Controls")                                                                                         \
    X(S_FR_INPUT_TEXT,                                                                                                        \
      "画面をタップするか、A ボタンで進みます。戻るは左上、ホームは右上と電源ボタンです。",                                   \
      "Tap the screen or press A. Back is at the top left, HOME at the top right and on the "                                 \
      "power button.")                                                                                                        \
    X(S_FR_WIFI_TEXT, "インターネットは必要ありません。あとで設定できます。",                                                 \
      "No internet needed. You can set it up later.")                                                                         \
    X(S_LATER, "あとで", "Later")                                                                                             \
    X(S_FR_SD_YES, "SD カードを使えます。", "The SD card is ready.")                                                          \
    X(S_FR_SD_NO, "SD カードはありません。内部ストレージで使えます。",                                                        \
      "No SD card. Internal storage will be used.")                                                                           \
    X(S_FR_DONE, "準備ができました", "All set")                                                                               \
    X(S_START, "はじめる", "Start")                                                                                           \
    X(S_N_SD, "SD カードが見つかりません。差し直すか、内部ストレージで続けてください。",                                      \
      "The SD card is missing. Reinsert it or continue with internal storage.")                                               \
    X(S_N_BROKEN, "%s が壊れています。削除して入れ直してください。",                                                          \
      "%s is damaged. Remove it and install it again.")                                                                       \
    X(S_N_SIGNATURE, "%s の署名が合いません。入手元を確かめてください。",                                                     \
      "%s has a signature that does not match. Check where it came from.")                                                    \
    X(S_N_NETWORK, "ネットワークに接続できませんでした。あとでもう一度試してください。",                                      \
      "Could not reach the network. Try again later.")                                                                        \
    X(S_N_SPACE, "空き容量が足りません。いらないものを削除してください。",                                                    \
      "Not enough space. Remove something you do not need.")                                                                  \
    X(S_N_FAILED, "%s を実行できませんでした。", "%s could not run.")                                                         \
    X(S_N_DONE, "%s：完了しました", "%s: done")                                                                               \
    X(S_N_GETTING, "%s をダウンロードしています。終わったらお知らせします。",                                                 \
      "Downloading %s; you will be told when it is in.")                                                                      \
    X(S_KB_ABC, "abc", "abc")                                                                                                 \
    X(S_KB_KANA, "かな", "kana")                                                                                              \
    X(S_KB_NUM, "123", "123")                                                                                                 \
    X(S_KB_SPACE, "空白", "Space")                                                                                            \
    X(S_KB_DEL, "削除", "Del")                                                                                                \
    X(S_SAFE, "セーフモード（アプリを起動しません）", "Safe mode (no apps start)")                                            \
    X(S_SYSTEM, "システム", "System")                                                                                         \
    X(S_THEME_TRY, "テーマを試しています", "Trying a theme")                                                                  \
    X(S_THEME_TRY_TEXT, "見やすければ「このテーマを使う」を押してください。%d 秒で元に戻ります。",                            \
      "If it is easy to read, press \"Use this theme\". It goes back in %d s.")                                               \
    X(S_THEME_KEEP, "このテーマを使う", "Use this theme")                                                                     \
    X(S_THEME_UNDO, "元に戻す", "Go back")                                                                                    \
    X(S_THEME_SAMPLE, "見本", "Sample")                                                                                       \
    X(S_THEME_SAMPLE_ITEM, "見本の項目", "Sample item")                                                                       \
    X(S_THEME_REVERTED, "テーマを元に戻しました。", "The theme was put back.")                                                \
    X(S_THEME_BOOT_REVERT, "試していたテーマを確認できなかったので、元のテーマに戻しました。",                                \
      "The theme on trial was not confirmed, so the previous one is back.")                                                   \
    X(S_THEME_BROKEN, "テーマ %s を読み込めないので、標準の表示にしました。",                                                 \
      "Theme %s could not be loaded; the standard look is used.")                                                             \
    X(S_THEME, "テーマ", "Theme")                                                                                             \
    X(S_THEME_PREV, "前のテーマに戻す", "Back to the previous theme")                                                         \
    X(S_THEME_STD, "標準", "Standard")                                                                                        \
    X(S_PROFILES, "設定プロファイル", "Settings profiles")                                                                    \
    X(S_PLAN_TITLE, "この設定にすると", "With these settings")                                                                \
    X(S_PLAN_CHANGES, "変わるもの", "What changes")                                                                           \
    X(S_PLAN_YOURS, "あなたが選んだ値のまま（そちらが優先）", "Stays as you set it (yours wins)")                             \
    X(S_PLAN_SKIPPED, "この端末では使わないもの", "Not used on this device")                                                  \
    X(S_PLAN_NONE, "変わるものはありません", "Nothing changes")                                                               \
    X(S_PLAN_TRIAL, "入力や画面が変わるので、試してから確定します",                                                           \
      "Input or the screen changes: try it, then keep it")                                                                    \
    X(S_ENABLE, "有効にする", "Enable")                                                                                       \
    X(S_PROFILE_TRY, "設定を試しています", "Trying settings")                                                                 \
    X(S_PROFILE_TRY_TEXT,                                                                                                     \
      "操作できるなら「この設定を使う」を押してください。%d 秒で元に戻ります。",                                              \
      "If you can still use it, press \"Keep these settings\". It goes back in %d s.")                                        \
    X(S_PROFILE_KEEP, "この設定を使う", "Keep these settings")                                                                \
    X(S_PROFILE_ACTIVE, "有効なプロファイル（後のものが優先）",                                                               \
      "Enabled profiles (later ones win)")                                                                                    \
    X(S_PROFILE_NONE, "有効なプロファイルはありません", "No profile is enabled")                                              \
    X(S_PROFILE_OFF, "押すと無効にします", "Tap to disable")                                                                  \
    X(S_UNDO_LAST, "直前の変更を元に戻す", "Undo the last change")                                                            \
    X(S_PROFILE_REVERTED, "設定を元に戻しました。", "The settings were put back.")                                            \
    X(S_EXTENSIONS, "拡張機能", "Extensions")                                                                                 \
    X(S_EP_WIDGET, "Home のウィジェット", "Home widgets")                                                                     \
    X(S_EP_LAUNCHER, "ホーム画面", "Home screens")                                                                            \
    X(S_EP_PAGE, "設定ページ", "Settings pages")                                                                              \
    X(S_EP_VIEWER, "ファイルを開くアプリ", "File viewers")                                                                    \
    X(S_EP_SHARE, "共有先", "Share targets")                                                                                  \
    X(S_EP_INPUT, "入力方法", "Input methods")                                                                                \
    X(S_EP_JOB, "バックグラウンドの処理", "Background jobs")                                                                  \
    X(S_EXT_NONE, "拡張機能はありません", "No extensions")                                                                    \
    X(S_EXT_OFF_WHY, "%s（止めました：%s）", "%s (turned off: %s)")                                                           \
    X(S_EXT_TRY, "ホーム画面として試す", "Try as Home")                                                                       \
    X(S_LAUNCHER_BUILTIN, "標準のホーム画面に戻す", "Back to the built-in Home")                                              \
    X(S_LAUNCHER_TRY, "ホーム画面を試しています", "Trying a Home screen")                                                     \
    X(S_LAUNCHER_TRY_TEXT,                                                                                                    \
      "使えるなら「このホーム画面を使う」を押してください。%d 秒で標準のホーム画面に戻ります。",                              \
      "If it works for you, press \"Keep this Home screen\". The built-in Home comes back in %d "                             \
      "s.")                                                                                                                   \
    X(S_LAUNCHER_KEEP, "このホーム画面を使う", "Keep this Home screen")                                                       \
    X(S_LAUNCHER_REVERTED, "標準のホーム画面に戻しました。", "The built-in Home is back.")                                    \
    X(S_WIDGETS, "ウィジェット", "Widgets")                                                                                   \
    X(S_WIDGET, "ウィジェット", "Widget")                                                                                     \
    X(S_CHOOSER, "送り先を選ぶ", "Choose where it goes")                                                                      \
    X(S_CHOOSE_ALWAYS, "次からもこれを使う", "Always use this")                                                               \
    X(S_CHOOSE_NONE, "受け取れるアプリがありません。", "No app can take it.")                                                 \
    X(S_LAUNCHER_FAILED, "ホーム画面の拡張が止まったので、標準のホーム画面に戻しました。",                                    \
      "The replacement Home stopped, so the built-in Home is back.")                                                          \
    X(S_USB_MODE, "USB の使い方", "How USB is used")                                                                          \
    X(S_USBM_CHARGE, "充電だけ", "Charge only")                                                                               \
    X(S_USBM_SYNC, "PC とファイルをやりとり", "Files with a PC")                                                              \
    X(S_USBM_CONTROLLER, "PC のコントローラーになる", "Be a PC controller")                                                   \
    X(S_USBM_MIDI, "MIDI 機器になる", "Be a MIDI device")                                                                     \
    X(S_USBM_HOST, "USB 機器をつなぐ", "Connect a USB device")                                                                \
    X(S_USBM_CHARGE_SUB, "PC には何も見えません", "The PC sees nothing")                                                      \
    X(S_USBM_SYNC_SUB, "アプリの導入、USB ドライブ", "Install apps, USB drive")                                               \
    X(S_USBM_CONTROLLER_SUB, "許可したアプリが画面にある間だけ入力を送ります",                                                \
      "Input goes out only while an allowed app is on screen")                                                                \
    X(S_USBM_MIDI_SUB, "許可したアプリが画面にある間だけ送ります",                                                            \
      "Sends only while an allowed app is on screen")                                                                         \
    X(S_USBM_HOST_SUB, "OTG アダプタでコントローラーなどをつなぐ。電池を使います",                                            \
      "Controllers through an OTG adapter; uses the battery")                                                                 \
    X(S_USB_IN_USE, "使用中", "In use")                                                                                       \
    X(S_USB_SENDING, "いま、アプリが PC に入力を送っています",                                                                \
      "An app is sending input to the PC now")
