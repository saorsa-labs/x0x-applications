# Dead-Drop Arcade

**Serverless peer-to-peer multiplayer games with no accounts, no matchmaking servers, and cryptographically signed moves.**

## Why It's Exciting
Modern multiplayer games die the day the company shuts down the lobby server. In Dead-Drop Arcade, every player *is* a node: invite a friend with a single `x0x` link or join a public game space, play straight over encrypted QUIC, and save tamper-proof signed match replays forever.

## First Two Games
1. **Signed Chess** *(v0.1 — ideal first build)*
   - Every move is signed by the player's **ML-DSA-65** identity (`POST /agent/sign`).
   - Turn history replicates in an `x0x` group KV store so async games work even when both players are never online at the same time.
   - Export signed PGN + replay hashes optionally to **Autonomi** for permanent tournament records.
2. **Light Cycles** *(v0.2 — real-time showcase)*
   - Two-player neon arena running on Blood `ui.canvas` over direct `x0x` QUIC connections (`POST /direct/send` / `/direct/events`).
   - Displays live RTT and direct/relayed path quality right in the corner.

## `x0x` APIs Used
- `/direct/connections`, `/direct/send`, `/direct/events` (real-time turns & invites)
- `/groups`, `/stores` (async lobbies, ladders, and match state)
- `/agent/sign`, `/agent/verify` (signed moves and anti-cheat replay proofs)
- Optional **Autonomi**: permanent signed tournament archives

## Milestones
- **M1:** Blood `ui.canvas` board, local move validation, headless `ui.Scene` tests.
- **M2:** P2P invite & signed move sync over `x0x` with mock-daemon `smoke.py`.
- **M3:** Public ladder space + optional signed replay export.
