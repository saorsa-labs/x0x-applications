# Vendored Microsoft WebView2 C/C++ Header

This directory vendors **only text files** from the official Microsoft WebView2 SDK NuGet package:

- `WebView2.h` — MIDL-generated C/C++ COM interface header (`COBJMACROS`-compatible)
- `LICENSE-WebView2.txt` — BSD-3-Clause license extracted verbatim from the NuGet package

No binary files (`.dll`, `.lib`, `.nupkg`) are checked into this repository. On Windows CI,
`scripts/setup-ci.sh` downloads the pinned `.nupkg`, verifies its SHA-256 and the extracted
`build/native/x64/WebView2Loader.dll` SHA-256 against `scripts/toolchain.env`, stages the DLL
outside the repo, and exports `X0X_WEBVIEW2_LOADER_DLL`. `scripts/package.sh` copies
`WebView2Loader.dll` and `LICENSE-WebView2.txt` beside `x0x-app-store.exe` strictly for
`app-store` on Windows.

## Provenance

- **NuGet package:** `Microsoft.Web.WebView2`
- **Pinned version:** `1.0.4443.33` (`WEBVIEW2_VERSION` in `scripts/toolchain.env`)
- **Download URL:**
  `https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4443.33/microsoft.web.webview2.1.0.4443.33.nupkg`
- **License:** BSD-3-Clause (`<license type="file">LICENSE.txt</license>` in `Microsoft.Web.WebView2.nuspec`; Copyright Microsoft Corporation)

## SHA-256 Checksums

| Artifact | SHA-256 |
|---|---|
| `microsoft.web.webview2.1.0.4443.33.nupkg` | `a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b` |
| `build/native/include/WebView2.h` (raw CRLF in `.nupkg`) | `730fa7bf0c90f0f3caebff4a2fd3827afa894c67bbc8fe06ffff0037183c9198` |
| `packages/x0x_wasm_host/c/vendor/WebView2.h` (LF-normalized per `.gitattributes`) | `b38cd0c04bbbb379b595869f285be8f2e88997b5ad384e0a8df5ccb77de6078b` |
| `LICENSE.txt` / `packages/x0x_wasm_host/c/vendor/LICENSE-WebView2.txt` (LF verbatim) | `0af8f1b807512aae39c2ac1aa4d0cae65cabecb6fd554b8439a5162a0d6eca55` |
| `build/native/x64/WebView2Loader.dll` (fetched at CI/packaging time, never committed) | `dd047a017443d2464760e48a135908e95a87d4b2a08e12e2b60ce54d94596044` |

## Reproducible Extraction & Verification

```bash
set -euo pipefail
VER=1.0.4443.33
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

curl -fsSL --proto '=https' \
  -o "$TMP/webview2.nupkg" \
  "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${VER}/microsoft.web.webview2.${VER}.nupkg"

shasum -a 256 "$TMP/webview2.nupkg"
# Expected: a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b

unzip -q "$TMP/webview2.nupkg" \
  build/native/include/WebView2.h \
  build/native/x64/WebView2Loader.dll \
  LICENSE.txt \
  -d "$TMP/unpacked"

shasum -a 256 \
  "$TMP/unpacked/build/native/include/WebView2.h" \
  "$TMP/unpacked/build/native/x64/WebView2Loader.dll" \
  "$TMP/unpacked/LICENSE.txt"

# Verify vendored LF-normalized WebView2.h and verbatim LICENSE-WebView2.txt match:
diff -u <(tr -d '\r' < "$TMP/unpacked/build/native/include/WebView2.h") packages/x0x_wasm_host/c/vendor/WebView2.h
diff -u "$TMP/unpacked/LICENSE.txt" packages/x0x_wasm_host/c/vendor/LICENSE-WebView2.txt
```
