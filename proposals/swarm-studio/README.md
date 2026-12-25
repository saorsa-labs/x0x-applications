# Swarm Studio

**An offline-first, end-to-end encrypted collaborative whiteboard and diagramming canvas — zero cloud accounts, zero central file hosts.**

## Why It's Exciting
Draw architecture diagrams, sketch UI flows, or brainstorm on a shared canvas in Blood with friends, teammates, or AI agents. Every stroke merges automatically via `x0x` CRDTs even if you go offline mid-session — and when you're ready to share a final view publicly, export a signed snapshot straight to **Autonomi**.

## Key Features
- **Live vector canvas** (`ui.canvas`): freehand strokes, boxes, arrows, sticky notes, pan/zoom.
- **MLS-encrypted group rooms:** only active room members can read or draw on private boards.
- **Offline merge:** keep sketching on a plane; changes reconcile automatically when you reconnect to peers.
- **AI-friendly boards:** agents can post clean diagram boxes/labels into a board via the same `x0x` store.
- **Optional Autonomi snapshots:** publish an immutable, publicly addressable board snapshot with SHA-256 verification.

## `x0x` APIs Used
- `/groups`, `/groups/:id/stores`, `/stores/:id/:key` (CRDT stroke storage & sync)
- `/events` / `/ws` (real-time remote cursor & stroke updates)
- `/agent/sign`, `/agent/verify` (signed public snapshots)
- Optional **Autonomi**: permanent read-only board snapshots

## Milestones
- **M1:** Local vector canvas (draw, select, delete, pan/zoom, undo) + headless tests.
- **M2:** CRDT sync across two local `x0xd` instances in `smoke.py`.
- **M3:** Presence cursors, board snapshots, and PNG export.
