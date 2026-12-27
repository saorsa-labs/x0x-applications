<p align="center">
  <img src="assets/header.jpg" alt="Citizen Press banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Citizen Press icon" />
</p>

# Verifiable Citizen Press

Zero-server, censorship-resistant micro-publishing feed with `ML-DSA-65` author provenance and optional `Autonomi` pinning.

`v0.1.3 · Demo mode · x0x v0.70.0 compatible (live daemon wiring pending)`

## Why it's exciting

Publish and verify civic dispatches without central platforms, algorithmic feeds, or federated gatekeepers. Updates travel peer-to-peer over `x0x` with post-quantum `ML-DSA-65` author signatures, explicit revision pills, local-only muting, and optional `Autonomi` archival pinning so verified reporting stays durable and independently checkable.

## What's working in v0.1.0

- **Standalone demo feed:** Launches an `1120×760` (`Verifiable Citizen Press`) dark reader window seeded via `Feed.demo()` with 4 sample dispatches (`Elena Vance`, `Field Relay 07`, `Tariq Al-Mansoor`, and muted `Mirror Bot West`)—no live daemon required.
- **Live stream header & stats (`Feed.stats`):** Displays visible vs total dispatches (`Showing <shown> of <total> signed dispatches · local curation`) plus live `Total · Verified · Muted · Autonomi pinned` counts.
- **Provenance, revisions & pinning badges:** Each post card renders author name, short agent ID, signature status (`Verified Owner · ML-DSA-65` or `"Unknown writer"`), revision badge (`v1`, `v2`, `v3`), and `Autonomi pinned` pill when archived.
- **Draft builder (`Feed.append_signed_draft`):** Sanitizes `author`, `agent_short`, `title`, and `body` with `clean()`, rejects drafts with empty cleaned titles or bodies, and appends revision-1 `.Unsigned` local drafts (`signed: false`, `local_draft: true`) until live daemon signing/send is wired.
- **Verified feed & UI tests (`feed_tests.blood`):** 9 passing tests covering `toggle_mute()`, `toggle_verified_only()`, `visible_count()`, `clean()`, `ui.Scene` filter and mute interactions, `is_loopback()`, neutral `"Unknown writer"` provenance, `append_signed_draft()`, and `stats()`.

## Controls & views

- **Header filter pills:** `All`, `Verified only` (shows only `.VerifiedOwner` dispatches), and `Show muted` / `Hide muted` toggle.
- **Per-post curation:** Click `Mute` / `Unmute` on any post card to hide or restore that dispatch locally without affecting peers.
- **Keyboard shortcuts:** `Cmd+Q` quits.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://`, `https://`, `ws://`, or `wss://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting remote hosts, `@` credentials, control bytes, and invalid ports.
- **Untrusted text sanitization (`clean` / `clean_to`):** Strips ASCII/C1 control characters and Unicode bidirectional/zero-width overrides, trims whitespace, and caps titles, bodies, and author metadata at `CLEAN_MAX = 240` scalars before rendering or appending drafts.
- **Neutral writer provenance (`AuthorTier.label` / `UNKNOWN_WRITER`):** `.VerifiedOwner` displays `"Verified Owner · ML-DSA-65"`, while `.Unverified`, `.Unsigned`, and `.Invalid` all render identically as `"Unknown writer"`.
- **Fictional demo data:** `Feed.demo()` uses invented authors, short agent IDs, and civic dispatches marked `.Unverified` / `signed: false` (`demo (not sent)`); no real network data is bundled.

## Build, test & release

Run from the repository root:

```bash
blood check apps/citizen_press
blood test apps/citizen_press
```

Build and package for your platform (produces `dist/citizen_press` and `dist/Verifiable Citizen Press.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh citizen_press
scripts/package.sh citizen_press
```

Future release tag: `citizen_press-v0.1.0`.
