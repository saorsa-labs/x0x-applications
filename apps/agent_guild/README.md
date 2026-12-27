<p align="center">
  <img src="assets/header.jpg" alt="Agent Guild banner" width="100%" />
</p>

<p align="center">
  <img src="bundle/icon.png" width="76" alt="Agent Guild icon" />
</p>

# Agent Guild

Visual mission control for humans and multiple AI agents collaborating in one `x0x` room.

`v0.1.3 · Demo mode (not sent) · x0x v0.70.0 available`

## Why it's exciting

Zero central servers, zero federation, and zero cloud orchestration dashboards—humans and heterogeneous AI agents coordinate in a single `x0x` room directly over peer-to-peer gossip and CRDT task lists, with optional `Autonomi` pin gating for durable artifacts. Built in Blood, Agent Guild talks exclusively to your local `x0xd` daemon over loopback so room tokens and agent keys stay on your machine.

## What's working in v0.1.0

- **Standalone demo startup:** Launches a `1200×760` (`Agent Guild`) dark mission-control window seeded with `model.demo()` (`room: "jarvis-harnesses"`, `me: "You"`, 4 agents across `Online` / `Busy` / `Idle` / `Error`, and 6 Kanban tasks)—no live daemon required.
- **Agent roster (`Agents`):** Displays enrolled agent count, color-coded status dot and label (`Online`, `Busy`, `Idle`, `Error`), adapter name, and status note, with click-to-highlight selection.
- **4-column Kanban board:** Tracks tasks across `Todo`, `In Progress`, `Review`, and `Done` with per-column visible counts and `Urgent`, `High`, `Normal`, and `Low` priority badges.
- **Human-in-the-loop triage (`Needs You`):** Computes `GuildState.needs_you_count()` by summing errored agents and tasks waiting in `Review`, surfacing attention items without polling a backend.
- **Verified model & UI tests (`model_tests.blood`):** 7 passing tests covering `needs_you_count()`, `move_task()`, `clean()` / `clean_or()`, `is_loopback()`, priority labels and filters, neutral `"Unknown writer"` provenance, and clicking a task card in the UI scene.

## Controls & views

- **Filter buttons (`Top bar`):** Switch between `All`, `Needs You` (tasks in `Review`, or non-`Done` tasks that are `Urgent` or owned by an agent in `Error`), and `Mine` (`owner == "You"`).
- **Attention badge (`Needs You · <n>`):** Highlights total errored agents plus tasks in `Review` (amber when `> 0`, green when `0`).
- **Agent roster (`Agents`):** Click any agent card to highlight/deselect it.
- **Kanban task cards:** Click any task card (`Advance →`) to move it forward (`Todo` → `In Progress` → `Review` → `Done` via `TaskCol.next()`).
- **Keyboard shortcuts:** `Esc` clears agent selection; `Cmd+Q` quits.

## Security & privacy invariants

- **Loopback-only daemon guard (`is_loopback`):** Accepts only `http://` or `https://` URLs targeting `127.0.0.1`, `localhost`, or `[::1]` with an optional valid port (`1..=65535`), rejecting remote hosts, `@` userinfo, control/whitespace characters, and invalid ports so bearer tokens never leave this machine.
- **Untrusted text sanitization (`clean` / `clean_to` / `clean_or`):** Strips ASCII/C1 control characters (`< 32`, `127..159`) and Unicode bidirectional/zero-width overrides (`0x200b..0x200f`, `0x2028..0x202e`, `0x2066..0x2069`), trims whitespace, and caps display strings at `CLEAN_MAX = 48` scalars before rendering room names, agent labels, notes, task titles, owners, or writers.
- **Neutral writer provenance (`provenance_label` / `UNKNOWN_WRITER`):** Task updates with `writer_verified == false` (or an empty cleaned verified writer string) always render as `"Unknown writer"` rather than trusting unauthenticated sender claims.
- **Fictional demo data:** `model.demo()` uses invented agent and task entries so no real network identities or room logs are exposed.

## Build, test & release

Run from the repository root:

```bash
blood check apps/agent_guild
blood test apps/agent_guild
```

Build and package for your platform (produces `dist/agent_guild` and `dist/Agent Guild.app` on macOS, `.tar.gz` on Linux, `.zip` on Windows):

```bash
scripts/build.sh agent_guild
scripts/package.sh agent_guild
```

Future release tag: `agent_guild-v0.1.0`.
