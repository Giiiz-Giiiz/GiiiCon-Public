# ADR-009: 公式ライブラリの署名付き index

- 状態: Accepted（Experimental。公式 root 鍵の生成と保管は ADR-006）
- 日付: 2026-10-06
- 関連 Issue: #19（入力: #6 信頼、#8 パッケージ、#17 ネットワーク、#18 時刻）

## 背景

本体が Wi-Fi で入れてよいのは、公式 index に登録した成果物だけである。配布 host が変わっても、改ざんされても、古い index を返されても、信頼が URL の文字列に依存してはならない。

アカウントや決済のための大きな backend は前提にしない。静的なファイルを置く host と、GitHub の pull request で運用する。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| HTTPS だけで信頼する | 単純 | host や CA を乗っ取られると任意の内容を配れる。mirror ごとに信頼が変わる |
| 1 本の鍵で index 全体に署名する | 単純 | 鍵を毎日使うので漏れやすい。漏れたときに入れ替える手段がない。巻き戻しを防げない |
| **TUF の役割分離を参考にした 4 役割（採用）** | 鍵の漏洩・巻き戻し・凍結・混在の攻撃を、それぞれ別の役割で防げる。オンラインの鍵（timestamp）が漏れても、被害は期限の短い範囲に限られる | 実装と運用が増える。TUF の全要件ではない |
| TUF の完全実装（python-tuf など） | 仕様が成熟している | 端末側の実装が大きい（JSON の正規化、委任のグラフ）。ESP32-S3 向けの実装がない |

## 決定

- **形式**：GIX1 envelope（`tools/src/giii_tools/index.py` に説明がある）。
  - payload は JSON のバイト列そのものに署名する。正規化は不要である。
  - 署名には、role ごとのドメイン分離を入れる（`GIIICON-INDEX-V1\0` + role）。
  - 長さの上限は role ごとに決める。root は 8 KB、timestamp は 2 KB、snapshot は 16 KB、targets は 64 KB。
- **役割**：
  - **root**：各 role の鍵と閾値を決める。offline で保管する。N+1 版は、N 版の閾値と N+1 版自身の閾値の両方で署名する。
  - **timestamp**：snapshot の version、hash、長さを示す。期限は 2 日。
  - **snapshot**：shard ごとの version、hash、長さ。ほかに、取り消した作者の鍵と mirror の一覧を持つ。期限は 14 日。
  - **targets**：パッケージ type ごとの shard（`apps-0`…）。各パッケージを SHA-256 と長さで固定する。取り消しの一覧も持つ。期限は 60 日。
- **端末の検証**（`components/giii_index`）：
  - root の鎖をたどる。
  - 署名の閾値を確かめる。
  - version は、信頼済みのものより小さくなってはならない（巻き戻しの防止）。
  - 期限を確かめる。
  - 長さは、固定値または role の上限を超えたところで打ち切る。
  - hash を確かめる。
  - timestamp や snapshot の鍵が root で入れ替わったら、それまでの固定を捨てる。
- **時刻**：
  - 信頼できる時計がないときは、次の 2 つの新しい方を「今」とみなす。
    - 最後に信頼できた時刻（保存してある）
    - firmware の commit 時刻
  - このとき結果に「時計未確定」の印を付ける。
  - そのため、時計が止まった端末でも、期限が古すぎる index は受け入れない。
- **保存**：信頼済みの metadata は内部 Flash に置く。
  - timestamp の書き込みが commit の時点である。それより前に電源が切れても、前の状態がそのまま使える。
  - shard は version と hash 付きの名前で保存するので、新旧が共存できる。
  - 壊れた cache は、使わずに次の refresh で取り直す。
- **導入の API**：受け付けるのは index の entry（id と version）だけである。URL を受け取る導入はない。
  - 依存は index の中だけで解決する。
  - 取り消された version と鍵は入れない。
  - パッケージ manager には、index の SHA-256 を渡して固定させる（origin OFFICIAL）。
- **パイプライン**：
  - pull request の検査は、鍵も書き込み権限も持たない（`library-check.yml`）。
  - 公開は、保護された environment の job だけが行う（`library-publish.yml`）。
    - merge された revision から archive を取り直し、固定された hash と一致するものだけを署名する。
    - 署名した後、自分の検証を通す。

## TUF との違い（TUF 準拠とは称さない）

- 委任（delegation）はない。作者ごとの鍵は、各 package に固定した publisher key で表す。
- consistent snapshot は、shard の名前に version を入れることで代わりにしている。
- root の更新では、期限切れの root をたどることも許している。ただし、最後の root は期限内でなければならない。
- 鍵の種類は Ed25519 だけである。

## 影響

- 公式 root 鍵の生成、保管、閾値は、ADR-006 で決める。
  - それまで firmware が埋め込むのは、`tests/fixtures/index` の **試験用 root** である。秘密鍵は公開されている。
  - release で使う前に、`CONFIG_GIII_INDEX_ROOT_FILE` を公式の root に差し替える。
- オンラインの鍵（timestamp、snapshot、targets）は、GitHub environment の secret に置く。漏れたときは、root を新しい version にして入れ替える。
- 端末の cache は、内部 Flash を最大で数百 KB 使う（shard 1 つにつき 64 KB 以下）。
