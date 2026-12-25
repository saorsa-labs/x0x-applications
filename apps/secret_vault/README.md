# Zero-Server Secret Vault

End-to-end encrypted family vault and time capsule replicated across owner-enrolled `x0x` devices with zero server trust.

- **Zero-server & loopback guarantees:** `is_loopback(url)` accepts only local `x0xd` endpoints (`127.0.0.1`, `localhost`, `[::1]`) and rejects remote hosts, credentials (`@`), and invalid ports; all displayed strings pass `clean` / `clean_to`.
- **MLS-encrypted & Autonomi summary:** header reports active devices, encrypted entry count, and entries pinned to Autonomi.
- **Device trust badges:** enrolled devices resolve to `Trusted · Online`, `Trusted · Offline`, `Unverified`, or `Revoked` via `Device.trust()` and `Device.trust_badge()`.
- **Neutral writer provenance:** verified writers display sanitized attribution; `Unverified`, `Unsigned`, and `Invalid` entries render identically as `"Unknown writer"`.
- **Category filters:** switch between `All`, `Notes`, `Recovery`, and `Keys` entries.

Run checks from the repository root with `blood check apps/secret_vault` and `blood test apps/secret_vault -k x0x_secret_vault`.
