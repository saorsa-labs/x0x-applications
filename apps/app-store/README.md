# x0x App Store

> **PRE-ALPHA / PRE-LAUNCH TEST**
>
> This package is an early desktop client for the decentralized x0x App Store written in Blood.
> It connects read-only to a local `x0xd` daemon for catalog discovery and Web-of-Trust reads,
> checks local `ant` CLI availability, and supports explicit user-triggered **Download & Verify**
> and **Install Verified** actions for live store listings (with a fallback catalog of 3 invented
> first-party toy apps when no live listings are present). There are **no automatic downloads,
> no automatic installs, no auto-launched apps, no automatic uploads, and no active payments** in
> this pre-alpha build.

## What is live

- **Hardened local `x0xd` probe (`packages/x0x_base/daemon.blood`):** discovers `api.port` and
  `api-token` in `x0xd`'s data directory, enforces loopback `127.0.0.1` only, sends bare
  unauthenticated `GET /health` first and confirms the reply looks like a real `x0xd` health
  response before sending `Authorization: Bearer` to `GET /agent` or any other endpoint.
- **Live `x0xd` store & WoT client (`packages/x0x_base/stores.blood`, `apps/app-store/live.blood`):**
  when local `x0xd` is running and has `x0x/app-store/*` stores, reads `GET /stores`,
  `GET /stores/:topic/keys`, `GET /stores/:topic/:key`, `GET /contacts`, and
  `GET /identity/revocations` (with strict percent-encoding, canonical `<agent64>/...` key
  grammar, pre-GET trust filtering across all key rows, `(topic, key, content_hash)` caching,
  `writer.verified` checks, and ML-DSA-65 + `agent_id` verification via `POST /agent/verify` on
  signed envelopes).
- **Subjective Web-of-Trust evaluator (`packages/x0x_base/wot.blood`):** no global scores. Counts
  only verified, non-revoked, user-selected trusted contacts, binds strictly to exact
  `(ant_id, sha256)`, deduplicates per contact, excludes `funded_by: "developer"` and developer
  self-votes from auto-apply eligibility, and binds heartbeat freshness per reviewer so a `good`
  vote counts (and can qualify for `Trusted` / auto-apply) only when that attester's own heartbeat
  is present and <=24h fresh (while `scam` and `caution` warnings still count regardless of
  freshness, and incomplete scans or failed revocation/contact reads fail closed).
- **Read-only / verified `ant` CLI adapter (`packages/x0x_base/ant.blood`):** probes
  `ant --version` (shown live in the status bar alongside `x0xd`), enforces the `--evm-network`
  allowlist (`arbitrum-one`, or `local` only in explicit devnet mode), scrubs `EVM_*` and wallet
  env vars from spawned children, parses `ant file cost <path> --merkle --json`, downloads into a
  fresh sibling `.part` temporary file (preserving any pre-existing destination on failure), and
  verifies bounded byte size + constant-time SHA-256 against the signed `AppManifest` before
  renaming into place.
- **Manual Download & Verify + Explicit Install Verified (`apps/app-store/actions.blood`, `view.blood`, `main.blood`):**
  - **Download & Verify (PRE-ALPHA):** user-triggered off the UI thread via read-only
    `ant --evm-network arbitrum-one file download` (scrubbed env, zero payment), verifying exact
    byte size, constant-time SHA-256, and pure-Blood archive safety (`inspect_archive_bytes`).
    Verified archives land at:
    `<x0x-data-dir>/app-store/downloads/<dev_agent_id>/<target>/<app_id>-seq<seq>.archive`.
  - **Install Verified (PRE-ALPHA):** requires a second explicit click after verification, reads
    the verified archive once into memory, re-verifies exact byte size and constant-time SHA-256
    on that buffer, extracts in pure Blood into sibling staging, refuses to clobber an existing
    install, and atomically moves into:
    `<x0x-data-dir>/app-store/installed/<dev_agent_id>/<target>/<app_id>/seq-<seq>`.
    Installed apps are **never auto-launched**.
  - **Fail-closed blocking:** listings flagged `Scam` by a trusted reviewer are always blocked
    from download and install; when live trust data is incomplete (`trust_complete == false`), the
    UI displays a global `TRUST DATA INCOMPLETE` warning and blocks downloads/installs; listings
    whose target does not match the running host target are refused; seeded pre-alpha toy fixtures
    (`source != .LiveStore`) are never downloadable and have no download/install buttons.
