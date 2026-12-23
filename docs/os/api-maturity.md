# 公開 API の成熟度と互換性（#31 / #27）

公開 API の成熟度は信頼水準とは別の軸である。Experimental を使う Lua/WASM アプリが
Expert/Native になることはなく、署名・権限・native 実行の同意は通常どおり必要である。

`sdk/abi/features.json` が公開機能の成熟度（Experimental / Stable）と feature revision の
台帳である。端末が使う `feature_revisions.inc` と一致することを `giii abi check` が検査する。
現在の公開機能はすべて Experimental、revision 1。Stable への変更には旧 package の互換試験と
移行方針を添える。Stable の同じ major 内では既存の呼び出し、データ形式、意味を保ち、破壊的変更は
major を上げて移行手順を記録する。Experimental の変更も revision と SDK 版を明示する。

```json
"sdk": {"min": "0.2.0", "exact": "0.2.0", "features": ["storage@1", "mic@1"]}
```

`sdk.min` は同じ major の最小 SDK、任意の `sdk.exact` は Experimental SDK の完全一致、
`sdk.features` は機能と revision の完全一致を要求する。hardware の `required_features` /
`optional_features` と区別する。SDK 機能の存在は実機の sensor や microphone が使えることを保証しない。
旧 SDK package はこれらの任意 field がなくても従来の `sdk.min` 規則で動作する。

USB INFO は target SDK と feature revision を返す。`giii install` / `giii usb install` は
archive を検証し、target の情報と照合して転送前に拒否理由を表示する。端末側でも staging 前に
同じ照合を行う。SDK を報告しない旧端末には新しい exact / feature pin を持つ package を送らない。

ABI の比較は二段階である。`giii abi check` は現在の header とコミット済み baseline の差を拒否する。
`giii abi check --base-ref REF` はさらに REF の baseline と比較し、baseline の同時書換えで
破壊的変更が隠れないように版の増加（0.x の破壊的変更は minor、Stable 1.x 以後は major）を検査する。
CI は PR の base SHA でこの比較を実行する。既存 `tests/fixtures/packages/hello-signed.giii` は旧 SDK の
固定 artifact として PC 互換性チェックと端末の導入・起動情報・更新・巻戻し試験で使い続ける。

## API Gap 台帳

OS の変更や native への回避より先に、公開 SDK の不足を `docs/api-gaps.md` に記録する。
分類は A: hardware に機能がない、B: OS / SDK の不足、C: library / VM の制限、
D: 資源競合、E: 不具合、F: app のロジック。分類は調査結果で更新する。

1. 期待する体験・再現手順・最小 artifact と、hardware / OS / SDK の版を記録する。
2. 提案には owner、資源の寿命、cancel、予算、エラー、互換性、権限、物理的制約を記録する。
3. 関連 Issue、demo、測定値、判断理由、担当・状態と host / 実機の試験を記録する。
4. 解消後も記録を残し、対応 feature revision と移行手順を付ける。

[API Gap Issue template](../../.github/ISSUE_TEMPLATE/api-gap.yml) を使える。
不足を理由に private ABI や OS ソースの変更を template の必須手順にしない。
