#!/usr/bin/env bash
set -euo pipefail
CLI_BIN="${2:?CLI_BIN required}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

MAX_CLI_BYTES=$((10 * 1024 * 1024))
BIN="dist/${CLI_BIN}"

if [[ "$(uname -s)" == "Darwin" ]]; then
    codesign --verify --strict "$BIN"
    BYTES="$(stat -f%z "$BIN")"
    if otool -L "$BIN" | grep -E '/opt/homebrew|/usr/local/Cellar'; then
        echo "FAIL: ${BIN} links a Homebrew runtime dylib" >&2
        exit 1
    fi
else
    BYTES="$(stat -c%s "$BIN")"
fi

if (( BYTES > MAX_CLI_BYTES )); then
    echo "FAIL: ${BIN} size ${BYTES} B exceeds budget ${MAX_CLI_BYTES} B" >&2
    exit 1
fi

SMOKE_OUT="$(env -i PATH=/usr/bin:/bin "./${BIN}" --version)"
echo "OK: ${BIN} (${BYTES} B, signed, zero Homebrew dylibs) -> ${SMOKE_OUT}"
