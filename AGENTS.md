# x0x-applications

Blood apps that talk to a local `x0xd` over HTTP. One package per folder in `apps/`; shared
Blood library packages live in `packages/`:
- `packages/x0x_base`: shared core that stays 100% FFI-free.
- `packages/x0x_win_sandbox`: static C11 Win32 AppContainer/LPAC shim on Windows (no-op stub on macOS/Linux).
- `packages/x0x_wasm_host`: runtime-probed C11 macOS WKWebView host shim via `libobjc` + `dlopen` (stub on Linux/Windows; zero link-time WebKit/AppKit/Network dependency).

## Commands
- Blood syntax: `blood guide`, `blood guide std`, `blood guide list`.
- After an edit: `blood check && scripts/prebuild-wasm-helpers.sh && blood test`.
- For a UI change: also `scripts/build.sh APP`, `scripts/package.sh APP`, and `scripts/smoke.sh APP`, then inspect `dist/pictures/`.
- Blood version is pinned in `workspace.blood` and `scripts/toolchain.env`; change both, then run `blood pkg update`.

## Standing invariants
- This repository contains separate apps only. Make zero changes to `x0x` or `ant` core.
- Live updates use push or subscribe only, never polling. Existing polling in the App Store DM panel, Tight, Swarm Studio, and Mesh DJ is legacy behaviour; add no new polling and do not copy it.
- All `x0x` communications use DMs or encrypted shares only (standing rule, 29 Dec 2026). Never use public shares or public stores, and never create new public `x0x` shares or stores. The existing App Store catalog features described below are not an exception: signed manifests, reviewer attestations, and heartbeats must use encrypted stores, and the `self_keyed` policy alone does not imply encryption. Agents must not add or extend public catalog publishing.
- Every app MUST implement safe, verified auto-upgrade and MUST auto-install `x0x`/`x0xd` on startup if missing (building on `packages/x0x_base`). App Store attempts `x0x` auto-install once per launch. Constellation's auto-upgrade and `x0x` auto-install are a tracked follow-up.
- App Store self-upgrade keeps startup journal recovery, post-render startup health confirmation, explicit two-step preview and "Apply & Restart" confirmation, pre-apply trust re-verification, post-close swap with a 60 s v1 watchdog, and rollback/`bad_seq` surfacing.
- In shipped App Store builds, while `ReleaseKeyPin.UnsetPreAlpha` and `ChecksumPin.UnsetPreAlpha` remain active, `x0x` auto-install, on-demand `ant` bootstrap, and self-upgrade stay inactive with zero network calls. Unattended auto-apply stays off until the real launch release-key pin lands. Starting an already installed but stopped `x0xd`, once per normal launch, is separate; App Store communicates with that daemon only over local loopback. `--picture` and `--help` always remain strictly passive and offline.
- No public third-party apps until secure sandboxing exists for all launch paths and is signed off for public use. External submissions stay held, and the shipped first-party allowlist stays empty (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`).
- App Store OS-sandboxed CLI launching (`packages/x0x_base/sandbox.blood` on macOS Seatbelt / Linux `bwrap`, `packages/x0x_win_sandbox` AppContainer/LPAC on Windows, `apps/app-store/launch.blood`) is fail-closed and never launches unsandboxed.
- App Store `wasm-web` support dispatches early zero-token helper modes at the top of `apps/app-store/main.blood` before UI/HOME/`x0xd` init: the archive-bound `--wasm-serve-helper` hardened dual-stack loopback server, and the `--wasm-host-helper` runtime-probed macOS WKWebView host via `packages/x0x_wasm_host`. Browser launch requires a live off-UI-thread `*.localhost` headless isolation probe and opens the exact probed binary, without OS default-handler fallback. Reset App Storage is target-bound.
- App Store `wasm-web` install is enabled with auto-apply off; launches stay gated by the empty first-party allowlist (`FIRST_PARTY_DEV_AGENTS_COUNT = 0` in shipped builds); `wasm-wasi` and `connectivity: "x0x"` remain refused. `AppManifest` v1 stays at 11 fields; macOS hardened-runtime media entitlements apply to `app-store` only (`constellation` untouched).
- App Store Publish remains a pre-alpha POC for signed manifest publishing, with optional payout and recovery inputs, local off-UI-thread archive inspection, read-only ANT/ETH cost estimates bounded to 5 minutes, a display-only external upload notice, and zero Autonomi upload capability. Tip Developer remains a POC simulation with pair-bound changed-payout acknowledgement, 0% cut, and hidden totals. Neither panel offers uploads. Tip Developer has zero copy, QR, wallet, or upload affordances, and `payout-pins.json` is fail-closed.
- App Store joins `self_keyed` stores only after user confirmation. Joining only syncs listings. Developer DM requests are held for explicit Accept Once / Drop. Crash incident reports are strictly opt-in. Every store write requires explicit user confirmation; heartbeats are published manually.
- Non-shipping local devnet proofs live in `fixtures/`, `apps/app-store/devnet_runner.blood`, and `scripts/devnet-proof.sh`.
- Pictures committed here come from `smoke.py`, never from a live network: real agent and space names are private.
- Names from the network are untrusted. Pass them through `sky.clean` (or `x0x_base.text.clean`) before drawing them.
- Secrets are used only by jobs in the `release` environment in `release.yml`.
- **Colour scheme (standing rule, 26 Dec 2026):** All apps use the Saorsa Labs / MootStone **Loch & Sandstone** Scottish pastel palette (`packages/x0x_base/palette.blood`). Light mode is the lead look, with a paired dark mode. Apps default to **`ThemePref.System` / Auto** with 3-way `Auto · Light · Dark` toggle; light tokens `--bg #F7F4EE`, `--bg-alt #ECE7DE`, `--surface #FCFBF8`, `--ink #213034`, `--muted #415358`, `--accent #256265`, `--btn-bg #245B5E` / `--btn-ink #F9F7F3`, `--heather #8C4E51`, `--line #D5CFC4`; paired dark tokens in `palette.dark()`. Text pairings must meet WCAG 2.2 AA. Avoid generic dark navy or neon accents.
