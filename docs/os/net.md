# 通信（#17）

`components/giii_net` は Wi-Fi、IP、BLE を OS が一度だけ所有し、アプリには所有者付きの handle として渡す。どれも OS 専用の機能にはしない。アプリ作者が自分の用途に使える共通 API である。

| 部品 | 役割 |
|---|---|
| `giii_wifi_*` | 保存したネットワーク、接続と再接続、機内モード、省電力、失敗理由の説明 |
| `giii_net_*` | TCP、UDP（TLS は provider）の非同期 handle。権限、所有者が選ぶ allow-list、上限、deadline、backpressure、回収 |
| `giii_ble_*` | BLE broker。scan の多重化、広告枠、接続の所有、GATT server と client、pairing と bond、回収 |
| `giii_blemidi_*` | BLE-MIDI の packet codec |
| `giii_ble_hid_*` / `giii_ble_midi_*` | HID Host を input router に、MIDI server/client を codec に結ぶ adapter |
| `giii_protocol_*` | 所有者付き TLS handle 上の非同期 HTTPS GET / WebSocket client |
| `giii_net_app_*` | Lua / WASM 用の所有者付き event mailbox |
| `giii_peer_*` | Experimental：アプリ独自 UUID の発見・紹介・message service |
| `giii/net/esp.h` | ESP-IDF backend（Wi-Fi STA、lwIP、ESP-TLS、NimBLE）。今回の firmware ビルドと実機は未検証 |

## 内蔵 Bluetooth の境界

- ESP32-S3 が対応するのは **Bluetooth LE だけ**である。Bluetooth Classic（BR/EDR）の SPP、A2DP、HFP、Classic 専用のゲームパッドは内蔵無線では使えない。
  - `giii_ble_caps_t.classic` は、backend が何を申告しても false に固定する。
  - 非対応の理由は `giii_ble_unsupported_reason()` が文章で返す。UI はそれを表示し、OS の不具合や設定ミスとしては扱わない。
- **LE Audio**（ISO／BAP）は、ESP-IDF が ESP32-S3 で対応していない。`le_audio = false`。BLE イヤホンで音声を再生できるとは約束しない。
- 独自 GATT によるデータ送受信と、標準の Bluetooth 音声機器への接続は別のものとして扱う。

## Wi-Fi

- **パスワードの扱い**：パスワードは manager と OS の設定 save にだけ置く。アプリや UI に渡す `giii_wifi_network_info_t` には `has_password` しかない。ESP の Wi-Fi driver に NVS へ保存させない（`CONFIG_ESP_WIFI_NVS_ENABLED` off、`WIFI_STORAGE_RAM`）。設定 save の暗号化は #7 の残り作業で、今は内部 Flash に平文で入る。
- **接続先の選び方**：優先度が高いものを先に、同じ優先度なら電波が強いものを選ぶ。隠し SSID も扱う。
- **失敗時の動き**：
  - 認証に 3 回失敗したネットワークは、所有者が設定し直すまで試さない（`auth_failed` を表示する）。
  - timeout は scan 10 s、association 15 s、DHCP 10 s。
  - 再試行は backoff で 2 s から 300 s まで延ばす。接続中に切れた場合は 2 s 後に再試行する。
- **状態**：`ONLINE`、`LIMITED`（captive portal や DNS 失敗で、到達確認の結果を `giii_wifi_probe` で渡す）、`WAITING`、`OFF`（機内モード）。理由ごとの説明文は `giii_wifi_explain()` が返す（shell が翻訳する）。captive portal のときは「スマホか PC でサインインする」という代わりの経路を案内する。
- **起動時**：ネットワークが保存されていなければ radio を起動しない。起動処理はネットワークを待たない。オフラインは異常ではなく、普通の状態である。
- **時刻**：最初に `ONLINE` になったとき SNTP を始め、得た時刻は clock に `NETWORK` として入れる（#18、RTC へも書き戻す）。

## アプリの通信

