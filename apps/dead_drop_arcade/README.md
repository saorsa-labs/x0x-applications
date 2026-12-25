# Dead-Drop Arcade

Serverless peer-to-peer signed chess over `x0x` — no accounts, no matchmaking servers, and no remote backend.

- **Zero-server guarantees:** `is_loopback` restricts `x0xd` HTTP endpoints to local loopback addresses (`127.0.0.1`, `localhost`, `[::1]`), `clean` strips control and bidirectional override characters, and `format_signed_move` pairs each move with `Verified` or neutral `Unknown writer` attribution.
- **Signed Chess (M1):** 8x8 interactive chess board, tap-to-select/move, turn alternation, piece-capture counter, turn clock, move log with attribution badges, `Esc` to clear selection, `Reset`, and `Cmd+Q` to quit.
- **Signed-mode badge:** indicates local ML-DSA-65 move-proof readiness for `x0x` peer sync.

Run checks from the repository root with:
- `blood check apps/dead_drop_arcade`
- `blood test apps/dead_drop_arcade -k x0x_dead_drop_arcade`
