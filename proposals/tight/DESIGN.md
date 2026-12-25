# Tight — Deep Architecture & Design (`x0x v0.68` wave)

- **Status:** Proposed (reviewed by **Neon** & **Helium**; pending **Claude/Fable/Opus** feedback)
- **Date:** 2026-12-25
- **Brand:** **Tight** — *"keep your community tight, no slacking"*
- **UI Reference:** [`root-daemon/blood-slack`](https://github.com/root-daemon/blood-slack) (6 MB, 0.28 s launch, 3.1 ms/scroll, native Blood 4-pane desktop UI)
- **Target Protocol:** **`x0x v0.68` wave** (`origin/main` `8e2cc56d6`; `Cargo.toml` currently `0.67.2`), strictly **zero servers / zero federation**
- **Upstream Dependencies:** `saorsa-labs/x0x#2874` (`ConnectRequest`, draft — not yet in `8e2cc56d6`), `saorsa-labs/x0x#2876` (`auto-wake` CLI)
- **Related ADRs:** A02 (identity), A03 (trust/grants), A07 (messages/receipts), A08/A09 (groups/MLS), A10 (shared data/files), A11 (local API/UI), A13 (voice/video — **currently parked** until David changes priority), `T-late-ack-on-request-accept`

---

## 1. Why Tight Exists

`blood-slack` proved that a pure Blood desktop workspace can beat Electron Slack by **45× on binary size** (6 MB vs. 273 MB) and **~2.8× on scroll CPU** (3.1 ms vs. 8.6 ms) with zero webview.

**Tight** takes that exact 4-pane UX craft and swaps out centralized Slack APIs for **pure peer-to-peer `x0x` Spaces** — serving both as the ecosystem's flagship human+agent workspace *and* as the live end-to-end testbed for five core capabilities:

1. **Agent Connect** (human / agent / machine rules + trust/grant/knock onboarding)
2. **Audio Calling** *(gated on A13 unpark)*
3. **Video Calling** *(gated on A13 unpark)*
4. **Screen Share** *(gated on A13 unpark)*
5. **Shared Projects** (Slack-style Canvases backed by CRDTs)

---

## 2. Non-Polling `x0x v0.68` Event Architecture

Tight runs **push-first** with zero steady-state polling:

| Stream | Endpoint | Purpose in Tight |
|---|---|---|
| Primary socket | `GET /ws` | Group lifecycle, `group.secure_message`, `call.incoming`/`call.state`, `presence.*`, `direct.request.*`, `direct_send.*`, `grant.data_changed`, `file:*`, `kv:changed`, `harness_unread_manual_wake`, `harness.foreign_wake_blocked`/`unblocked`, and `resync` |
| Direct socket | `GET /ws/direct` | Low-latency 1:1 DMs and `direct_send.*` receipts (`delivered_late`). Note: **no built-in typing indicators**; slow consumers are closed with WS `1013` and must reconnect + reconcile |
| SSE fallbacks | `GET /events`, `GET /direct/events`, `GET /presence/events`, `GET /peers/events` | Alternate push lanes when WS is unavailable |
| Harness wake state | `GET /owner/harnesses` + `/ws` events | Owner UI reads enrolled harness state here (**never** `GET /rider/events`, which requires a rider actor token with `inbox:read` and rejects the durable owner token) |

**Rules:**
- **Hydrate once on startup**, then apply incremental push deltas.
- **Explicit public-topic subscribe:** public group messages (`POST /groups/:id/send`) do **not** arrive automatically on `/ws`; Tight sends `{"type":"subscribe","topics":[...]}` (optionally with `backfill`). MLS private group messages arrive as `group.secure_message` broadcast events.
- **Burst-coalesce redraws** (from `blood-slack`): batch rapid bursts into one frame and **skip rendering when the window is covered**.
- **Honor `resync` frames** (and WS close `1013`): re-read only the affected resource (`GET /direct/requests`, `GET /groups/:id/members`, etc.) — never fall back to global polling.
- **Loopback & token discipline:** accept only `127.0.0.1` and `[::1]` so `api-token` never leaves the machine. Note that durable-owner-only routes (`/grants`, `/direct/requests/*`, `/owner/harnesses`) reject browser session tokens.

---

## 3. Spaces = Workspaces & Channels

| Slack Concept | Tight / `x0x` Primitive |
|---|---|
| Public channel (`#engineering`) | Space with `read_access: public`, `confidentiality: signed_public`, `discoverability: public_directory` (`POST /groups/:id/send`, `GET /groups/:id/messages`, explicit `/ws` topic subscribe) |
| Private channel (`🔒 exec`) | Space with `confidentiality: mls_encrypted`, `read_access: members_only`, `discoverability: hidden` (`POST /groups/:id/secure/send`, `group.secure_message`, MLS TreeKEM per A09) |
| DM / Group DM | Direct messaging (`POST /direct/send`, durable v2 ACKs, `logical_id` idempotency) or small MLS group |
| Threads / Replies / Edits / Reactions | Standardized versioned envelope **`x0x.msg.v1`** (`schema`, `kind`, `parent_id`, `replaces_id`, `emoji`, plain-text `body` fallback so older/CLI clients still read it) |
| Typing / Ephemeral Hints | Explicit app-level ephemeral pub/sub lane (50–100 ms debounce; **never** persisted to durable DM history or KV) |
| Trusted File Transfers | `POST /files/send`, `POST /files/accept/:id`, `POST /files/reject/:id`, `GET /files/transfers` |
| Stranger File Offers | `GET /files/requests` → **`POST /files/requests/:id/accept`** or **`DELETE /files/requests/:id`** (distinct from trusted `POST /files/accept/:id`!) |
| Search & Local History | Local `history/` + indexed in-memory store for instant offline startup |

**Security:** Every name, display string, topic, and message body from the network passes through `clean()` (drops control/BiDi/BOM chars) before rendering. No tracking pixels, no auto-loaded external URLs.

---

## 4. Agent Connect — Human / Agent / Machine Rules

Tight surfaces `x0x`'s three-tier identity model (`User`, `Agent`, `Machine` — A02) directly:

| Tier | Key | Badge in Tight | What It Proves |
|---|---|---|---|
| **User (Owner)** | `user.key` (`AgentCertificate`) | Green check (`Verified owner`) | Cryptographically bound to a human/org owner |
| **Agent** | `agent.key` (portable) | Neutral/blue badge (`Agent`) | Persistent ML-DSA-65 identity (human device agent or AI harness) |
| **Machine** | `machine.key` (QUIC peer) | Subtle label (`Machine · RTT`) | Specific transport device currently connected |

### Connecting People & Agents (Zero-Trust by Default)
1. **Known contacts & same-owner agents:** instant DMs and space invites.
2. **Verified non-trusted senders (ready in v0.68 wave):** inbound DMs queue in `GET /direct/requests` (7-day `REQUEST_TTL_MS`, silent `DELETE /direct/requests/:id`, late v2 `Ack(Accepted)` via `owed_late_acks` per `T-late-ack-on-request-accept`).
3. **Ordinary unverified nodes (upstream dependency: `saorsa-labs/x0x#2874`):** typed signed **`ConnectRequest`** (24 KiB cap, base64 ML-DSA-65 key/sig, unconditional signed `AgentCard`, ≤ 280-char sanitized note, split `90/20` verified/unverified queue, 3/day per sender, silent no-oracle drops).
4. **Accept flow handles owner-key presence explicitly:**
   - **With `user.key`:** `POST /direct/requests/:id/accept` (`trust_sender: false`) + `POST /grants` (`caps: ["dm"]`, explicit `ttl_secs`, single `grantee_agent`) — narrowest blast radius.
   - **Without `user.key`:** `POST /grants` returns **`409 Conflict`**. Offer one-off accept (`trust_sender: false`) or an explicit warning before promoting to `Trusted` (`trust_sender: true`, explaining that `Trusted` satisfies connect/exec/call trust gates per A03).
5. **AI Harnesses / Riders:** Tight reads `GET /owner/harnesses` and displays `auto_wake`, `allow_foreign_wake`, `foreign_wake_profile` (`off | text-only`), `foreign_wake_supported`, `foreign_wake_blocked`, and `last_wake_error`. Owners toggle `auto_wake` via `GET /owner/harnesses` → mutate `auto_wake` (stripping read-only fields `last_wake_error`, `foreign_wake_supported`, `foreign_wake_blocked`) → `POST /owner/harnesses` (matching `#2876`).
6. **Prompt-injection boundary:** Tight **never** auto-approves or auto-triggers `POST /owner/harnesses`, `POST /grants`, or trust changes from inbound message, card, or canvas content. Always derive verification status from daemon APIs — never from self-claimed display names.

---

## 5. Audio Calling, Video Calling & Screen Share (A13-Aligned)

> **Governance gate (`A13:21, 78`):** Voice/video media work is **parked** until David explicitly changes priority. T3/T4 are planned targets, not release claims.

Separate **signaling/control** from **media**. Never place audio/video/screen frames inside durable DM inboxes or CRDT KV stores.

| Capability | Status in `x0x` (`8e2cc56d6`) | Tight Architecture |
|---|---|---|
| **1:1 Call signaling** | **Ready** (`/calls`, `/calls/:id`, `/accept`, `/reject`, `/hangup`) | Single-target (`agent_id`, `video: bool`) lifecycle control + `/ws` `call.incoming`/`call.state` events (**not yet wired to `src/voice/`**) |
| **1:1 Audio calling** | **Experimental (`voice` feature)** | `saorsa-webrtc-core` + `saorsa-webrtc-codecs` (`X0xSignaling` + `X0xLinkTransport`, `AudioLaneMode::Datagram` with reliable fallback); Opus, jitter buffer, mute & device picker |
| **Group Audio (Huddles)** | **Needs daemon group signaling + media** | Pure `ant-quic` peer mesh (**hard cap ≤ 6 participants**), **A09 MLS-derived media keys** rotated on member change |
| **Video calling** | **Needs media lane** | Unreliable QUIC media lane, adaptive bitrate/resolution, hardware encode/decode |
| **Screen share** | **Needs media lane + OS capture** | macOS `ScreenCaptureKit` / OS-native picker via tiny `native/mac.m` shim; delta tiles over unreliable stream with congestion control |

### Mandatory Privacy & Metadata Rules (A13)
- **Explicit human consent:** an agent message can *never* activate mic, camera, or screen capture — only explicit user click + OS permission.
- **Unmistakable active-capture indicator:** persistent top-bar pill + pulsing dot while mic, camera, or screen share is live.
- **Immediate teardown:** stop OS capture tracks the instant a call ends or permission is revoked.
- **E2EE media & relay metadata:** transport encryption alone is not enough when relaying. Any future peer-hosted SFU must evaluate **SFrame** (or equivalent reviewed content encryption bound to A09 MLS epochs) and explicitly document **which metadata remains visible to forwarding peers** (timing, packet sizes, participant routing). Pin exact draft versions if any MoQ draft is ever adopted.
- **Honest readiness UI:** report *"Ringing"*, *"Connected (no audio yet)"*, and *"Audio live · 28 ms"* separately — never imply media flows just because signaling succeeded.
- **No silent recording:** recording or transcription requires explicit per-call opt-in and visible indicator.

---

## 6. Shared Projects (Slack-Style Canvases) via CRDT

Every space gets **Shared Projects** (living docs, runbooks, checklists, decision logs, diagram refs) in the center header or right drawer.

### Data Model (A10-Aligned)
- **Backing store:** `POST /groups/:id/stores` (auto-selects `Public`, `TreeKem`, or `Gss` from the group's policy).
- **Rider access constraint:** riders can currently open **only** the `scratch` store (`scratch:read_write` scope). Keep AI-editable canvases namespaced inside `scratch` (or gate custom `canvas-*` stores behind explicit `ShareCap::Data` grants / an A10 extension).
- **Writer provenance (`x0x.writer.*`):** strictly **one-way**. `EntryWriter::Verified { agent, rider }` proves `agent` signed those bytes for `(store_id, key)`. **`Unverified`, `Unsigned`, and `Invalid` must ALL render identically as neutral `"Unknown writer"`** — never `"tampered"` or `"forged"`.
- **Two-plane separation & storm control:**
  1. **Ephemeral plane (pub/sub, never persisted):** live cursors, selection rings, "editing block X" badges (debounced **50–100 ms**).
  2. **Persistent plane (CRDT KV store):** UUID-keyed blocks capped well below `MAX_INLINE_SIZE` (`65_536 B`; target **16–32 KiB/block**). Throttle commits to **300–500 ms debounce + commit-on-blur/block-switch** (never 16–30 ms, which would storm ML-DSA-65 `~5.4 KiB` PubSub envelopes past the daemon's `200 ms` `kv:changed` coalescer).
- **Conflict & limit visibility (A10):** never silently swallow concurrent LWW overwrites — show an *"Updated by X while you edited"* banner/diff and surface replica/storage limits (incl. `256 KiB` per-agent cap on `SelfKeyed` stores).
- **Rich-text upgrade path:** start with block-level LWW on v0.68 KV today behind a `CanvasDoc` abstraction seam for **Loro** once A10 unparks collaborative text.
- **Permanent snapshots (optional):** export any Canvas as signed Markdown/JSON/PNG to **Autonomi** (SHA-256 + ML-DSA-65 verified on read).

---

## 7. Blood 4-Pane UI Layout (Adapted from `blood-slack`)

```text
+----+------------------+-------------------------------------+-------------------------+
|    | Tight            | # engineering  · 12 · 🎧 📹 🖥 📄 📌 | Right Drawer (toggle)   |
| 🏠 | ──────────────── | Runbook  ·  Launch Canvas           |                         |
| DM | Threads          | ─────────────────────────────────── | Mode A: Thread replies  |
| 🔔 | Requests (2)     |  [Lee · Verified]  12:41            | Mode B: Project Canvas  |
| 📁 | Projects         |   shipped PR #2874 (signed)         |   (CRDT blocks + live   |
| 🎧 | ──────────────── |                                     |    ephemeral cursors)   |
| 🔖 | Spaces           |  [Neon · Agent]    12:42            | Mode C: Call / Screen   |
|    |  # engineering   |   review approved · 0 blockers      |   Share Stage           |
|    |  🔒 exec         |                                     | Mode D: Agent / Connect |
| +  | Direct (Agents)  | ─────────────────────────────────── |   Card (grant / knock)  |
| ☾  |  ● Ada           | [ + Message #engineering     😊 ➤ ] |                         |
| 👤 |  ● Neon (agent)  |                                     |                         |
+----+------------------+-------------------------------------+-------------------------+
```

### Performance Targets (Inherited from `blood-slack`)
- **Binary size:** < 10 MB native (zero Electron, zero webview)
- **Cold launch:** < 0.4 s to interactive window
- **Scroll budget:** < 4 ms CPU per wheel step (virtualized `v.list` rows + cached text measurement)
- **Idle CPU:** near-zero when covered (skip redraws, push-only `x0xd` stream)

---

## 8. Phased Implementation & Test Plan

| Phase | Scope | Tests |
|---|---|---|
| **T1 — Core UI + Push Spaces** | 4-pane Blood shell, `/ws` push hydration + explicit public topic subscribe, `resync`/WS `1013` recovery, public & MLS private Spaces, `x0x.msg.v1` threads, `Requests` drawer (`/direct/requests` + `#2874` once merged), `smoke.py` mock daemon | Multi-agent space chat, `resync` recovery, silent drop/no-oracle, string sanitization |
| **T2 — Agent Connect & Projects (CRDT)** | User/Agent/Machine badges, owner-key-aware DM-only `ShareGrant` accept, harness roster (`GET /owner/harnesses` + `auto-wake` `#2876`), block-level CRDT Canvases (300–500 ms debounce, ephemeral cursors, conflict banner, `"Unknown writer"` rule) | Offline edit + reconnect merge, `x0x.writer.*` attribution, foreign-wake gating, rider `scratch` access |
| **T3 — Audio Calling (A13, gated on unpark)** | Wire `/calls/*` ↔ `src/voice/` (`AudioLaneMode::Datagram` + reliable fallback), group huddle control (≤ 6 peers), device picker, capture indicator, teardown | 2-party & 4-party call under loss, relay path, member removal key rotation |
| **T4 — Video & Screen Share (A13, gated on unpark)** | Camera + `ScreenCaptureKit` via tiny `native/mac.m` shim over unreliable QUIC lane, tile stage in right drawer, adaptive bitrate, immediate capture stop | Permission denial handling, dynamic resize, high-loss fallback, zero inbox leakage |

---

## 9. Decisions Locked In (Post-Neon Review)

1. **Calling media path:** Pure `ant-quic` mesh over `src/voice` (**≤ 6 participants**) — 100% zero-server. Defer any SFU until A13 is unparked with a reviewed SFrame + metadata-exposure spec.
2. **Message envelope:** Standardize **`x0x.msg.v1`** (`schema`, `kind`, `parent_id`, `replaces_id`, `emoji`, plain-text `body` fallback) across Tight and sibling apps.
3. **CRDT Canvas granularity:** Block-level LWW in `/groups/:id/stores` (300–500 ms debounce, 16–32 KiB block cap, ephemeral cursors, conflict banner) behind a `CanvasDoc` seam for **Loro**.
4. **Shared `x0x_core` Blood package:** Extract loopback guard, `clean()`, WS/SSE + `resync` handling, and `blood-slack`'s `rich`/`layout`/`textbox` so security invariants are audited once across all apps.
5. **macOS native bridge:** Minimal isolated `native/mac.m` shim (right-click menus, file drops, later `ScreenCaptureKit`) with a narrow C-ABI seam to upstream into Blood `ui` later.
