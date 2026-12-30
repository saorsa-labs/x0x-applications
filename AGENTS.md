# x0x-applications

Blood apps that talk to a local `x0xd` over HTTP. One package per folder in `apps/`; shared
Blood library packages live in `packages/`:
- `packages/x0x_base`: 100% FFI-free shared core.
- `packages/x0x_win_sandbox`: static C11 Win32 AppContainer/LPAC shim on Windows (no-op stub on macOS/Linux).
- `packages/x0x_wasm_host`: runtime-probed C11 macOS WKWebView host shim via `libobjc` + `dlopen` (stub on Linux/Windows; zero link-time WebKit/AppKit/Network dependency).

## Commands
- Blood syntax: `blood guide`, `blood guide std`, `blood guide list`.
- After an edit: `blood check && scripts/prebuild-wasm-helpers.sh && blood test`.
- For a UI change: also `scripts/build.sh APP`, `scripts/package.sh APP`, and `scripts/smoke.sh APP`, then inspect `dist/pictures/`.
- Blood version is pinned in `workspace.blood` and `scripts/toolchain.env`; change both, then run `blood pkg update`.

## Standing invariants
- Every app MUST implement safe, verified auto-upgrade and auto-install `x0x`/`x0xd` on startup if missing (building on `packages/x0x_base`). Constellation's auto-upgrade and `x0x` auto-install are a tracked follow-up.
- In shipped App Store builds, `ReleaseKeyPin.UnsetPreAlpha`, `ChecksumPin.UnsetPreAlpha`, and `FIRST_PARTY_DEV_AGENTS_COUNT = 0` stay active (no unattended auto-apply, zero network calls during `--picture` / `--help`).
- App Store OS-sandboxed CLI launching (`packages/x0x_base/sandbox.blood`, `packages/x0x_win_sandbox`, `apps/app-store/launch.blood`) is fail-closed.
- App Store `wasm-web` support uses early zero-token helper modes (`--wasm-serve-helper`, `--wasm-host-helper`), with auto-apply off and `wasm-wasi` / `connectivity: "x0x"` refusals active. `AppManifest` v1 stays at 11 fields; macOS hardened-runtime media entitlements apply to `app-store` only (`constellation` untouched).
- App Store Publish & Tip Developer panels remain POC/display-only with zero Autonomi upload, copy, QR, or wallet affordances, and fail-closed `payout-pins.json`.
- Non-shipping local devnet proofs live in `fixtures/`, `apps/app-store/devnet_runner.blood`, and `scripts/devnet-proof.sh`.
- Pictures committed here come from `smoke.py`, never from a live network: real agent and space names are private.
- Names from the network are untrusted. Pass them through `sky.clean` (or `x0x_base.text.clean`) before drawing them.
- Secrets are used only by jobs in the `release` environment in `release.yml`.
- **Colour scheme (standing rule, 26 Dec 2026):** All apps use the Saorsa Labs / MootStone **Loch & Sandstone** Scottish pastel palette (`packages/x0x_base/palette.blood`, **defaulting to `ThemePref.System` / Auto** with 3-way `Auto · Light · Dark` toggle; light tokens `--bg #F7F4EE`, `--bg-alt #ECE7DE`, `--surface #FCFBF8`, `--ink #213034`, `--muted #415358`, `--accent #256265`, `--btn-bg #245B5E` / `--btn-ink #F9F7F3`, `--heather #8C4E51`, `--line #D5CFC4`; paired dark tokens in `palette.dark()`). Avoid generic dark navy or neon accents.
