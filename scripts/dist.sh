#!/usr/bin/env bash
set -euo pipefail
CLI_BIN="${2:?CLI_BIN required}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

echo ">>> Packaging CLI: dist/${CLI_BIN}"
strip "dist/${CLI_BIN}"
if [[ "$(uname -s)" == "Darwin" ]]; then
    codesign --force --sign - "dist/${CLI_BIN}"
    codesign --verify --strict "dist/${CLI_BIN}"
fi
