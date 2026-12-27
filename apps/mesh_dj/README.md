<p align="center">
  <img src="assets/header.jpg" alt="Mesh DJ banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Mesh DJ icon" />
</p>

# Mesh DJ

Synchronized peer-to-peer listening rooms on `x0x` where friends hear the same track and vote on what plays next.

`v0.1.3 · Demo mode · x0x v0.70.0 compatible (live daemon wiring pending)`

## Why it's exciting

Run shared listening rooms with zero central streaming servers, zero federation, and zero subscription lock-in. Queue votes and playback clocks converge directly across peers using `x0x` CRDTs (with optional `Autonomi` backing for shared audio pointers), while all daemon requests stay strictly on local loopback.

## What's working in v0.1.0

- **Standalone demo room:** Launches a `920×680` (`Mesh DJ`) dark window seeded via `Room.demo()` with 4 tracks, active playback (`playing: true`, `elapsed_s: 64`), `peers: 5`, and `drift_ms: -4`—no live daemon required.
- **Now-playing card & waveform canvas:** Displays the active track title, artist, playback state (`NOW PLAYING • DEMO PLAYBACK` / `NOW PLAYING • PAUSED`), `m:ss / m:ss` clock, and a 48-bar `ui.canvas` waveform visualizer driven by 250 ms ticks.
- **Sync status pill:** Formats connected peer count and CRDT clock drift via `format_drift()` (`In sync`, `+<n> ms`, or `<n> ms`).
- **Vote-sorted CRDT queue:** Lists ranked tracks (`#1`, `#2`, …) with durations and vote counts, re-sorting highest votes first (`sort_queue()`) on every upvote and supporting new track additions via `add_track()` / `add_demo_track()`.
- **Verified room & UI tests (`room_tests.blood`):** 8 passing tests covering `toggle_play()`, `upvote()` + `sort_queue()`, `next_track()`, `ui.Scene` play/upvote/`+ Demo Track` clicks, `clean()`, `is_loopback()`, `add_track()` validation, and `format_drift()`.

## Controls & views

- **Now-playing controls:** `Play` / `Pause` button (or `Space`), `Skip` button (`next_track()`, advances to the next track and resets `elapsed_s` to `0`).
- **Queue header (`CRDT Queue`):** `+ Demo Track` button appends the next cycling sample track (`Loopback Pulse`, `Gossip Static`, `QUIC Handshake`, `CRDT Resonance`).
- **Queue rows:** Click any track row or its `+1` button to upvote and reorder highest votes first.
- **Header sync pill:** `Demo · Simulated Sync (<drift>)`.
- **Keyboard shortcuts:** `Space` toggles play/pause; `Cmd+Q` quits.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting `https://`, remote hosts, `@` credentials, and invalid ports.
- **Metadata sanitization (`clean` / `clean_to`):** Strips ASCII/C1 control characters and Unicode bidirectional/zero-width overrides, trims whitespace, and caps titles/artists at `CLEAN_MAX = 64` scalars; `add_track()` rejects empty cleaned titles and falls back to `"Unknown artist"` when artist text is blank.
- **Neutral provenance posture:** Queue items display sanitized track metadata without trusting unauthenticated sender labels (live `x0x v0.70.0` peer queue updates apply neutral `"Unknown writer"` provenance when unverified).
- **Fictional demo data:** `Room.demo()` and `add_demo_track()` contain only invented track and collective names.

## Build, test & release

Run from the repository root:

```bash
blood check apps/mesh_dj
blood test apps/mesh_dj
```

Build and package for your platform (produces `dist/mesh_dj` and `dist/Mesh DJ.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh mesh_dj
scripts/package.sh mesh_dj
```

Future release tag: `mesh_dj-v0.1.0`.