- `GIII_PERM_NETWORK` を持つアプリは**任意の host** に接続できる。メーカーが指定した domain だけ、という制限はない。
- endpoint の allow-list は、**所有者がアプリごとに選ぶ追加の制限**である（`*.example.com` の形も使える）。アプリを作るための前提条件にはしない。
- 接続数は app ごと（既定 4）と、IP stack の実際の上限（lwIP socket 10）の小さい方で決まる。`giii_net_capacity()` で、あといくつ開けるかを確かめられる。
- 接続は非同期で、connect に deadline（既定 15 s）がある。`send` が受け付けた量より少なければ backpressure で、後で `WRITABLE` event が来る。`READABLE` は、読むまで一度だけ届く（edge）。
- event：`CONNECTED`、`READABLE`、`WRITABLE`、`CLOSED`、`ERROR(err)`。オフラインで開こうとすると `GIII_ERR_UNAVAILABLE` になり、Wi-Fi の理由が付く。
- **後始末**：
  - 権限が失効したら、その app の socket はすべて `ERROR(DENIED)` で閉じる。
  - app が終了・crash したら、何も通知せずに閉じる。
  - link を失ったら、すべての socket を `ERROR(UNAVAILABLE)` にする。
- **TLS**：`giii_sock_tls_esp_backend()` は raw TCP/UDP に最大 2 本の ESP-TLS session を加える。DNS と handshake は bounded worker で実行し、OS task を待たせない。証明書 bundle と host 名を検証する。無効な証明書を通す設定はない。TX/RX は各 session 1 KB、送信が詰まると backpressure。取り消した worker の結果は generation で捨てる。raw backend 単体は TLS 非対応のまま。
- **HTTPS / WebSocket**：`giii_protocol_open/tick/recv/send/close` は broker の TLS handle を使い、部分送受信、request と response の deadline、所有者の権限失効を扱う。HTTP は GET、`Content-Length`、`Transfer-Encoding: chunked`（chunk extension は読み飛ばし、trailer は検証して捨てる。size 行と trailer は上限あり）、または接続終了までの body streaming。header は最大 2 KB。WebSocket は upgrade の accept を検証し、最大 4 KB の text/binary/control frame を扱い、fragment（FIN=0 と continuation）は最大 4 KB の 1 message に組み立てて返す。fragment の間の ping/pong/close はその場で返し、組み立て中の message は保持する。上限超過は `OVERFLOW`、開始のない continuation や message 途中の新しい data frame は `CORRUPT` で protocol が失敗する。client frame は mask 必須。`giii_ws_nonce()` が nonce から key と accept を作る。呼び出し側は新しい安全な乱数の nonce（16 B）と frame mask（4 B）を渡す。
- **明示的な制限**：chunked 以外の Transfer-Encoding（gzip 等）は `UNSUPPORTED`、`Transfer-Encoding` と `Content-Length` の併用は `CORRUPT`。4 KB を超える WebSocket message は扱えない。WebSocket の ping/pong/close は frame としてアプリへ渡し、応答の方針はアプリが決める。POST、redirect の自動追従、WebSocket server はない。
- **#19 との共通化**：一般 TLS と公式 catalog fetcher は ESP の certificate bundle を共有する。catalog の Range、mirror fallback、署名・hash・長さの検証は `giii_index` に残す。任意 URL のアプリ通信を公式 package の導入 API に混ぜない。
- この API には**パッケージを導入する経路がない**。未登録作品の導入は USB（#20）、公式なものは署名付き catalog（#19）だけで行い、BLE や socket を隠れた installer にしない。アプリ同士の通常のデータ交換は妨げない。

## BLE broker

