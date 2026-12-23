# 実機計測ハーネス

`hardware-test` profile のファームウェアは、起動時の計測スイートと定期スナップショットを
`GIIIMEAS {json}` 形式の行でコンソールに出す（`components/giii_measure`）。`giii measure` が
その生ログを保存し、JSON / CSV に変換する。

## 記録される値

- `meta`: build id、commit、dirty、profile、ボード、ESP-IDF 版、toolchain.lock の SHA-256
- `memory`: 内部 RAM / PSRAM の total・free・**最小空き（min_free）**・最大連続ブロック
- `task`: 全タスクの **stack high-water mark**（バイト）と優先度
- `value`: `boot.app_main`（起動から app_main まで）、`flash.size`、`psram.size`、`app.hello.run`
- `result`: Flash 16MB 検出、PSRAM 検出、内蔵 SDK アプリの終了コード
- `idle` スイート: 30 秒毎の memory スナップショット（soak 用）

Flash マップ（`partitions.csv`）と静的な内部 RAM 区分（`size.json`）は、ビルド成果物
（`giii fw build`）側に記録される。

## boot suite

```sh
uv run --project tools giii fw build --profile hardware-test
cd firmware && idf.py -B ../build/fw-hardware-test -p <PORT> flash && cd ..
uv sync --project tools --extra hw
uv run --project tools giii measure capture --port <PORT> \
    --board-serial <本体の識別> --lcd-revision <旧/新> --power usb-5v \
    --covers hw.boot.suite --covers hw.boot.memory-baseline
```

`capture` は `boot` スイートの `end` 行で止まる。既に取った生ログは
`giii measure parse --log raw.txt ...` で同じ形式に変換できる。

出力 `measurements/<run-id>/`:

| ファイル | 内容 |
|---|---|
| `raw.log` | 端末が出力したそのままのログ |
| `results.json` | 実施条件（`conditions`）、判定（`summary.verdict`）、全レコード |
| `results.csv` | 1 レコード 1 行の表 |

`meta` が無い、`end` が無い、壊れた行がある、`result` に失敗がある、のいずれかで判定は `fail`。

`--environment` は既定で `hardware`。QEMU などのログを変換するときは必ず `--environment qemu` を付ける。
`giii tests report` は `hardware` の run だけを実機結果として扱う。

## QEMU での事前確認（実機の代わりではない）

ESP-IDF の QEMU（`idf_tools.py install qemu-xtensa`）では、コンソールを UART に切り替えた
hardware-test ビルドで計測スイートの出力形式を確認できる。QEMU は octal PSRAM を模擬しないため
`psram.present` は fail になり、時間・メモリの値も実機とは異なる。

## soak

`hardware-test` ビルドを起動したまま `--until-suite-end ''` と `--duration 3600` で capture し、
`idle` スナップショットの `internal_min_free` の推移を見る。

## GPIO marker

ロジックアナライザーで外部計測する場合、`hardware-test` profile でのみ
`CONFIG_GIII_MEASURE_GPIO_MARKER` を有効にできる（menuconfig → GiiiCon measurement）。既定ピンは
GPIO9（Port B）だが、**接続する機器と競合しないことを実機配線で確認してから**有効にする。
`app.hello.run` の区間で High になる。他の profile では Kconfig で選べない。
