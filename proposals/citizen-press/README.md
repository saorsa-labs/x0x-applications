# Verifiable Citizen Press

**A censorship-resistant micro-publishing feed where every post, photo, and correction is ML-DSA-65 signed and optionally pinned permanently on Autonomi.**

## Why It's Exciting
Platforms can silently edit, shadow-ban, or erase history overnight. Verifiable Citizen Press proves *who* wrote *what* and *when* using native `x0x` post-quantum signatures — replicated across public `x0x` spaces so no single server can take a feed down, with optional **Autonomi** pinning so posts stay readable forever.

## Key Features
- **Cryptographic author badges:** distinguish verified owner-certified authors from anonymous/unverified posters at a glance.
- **Tamper-proof posts & threads:** every post displays signature verification status; edits link explicitly to prior signed versions (no silent rewrites).
- **Local-first feed curation:** follow/mute by `agent_id` or `user_id` locally — zero global recommendation algorithm.
- **Immutable media attachments:** store photos/PDFs on **Autonomi** and embed only the content address + SHA-256 hash, verified before display.
- **Strict text safety:** every untrusted string passes `sky.clean`, zero remote tracking pixels, zero auto-loaded external links.

## `x0x` APIs Used
- `/groups/discover`, `/groups/:id/messages`, `/groups/:id/send` (public feeds)
- `/agent/sign`, `/agent/verify` (author & edit-chain signatures)
- `/contacts` (local follow/mute/block lists)
- Optional **Autonomi**: permanent post & media archives

## Milestones
- **M1:** Feed reader, signature verification badge, local follow/mute filter + tests.
- **M2:** Public-space sync and invented-data `smoke.py`.
- **M3:** Signed edit-history chain viewer and optional Autonomi media pinning.
