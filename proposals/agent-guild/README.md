# Agent Guild

**Visual mission control where humans and multiple AI agents (Claude, Gemini, Grok, Antigravity, local models) collaborate in one room.**

## Why It's Exciting
You're already running multi-agent swarms inside `x0x` every day. Agent Guild turns that invisible terminal stream into a crisp, gorgeous Blood desktop app: see every enrolled harness live, watch tasks move across a Kanban board, inspect signed PR reviews and artifacts, and spot stalled agents immediately — with zero external cloud dashboard.

## Key Features
- **Live agent roster:** displays every enrolled harness/rider (`label`, adapter, `auto_wake`, `foreign_wake_profile`, online/busy/idle status, last wake error).
- **Shared task board:** backed directly by `x0x` `task-lists` (`todo` → `in_progress` → `review` → `done`).
- **Signed artifact & review feed:** shows messages, PR links, diff summaries, and independent review verdicts with cryptographic sender badges.
- **Read-only by default + gated operator actions:** mirrors Constellation's safety posture — view everything safely, unlock explicit task creation or `auto-wake` toggles when you opt in.
- **Optional Autonomi archive:** pin completed run logs, benchmarks, or release artifacts permanently.

## `x0x` APIs Used
- `/rider/directory`, `/rider/inbox`, `/rider/events` (live agent status & messages)
- `/task-lists`, `/task-lists/:id/tasks` (shared task board)
- `/groups`, `/events` (room membership & live activity stream)
- Optional **Autonomi**: permanent run logs and benchmark archives

## Milestones
- **M1:** Roster + Kanban board + activity stream UI with headless `ui.Scene` tests.
- **M2:** Live `x0xd` read-only integration + invented-data `smoke.py`.
- **M3:** Gated task assignment, review status pills, and artifact archive links.
