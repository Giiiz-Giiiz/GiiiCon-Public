# GiiiCon 公式ライブラリ（#19）

ここに登録したパッケージだけが、本体から Wi-Fi で入れられる。署名済みの index に入るのは、ここに登録したものだけである。USB での導入（#20）は、登録の有無にかかわらず使える。

- **人が編集するもの**：
  - `packages/<id>/package.json`（[schema](../sdk/schema/library-package.schema.json)）
  - `revocations.json`
  - `config.json`
- **端末が読むもの**：`giii index build` が作る、署名付きの metadata と、hash で固定した archive。リポジトリには置かず、配布用の静的ホストに置く。

形式と信頼のしくみは [ADR-009](../docs/adr/ADR-009-official-index.md) と [docs/os/store.md](../docs/os/store.md) で説明している。

## 投稿の流れ

1. 鍵を作る：`giii keygen --out me.pem`。秘密鍵は自分で保管する。表示された鍵 ID を `publisher_keys` に書く。
2. パッケージを作る：`giii pack my-app/ --out my-app-1.0.0.giii --key me.pem`
3. `templates/<type>.package.json` を `packages/<id>/package.json` にコピーし、`releases` に version、`sha256`、`length` を書く。archive の置き場所は次のどちらか。
   - GitHub Release などの外部 URL（`url`）
   - 小さいものは `artifacts/` に入れる（`archive`）
4. 手元で確かめる：`giii index check --online`
5. pull request を出す。

### 何が審査されるか

1. **自動検査**：`.github/workflows/library.yml` の `check` job が行う。この job には書き込み権限も署名鍵もない。
   - schema
   - archive が、固定した hash と長さに一致するか
   - 署名が、`publisher_keys` に書いた鍵によるものか
   - manifest と package.json の id、version、type が一致するか
   - 依存するパッケージが、公式 index の中で解決できるか
   - ライセンスが書かれているか
2. **simulator での確認**：パッケージを simulator で起動する。対応する runtime（#9／#10／#11）ができてから行う。今は、展開と検証だけを行う。
3. **人による確認**：権限と内容が説明と合っているか、掲載基準を満たすか。
4. **公開**：merge すると `publish` job が動く。
   - この job は、保護された environment `library-publish` の中だけで動く。そこにだけ署名鍵があり、公開には承認が要る。
   - merge された revision の archive を取り直す。固定された hash と一致するものだけを署名する。こうして、レビューしたものと署名するものが取り違わないようにしている。
   - 署名した後、自分の検証（`giii index verify`）を通してから upload する。

## 掲載基準

| type | 基準 |
|---|---|
| app、widget | 説明と権限が合っている。必要な機能を宣言している。強い権限（ネットワーク、マイク、カメラ）には、理由が description に書いてある |
| theme、asset | 画像、フォント、音のライセンスと出典が明らか |
| profile | 依存先が公式 index にある |
| extension（ネイティブコード） | 運営の動作確認（`reviewed: true`）が済むまで掲載しない |

本体の画面では、次の 2 つを分けて表示する。

- **「署名済み」**：作者の鍵で署名されている。
- **「運営が動作確認」**：`reviewed: true`。運営が実機で確かめた。

## 運用

- **悪い version**：`revocations.json` の `versions` に、`kind: bad_version` と理由を書く。
  - 本体はその version を新たに入れず、その version への更新もしない。
  - すでに入っているものには警告を出す。
  - 削除しない。セーブデータも消さない。遠隔で消す機能はない。
- **登録の取り消し**：`package.json` から release を外す。本体にすでに入っているものは、そのまま残る。
- **作者の鍵が漏れた**：`revocations.json` の `keys` に鍵 ID を書き、その鍵で署名したものを止める。作者は新しい鍵で出し直す。
- **作者の移行**：`publisher_keys` に新しい鍵を足す pull request を出す。旧鍵の持ち主の同意（同じ PR へのコメント、または旧鍵での署名）を要件とする（#6 の契約）。
- **index の鍵**：
  - root は offline で、閾値付きで管理する。ほかの role（timestamp、snapshot、targets）は root で入れ替える（`giii index rotate`）。
  - 漏れたときは、root を新しい version にして鍵を入れ替える。本体は古い timestamp と snapshot の固定を捨てて、取り直す。
- **期限**：timestamp は 2 日、snapshot は 14 日、targets は 60 日、root は 365 日で切れる。そのため、publish は定期的に（少なくとも毎日）署名し直す。
