# blood-gcp

Native **Blood `0.0.27`** SDK and CLI (`bgcp`) for Google Cloud Platform — built with an isolated C11 native transport + RS256 crypto shim (`libcurl` + macOS `Security.framework` / Linux OpenSSL `libcrypto`) and pure Blood `caps: []` core & service clients.

## Architecture

- **`gcp/transport`** (`allow_ffi: true`) — C11 shim (`blood_gcp_native.c`) wrapping system `libcurl` (HTTP/2 + TLS verification + bounded buffers, zero Homebrew dylibs on macOS) and native PKCS#8 RSA-SHA256 JWT signing (`Security.framework` on macOS, `libcrypto` on Linux).
- **`gcp/core`** (`caps: []`, zero I/O, zero `unsafe`) — `GcpError`, `Transport`, `JwtSigner`, `TokenProvider`, `Config`, `Call` / `Call.Live` with retries and `x-goog-user-project` quota header.
- **`gcp/auth`** (`caps: [.Env, .Fs, .Clock]`) — Google Application Default Credentials (ADC):
  1. `GOOGLE_OAUTH_ACCESS_TOKEN` / `CLOUDSDK_AUTH_ACCESS_TOKEN`
  2. `GOOGLE_APPLICATION_CREDENTIALS` (`service_account` RS256 JWT exchange OR `authorized_user` refresh token)
  3. `$HOME/.config/gcloud/application_default_credentials.json` (`authorized_user` OAuth2 refresh exchange)
  4. GCE / Cloud Run Metadata Server fallback
- **`gcp/services`** (`caps: []`) — Typed REST clients for Cloud Resource Manager, Service Usage, IAM, Cloud Storage, Compute Engine, GKE, Cloud SQL, Artifact Registry, and Cloud Logging.
- **`apps/bgcp`** — Agent-first CLI (`bgcp projects`, `bgcp probe --project <ID>`, `bgcp guide`, `--json`).

## Quick Start

```sh
make pipeline   # doctor -> check -> lint -> quality -> test -> build -> dist -> dist-verify -> security
make install    # installs signed binary to ~/.local/bin/bgcp

bgcp projects
bgcp probe --project <your-project-id> --json
```
