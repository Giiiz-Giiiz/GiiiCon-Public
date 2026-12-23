# 公式ライブラリと Wi-Fi での導入（#19）

公式 index に登録したパッケージ（アプリ、テーマ、プロファイル、ウィジェット、アセット、拡張）だけを、本体が Wi-Fi で入れる。未登録のものを入れる経路は USB（[#20](usb.md)）で、こちらはそのまま残る。

形式と信頼のしくみは [ADR-009](../adr/ADR-009-official-index.md) で決めた。投稿と運用の手順は [library/README.md](../../library/README.md) にある。

| 部品 | 場所 |
|---|---|
| 人が編集する metadata | `library/packages/<id>/package.json`（[schema](../../sdk/schema/library-package.schema.json)）、`library/revocations.json`、`library/config.json` |
| 生成、署名、検証のツール | `giii index check | build | verify | init | rotate | keygen`（`tools/src/giii_tools/index.py`） |
| 端末の検証器 | `components/giii_index`（`index.c`、`fetch_fs.c`、`fetch_http_esp.c`） |
| firmware 側 | `firmware/main/store_glue.c` |
| パイプライン | `.github/workflows/library-check.yml`（PR）、`library-publish.yml`（保護された environment） |

## 配布 host に置くもの

```
root/<N>.gix                 root の鎖（N = 1, 2, …。変更しない）
timestamp.gix                頻繁に更新する。snapshot を指す
snapshot/<V>.gix
targets/<shard>.<v>.gix      apps-0、themes-0、…
blobs/<sha256>.giii          パッケージの本体（hash で名前を付けるので cache しやすい）
icons/<sha256>.png
```

- **mirror**：静的なファイルを置けるところなら、どこでも mirror にできる（GitHub Pages、S3、CDN）。端末は `CONFIG_GIII_INDEX_URL` に続けて、署名付き snapshot の mirror の一覧を順に試す。どの host が答えても、signature と hash で検証するので、信頼は変わらない。
- **外部 URL**：外部の Release に置いた本体も使える。その場合も、取り込むのは `package.json` に固定した hash と長さに一致するバイト列だけである。可変 URL の中身を、検証せずに最新版として扱うことはない。

## 端末の動作

### 更新（`giii_index_refresh`）

1. **root**：新しい version（`root/<N+1>.gix`）があれば、旧 root と自分自身の両方の署名を確かめる。確かめたら、内部 Flash に保存する。起動のたびに、埋め込みの anchor から鎖を検証し直す。
2. **timestamp**：署名、version（巻き戻していないか）、期限を確かめる。指している snapshot が前と同じなら、それで終わる。
3. **snapshot**：timestamp が固定した長さと hash に一致するかを確かめる。そのうえで、署名、version、各 shard の version が巻き戻していないかを確かめる。
4. **shard**：中身が変わったものだけを取り直し、長さ、hash、署名、名前と version、期限を確かめる。
5. **commit**：snapshot を書き、最後に timestamp を書く。ここで commit が成立する。どの段階で失敗しても、それまでの信頼済みの状態はそのまま残る。

`root`、`timestamp`、`snapshot`、`targets` には、それぞれ固定の長さ（または role の上限、2〜64 KB）がある。それを超えた時点で受信を打ち切るので、巨大な metadata を最後まで読むことはない。

### 時計

| 時計 | 期限の判定に使う「今」 |
|---|---|
| network、RTC、利用者の入力（信頼できる） | その時刻。最後に信頼できた時刻より前には戻らない |
| 未設定（RTC の電源が切れた） | 最後に信頼できた時刻と、firmware の commit 時刻の新しい方。結果に `time_unverified` の印を付ける |

最後に信頼できた時刻は、内部 Flash に保存する。

### offline、cache、壊れた更新

- **offline の一覧**：一覧（`giii_index_list`）と検索は、cache だけで動く。期限切れでも動く。
- **offline の導入**：導入（`giii_index_install`）は、cache の metadata が期限内のときだけ行う。offline でも、期限内なら入れられる。
- **入っているもの**：すでに入っているアプリと設定は、index と関係なく動く。サービスが止まっても、圏外でも影響しない。
- **壊れた cache**：shard が消えたり壊れたりしていたら、一覧から外し、次の refresh で取り直す。保存した timestamp が壊れていたら、catalog を空とみなし、次の refresh で戻す。

### 導入と更新

- **計画（`giii_index_plan`）**：依存は index の中だけで解決する。依存を先に並べる。
  - すでに入っていて条件を満たすものは飛ばす。
  - index にない依存があれば拒否する。ネットワークから勝手に入れることはない。
  - index にない id を指定すると、「USB なら入れられる」と案内する。
- **ダウンロード（`giii_index_download`）**：`.part` に受け、hash と長さを確かめてから名前を変える。
  - 中断したところから再開する（HTTP の Range）。
  - 再試行と取り消しができ、進み具合を通知する。
  - 取り消した `.part` は残すので、後で続きから再開できる。
- **導入（`giii_index_install`）**：
  - 取り消された version と、取り消された作者の鍵は拒否する。
  - パッケージ manager には、index の SHA-256 を渡して固定させる（origin OFFICIAL）。
  - 同じ id の USB 版や別の作者の版との関係は、#6 と #8 の契約（作者の鍵、別作者の確認）に従う。
- **更新（`giii_index_update_for`）**：入っている版より新しく、取り消されていない版を返す。
- **一覧と画面（firmware）**：ストアの一覧はパッケージごとに、導入で選ばれる版（取り消されていない最新）だけを並べる。
  「更新する」は、入っている版より semver で新しく、同じ作者の版があるときだけ出る。押すとダウンロードを始め、
  お知らせに「ダウンロードしています」と出す。導入が終わると、成功・失敗の結果をお知らせ（新しい順）に出し、
  開いている画面を読み直す（`giii_shell_packages_changed`）。
- **別の作者の版が入っているとき**：USB で入れた署名なしの版（`local:`）などは「更新」しない。詳細画面に
  「ライブラリの版に置き換える」を出し、二段階の確認（前の版のセーブは引き継がず退避すると明記）の後だけ、
  `giii_index_install(..., replace = true)` で置き換える（#6 の契約）。
- **取り消し**：取り消された版でも、入っているものは消さない。セーブデータも消さない。遠隔で消す機能はない。表示に使う理由は `revoked`／`revoke_reason` で分かる。
- **「署名済み」と「運営が動作確認」**：catalog の entry では、作者の鍵（`key`）と `reviewed` を別の欄で持つ。画面（#22）でも分けて表示する。

### firmware

- **作業 task（`store_glue.c`）**：refresh とダウンロードを行う。online の間は、起動後に 1 回、その後は `CONFIG_GIII_INDEX_REFRESH_HOURS`（既定 6 時間）ごとに refresh する。
- **計画と導入**：OS task で行う。USB と同じパッケージ manager を使う。
- **HTTPS**：esp_http_client を使い、証明書は ESP-IDF の bundle で確かめる。ただし、信頼の根拠は署名である。
- **trust anchor**：埋め込みの anchor（`CONFIG_GIII_INDEX_ROOT_FILE`）は公式ライブラリの root（`library/root/1.gix`）。鍵は maintainer が手元で保管し、リポジトリには入れない。試験用 root（`tests/fixtures/index/site1/root/1.gix`、秘密鍵は公開）は host 試験だけが使う。
- **配布先**：`CONFIG_GIII_INDEX_URL` の既定は `https://giiiz-giiiz.github.io/giii-s-mods/`（公開リポジトリ [Giiiz-Giiiz/giii-s-mods](https://github.com/Giiiz-Giiiz/giii-s-mods) の GitHub Pages）。署名付きの metadata とパッケージ本体だけを置く。
- **画面**：導入の画面とその入口は shell（#22）で作る。今は `store_glue_request_install(id)` を API として用意してある。
- **メモリ**：作業用に 66 KB を heap から取る。PSRAM のない環境（QEMU）では無効になり、ログに `needs PSRAM` と出る。

## 試験の状況

- **Python（`tests/tools/test_index.py`）**：参照 client で次を確かめている。
  - 更新、取り消し、root の回転
  - 巻き戻し、期限切れ、root にない鍵の拒否
  - 改ざんした shard と archive の拒否
  - 巨大な envelope の拒否
  - 新しい鍵だけで署名した root の拒否
  - PR の検査：hash の不一致、作者鍵の不一致、index にない依存
- **host（`tests/host/test_index.c`）**：Python が作ったサイト（`tests/fixtures/index/site1..3`）を、C の検証器で読む。2 つの実装の突き合わせになっている。
  - 初回の導入：依存の計画と、OFFICIAL としての導入。未登録 id の拒否
  - 更新：0.2.0 への更新、取り消した 0.1.0 の拒否
  - root の回転と、起動時の鎖の再検証
  - offline での一覧と導入
  - 巻き戻しの拒否：snapshot と、timestamp 単独のもの
  - 期限切れと、時計が未設定のときの扱い。時刻の下限
  - 偽の鍵の拒否
  - 100 KB の timestamp を role の上限で打ち切ること
  - shard と archive の改ざんの拒否
  - 中断からの再開と取り消し
  - hash の固定による別 archive の拒否
  - 壊れた cache からの復帰
- **fuzz（`tests/fuzz/fuzz_index.c`）**：正しいサイトのファイルの 1 つを任意のバイト列に替えて、refresh と一覧を行う。90 秒で問題は出なかった。
- **firmware**：3 つの profile とも予算内で build できる。QEMU では PSRAM がないため、store は無効になる（正しく報告される）。

<a id="hardware"></a>
実機（development profile、CoreS3 Lite）で確かめたのは次のとおり（2026-10-14）。公式ライブラリから
refresh し、アプリを導入、0.1.2 → 0.1.3 へ更新（ダウンロード中・完了のお知らせ、更新ボタンが消える）。
USB で入れた別の作者の版を、確認のうえライブラリの版に置き換え。下の残りは**まだ試験していない**（`hw.store.*`）。

- テーマ・profile の取得、hardware-test profile での refresh
- 中断（電波が切れる）からの再開
- 時計が未設定のときの表示
- 内部 Flash の cache の容量
