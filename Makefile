# blood-gcp — Native Blood 0.0.26 SDK & CLI for Google Cloud Platform
export PATH := $(HOME)/.blood/bin:$(HOME)/.local/bin:$(PATH)

APP_NAME   := Blood GCP CLI
CLI_BIN    := bgcp
BLOOD_VER  := 0.0.26
PREFIX_BIN ?= $(HOME)/.local/bin

.DEFAULT_GOAL := help

.PHONY: help pipeline doctor check lint quality test build dist dist-verify install uninstall security clean

pipeline: pipeline-banner-doctor doctor pipeline-banner-check check pipeline-banner-lint lint pipeline-banner-quality quality pipeline-banner-test test pipeline-banner-build build pipeline-banner-dist dist pipeline-banner-dist-verify dist-verify pipeline-banner-security security ## PRIMARY ENTRY POINT: doctor, check, lint, quality, test, build, dist, dist-verify, security

.NOTPARALLEL: pipeline

pipeline-banner-%:
	@echo "==> pipeline: $*"

help: ## Show this help
	@grep -E '^[a-zA-Z_-]+:.*?## .*$$' $(MAKEFILE_LIST) | awk 'BEGIN {FS = ":.*?## "}; {printf "  \033[36m%-18s\033[0m %s\n", $$1, $$2}'

doctor: ## Verify Blood 0.0.26 toolchain and native tools
	@command -v blood >/dev/null || { echo "ERROR: blood not found on PATH"; exit 1; }
	@blood --version | grep -q "$(BLOOD_VER)" || { echo "ERROR: expected blood $(BLOOD_VER), got: $$(blood --version)"; exit 1; }
	@command -v clang >/dev/null || { echo "ERROR: clang not found"; exit 1; }
	@command -v bandage >/dev/null || { echo "ERROR: bandage not found"; exit 1; }
	@blood --version
	@bandage --version

check: ## Typecheck, ownership check, and capability audit
	blood check --all-errors --format=compact

lint: ## Soundness, style, and dead-code lints
	blood lint --dead

quality: ## Static architecture & complexity gate (bandage)
	bandage

test: ## Run all unit tests with overflow/underflow guards
	blood test --guard

build: ## Compile release bgcp CLI
	@mkdir -p dist
	blood build bgcp_cli.main --release --opt 2 --lto thin -o dist/$(CLI_BIN)

dist: build ## Strip and ad-hoc sign dist/$(CLI_BIN) on macOS
	./scripts/dist.sh "$(APP_NAME)" "$(CLI_BIN)"

dist-verify: ## Verify signature, binary size budget, zero Homebrew dylibs, and env -i smoke
	./scripts/dist-verify.sh "$(APP_NAME)" "$(CLI_BIN)"

install: dist dist-verify ## Install signed CLI to $(PREFIX_BIN)
	@mkdir -p "$(PREFIX_BIN)"
	install -m 0755 "dist/$(CLI_BIN)" "$(PREFIX_BIN)/$(CLI_BIN)"
	@if [ "$$(uname -s)" = "Darwin" ]; then codesign --verify --strict "$(PREFIX_BIN)/$(CLI_BIN)"; fi
	@echo "Installed CLI: $(PREFIX_BIN)/$(CLI_BIN) ($$($(PREFIX_BIN)/$(CLI_BIN) --version))"

uninstall: ## Remove installed CLI
	rm -f "$(PREFIX_BIN)/$(CLI_BIN)"

security: ## Ban unsafe outside gcp/transport and run gitleaks
	./scripts/security-check.sh

clean: ## Remove build artifacts
	rm -rf dist build target .blood