- **scan**：1 つの radio scan を、全アプリの filter の和集合で動かす。active scan はどれか 1 つが求めたときだけ行う。報告は filter（UUID16、UUID128、名前の前方一致、RSSI 下限）に合うアプリにだけ届ける。壊れた広告 data は捨てる。
- **広告**：広告枠は caps の数だけあり、legacy 広告では 1 つ。枠が全部使われていれば `BUSY` を返し、理由を付ける。AD 構造は検証してから流す。legacy 広告は接続されると止まる。接続は、その広告を出していたアプリのものになる。
- **接続**：central では要求したアプリのもの、peripheral では広告を出していたアプリのものになる。誰も求めていない接続は切る。他のアプリの接続を切ったり、GATT 操作に使ったりはできない（`DENIED`）。
- **pairing と bond**：
  - bond は OS 全体で管理する。新しい機器を pairing するときは、所有者の確認（`confirm_pairing` で UI に聞く）が要る。
  - bond 済みの機器が再接続するときは、毎回確認しない。
  - UI がなければ、黙って pairing しない。
  - scan や広告は pairing と別の操作で、確認を要求しない。
- **GATT server**：
  - アプリは独自の service と characteristic（read、write、write-no-response、notify、indicate、暗号化必須）を登録できる。
  - GAP、GATT、Device Information、Battery の UUID は OS が持つので登録できない。他のアプリと同じ UUID も登録できない。
  - attribute id は再利用しないので、古い id が新しい service に当たることはない。
  - read はアプリが設定した値（最大 64 B）を返す。write はアプリへの event になる。長さと暗号化は ATT エラーで検査する。
  - notify は購読している接続だけに送り、MTU−3 に収まる大きさに限る。
- **GATT table の変更**：動かしたまま table を変えられない stack（`dynamic_gatt = false`）では、`giii_ble_gatt_apply()` が次のように扱う。アプリごとに stack を初期化し直すことはしない。
  - 接続がなければその場で反映する。
  - 接続中は `AGAIN` を返して待つ。
  - `force` を付けると接続を `CANCELLED` で切り、反映後に再接続を待つ。
- **GATT client**：discover、read、write、subscribe を request id 付きで非同期に行う。書き込みは MTU−3 までに限る。切断すると、残っていた request を `CANCELLED` で返す。遅れて届いた応答は捨てる。
- **後始末**：アプリの終了や `GIII_PERM_BLUETOOTH` の失効で、そのアプリの scan、広告、接続、service、request をすべて片付ける。古い callback や広告は残らない。
- **ESP backend**：NimBLE を OS が一度だけ初期化する。Central/Peripheral、GATT Client/Server、legacy 広告 1 枠、最大 4 接続、MTU 上限 247 を申告する。これは設定値であり実測値ではない。`dynamic_gatt = false` として接続がない時に table を rebuild し、app ごとの stack 再初期化はしない。
- NimBLE host task の callback は最大 24 event の queue にコピーし、`giii_ble_esp_poll()` が OS task で broker に渡す。ATT read は mutex で守った値の snapshot を使う。削除・失効した service の snapshot は無効にする。queue 溢れでは不明な接続を切り、残った lease/request を回収する。大きな backend state と queue buffer は PSRAM 優先で確保する。
- discovery は primary service、characteristic、descriptor の 3 操作。結果は tag、ATT handle、properties、UUID の little-endian record（`ble.h`）で返す。subscribe には発見した CCCD handle を渡す。`value_handle + 1` と決めつけない。
- bond は NimBLE の NVS store に保存・復元・削除する。既存 bond の再接続に新規確認は不要。**firmware の新規 pairing は確認 UI が未結線のため拒否する**。黙って承認はしない。OS は `confirm_pairing` と `giii_ble_pair_reply()` の経路で確認を実装できる。

## アプリ向け公開（Experimental）

binding は `components/giii_lua/src/network.c` と `components/giii_wasm/src/network.c` に分けた。runtime の host に `giii_net_app_t *network` を設定する。未提供なら `UNSUPPORTED`。firmware の Lua/WASM は同じ facade を使う。ネットの許可と Bluetooth の許可は別で、raw stack API をアプリに渡さない。

