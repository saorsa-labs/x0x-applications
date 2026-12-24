# x0x App Store

> **PRE-ALPHA / PRE-LAUNCH TEST**
>
> This package is an early desktop client for the decentralized x0x App Store written in Blood.
> It connects read-only to a local `x0xd` daemon and checks local `ant` CLI availability, with a
> fallback catalog of 3 invented first-party toy apps when no live listings are present. There
> are **no automatic downloads, no automatic installs, no automatic uploads, and no active
> payments** in this pre-alpha build.

## What is live

- **Hardened local `x0xd` probe (`packages/x0x_base/daemon.blood`):** discovers `api.port` and
  `api-token` in `x0xd`'s data directory, enforces loopback `127.0.0.1` only, sends bare
  unauthenticated `GET /health` first and confirms the reply looks like a real `x0xd` health
  response before sending `Authorization: Bearer` to `GET /agent` or any other endpoint.
- **Live `x0xd` store & WoT client (`packages/x0x_base/stores.blood`, `apps/app-store/live.blood`):**
  when local `x0xd` is running and has `x0x/app-store/*` stores, reads `GET /stores`,
  `GET /stores/:topic/keys`, `GET /stores/:topic/:key`, `GET /contacts`, and
  `GET /identity/revocations` (with strict percent-encoding, `writer.verified` checks, and
  ML-DSA-65 + `agent_id` verification via `POST /agent/verify` on signed envelopes).
- **Subjective Web-of-Trust evaluator (`packages/x0x_base/wot.blood`):** no global scores. Counts
  only verified, non-revoked, user-selected trusted contacts, binds strictly to exact
  `(ant_id, sha256)`, deduplicates per contact, excludes `funded_by: "developer"` and developer
  self-votes from auto-apply eligibility, and binds heartbeat freshness per reviewer so a `good`
  vote counts (and can qualify for `Trusted` / auto-apply) only when that attester's own heartbeat
  is present and <=24h fresh (while `scam` and `caution` warnings still count regardless of
  freshness, and incomplete scans or failed revocation reads fail closed).
- **Read-only / verified `ant` CLI adapter (`packages/x0x_base/ant.blood`):** probes
  `ant --version` (shown live in the status bar alongside `x0xd`), enforces the `--evm-network`
  allowlist (`arbitrum-one`, or `local` only in explicit devnet mode), scrubs `EVM_*` and wallet
  env vars from spawned children, parses `ant file cost <path> --merkle --json`, and verifies
  downloaded file byte size + SHA-256 against the signed `AppManifest`.
- **Hardened AppManifest v1, archive, and upgrade gates:**
  - `manifest.blood`: 11-field schema with `@std.Json(deny_unknown_fields)`, 64 KiB cap, strict
    64-lowercase-hex `dev_agent_id`/`ant_id`/`sha256` (canonical bare hex in data; `"ant::"`
    added only on display), bounded safe `app_id` and `version`, host-aware `decide_install` and
    `decide_auto_apply` (`wasm-web` refused as reserved for v1.1).
  - `archive.blood`: fail-closed entry count / per-entry / total uncompressed byte caps with
    checked addition, case-insensitive collision detection, Windows reserved device name checks,
    trailing dot/space checks, symlink/special/mode-bit refusals.
  - `upgrade.blood`: monotonic sequence, expiry, 64-hex digest, and reviewer heartbeat freshness
    (<= 24h) enforced inside both `stage` and `apply`.
- **Untrusted text sanitization (`view.blood`):** every rendered app and status field is passed
  through `x0x_base.text.clean` before drawing.
- **Seeded pre-alpha fallback:** when `x0xd` is not running or has no live listings, displays the
  3 invented first-party toy apps with `PRE-ALPHA / PRE-LAUNCH TEST` labelling.

## What is still stubbed

- **`x0x` / `x0xd` runtime auto-install:** `packages/x0x_base/bootstrap.blood` models the release
  plan and SHA-256/archive verification primitives, while the UI displays the pre-alpha stub
  status (`x0x not installed: auto-install will run here (pre-alpha stub)`). Runtime HTTPS
  download/extraction/install is not yet wired.
- **App Store runtime self-upgrade:** `packages/x0x_base/upgrade.blood` enforces monotonicity,
  expiry, digest, and reviewer freshness in `stage` and `apply`, while the UI shows the pre-alpha
  stub notice (`App Store updates: auto-upgrade will run here (pre-alpha stub)`).
- **Interactive app install & developer publish:** install buttons are manual pre-alpha stubs
  (no automatic downloads or installs); the `ant` upload command builder is explicitly gated on
  user confirmation and never called in the UI. Public submissions remain held until app
  sandboxing lands.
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
| `manifest.blood` | `AppManifest` v1 parser, 64 KiB cap, strict field/hex validation, canonical bare-hex `ant_id`, and host-aware fail-closed `decide_install` / `decide_auto_apply` |
| `manifest_tests.blood` | unit tests for v1 manifest schema, field rules, and host-aware target decisions |
| `catalog.blood` | `AppListing` types, canonical bare-hex `ant_id` validation + `"ant::"` display helpers, and seeded pre-alpha fallback toy apps |
| `live.blood` | live `x0xd` store discovery, writer + ML-DSA-65 verification, and subjective WoT evaluation |
| `live_tests.blood` | offline unit tests for live store loading, unverified-entry rejection, and WoT evaluation |
| `view.blood` | pure Blood UI layout, pre-alpha banner, `x0xd` + `ant` status bar, sanitized catalog cards, and stub panels |
| `main.blood` | CLI options (`--help`/`-h`), background `x0xd` + `ant` + live-store poller, and window runner |
| `smoke.py` | runs the packaged app against a fake loopback `x0xd`, verifies bare `/health`, auth on other GET routes, GET-only browse, and non-blank PNG output |
