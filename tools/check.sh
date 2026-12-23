#!/usr/bin/env bash
# Runs every check CI's host job runs, locally. Firmware builds: `giii fw build`.
set -euo pipefail
cd "$(dirname "$0")/.."
giii() { uv run --project tools giii "$@"; }
giii pins
giii schema
giii abi check
git ls-files '*.c' '*.h' '*.cpp' ':!third_party' | xargs clang-format --dry-run -Werror
uv run --project tools ruff format --check tools tests/tools
uv run --project tools ruff check tools tests/tools
cmake -S . -B build/host -G Ninja > /dev/null
cmake --build build/host
ctest --test-dir build/host --output-on-failure
uv run --project tools pytest -c tools/pyproject.toml -q
git ls-files -co --exclude-standard 'components/*.c' 'sdk/*.c' 'examples/*.c' \
    | grep -v '_esp\.c$' | grep -v '^examples/wasm/' | grep -v '^components/lua/' | grep -v '^sdk/native/template/' | grep -v '^sdk/src/native_host.c$' | xargs clang-tidy -p build/host --warnings-as-errors='*' --quiet
echo "all host checks passed"
