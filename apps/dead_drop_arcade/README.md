<p align="center">
  <img src="assets/header.jpg" alt="Dead-Drop Arcade banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Dead-Drop Arcade icon" />
</p>

# Dead-Drop Arcade

Serverless peer-to-peer signed chess over `x0x` — no accounts, no matchmaking servers, and no remote backend.

`v0.1.3 · Demo mode (not sent) · x0x v0.70.0 available`

## Why it's exciting

Play turn-based chess directly across peers with zero matchmaking servers, zero federation, and zero user accounts. Moves are structured for post-quantum `ML-DSA-65` cryptographic signing over `x0x` (with optional `Autonomi` archive support for tamper-evident game logs), talking solely to your local `x0xd` daemon over loopback.

## What's working in v0.1.0

- **Standard 8×8 chess board:** Opens a `980×720` (`Dead-Drop Arcade — Signed Chess`) window initialized via `Game.new()` with 64 squares (`a8` = `0` to `h1` = `63`), algebraic coordinate labels, Unicode pieces, and White to move.
- **Turn alternation, captures & clock:** Supports tap-to-select/move (`Game.tap()`), automatic side alternation (`Side.other()`), capture counters (`white_captures`, `black_captures`, `capture_count()`), and a 500 ms tick-driven turn clock (`Turn m:ss`).
- **Demo header & move log:** Displays the `Demo · Local Hotseat` header pill and a scrollable `Move Log` (`1. W e2 → e4`) with `Local (not sent)` or `"Unknown writer"` attribution pills (never `"Verified"` until live cryptographic verification is wired), backed by `format_signed_move()` for signed move envelopes.
- **Verified chess & UI tests (`chess_tests.blood`):** 8 passing tests covering initial 64-square state, piece selection and turn alternation, `reset()`, `ui.Scene` tap and reset flows, `clean()`, `is_loopback()`, `format_signed_move()`, and capture/writer tracking.

## Controls & views

- **Chessboard (`8×8`):** Tap a piece matching the active turn (`White` or `Black`) to select it, tap another piece of your color to switch selection, tap the selected square again to deselect, or tap a target square to move.
- **Sidebar:** Shows active turn indicator, turn clock (`Turn m:ss`), selection prompt (`Selected: <coord>` or `Tap a <Side> piece to select`), capture totals (`Captures: W <n> · B <n>`), scrollable `Move Log` with attribution badges, and `Reset` button.
- **Header badge:** `Signed Mode · ML-DSA-65`.
- **Keyboard shortcuts:** `Esc` clears current square selection; `Cmd+Q` quits.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting `https://`, remote hosts, `@` credentials, and invalid ports.
- **Move & writer sanitization (`clean` / `clean_to`):** Strips ASCII/C1 control characters and Unicode bidirectional/zero-width overrides, trims whitespace, and caps strings at `CLEAN_MAX = 64` scalars before storing or rendering moves and writer attribution.
- **Neutral writer provenance:** `format_signed_move()` falls back to `"Unknown writer"` when writer attribution is empty after sanitization, and `Move Log` entries without a non-empty `move_writer(i)` render neutrally as `"Unknown writer"` (local taps record `"Local"`).
- **Fictional demo data:** Starts from a clean standard board (`Game.new()`) with no embedded peer identities or real match history.

## Build, test & release

Run from the repository root:

```bash
blood check apps/dead_drop_arcade
blood test apps/dead_drop_arcade
```

Build and package for your platform (produces `dist/dead_drop_arcade` and `dist/Dead-Drop Arcade.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh dead_drop_arcade
scripts/package.sh dead_drop_arcade
```

Future release tag: `dead_drop_arcade-v0.1.0`.
