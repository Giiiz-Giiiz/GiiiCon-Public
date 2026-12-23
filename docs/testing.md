# 試験の種類と、CI が保証すること

GiiiCon では「どこで何を確かめたか」を混ぜない。シミュレーター／fake backend の成功を実機の成功として
扱わない（#3、#30）。

| 層 | どこで | 何を確かめるか | 何は確かめないか |
|---|---|---|---|
| host | CI・手元 | `tests/host` の C 単体テスト（ASan/UBSan）、SDK サンプルの実行、`tests/tools` | 実機のタイミング・メモリ量・周辺機器 |
| firmware-build | CI（固定コンテナ） | 3 profile のビルド、サイズ予算、profile ポリシー、SBOM、依存固定、キャッシュ無しでの再現 | 起動・動作 |
| hardware | 実機（手動 / 将来 HIL） | `tests/hardware/registry.json` の項目 | — |

## CI（`.github/workflows/ci.yml`）

| ジョブ | 内容 |
|---|---|
| host | `giii pins`（版固定漏れ・禁止依存・ワークフロー権限）、`giii schema`、`giii abi check`、clang-format / ruff、pytest、ホストビルド＋ctest、clang-tidy |
| firmware | 3 profile を ccache 有りでビルド → 予算・ポリシー・SBOM、`dependencies.lock` のずれ検出、アーティファクト保存 |
| reproducibility | キャッシュ無しのクリーンビルドを行い、firmware ジョブの成果物とバイナリ単位で SHA-256 を比較 |
| report | JUnit と実機台帳を `giii tests report` で 1 つの表にし、Job summary へ出す。実機項目は常に「未実行」と表示される |

PR で動くワークフローは `permissions: contents: read` で、`secrets.*` を参照できない
（`giii pins` が検査する）。

## fake backend でのロジック試験

OS 部品はハードを直接触らず `giii_platform_t`（`components/giii_platform`）経由で時刻・メモリ・
出力を扱う。`giii_platform_fake_init()` で全ての値を設定・出力を捕捉できるので、実機なしで
ロジックを試験できる（例: `tests/host/test_measure.c`）。新しいサービスも同じ形で backend を分ける。

## 実機試験の記録

実機で試験したら `giii measure`（[measurement.md](measurement.md)）で run を作り、
`--covers <registry id>` で台帳の項目と結び付ける。`giii tests report --hardware-runs measurements`
を使うと、その項目だけが結果付きで表示される。
