# ADR-012: ネイティブ ELF アプリ（elf_loader、公開 ABI、Native Trust、メモリ保護）

- 状態: Accepted（暫定。release での扱いは ADR-006 で決める）
- 日付: 2026-10-06
- 関連 Issue: #11、#6 信頼、#8 パッケージ、#20 USB、#22 shell

## 背景

VM（WASM、Lua）の性能や API で足りない用途がある。エミュレーター、独自の DSP、画像処理、新しいドライバーなどである。そのために、機械語のアプリを OS を作り直さずに入れる、正式な経路が要る。

ただし native のコードは、隔離も中断もできない。だから、次の 3 つを守る。

- 読み込む前に、検査できることはすべて検査する。
- 所有者が明示的に選んだときだけ動かす。
- 落ちたときに、端末が戻れるようにする。

## 選択肢

| 選択肢 | 利点 | 欠点 |
|---|---|---|
| **Espressif elf_loader 1.3.3（採用）** | ESP32-S3 に対応している。PSRAM に置ける。symbol の resolver を差し替えられる | 入力を信用する（境界を検査しない）。再配置は 4 種類だけ |
| 自作の loader | 完全に制御できる | 検証の量が大きい。キャッシュや MMU の扱いを作り直すことになる |
| firmware に同梱するだけ（動的な読み込みなし） | 安全 | 「OS を書き換えずに入れる」を満たさない |

## 決定

### loader と検査

- **loader**：elf_loader は改変せずに vendor する（`third_party/elf_loader`）。読み込み、再配置、解放だけに使う。
- **検査**：その前に、GiiiCon の検査器（`giii_native_inspect`、portable）が、loader の触るものをすべて検査する。
  - header、section、文字列、symbol
  - 再配置の種類と書き先、ポインタの行き先
  - 大きさ
  - import と ABI の note
- **確かめ方**：検査器は、host test と fuzz で、実際の ESP32-S3 の build に対して確かめる。

### ABI

- **サービス C ABI**：版は 1.x（`sdk/native/symbols.txt`）。minor の版は symbol を足すだけである。
  - 各 minor の一覧の hash を、アプリが note に持つ。端末は、自分の表から同じ hash を計算して比べる。
  - libc と ESP-IDF の symbol 表は無効にする。M5 や IDF の内部は export しない。
- **expert API**：task、DMA、provider。OS の版に結び付く。「experimental」の権限と、note の expert フラグが要る。

### Native Trust

- **同意**：native のパッケージには、通常の同意とは別の同意が要る。
  - USB（#20）：native 用の確認か、native を含めた開発セッション。
  - カタログ：shell の二段階の確認。
- **記録**：承認は、trust store（#6）に identity ごとに記録する。
- **runtime の検査**：runtime は、`GIII_PERM_NATIVE` が与えられていない限り、読み込まない。
- **撤回**：削除すると、記録も消える。
- **署名なしのもの**：USB の署名なしのものも、所有者が選べば入れられる（expert の経路）。

### 寿命

- **アプリに属するもの**：heap、DMA、task の stack、handle、lease、provider の参照は、アプリの終了時に必ず回収する。
- **解放の条件**：使われている provider と、止まらない task がある間は、コードを解放しない。
  - provider：使っているアプリを先に止める。
  - 止まらない task：再起動する。
- **クラッシュ**：RTC の印で検出し、そのアプリを次の起動で無効にする。入れ直せば、また有効になる。

### メモリ保護

- **外す理由**：ESP32-S3 のメモリ保護（PMS、`ESP_SYSTEM_MEMPROT_FEATURE`）は、RAM 上のコードの実行を禁じる。native のアプリにはこれを外す必要がある。
- **profile ごとの扱い**：
  - development と hardware-test：外して、native のアプリを有効にする（`CONFIG_GIII_NATIVE_ELF`）。
  - release：メモリ保護を保ち、native のアプリはない。`giii profiles` がこれを強制する。
- **release を決める場所**：release で外すかどうかは ADR-006 で決める。そのとき比べるのは、次の 3 つである。
  - 外さない（native なし）
  - 外して、Secure Boot と Native Trust で補う
  - native を PSRAM の実行に限り、内部 RAM の保護を保つ（elf_loader が対応するかを実機で確かめる）

## 影響

- **開発の流れ**：外部の開発者は、テンプレート（`sdk/native/template`）、公開 symbol の一覧、PC の検査器（`giii_native_check`）で開発できる。端末は、合わない ELF を、理由と必要な SDK を示して断る。
- **合格条件にしないこと**：VM と同じ「止まらない隔離」は、native の合格条件にしない。ドキュメント（`docs/os/native.md`）と SDK の header に、そう明記する。
- **内部構造への依存**：OS の深い部分に依存するドライバーは、引き続き firmware に同梱する。provider で足りない内部構造は、export しない。
- **実機で測ること**：実行可能メモリ、内部 RAM、PSRAM の上限と、PSRAM から実行したときの速さは、実機で測る（`hw.native.*`）。
