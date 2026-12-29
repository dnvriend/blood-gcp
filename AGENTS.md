# AGENTS.md — blood-gcp

Native Blood `0.0.26` SDK and CLI for Google Cloud Platform.

## Hard Rules

- Keep `gcp/core` and `gcp/services` at `caps: []` (zero I/O, zero `unsafe`).
- Keep all C FFI isolated inside `gcp/transport` (`c/blood_gcp_native.c`).
- Zero Homebrew runtime dylibs on macOS (system `/usr/lib/libcurl.4.dylib` + `Security.framework` + `CoreFoundation.framework`).
- Never print OAuth2 tokens, refresh tokens, client secrets, or PEM private keys to stdout/stderr/logs.
- Always pass `make pipeline` before committing or installing.
