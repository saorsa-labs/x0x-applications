# x0x App Store

> **PRE-ALPHA / PRE-LAUNCH TEST**
>
> This package is an early desktop client for the decentralized x0x App Store written in Blood.
> It connects read-only to a local `x0xd` daemon for catalog discovery and Web-of-Trust reads,
> wires pre-window startup journal recovery and post-render health confirmation, runs pin-gated
> `x0x` auto-install / stopped-daemon startup on normal launches (failing closed on
> `ChecksumPin.UnsetPreAlpha` with zero network requests), offers one-click on-demand `ant`
> bootstrap when downloads are requested while `ant` is missing, and supports explicit
> user-triggered **Download & Verify** and **Install Verified** actions for live store listings
> (with a fallback catalog of 3 invented first-party toy apps when no live listings are present).
> There are **no automatic app downloads, no automatic app installs, no auto-launched apps, no
> automatic uploads, and no active payments** in this pre-alpha build.

## What is live

- **Startup journal recovery & health confirmation (`packages/x0x_base/upgrade.blood`, `apps/app-store/startup.blood`, `main.blood`):**
  - App Store's own self-upgrade journal lives at `<x0x-data-dir>/app-store/self-upgrade.journal.json`
    and validates against the running executable path (`std.sys.Process.self_path()`). When no
    journal exists, both recovery and confirmation are pure no-ops that create nothing on disk.
  - On normal launches, `upgrade.recover_startup_journal` runs synchronously **before** opening
    the window (immediately restoring `.previous -> live` when `live` is missing during
    `pending_health`, even before the 60 s deadline). Recovery errors disable self-upgrade and
    display a warning banner while still opening the window; rollbacks display a restart-required
    banner.
  - After the first rendered frame (independent of `x0xd` availability), `upgrade.confirm_startup_health`
    validates paths/seq/deadline and atomically transitions a matching `pending_health` journal for
    the running build sequence to `applied` while preserving `bad_seq` history.
  - `--help` / `-h` prints usage and exits with zero filesystem, network, journal, window, or
    daemon work. `--picture <png>` (CI smoke) is strictly passive and offline (no journal writes
    or recovery, no auto-install, no daemon start, no `ant` bootstrap; loopback GET-only probes).
- **Hardened local `x0xd` probe, auto-install, and stopped-daemon startup (`packages/x0x_base/daemon.blood`, `packages/x0x_base/bootstrap.blood`, `apps/app-store/main.blood`):**
  - Classifies installation strictly by binary presence (user bin dir first, then `PATH`) so an
    existing data directory without `x0x` reports `NotInstalled` rather than `NotRunning`.
  - Discovers `api.port` and `api-token` in `x0xd`'s data directory, enforces loopback `127.0.0.1`
    only, sends bare unauthenticated `GET /health` first (and re-verifies bare `/health` before
    each catalog scan) before sending `Authorization: Bearer` to `GET /agent` or store routes.
  - On normal launches, when `x0x` is missing, automatically triggers `bootstrap.auto_install_cancellable`
    once per launch off the UI thread (with Cancel/Retry controls and per-run random staging nonce).
    While release checksums remain `ChecksumPin.UnsetPreAlpha`, it fails closed **before any network
    request** and surfaces the honest pre-alpha notice with no override anywhere.
  - When `x0x` is installed but `x0xd` is stopped (default data dir), attempts `x0x start` once per
    launch off the UI thread with a 20 s start timeout and bounded `/health` + `/agent` poll
    (never leaking or logging the bearer token). If `x0xd` is in a `Trouble` state, it never
    installs over it or starts a second daemon. If `x0xd` stops mid-session, it offers an explicit
    **Start x0xd** button with no silent restart.
