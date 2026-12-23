# External SDK projects

`giii new my-app --template lua --id dev.example.my-app` creates an independent
project. The OS source does not need to change. Supported templates:
`lua`, `wasm-c`, `wasm-rust`, `native`, `theme`, `profile`, `widget`, `i2c-driver`.
The I2C template is a Lua BH1750 driver using the public Bus Broker; change its
address and protocol for your own 3.3 V sensor, without accessing internal buses.

```
giii lint my-app
giii build my-app
giii sim my-app/dist/pkg
giii keygen --out publisher.pem
giii sign my-app/dist/my-app.giii --key publisher.pem --out signed.giii
giii install signed.giii --port /dev/ttyACM0
giii run dev.example.my-app --port /dev/ttyACM0
giii logs --port /dev/ttyACM0
```

`build` publishes `dist/pkg` and an unsigned `.giii` only after compilation and
package validation succeed. Only deployable Lua modules, declared metadata and
asset directories are bundled; source C/Rust, build cache and signing keys are
excluded. `pack` remains available for manually assembled package directories.
`install/run/logs` use the existing USB pairing, developer session and on-device
approval protocol. `lint` validates manifests, required source files, theme/profile
content and obvious dependencies on internal OS headers/symbols. It does not claim
to prove arbitrary source programs free of indirect private dependencies.

WASM C requires clang supporting `wasm32` and a WASM linker. Choose an installed
compiler with `--compiler` or `GIII_WASM_CC`, and an installed linker directory with
`GIII_WASM_LD_DIR` (passed to clang's `-B`). Apple clang alone may lack WASM support.
Rust requires an already installed `wasm32-unknown-unknown` target; builds run
`cargo --offline` and use the local public SDK crate. No toolchains are downloaded.
Native requires `xtensa-esp32s3-elf-gcc` (`--compiler` can override), and Native
Trust approval on the device; it is not a portable PC executable. Declarative
packages can be linted and packed without a compiler, and theme preview uses
`giii theme preview`. PC runtime speed does not guarantee device performance.
