#!/usr/bin/env bash
# Rebuilds the WASM samples and test modules (#9). Needs clang with the wasm32 target and wasm-ld.
# The outputs are committed so host tests run without a WASM toolchain.
set -euo pipefail
cd "$(dirname "$0")/../../.."
out=tests/fixtures/wasm
cc() { clang --target=wasm32 -O2 -nostdlib -fno-builtin -Wl,--no-entry -Wl,--strip-debug \
    -Wl,--export-if-defined=giii_event -Wl,--export-if-defined=giii_start \
    -Wl,--export-if-defined=something_else -Wl,-z,stack-size=8192 -Wl,--initial-memory=131072 \
    -Wl,--max-memory=262144 -I sdk/wasm/include "$@"; }
cc examples/wasm/puzzle.c -o $out/puzzle.wasm
cc examples/wasm/beeper.c -o $out/beeper.wasm
cc $out/src/bus_usb.c -o $out/bus_usb.wasm
cc $out/src/services.c -o $out/services.wasm
cc $out/src/cam.c -o $out/cam.wasm
cc -Wl,-z,stack-size=4096 -Wl,--initial-memory=65536 -Wl,--max-memory=65536 $out/src/selftest.c -o $out/selftest.wasm
cc -Wl,--initial-memory=196608 -Wl,--max-memory=1048576 $out/src/hostile.c -o $out/hostile.wasm
for m in badimport wasi badsig noevent; do cc $out/src/$m.c -o $out/$m.wasm; done
cc -Wl,--import-memory $out/src/noevent.c -o $out/memimport.wasm
# a SIMD module: the runtime is built without SIMD, the loader must refuse it
printf 'int32_t giii_event(int t,int a,int b,int h,long long u){typedef int v4 __attribute__((vector_size(16)));static volatile v4 x;x+=t;return x[0]+a+b+h+(int)u;}' \
    | sed '1i #include <stdint.h>' > /tmp/giii_simd.c
cc -msimd128 /tmp/giii_simd.c -o $out/simd.wasm
ls -la $out/*.wasm
# Rust sample (needs the wasm32-unknown-unknown target: rustup target add wasm32-unknown-unknown)
if command -v cargo >/dev/null; then
    (cd examples/wasm/rust-beeper && cargo build --release --quiet)
    cp examples/wasm/rust-beeper/target/wasm32-unknown-unknown/release/rust_beeper.wasm $out/
fi
