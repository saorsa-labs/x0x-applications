# Tight

> *Keep your community tight — no slacking.*

A pure peer-to-peer, zero-server team workspace written in **Blood**, inspired by the 6 MB / 0.28 s native 4-pane UX of [`root-daemon/blood-slack`](https://github.com/root-daemon/blood-slack) and rebuilt natively on **`x0x v0.68` Spaces**.

See **[DESIGN.md](DESIGN.md)** for the full architecture, `x0x v0.68` API mapping, identity/trust model, A13 calling/video/screen-share design, CRDT shared projects (canvases), non-polling push strategy, and phased test plan.

## What Tight Tests & Showcases
- **Agent Connect** — humans, AI agents, and machines side-by-side under `x0x` identity rules (`AgentCertificate`, `ShareGrant`, `/direct/requests`, and `ConnectRequest` `#2874`)
- **Audio Calling** — A13-aligned call signaling + low-latency unreliable media path
- **Video Calling** — E2EE camera streams with explicit OS capture indicators
- **Screen Share** — live peer-to-peer screen capture inside the channel/call drawer
- **Shared Projects (CRDT Canvases)** — Slack-style living docs/boards synced via MLS-encrypted `x0x` group KV stores with `x0x.writer.*` signatures

## Core Invariants
- **Zero servers, zero federation, zero Electron/webview.**
- Local `127.0.0.1` `x0xd` only; **non-polling push** (`/ws`, `/events`, `/direct/events`, `/rider/events` with `r1:` cursors).
- All untrusted network strings sanitized (`clean`) before rendering; all Autonomi blobs verified by **SHA-256 + ML-DSA-65**.
