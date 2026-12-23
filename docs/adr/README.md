# Architecture Decision Records

新しい ADR は [0000-template.md](0000-template.md) をコピーして番号を振る。状態は
Proposed → Accepted / Rejected / Superseded。

| ADR | 題目 | 状態 | 追跡 |
|---|---|---|---|
| [ADR-001](ADR-001-os-foundation.md) | Tactility 全体流用／部分流用／直接 IDF 構築 | Accepted（暫定・実機比較待ち） | #2 |
| [ADR-002](ADR-002-application-runtimes.md) | WASM / Lua / native の実行経路 | Accepted（暫定・実機比較待ち） | #2 |
| [ADR-003](ADR-003-display-and-bus-ownership.md) | 描画系と LCD・SD・I2C の所有 | Accepted（暫定・実機待ち） | #2 / #4 / #12 |
| [ADR-004](ADR-004-package-container.md) | パッケージコンテナ・署名・ID | Accepted（Experimental） | #8 |
| [ADR-005](ADR-005-flash-layout.md) | Flash 配分（A/B OTA・復旧・NVS）とサイズ予算 | Accepted（暫定・実機待ち） | #2 / #28 |
| [ADR-006](ADR-006-signing-secure-boot-recovery.md) | 署名・Secure Boot・復旧ポリシー（owner-open、eFuse は自動で有効にしない） | Accepted（暫定・出荷鍵と eFuse は実機の復旧試験後） | #2 / #28 |
| [ADR-007](ADR-007-repository-layout-and-build-baseline.md) | リポジトリ構成とビルド基盤 | Accepted | #3 |
| [ADR-008](ADR-008-usb-transport-and-import-volume.md) | USB の経路と PC に見せる import ボリューム | Accepted（暫定・実機待ち） | #20 / #2 |
| [ADR-009](ADR-009-official-index.md) | 公式ライブラリの署名付き index | Accepted（Experimental） | #19 |
| [ADR-010](ADR-010-wasm-runtime.md) | WASM 実行系（WAMR fast interpreter、命令予算） | Accepted（暫定・実機待ち） | #9 / #2 |
| [ADR-011](ADR-011-lua-runtime.md) | Lua 実行系（5.4.7、source 配布、命令予算と C stack） | Accepted（暫定・実機待ち） | #10 / #2 |
| [ADR-012](ADR-012-native-elf.md) | ネイティブ ELF（elf_loader、公開 ABI、Native Trust、メモリ保護） | Accepted（暫定・release は ADR-006） | #11 / #6 |
| [ADR-013](ADR-013-usb-otg-modes.md) | USB OTG のモード（CHARGE／SYNC／CONTROLLER／MIDI／HOST）とアプリの USB 出力 | Accepted（暫定・実機待ち） | #21 |