- **On-demand `ant` bootstrap (`packages/x0x_base/ant_bootstrap.blood`, `apps/app-store/startup.blood`, `view.blood`):**
  - Passive at startup (`ant --version` probe only; never auto-downloads `ant`).
  - When the user clicks **Download & Verify** on an installable live listing while `ant` is
    missing, displays a one-click **Install ant** confirmation prompt (with Cancel/Retry).
  - Mirrors `bootstrap.blood` with HTTPS-only production fetch and compiled-in SHA-256 pins as
    the sole authenticity gate (`ChecksumPin.UnsetPreAlpha` fails closed before any network call).
- **Live `x0xd` store & WoT client (`packages/x0x_base/stores.blood`, `apps/app-store/live.blood`):**
  - When local `x0xd` is running and has `x0x/app-store/*` stores, reads `GET /stores`,
    `GET /stores/:topic/keys`, `GET /stores/:topic/:key`, `GET /contacts`, and
    `GET /identity/revocations` (strict percent-encoding, canonical `<agent64>/...` key grammar,
    pre-GET trust filtering across all key rows, Tier-1 GET budget capped at 512 with
    `trust_complete = false` on overflow or non-UTF-8 Tier-1 replies, negative-caching of rejected
    `(topic, key, content_hash)` entries, `(topic, key, content_hash)` verification caching,
    `writer.verified` checks, and ML-DSA-65 + `agent_id` verification via `POST /agent/verify`).
  - Transient `/stores` or `/health` scan errors keep the last live catalog and selection visible
    while marking `trust_complete = false` (blocking downloads/installs until the next clean scan).
- **Subjective Web-of-Trust evaluator (`packages/x0x_base/wot.blood`):** no global scores. Counts
  only verified, non-revoked, user-selected trusted contacts, binds strictly to exact
  `(ant_id, sha256)`, deduplicates per contact, excludes `funded_by: "developer"` and developer
  self-votes from auto-apply eligibility, and binds heartbeat freshness per reviewer (<= 24h for
  `good` votes; `scam` and `caution` warnings survive regardless of freshness).
- **Read-only / verified `ant` CLI adapter (`packages/x0x_base/ant.blood`):** enforces the
  `--evm-network` allowlist (`arbitrum-one` in production), scrubs `EVM_*` and wallet env vars,
  downloads into a fresh sibling `.part` file (preserving any pre-existing destination on failure),
  and verifies bounded byte size + constant-time SHA-256 before renaming into place.
- **Manual Download & Verify + Explicit Install Verified (`apps/app-store/actions.blood`, `view.blood`, `main.blood`):**
  - **Download & Verify (PRE-ALPHA):** user-triggered off the UI thread (with guaranteed result
    delivery so full channels never strand the UI in `Working`), pre-read `lstat` regular-file/size
    guard, constant-time SHA-256 check, and pure-Blood archive inspection (`inspect_archive_bytes`).
  - **Install Verified (PRE-ALPHA):** requires a second explicit click after verification, reads
    the verified archive once into memory, re-verifies byte size and SHA-256, extracts into a
    unique-nonce sibling staging dir (`.stage-seq-<seq>-<nonce>`), refuses to clobber an existing
    install, and atomically moves into `<x0x-data-dir>/app-store/installed/<dev_agent_id>/<target>/<app_id>/seq-<seq>`.
    Installed apps are **never auto-launched**.
  - **Fail-closed blocking:** `Scam` listings, incomplete trust data, unsupported hosts, host
    target mismatches (with distinct messages for unsupported host vs target mismatch), and seeded
    pre-alpha toy fixtures are all blocked before spawning `ant`.
- **Untrusted text sanitization (`view.blood`):** every rendered app and status field is passed
  through `x0x_base.text.clean` before drawing.

## What comes in next slices

- **App Store self-upgrade apply:** applying a newly downloaded App Store build (external helper,
  macOS `.dmg`/bundle handling, Windows running-exe swap, and signed self-upgrade release manifest)
  is deferred to a next slice. Today, startup journal recovery and post-render health confirmation
  are wired, and `packages/x0x_base/upgrade.blood` provides the paced staging/swap library.
- **Signed publishing & devnet E2E proof:** `POST /agent/sign` client, developer publish workflow,
  toy fixture, and local `studio1` 3-node + Autonomi devnet E2E harness are next (Slice 4b). The
  `ant` upload command builder remains uninvoked in the UI.