| Lua API | 操作 |
|---|---|
| `giii.net.open(kind, host, port, timeout_ms)` | kind は `"tcp"` / `"udp"` / `"tls"`。`send` / `recv` / `close` / `capacity` |
| `giii.net.http_open(host, path, port?, timeout_ms?)` | HTTPS GET の userdata。`:tick()` / `:read(cap?)` / `:close()` |
| `giii.net.ws_open(host, path, nonce16, port?, timeout_ms?)` | WebSocket userdata。同じ method と `:send(opcode, data, mask4)` |
| `giii.ble.scan` / `advertise` / `connect` | GAP。`scan_stop` / `advertise_stop` / `disconnect` |
| `giii.ble.service` / `set_value` / `notify` / `request` | 独自 GATT。`service_remove` / `apply`（他 app を強制切断しない） |
| `giii.net.poll()` / `giii.ble.poll()` | 共通 mailbox から 1 event を読む。空なら `AGAIN` |
| `giii.peer.open(uuid16bytes, name, intro)` / `close` | 発見・紹介・message service。成熟度は Experimental |

数値 error は負、成功 handle は正。Lua の characteristic index は C と同じ 0 起点。UUID は整数の UUID16 または 16 B の little-endian UUID128。GATT 定義は `service(uuid, {{uuid=..., properties=..., max_length=...}})`。型、整数範囲、NUL を含む host、buffer 長を検査する。protocol userdata の buffer は Lua のメモリ予算内で確保し、GC と app 終了で socket を閉じる。

WASM は `giii` module の `net_open/send/recv/close/poll` と `ble_scan/scan_stop/advertise/advertise_stop/connect/disconnect/service/service_remove/apply/set_value/notify/request` を import できる。guest pointer は WAMR の linear memory 検査を通し、所有者は runtime から取る。event と service の wire format は `giii/wasm/network.h` に定義した。`net_poll` の出力領域は最低 575 B。HTTP/WS の専用 WASM import はなく、TLS socket と公開 protocol 仕様を使う。

mailbox は最大 4 所有者 × 4 event、payload 512 B。callback の借用 pointer は残さずコピーする。溢れは `source=0, err=NO_MEM, value=捨てた数` で知らせる。poll は頻繁に呼び、溢れた場合は状態を再取得する。停止した scan/service、切断前の通知、権限失効後の data は捨てる。終了・crash・Lua reload では broker の lease と mailbox を回収する。

## 端末同士の通信（Experimental）

`giii_peer_open()` は同じアプリの UUID128 を広告・scan し、紹介（read、最大 64 B）と message（write/notify、MTU 制限）の characteristic を登録する。登録途中の失敗では追加した service・広告・scan を戻す。name は広告予算内の最大 8 B。アプリ独自 UUID を使えるためメーカー登録は不要。

発見 event の address へ `connect` → service/characteristic/CCCD を `request` で discovery → 紹介を read → message へあいさつ・訪問を書き込み、応答は notify で受ける。訪問履歴はアプリ自身の save に保存する。切断を受けたら古い conn/request を使わず、scan から再発見して discovery し直す。legacy 広告は接続で停止するので、追加の友達を待つ場合は空いた枠で広告し直す。自動 retry、友達の永続 identity、message の認証・暗号化、重複排除はアプリの protocol で決める。OS package 導入経路はない。

**ESP-NOW は今回は追加しない。** 独自 GATT で担当の交流経路を公開できるため、AP と共有する channel の変更、peer 鍵と broadcast の認証、RF の実測が必要な別 transport を同時に増やす必要はない。provider の拡張余地は残すが、未試験の ESP-NOW 対応を能力として申告しない。

## BLE-MIDI

BLE-MIDI 1.0 の packet を扱う。

- 13 bit の ms timestamp を使い、header の上位ビットと packet 内での下位ビットの折り返しを扱う。
- running status は、timestamp byte がある場合もない場合も扱う。
- SysEx は packet をまたいでよく、途中に real-time byte が入ってもよい。
- 壊れた packet は数え、その場で再同期する。

encoder は、1 つの packet に timestamp の上位ビットを 1 つだけ載せ、MTU を守る。GATT の service と characteristic の UUID は `giii_blemidi_*_uuid` にある。

