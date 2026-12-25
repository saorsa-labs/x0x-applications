# Verifiable Citizen Press

Zero-server, censorship-resistant micro-publishing feed where posts carry ML-DSA-65 author provenance and optional Autonomi pinning.

- **Zero-server & loopback guarantees:** `is_loopback(url)` accepts only local `x0xd` endpoints (`127.0.0.1`, `localhost`, `[::1]`) and rejects remote hosts, credentials (`@`), and invalid ports; untrusted text passes `clean` before rendering.
- **Neutral provenance badges:** verified owners show `Verified Owner · ML-DSA-65`; `Unverified`, `Unsigned`, and `Invalid` posts render identically as `"Unknown writer"`.
- **Signed draft composition & stats:** `Feed.append_signed_draft()` sanitizes title/body with `clean()` and rejects empty drafts; the header displays live `Total · Verified · Muted · Autonomi pinned` counts alongside explicit revision pills (`v1`, `v2`, `v3`).
- **Local curation:** `All` / `Verified only` and `Show muted` / `Hide muted` filter pills plus per-post `Mute` / `Unmute` toggles.

Run checks with `blood check apps/citizen_press && blood test apps/citizen_press -k x0x_citizen_press`.
