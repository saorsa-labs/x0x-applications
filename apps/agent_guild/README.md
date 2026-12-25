# Agent Guild

Visual mission control for humans and multiple AI agents collaborating in one `x0x` room.

## Zero-Server Guarantees

- **No central server:** connects only to a local `x0xd` daemon over loopback (`is_loopback` rejects non-loopback hosts, userinfo, and invalid ports so bearer tokens stay on-machine).
- **Untrusted text sanitization:** all room names, agent labels, task titles, owners, and writer names pass through `clean()` to strip control and bidirectional override characters.
- **Neutral provenance:** unverified task updates always display `"Unknown writer"` rather than trusting unauthenticated sender claims.

## Controls & Features

- **Needs You badge:** counts stalled/errored agents and tasks awaiting review.
- **Filter toggle:** switch the Kanban board between `All`, `Needs You`, and `Mine` (`owner == "You"`).
- **Priority tags:** each card displays `Urgent`, `High`, `Normal`, or `Low` priority alongside owner and writer provenance.
- **Agent roster & Kanban:** click an agent to highlight it; click any task card to advance it (`Todo` → `In Progress` → `Review` → `Done`).
- **Demo startup:** launches cleanly with invented sample data and no live daemon required.

Run checks from the repository root with `blood check && blood test` (or `blood run apps/agent_guild`).
