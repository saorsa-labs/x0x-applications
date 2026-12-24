# x0x App Store

> **PRE-ALPHA / PRE-LAUNCH TEST**
>
> This package is an early scaffold of the x0x App Store desktop client written in Blood.
> It is seeded with invented first-party toy app fixtures only. There are **no real uploads,
> no real downloads or installs, and no active payments** in this pre-alpha build.

## What this pre-alpha build shows

- **Local `x0xd` status (read-only GET):** discovers `api.port` and `api-token` in `x0xd`'s data
  directory, enforces loopback `127.0.0.1` only, and probes `GET /health` and authenticated
  `GET /agent` via `packages/x0x_base`. If `x0x` is not installed, it displays the bootstrapper
  stub status (`x0x not installed: auto-install will run here (pre-alpha stub)`).
- **App Store auto-upgrade stub:** displays the pre-alpha self-update stub notice
  (`App Store updates: auto-upgrade will run here (pre-alpha stub)`), reflecting the repository
  rule that every app must implement safe verified auto-upgrade and auto-install `x0x`/`x0xd`
  on startup if missing.
- **Seeded catalog:** 3 invented first-party toy apps with synthetic 64-hex `ant::` content
  addresses, version lineage sequence numbers, `"Free"` pricing, and Web-of-Trust reviewer badges
  (`2 friends say good`, `unranked (new version)`, `1 friend flagged scam`).
- **Publish (developer) stub:** displays the pre-alpha proof-of-concept stub notice and the
  on-demand `ant` bootstrapper stub.
- **Donations stub:** placeholder for optional tips coming in a later release.

## Launch scope & safety notes

- **Public submissions are held until sandboxing is ready.** Only first-party apps and synthetic
  fixtures appear during pre-alpha testing.
- **No real uploads:** the developer publish panel is a static UI stub and never mutates state or
  uploads files.
- **AppManifest v1 (fail-closed target rule):** parses the canonical 11-field v1 manifest with
  unknown fields denied (`@std.Json(deny_unknown_fields)`), enforces a 64 KiB size cap, requires
  mandatory `(ant_id, sha256, byte_size)` (normalising an optional `ant::` prefix on `ant_id` to
  64 lowercase hex characters), and accepts only `"macos-aarch64"`, `"linux-x86_64"`, and
  `"windows-x86_64"`. Every other target — including `"wasm-web"`, which is **reserved for
  v1.1** — is refused for both install and auto-apply.
- **Payments & donations later:** optional tips and developer settlement target **Arbitrum One**
  in a future release; no wallet or payment flow is wired in pre-alpha.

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
| `manifest.blood` | `AppManifest` v1 parser, 64 KiB cap, 64-hex validation, and fail-closed `TargetDecision` (`wasm-web` reserved for v1.1) |
| `manifest_tests.blood` | unit tests for v1 manifest schema, hex/size/JSON validation, and fail-closed target decisions |
| `catalog.blood` | seeded pre-alpha toy apps and `ant::` ID helpers |
| `view.blood` | pure Blood UI layout, pre-alpha banner, status bar, catalog cards, and stub panels |
| `main.blood` | CLI options (`--help`/`-h`), read-only background `x0xd` poller, and window runner |
| `smoke.py` | runs the packaged app against a fake loopback `x0xd` and verifies GET-only + PNG output |
