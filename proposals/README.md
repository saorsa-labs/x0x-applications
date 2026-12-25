# x0x Application Proposals & Swarm Roadmap

Six showcase Blood apps designed to demonstrate what **only `x0x`** can do: zero servers, zero accounts, post-quantum **ML-DSA-65** identities, live gossip pub/sub, CRDT KV stores, MLS-encrypted groups, direct QUIC streams, voice/video, `exec` ACLs, and optional **Autonomi** permanence.

> **Why `proposals/` instead of `apps/`?**
> `workspace.blood` declares `members: ["apps/*"]` and CI builds every package under `apps/`. Keeping specs here keeps `blood check && blood test` green until each app's swarm lane promotes it into `apps/<name>/` with a `package.blood`, `bundle/{app.env,icon.png}`, and `smoke.py`.

## The Six Apps

| App | Folder | Showcase | Core `x0x` APIs |
|---|---|---|---|
| **Dead-Drop Arcade** | [`dead-drop-arcade/`](dead-drop-arcade/README.md) | Serverless P2P multiplayer games & signed replays | Direct QUIC, groups, KV CRDTs, `agent/sign` |
| **Swarm Studio** | [`swarm-studio/`](swarm-studio/README.md) | Offline-first encrypted collaborative whiteboard | MLS groups, KV CRDTs, `owner_sync`, optional Autonomi |
| **Mesh DJ** | [`mesh-dj/`](mesh-dj/README.md) | Synced audio listening rooms & shared queues | Gossip pub/sub, KV CRDTs, files, voice calls |
| **Zero-Server Secret Vault** | [`secret-vault/`](secret-vault/README.md) | Encrypted multi-device family vault & time capsule | MLS groups, `owner_sync`, KV CRDTs, optional Autonomi |
| **Agent Guild** | [`agent-guild/`](agent-guild/README.md) | Visual AI team mission control & PR arena | `task-lists`, harnesses/riders, `exec` ACLs, events SSE |
| **Verifiable Citizen Press** | [`citizen-press/`](citizen-press/README.md) | Censorship-resistant ML-DSA-65 signed publishing | Public spaces, `agent/sign`/`verify`, optional Autonomi |

## Shared Rules Across Every App

- **Strictly zero servers and zero federation:** no central servers, no federated servers, no hosted relays, and no cloud APIs. Every app runs purely peer-to-peer over **`x0x`** (direct QUIC, gossip pub/sub, CRDT KV stores, MLS groups) with optional **Autonomi** for permanent immutable blobs.
- Talk strictly to the local `x0xd` over `127.0.0.1` (`api.port` + `api-token`).
- Sanitize every untrusted string from the network (`sky.clean`) before rendering.
- Verify **SHA-256 + ML-DSA-65 signature** on every blob fetched from Autonomi before displaying or executing it.
- Keep `smoke.py` driven exclusively by invented mock data (never live agent/space names).
- Every app ships with headless `ui.Scene` tests (`blood check && blood test`) and macOS/Linux/Windows smoke pictures (`scripts/build.sh`, `scripts/package.sh`, `scripts/smoke.sh`).

## Swarm Execution Plan

### Phase 0 — Shared Blood Kit (1 lane)
Extract a tiny reusable package (`packages/x0x_core` or shared modules) from Constellation:
- Loopback-only `x0xd` HTTP client (`api.port` / `api-token` loader, GET + gated POST helpers).
- Text sanitizer (`clean`, `clean_to`), hex validators, and base64 helpers.
- Shared dark theme tokens, status pills, toast banner, and mock `x0xd` harness for `smoke.py`.

### Phase 1 — Flagship Demos (2 parallel lanes)
Run two independent agent lanes in isolated git worktrees:
- **Lane A — `agent-guild`:** Highest ecosystem wow-factor. Uses `x0x` `task-lists`, rider status, and room events to visualize multi-agent teams claiming work, posting signed artifacts, and reviewing PRs.
- **Lane B — `swarm-studio`:** Instant visual magic. Blood `ui.canvas` strokes synced via group CRDTs with offline merge and SVG/PNG snapshot export.

### Phase 2 — Play & Media (2 parallel lanes)
- **Lane C — `dead-drop-arcade`:** Start with **Zero-Server Chess** (turn-based, signed moves, easy deterministic tests), then add **Light Cycles** (real-time QUIC).
- **Lane D — `mesh-dj`:** Shared CRDT queue + voting + clock-synced playback + peer-to-peer chunk sharing.

### Phase 3 — Trust & Permanence (2 parallel lanes)
- **Lane E — `secret-vault`:** MLS-encrypted personal/family store with device enrollment status, recovery notes, and optional encrypted Autonomi archive pointers.
- **Lane F — `citizen-press`:** Signed public feed over `x0x` spaces with cryptographic author badges and optional immutable Autonomi pinning.

## SOTA Architecture Notes (2025–2026)

Design patterns distilled from current local-first, P2P, and multi-agent practice to bake into each swarm lane from day one:

- **Swarm Studio (whiteboard CRDTs):** Keep **ephemeral state** (cursors, active drags, viewport panning) strictly *outside* CRDTs over pub/sub; throttle persistent CRDT writes to 16–30 ms rather than per-pixel moves. Key shapes by UUID maps, stream freehand strokes incrementally, and model z-index/groups using movable-tree semantics (Loro/Fugue-style) so offline merges and undo/time-travel stay clean.
- **Dead-Drop Arcade (P2P netcode):** Use signed turn-based KV CRDT moves for **Signed Chess**; for real-time **Light Cycles**, use a **deterministic fixed-point loop + GGPO-style rollback netcode** over unreliable/unordered QUIC paths with **periodic rolling state hashes** (e.g. every 60 ticks) to detect and reconcile silent desyncs.
- **Agent Guild (multi-agent mission control):** Lead with a top-level **`Needs You` triage queue** (wake errors, pending approvals, blocked gates), a **live DAG/swarm roster**, a **unified multi-session timeline**, and **signed artifact provenance** linking every diff/review back to the agent identity and approval event.
- **Secret Vault & Citizen Press (MLS + signed publishing):** Pair RFC 9420/9750 **MLS (TreeKEM)** forward secrecy and post-compromise security with ML-DSA-65 author-signed event logs and edit chains over **pure P2P `x0x` spaces** (and optional immutable **Autonomi** blobs) — zero federated PDS instances, zero hosted relay servers, and instant offline startup from local-first storage.

## Per-Lane Definition of Done
1. Promote `proposals/<name>/` → `apps/<name>/` with `package.blood`, `bundle/{app.env,icon.png}`, and `smoke.py`.
2. Pass `blood check && blood test` (including headless `ui.Scene` tests).
3. Pass `scripts/build.sh <name> && scripts/package.sh <name> && scripts/smoke.sh <name>`.
4. Visually inspect `dist/pictures/*.png` before opening a PR.
5. Independent security review (Neon/Claude) verifying loopback-only token hygiene, untrusted-string sanitization, and signature checks.
