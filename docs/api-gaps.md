# API Gap 台帳

形式と判断規則は [API 成熟度](os/api-maturity.md)。状態は open / implementing / resolved。

| ID / 分類 / 状態 | 体験・再現・版 | 提案・境界 | 証拠・判断 |
|---|---|---|---|
| gap.sdk.hardware / B / open | 外部 sensor を WASM 配布アプリから読む。SDK 0.2.1 で I2C と device enumeration を追加。WASM の GPIO/UART 操作・provider 登録は未公開 | owner-scoped lease、external_bus 権限、有限 transfer、終了時解放。`bus@1` の additive import として公開 | #26 / #27。OS broker と Lua 公開済み。WASM I2C / enumeration は host 試験済み。GPIO/UART/provider が残る。実機未検証 |
