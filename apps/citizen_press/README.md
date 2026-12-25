# Verifiable Citizen Press

Censorship-resistant micro-publishing feed where posts carry ML-DSA-65 author badges and optional Autonomi pinning.

- **Author badges:** separates `Verified Owner · ML-DSA-65` from `Unverified · ML-DSA-65` dispatches.
- **Tamper-evident revisions:** displays explicit revision counts (`v1`, `v2`, `v3`) and `Autonomi pinned` pills.
- **Local curation:** `All` / `Verified only` filter pills plus per-post `Mute` / `Unmute` toggles.
- **Text safety:** untrusted strings pass `x0x_citizen_press.feed.clean` before rendering.

Run checks with `blood check apps/citizen_press && blood test apps/citizen_press -k x0x_citizen_press`.
