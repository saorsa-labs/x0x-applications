# Swarm Studio

Offline-first zero-server collaborative vector whiteboard built with Blood `ui.canvas` and `ui.app.Runner` over `x0x`.

## Zero-Server Guarantees

- **No central server:** syncs peer-to-peer through a local `x0xd` daemon only; `is_loopback()` restricts daemon URLs to `127.0.0.1`, `localhost`, or `[::1]` so tokens never leave the machine.
- **Node label sanitization:** `clean()` strips control and bidirectional override characters and caps length before drawing canvas labels.
- **A10 storm-control bounds:** enforces a `32 KiB` per-element cap (`MAX_ELEMENT_BYTES = 32768`) and a `400ms` debounce window (`DEBOUNCE_MS = 400`) before broadcasting edits.

## Controls & Features

- **Status badge:** toolbar pill shows `Synced` / `Dirty` state and total element count (click or press `Cmd+S` to mark synced).
- **Tools:** `Box`, `Arrow`, and `Line` (click toolbar buttons or press `1`, `2`, `3`, then drag on the canvas).
- **History & View:** `Undo`, `Redo`, `Clear`, `Zoom +`, `Zoom -`, and `Reset` (`Cmd+Z`, `Cmd+Shift+Z`, `=`, `-`, `0`).
- **Check:** `blood check apps/swarm_studio`
- **Test:** `blood test -k x0x_swarm_studio`
- **Run:** `blood run x0x_swarm_studio.main`
