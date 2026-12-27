<p align="center">
  <img src="assets/header.jpg" alt="Swarm Studio banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Swarm Studio icon" />
</p>

# Swarm Studio

Offline-first zero-server collaborative vector whiteboard built with Blood over `x0x`.

`v0.1.3 · Demo mode (not sent) · x0x v0.70.0 available`

## Why it's exciting

Collaborate on architecture diagrams and shared sketches with zero central canvas servers, zero federation, and zero account walls. Vector strokes render at native GPU speed via Blood `ui.canvas`, while `x0x` peer-to-peer CRDT gossip and A10 storm-control bounds (`32 KiB` per element, `400 ms` debounce) keep multi-peer synchronization fast and resilient.

## What's working in v0.1.0

- **Standalone starter canvas:** Launches an `1180×760` (`Swarm Studio`) dark vector whiteboard initialized by `view.starter()` / `Board.sample()` with an 8-element `x0x` swarm diagram (`Agent A`, `Coordinator`, `Agent B`, `x0x Gossip Mesh`, arrows, and divider line) in `Synced` state.
- **Chunked vector rendering:** Draws an adaptive dot grid (`GRID_SPACING = 40.0`, `DOTS_PER_CANVAS = 200`) and committed shapes (`SHAPES_PER_CANVAS = 48`) across `Box`, `Arrow`, and `Line` primitives, plus a live translucent drag preview (`alpha = 0.72`).
- **History & viewport controls:** Maintains `undo_stack` for `Undo` / `Redo`, supports `Clear`, and clamps zoom between `ZOOM_MIN = 0.25` and `ZOOM_MAX = 4.0` with a live zoom percentage readout.
- **A10 storm-control enforcement:** `add_shape_checked()` and `fits_element_cap()` enforce `MAX_ELEMENT_BYTES = 32768` (`32 KiB`) per element, and `advance_debounce()` models the `DEBOUNCE_MS = 400` (`400 ms`) window before transitioning `Dirty` → `Synced`.
- **Verified board & UI tests (`board_tests.blood`):** 8 passing tests covering shape creation, undo/redo, clear, view reset, label sanitization, `is_loopback()`, A10 `32 KiB` / `400 ms` limits, and `ui.Scene` rendering.

## Controls & views

- **Drawing tools:** `Box` (`1`), `Arrow` (`2`), and `Line` (`3`) — choose a tool and drag on the canvas (`|w| >= 4.0` or `|h| >= 4.0` commits the shape).
- **History:** `Undo` (`Cmd+Z`), `Redo` (`Cmd+Shift+Z`), `Clear`.
- **Viewport:** `Zoom +` (`=`), `Zoom -` (`-`), `Reset` (`0`), alongside the live `<pct>%` readout.
- **Status badge:** Toolbar pill displays `Synced · <n> elements` or `Dirty · <n> elements`; click it or press `Cmd+S` to mark synced.
- **Quit:** `Cmd+Q`.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://` or `https://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting remote hosts, `@` userinfo, control/whitespace characters, and invalid ports so daemon tokens never leave the machine.
- **Node label sanitization (`clean` / `clean_to` / `Shape.clean_label`):** Strips ASCII/C1 control characters and Unicode bidirectional/zero-width overrides, trims whitespace, and caps labels at `CLEAN_MAX = 48` scalars before storage or canvas rendering.
- **Bounded elements & neutral provenance:** Enforces `MAX_ELEMENT_BYTES = 32768` and `DEBOUNCE_MS = 400` against oversized or bursty updates; local shapes carry no unverified writer claims (and live `x0x v0.70.0` peer sync applies the neutral `"Unknown writer"` fallback when unverified).
- **Fictional demo data:** `Board.sample()` contains only a generic invented `"Agent A"` / `"Coordinator"` / `"Agent B"` / `"x0x Gossip Mesh"` starter diagram.

## Build, test & release

Run from the repository root:

```bash
blood check apps/swarm_studio
blood test apps/swarm_studio
```

Build and package for your platform (produces `dist/swarm_studio` and `dist/Swarm Studio.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh swarm_studio
scripts/package.sh swarm_studio
```

Future release tag: `swarm_studio-v0.1.0`.
