# x0x-applications

Blood apps that talk to a local `x0xd` over HTTP. One package per folder in `apps/`; shared
Blood library packages live in `packages/` (`packages/x0x_base`, which stays 100% FFI-free,
`packages/x0x_win_sandbox`, which statically links the C11 Win32 AppContainer/LPAC sandbox shim on
Windows with a no-op stub on macOS/Linux, and `packages/x0x_wasm_host`, which links the plain C11
runtime-probed macOS WKWebView host shim via `libobjc` + `dlopen` with a clean stub on
Linux/Windows and zero link-time WebKit/AppKit/Network dependency).

- Blood syntax: `blood guide`, `blood guide std`, `blood guide list`.
- After an edit: `blood check && scripts/prebuild-wasm-helpers.sh && blood test`. For a UI change, also `scripts/build.sh APP`,
  `scripts/package.sh APP` and `scripts/smoke.sh APP`, then look at `dist/pictures/`.
- Every app in this repository MUST implement safe, verified auto-upgrade and MUST auto-install
  `x0x`/`x0xd` on startup if missing (building on `packages/x0x_base`). Constellation's
  auto-upgrade and `x0x` auto-install are a tracked follow-up; in App Store, startup journal
  recovery, post-render startup health confirmation (`upgrade.confirm_startup_health`),
  once-per-launch `x0x` auto-install / stopped-daemon startup, on-demand `ant` bootstrap
  (`x0x_base.ant_bootstrap`), and the App Store self-upgrade engine + UI panel
  (`apps/app-store/self_upgrade.blood`, `view.blood`, `main.blood`: automatic background
  check/download/verify/stage, explicit two-step preview + "Apply & Restart" confirmation,
  pre-apply trust re-verification, post-close swap + 60 s v1 watchdog, rollback/`bad_seq`
  surfacing across `macos-aarch64`, `linux-x86_64`, `linux-aarch64`, and `windows-x86_64`) are
  wired end-to-end into normal launches — staying inactive in shipped builds
  while `ReleaseKeyPin.UnsetPreAlpha` and `ChecksumPin.UnsetPreAlpha` remain active with zero
  network calls (`--picture` and `--help` remain strictly passive and offline), waiting only on
  the real launch release-key pin for unattended auto-apply. App Store also provides signed
  manifest publishing (`apps/app-store/publish.blood` + pre-alpha POC Publish panel with zero
  Autonomi upload capability), confirmed `self_keyed` store joining, reviewer attestation and
  manual heartbeat publishing, a Developer DM panel with held-request Accept Once / Drop and
  opt-in crash incident reports (`apps/app-store/incident.blood`), fail-closed OS-sandboxed CLI
  launching (`packages/x0x_base/sandbox.blood` on macOS Seatbelt / Linux `bwrap`,
  `packages/x0x_win_sandbox` AppContainer/LPAC on Windows, `apps/app-store/launch.blood`, empty
  shipped first-party allowlist `FIRST_PARTY_DEV_AGENTS_COUNT = 0`), payments core + UI
  (`apps/app-store/payments.blood`,
  `apps/app-store/payments_tests.blood`: Publish panel optional `payout_addr`/`recovery_key`
  inputs, off-UI-thread local archive inspect, 5-minute bound read-only ANT/ETH cost estimates,
  display-only external upload notice; Tip Developer POC simulation replacing the Donations stub
  with pair-bound changed-payout acknowledgement, fail-closed `payout-pins.json`, 0% cut, hidden
  totals, zero copy/QR/wallet/upload affordances), and a non-shipping local devnet proof harness
  (`fixtures/toy-hello/`, `fixtures/toy-calc/`, `fixtures/toy-notes/`, `fixtures/hostile-probe/`,
  `fixtures/upgrade-probe/`, `fixtures/wasm-web-toy/`, `apps/app-store/devnet_runner.blood`,
  `scripts/devnet-proof.sh`), plus v1.1 WebAssembly (`wasm-web`) support (Slices 11a–11d): early
  zero-token helper modes at the top of `apps/app-store/main.blood` before UI/HOME/`x0xd` init
  (archive-bound `--wasm-serve-helper` hardened dual-stack loopback server and `--wasm-host-helper`
  runtime-probed macOS WKWebView host via `packages/x0x_wasm_host`), `wasm-web` install enabled
  with auto-apply off, parent launch orchestrator `apps/app-store/wasm_launch.blood`, live
  off-UI-thread `*.localhost` headless isolation probe + exact-probed-binary browser launch without
  OS default-handler fallback, target-bound Reset App Storage, and `app-store`-only macOS
  hardened-runtime media entitlements (`constellation` untouched), while
  `FIRST_PARTY_DEV_AGENTS_COUNT = 0`, `ReleaseKeyPin.UnsetPreAlpha`, `AppManifest` v1 11 fields,
  and `wasm-wasi`/`connectivity: "x0x"` refusals remain active.
- The Blood version is pinned in `workspace.blood` and `scripts/toolchain.env`; change both, then
  run `blood pkg update`.
- Pictures committed here come from `smoke.py`, never from a live network: real agent and space
  names are private.
- Names from the network are untrusted. Pass them through `sky.clean` (or `x0x_base.text.clean`)
  before drawing them.
- Secrets are used only by jobs in the `release` environment in `release.yml`.
- **Colour scheme (standing rule, 26 Dec 2026):** All apps use the Saorsa Labs / MootStone
  **Loch & Sandstone** Scottish pastel palette (`packages/x0x_base/palette.blood`, **defaulting to
  `ThemePref.System` / Auto** with 3-way `Auto · Light · Dark` toggle; light tokens `--bg #F7F4EE`,
  `--bg-alt #ECE7DE`, `--surface #FCFBF8`, `--ink #213034`, `--muted #415358`, `--accent #256265`,
  `--btn-bg #245B5E` / `--btn-ink #F9F7F3`, `--heather #8C4E51`, `--line #D5CFC4`; paired dark
  tokens in `palette.dark()`). Avoid generic dark navy or neon accents.
