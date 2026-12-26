#!/usr/bin/env bash
# Prebuilds the app-store --wasm-serve-helper and --wasm-host-helper dev test binaries into the
# per-user fingerprint-keyed cache BEFORE `blood test`, outside Blood's 30 s per-test timeout.
# Invokes the shared Blood entrypoint `x0x_app_store.wasm_prebuild_entry.main` so fingerprint
# calculation, cache root permissions, and build locking stay in one place.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

blood run --dev x0x_app_store.wasm_prebuild_entry.main

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*)
    if [[ -n "${X0X_WEBVIEW2_LOADER_DLL:-}" && -f "$X0X_WEBVIEW2_LOADER_DLL" && -f "$ROOT/dist/app-store.exe" ]]; then
      cp "$X0X_WEBVIEW2_LOADER_DLL" "$ROOT/dist/WebView2Loader.dll"
    fi
    ;;
esac
