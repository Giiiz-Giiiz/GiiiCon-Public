#!/usr/bin/env bash
# Builds the native test apps with the ESP32-S3 toolchain (from ESP-IDF's export.sh), then
# derives the broken variants. The outputs are committed: CI's host job has no Xtensa
# toolchain. Flags are the SDK template's (sdk/native/template/Makefile).
set -euo pipefail
cd "$(dirname "$0")"
CC=${CC:-xtensa-esp32s3-elf-gcc}
FLAGS="-Os -mlongcalls -fPIC -shared -nostdlib -nostartfiles -e giii_native_main
       -ffunction-sections -fdata-sections -Wl,--gc-sections -fvisibility=hidden
       -Wall -Werror -I../../../sdk/native/include"
build() { # out src [extra flags]
    local out=$1 src=$2
    shift 2
    # shellcheck disable=SC2086
    $CC $FLAGS "$@" "src/$src" -lgcc -o "$out"
}
build hello.elf hello.c
build expert.elf expert.c
build noexpert.elf expert.c -DNO_EXPERT_NOTE
build printf.elf printf.c
build big.elf big.c
build ctor.elf ctor.c
build noabi.elf noabi.c
python3 generate.py