`giii_ble_midi_server/client/event/send/close/poll` が GATT と codec を結ぶ。server の decoder は接続ごとに持ち、複数の相手の SysEx を混ぜない。HID Host は `giii_ble_hid_open/event/poll/close` に report map、Report Reference の report ID、report value、CCCD を渡すと既存 input router に入る。切断・権限失効・終了時の poll で neutral に戻る。呼び出し側は event の転送と poll を行う。keyboard/gamepad は既存 parser の範囲、mouse と HOGP Device は未対応で、全 Bluetooth 機器への互換性を約束しない。

## Flash と RAM の予算

Wi-Fi、lwIP、wpa_supplicant を入れると、app が約 +500 KB、static DIRAM が約 +25 KB 増える。DIRAM の増分は Wi-Fi blob の .bss／.data と ISR 用の IRAM で、次の設定を入れても残る。

- Wi-Fi／lwIP の IRAM 最適化を off にする
- buffer を PSRAM に置く（`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`）

これに合わせて `firmware/budget.json` の予算を変えた（理由は `history` に記録した）。

- app：1 MB → 2 MB
- static DIRAM：96 KB → 128 KB

IRAM 最適化を切った分、throughput は下がる。実測してから見直す。

## 試験の状況

- host：`tests/host/test_net.c`。次を確認している。
  - Wi-Fi：優先度、パスワードの非開示、認証失敗、各 timeout、backoff の上限、接続中の切断、機内モード、captive portal、保存と破損
  - socket：権限、任意 host、所有者の allow-list、TLS の非対応、不正な host、quota、オフラインの説明、各 event、backpressure、timeout、revoke、crash、link の喪失
  - BLE：caps、AD の解析と切り詰め、scan の多重化、広告枠、接続の所有、pairing と bond、GATT server（予約 UUID、重複、ATT エラー、暗号化、notify、MTU、table の変更、attr の非再利用）、GATT client、終了時の後始末
  - BLE-MIDI：往復、running status、wrap、SysEx の分割、破損、上限、ランダムな往復
- fuzz：`fuzz_ble`（AD の解析、BLE-MIDI の decode）
- 追加 host：`test_net_protocol`（部分送受信、HTTP/WS、deadline、revoke）、`test_net_bindings`（Lua と実際の WASM import、OOB、quota、所有者、失効、接続 ID の再利用、peer の rollback）。`test_net` に HID/MIDI adapter と暗号化 notify を追加。
- `fuzz_ble` は HTTP header / WS upgrade / frame の parser も入力にする。
- QEMU：`net.wifi_driver`（driver の初期化。電波は使わない）

<a id="hardware"></a>
**実機ではまだ何も試験していない**（`hw.net.*`）。

- 実際の AP への接続、再接続、captive portal、SNTP
- lwIP socket の非同期の動き（DNS は resolver task で行う）
- 消費電力と throughput
- Wi-Fi、BLE、ESP-NOW を同時に使ったときの干渉（BLE 入力の遅延、MIDI の timing）
- BLE の各役割の組合せ、接続数、latency、MTU、RAM、電力
- `hw.net.peers`：2〜3 台で発見→紹介・あいさつ→訪問→記録を行い、各役割と接続数・MTU・RAM を記録する。
- `hw.net.peer-reconnect`：通信中に電源断・圏外・権限失効・終了を入れ、古い通知が残らず、再発見から再開する。
- `hw.net.peer-wifi`：同じ交流に Wi-Fi scan/HTTPS download を重ね、入力遅延・MIDI timing・電力を測る。
- `hw.net.tls-websocket`：TLS/HTTPS/WS と不正証明書・名前違い・timeout・backpressure・link 喪失。
- `hw.net.ble-adapters`：HID の neutral、MIDI の送受信、確認 UI を結線した後の pairing と bond 再接続。
- スマートフォンや PC との独自 GATT 連携のサンプル（相手側のアプリが要る）
- 公式 catalog の取得（#19）