- **Hardened AppManifest v1, archive, and upgrade gates:**
  - `manifest.blood`: 11-field schema with `@std.Json(deny_unknown_fields)`, 64 KiB cap, strict
    64-lowercase-hex `dev_agent_id`/`ant_id`/`sha256` (canonical bare hex in data; `"ant::"`
    added only on display), bounded safe `app_id` (rejecting Windows reserved device names) and
    `version`, host-aware `decide_install` and `decide_auto_apply` (`wasm-web` refused as reserved
    for v1.1).
  - `archive.blood`: pure-Blood two-pass USTAR `.tar.gz` and `.zip` validator/extractor (no
    system `tar`/`unzip` shell-outs) with fail-closed entry count / per-entry / total uncompressed
    byte caps, checked addition, case-insensitive collision detection, Windows reserved device
    name checks (`CON`..`LPT9`, `CONIN$`, `CONOUT$`), trailing dot/space checks, symlink/special/
    mode-bit refusals, and `CreateNew` extraction.
  - `upgrade.blood`: monotonic sequence, expiry, 64-hex digest, per-reviewer heartbeat freshness
    (<= 24h), two-phase persisted journal (`prepared` -> `pending_health`), sibling atomic swap,
    and caller-validated startup recovery.
- **Untrusted text sanitization (`view.blood`):** every rendered app and status field is passed
  through `x0x_base.text.clean` before drawing.
- **Seeded pre-alpha fallback:** when `x0xd` is not running or has no live listings, displays the
  3 invented first-party toy apps with `PRE-ALPHA / PRE-LAUNCH TEST` labelling (non-downloadable).

## What is library-only or still stubbed

- **`x0x` / `x0xd` auto-install (`packages/x0x_base/bootstrap.blood`):** `bootstrap.auto_install`
  implements the full HTTPS-only, pure-Blood archive + `x0x --verify-release-manifest` runtime
  pipeline (failing closed on `ChecksumPin.UnsetPreAlpha` before any network request), but it is
  **library-only and not yet wired into app startup**. The UI `Check Updates / x0x (PRE-ALPHA)`
  button and status bar report the pre-alpha pin state honestly (`x0x not installed: auto-install
  will run here (pre-alpha stub)`).
- **App Store self-upgrade (`packages/x0x_base/upgrade.blood`):** `stage_archive`,
  `apply_staged_with_health`, and `recover_startup_journal` are **library-only and not yet wired
  into app startup**. The UI shows the pre-alpha notice (`App Store updates: pre-alpha (no signed
  self-upgrade pinned)`).
- **Signed store publishing (`packages/x0x_base/stores.blood`):** `put_signed_envelope` is
  **library-only and not wired into the UI** (the UI remains read-only against `x0xd` stores).
  The `ant` upload command builder is explicitly gated on user confirmation and never called in
  the UI. Public submissions remain held until app sandboxing lands.
- **Donations / tips:** optional tips targeting Arbitrum One are deferred to a later release; no
  wallet or payment flow is active in pre-alpha.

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
- `--picture file.png` renders the window, saves a screenshot after the first draw, and exits.
- `-h`, `--help` prints the pre-alpha usage text to stdout and exits `0` without opening a window.

## Code

| File | Holds |
|---|---|
| `manifest.blood` | `AppManifest` v1 parser, 64 KiB cap, strict field/hex validation, Windows reserved name rejection, canonical bare-hex `ant_id`, and host-aware fail-closed `decide_install` / `decide_auto_apply` |
| `manifest_tests.blood` | unit tests for v1 manifest schema, field rules, reserved names, and host-aware target decisions |
| `catalog.blood` | `AppListing` types, canonical bare-hex `ant_id` validation + `"ant::"` display helpers, and seeded pre-alpha fallback toy apps |
| `catalog_tests.blood` | unit tests for seeded fixtures and canonical `ant_id` helpers |
| `live.blood` | live `x0xd` store discovery, pre-GET trust filtering across all key rows, verification cache, writer + ML-DSA-65 verification, and subjective WoT evaluation |
| `live_tests.blood` | offline and loopback e2e tests for live store loading, junk-key flood resistance, caching, unverified-entry rejection, and WoT evaluation |
| `actions.blood` | off-UI-thread manual Download & Verify (`ant` read-only), explicit single-read Install Verified (namespaced paths, no clobber, never auto-launched), Scam/seeded/incomplete-trust/target gates, and pre-alpha pin check |
| `actions_tests.blood` | unit tests for Scam/seeded/incomplete-trust/target blocking, two-developer path isolation, existing-install preservation, and verified download/install flows |
| `view.blood` | pure Blood UI layout, pre-alpha banner, `x0xd` + `ant` status bar, incomplete-trust warning, sanitized catalog cards, action controls, and stub panels |
| `view_tests.blood` | unit tests for status formatting, selection preservation across catalog updates, seeded/incomplete-trust button hiding, and UI rendering |
| `main.blood` | CLI options (`--help`/`-h`), fast `x0xd`/`ant` probe worker, cached live-store worker, off-UI action worker, and window runner |
| `smoke.py` | runs the packaged app against a fake loopback `x0xd`, verifies bare `/health`, auth on other GET routes, GET-only browse, and non-blank PNG output |
