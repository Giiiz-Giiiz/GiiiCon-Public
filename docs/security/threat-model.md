# 脅威モデルと保証範囲（#6）

GiiiCon は創作・改造・復旧を優先する。メーカーの事前承認や既知作品リストで開発を制限しない。保護は
「利用者のデータ」「望まない撮影・録音・対 PC 入力」「資源の競合」「端末の復旧」に集中させる。
小型機であることを理由に脅威が無いとは扱わないが、新機能を拒否する口実にもしない。

## 守る対象

| 資産 | 例 | 主な対策 |
|---|---|---|
| セーブ・ユーザーデータ | ペット、写真、録音 | 世代付きセーブ、バックアップ、識別子（鍵 + ID）による上書き防止（#7） |
| 周囲のプライバシー | カメラ、2 つのマイク | 権限グループ、使用中表示（`giii_privacy_*`）、権限失効で停止 |
| 接続先 | PC への HID 入力、BLE 機器、ネットワーク | `HID_OUTPUT` / `BLUETOOTH` / `NETWORK` の同意、HID 出力の常時表示 |
| 秘密情報 | Wi-Fi 認証、bond 鍵、署名鍵 | NVS の別ストア、通常アプリに渡さない、バックアップ・診断・profile に含めない |
| 端末の復旧性 | 不調な theme / shell / native | 内蔵 shell、safe boot、USB 復旧（#28）、資源回収（#5） |

## 実行の信頼水準と保証

| 水準 | 隔離 | OS が保証すること | 保証しないこと |
|---|---|---|---|
| 通常 VM（WASM / Lua） | メモリ範囲検査あり | handle 所有権、範囲外参照の拒否、停止・回収、予算 | — |
| Trusted native（ELF） | **なし** | 公開 API 経由の検査、停止できなければ safe reboot、次回起動時に無効化 | 悪意ある native による直接メモリアクセスの封じ込め |
| 所有者の custom firmware | OS 自体を置換 | 何も強制しない（所有者の選択） | GiiiCon の保護一切 |

UI・SDK・この文書で同じ説明をする。native を有効にする同意画面には「隔離されない」ことを表示する
（`giii_trust_decision_t.native_warning`）。

## 識別子と更新元

- パッケージの識別子は **発行者鍵のフィンガープリント（未署名は `local:<project>`）+ パッケージ ID**。
- 同じ ID でも鍵が違えば別作者（`GIII_TRUST_PUBLISHER_CHANGED`）。信頼・権限・セーブを引き継がず、
  所有者が明示的に置換・移行を選ばない限り上書きしない（#8 / #7 の restore policy）。
- 公式掲載・署名・導入経路・API 成熟度（Experimental / Stable）・native trust はそれぞれ別の属性。
  公式掲載は権限を自動付与しない。

## 同意（許可）の扱い

- 描画、音の出力、一般センサー、自分の領域へのファイル保存は**権限ではなく**、確認しない。
- 同意が必要なのは `GIII_TRUST_CONSENT_GROUPS`（camera, microphone, network, bluetooth, external bus,
  background, shared files, HID output, experimental API, native）。要求されたものを**まとめて 1 回**確認し、
  許可・拒否を記憶する。API 呼出し毎の確認はしない。
- 再確認するのは: 新しいグループが要求されたとき、鍵が変わったとき、所有者が信頼を取り消したとき。
  同じ識別子の再 build・更新では聞き直さない。
- Developer Mode: 所有者が有効化し、ローカル project 単位で一括信頼できる（`giii_trust_trust_project`）。
  hot reload で確認を繰り返さない。Developer Mode を切ると project 信頼は効力を失う。別 project は対象外。
  インストール済みの全アプリを黙って特権化することはない。
- `GIII_PERM_SYSTEM` はどの経路でもパッケージに付与されない。

## 残す保護（創作を妨げるためではなく不具合から OS を守るため）

通常 VM の範囲検査、handle 所有権、タイムアウト、終了後の資源回収、SD の排他的 mount、セーブと
更新の transaction、パッケージ・公式 index の改ざん検出、復旧手段。資源の上限は実機の空きから交渉し、
一律の小さな枠は設けない（#5）。

## 通信と配布

Wi-Fi でのパッケージ導入は公式 index 登録済みのみ、未登録作品は USB。これは **OS のパッケージ導入 API の
方針**であり、USB 自作アプリの BLE・ネットワーク利用を禁止するものではない。独自 UUID・GATT・接続先を
メーカーの許可制にしない。任意の通信データをコードか否かに完全分類できるとは主張しない。

## telemetry

既定で無効（`giii_trust_state_t.telemetry = false`）。OS は所有者が有効にしない限りデータを送らない。
ログ（`giii_log_*`）は payload・認証情報・写真・録音を記録しない構造になっている。

## 不可逆な設定

eFuse やメーカー専用鍵による不可逆ロックを初期の標準方針にしない。全 profile で Secure Boot・Flash 暗号化を
無効にし（`giii profiles check`）、出荷構成は自由な改造・復旧と整合させて ADR-006 で決める。