- **Cross-OS sandboxing & app launching:** launching installed apps remains disabled until Slice 5
  ships OS-native sandboxing (`sandbox-exec`, `bwrap`+AppArmor+seccomp, AppContainer/LPAC), a
  durable-token broker, and a typed capability proxy. Public submissions remain held until then.
- **Pinned production checksums & donations/tips:** release SHA-256 pins for `x0x` and `ant`
  remain `ChecksumPin.UnsetPreAlpha` until launch; optional Arbitrum One tips come later.

## Run

Build, package, and smoke-test from the repository root:

```bash
blood check && blood test
scripts/build.sh app-store
scripts/package.sh app-store
scripts/smoke.sh app-store
```

Options: `app-store [data-dir] [--picture file.png]` (or `app-store --help` / `-h`)

- `data-dir` overrides the default `x0xd` data directory.
- `--picture file.png` runs in passive offline mode: renders the window, saves a screenshot, and exits.
- `-h`, `--help` prints the pre-alpha usage text to stdout and exits `0` with no side effects.

## Code

| File | Holds |
|---|---|
| `startup.blood` | CLI option parsing (`--help`, `--picture`, normal), pre-window startup journal recovery, post-render health confirmation, and deterministic `x0x`/`ant` bootstrap state machines |
| `startup_tests.blood` | offline cross-platform tests for recovery ordering, confirmation, once-per-launch guards, Cancel/Retry, and `--picture`/`--help` passivity |
| `manifest.blood` | `AppManifest` v1 parser, 64 KiB cap, strict field/hex validation, Windows reserved name rejection, canonical bare-hex `ant_id`, and host-aware fail-closed `decide_install` / `decide_auto_apply` |
| `manifest_tests.blood` | unit tests for v1 manifest schema, field rules, reserved names, and host-aware target decisions |
| `catalog.blood` | `AppListing` types, canonical bare-hex `ant_id` validation + `"ant::"` display helpers, and seeded pre-alpha fallback toy apps |
| `catalog_tests.blood` | unit tests for seeded fixtures and canonical `ant_id` helpers |
| `live.blood` | live `x0xd` store discovery, pre-GET trust filtering across all key rows, Tier-1 budget + negative cache + non-UTF-8 fail-closed, verification cache, writer + ML-DSA-65 verification, and subjective WoT evaluation |
| `live_tests.blood` | offline and loopback e2e tests for live store loading, junk-key flood resistance, Tier-1 budget/negative cache/non-UTF-8, caching, and WoT evaluation |
| `actions.blood` | off-UI-thread manual Download & Verify (`ant` read-only, pre-read `lstat` guard), explicit single-read Install Verified (namespaced paths, unique staging nonce, no clobber, never auto-launched), Scam/seeded/incomplete-trust/target gates, and pre-alpha pin check |
| `actions_tests.blood` | unit tests for Scam/seeded/incomplete-trust/target blocking, two-developer path isolation, staging nonce isolation, existing-install preservation, and verified download/install flows |
| `view.blood` | pure Blood UI layout, pre-alpha banner, startup recovery banners, `x0xd` + `ant` status bar with Cancel/Retry/Start controls, incomplete-trust warning, sanitized catalog cards, on-demand `ant` confirm box, and action controls |
| `view_tests.blood` | unit tests for status formatting, selection preservation & transient `/stores` preservation, recovery/bootstrap rendering, and seeded/incomplete-trust button hiding |
| `main.blood` | CLI options (`--help`/`-h`, `--picture`), pre-window recovery, fast `x0xd`/`ant` probe worker, `/health`-re-verified cached live-store worker, guaranteed-delivery action worker, off-UI bootstrap worker, and window runner |
| `smoke.py` | runs the packaged app against a fake loopback `x0xd`, verifies bare `/health`, auth on other GET routes, GET-only browse, zero passive state writes, and non-blank PNG output |
