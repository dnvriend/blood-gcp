#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BAD_UNSAFE="$(grep -rnE '\bstd\.Unsafe\b|\bunsafe\s*\{' gcp/core gcp/auth gcp/services apps 2>/dev/null || true)"
if [[ -n "$BAD_UNSAFE" ]]; then
    echo "FAIL: unsafe usage found outside gcp/transport:" >&2
    echo "$BAD_UNSAFE" >&2
    exit 1
fi
echo "OK: zero unsafe outside gcp/transport"

if command -v gitleaks >/dev/null 2>&1; then
    gitleaks detect --no-git --source . --config .gitleaks.toml --redact >/dev/null
    echo "OK: gitleaks clean"
else
    echo "WARN: gitleaks not installed"
fi
