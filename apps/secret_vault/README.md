<p align="center">
  <img src="assets/header.jpg" alt="Secret Vault banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Secret Vault icon" />
</p>

# Zero-Server Secret Vault

End-to-end encrypted family vault and time capsule replicated across owner-enrolled `x0x` devices with zero server trust.

`v0.1.3 · Demo mode · x0x v0.70.0 compatible (live daemon wiring pending)`

## Why it's exciting

Keep recovery checklists, hardware key pointers, and private notes synchronized across your own devices using MLS end-to-end encryption over `x0x`—with zero cloud password managers, zero central servers, and zero federation. Optional `Autonomi` pinning backs up encrypted time-capsule snapshots for full device-loss recovery while daemon communication stays strictly on loopback.

## What's working in v0.1.0

- **Standalone 3-pane demo vault:** Launches a `1200×760` (`Zero-Server Secret Vault`) UI initialized via `Vault.demo()` with 4 enrolled devices (`Studio Mac`, `Travel Air`, `Home Mini`, `Old Phone`) and 6 encrypted entries across `Note`, `Recovery`, and `Key` (`KeyRef`) categories—no live daemon required.
- **MLS & Autonomi summary header:** Reports active devices, trusted devices, total encrypted entries, and `Autonomi`-pinned count alongside the `Demo (offline)` and `MLS · E2EE (demo)` badges.
- **Device trust resolution (`Device.trust` / `Device.trust_badge`):** Classifies enrolled machines into `Trusted · Online`, `Trusted · Offline`, `Unverified` (including missing `machine_id`), or `Revoked` (revocation overrides `verified`).
- **Entry list & detail inspector:** Displays `Autonomi` / `Autonomi Backup` badges, category labels, writer provenance cards (`Writer attribution (x0x.writer ML-DSA-65)` vs `Writer provenance`), entry key IDs, and sanitized body text up to 400 scalars.
- **Verified vault & UI tests (`vault_tests.blood`):** 9 passing tests covering `active_device_count()`, `select()`, `set_filter()`, `clean()`, `ui.Scene` filter clicks, `is_loopback()`, `pinned_count()`, `Device.trust_badge()`, and neutral `"Unknown writer"` provenance.

## Controls & views

- **Category filter pills (`Vault Entries`):** Switch between `All`, `Notes`, `Recovery`, and `Keys` (updates selection to a matching entry automatically when needed).
- **Entry list:** Click any entry card to inspect its contents, `Autonomi Backup` status, and writer provenance in the right-hand detail pane.
- **Enrolled Devices sidebar:** Shows `<active>/<total>` devices, trust badges, and sanitized machine IDs.
- **Keyboard shortcuts:** `Cmd+Q` quits.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://`, `https://`, `ws://`, or `wss://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting remote hosts, `@` credentials, control bytes, and invalid ports.
- **Untrusted text sanitization (`clean` / `clean_to`):** Strips ASCII/C1 control characters and Unicode bidirectional/zero-width overrides, trims whitespace, and caps display labels at `CLEAN_MAX = 48` scalars (and inspected entry bodies at `400` scalars via `clean_to(e.body, 400)`).
- **Neutral writer provenance (`writer_provenance_label` / `UNKNOWN_WRITER`):** `.Verified` entries render sanitized writer attribution (or `"Unknown writer"` if blank), while `.Unverified`, `.Unsigned`, and `.Invalid` entries render identically as `"Unknown writer"`.
- **Fictional demo data:** `Vault.demo()` contains only invented device names, truncated machine IDs, and synthetic sample entries—no real keys or secrets, and all demo items default to `Unverified` / `verified: false` until live daemon verification is wired.

## Build, test & release

Run from the repository root:

```bash
blood check apps/secret_vault
blood test apps/secret_vault
```

Build and package for your platform (produces `dist/secret_vault` and `dist/Secret Vault.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh secret_vault
scripts/package.sh secret_vault
```

Future release tag: `secret_vault-v0.1.0`.
