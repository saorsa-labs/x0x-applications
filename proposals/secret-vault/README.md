# Zero-Server Secret Vault

**An end-to-end encrypted family vault and time capsule that syncs across your enrolled devices with zero cloud trust.**

## Why It's Exciting
Password managers and family archives force a choice between convenience and trusting a vendor's servers. Secret Vault stores notes, emergency docs, photos, and recovery instructions inside MLS-encrypted `x0x` stores replicated strictly across devices bound to your owner key — with optional **encrypted immutable backups on Autonomi** that survive losing every laptop you own.

## Key Features
- **Owner-scoped device dashboard:** see every enrolled machine, last sync time, and revocation status at a glance.
- **MLS-encrypted entries:** text notes, recovery checklists, and attached files — encrypted before leaving the device.
- **Conflict-safe merge & audit trail:** per-entry `x0x.writer.*` ML-DSA-65 signatures show exactly which device wrote every update.
- **Time-capsule snapshots:** optionally pin encrypted backup archives to **Autonomi** with SHA-256 + signature verification.
- **One-click lost-device guide:** surface exact revoke/loss commands without silently mutating keys.

## `x0x` APIs Used
- `/owner/agents`, `/owner/machines`, `/sync/devices` (device inventory & trust)
- `/groups`, `/groups/:id/stores`, `/stores/:id/:key` (encrypted vault entries)
- `/files/send`, `/files/transfers` (encrypted attachment sync)
- Optional **Autonomi**: encrypted immutable off-device backups

## Milestones
- **M1:** Vault UI, device inventory panel, entry list/viewer + `ui.Scene` tests.
- **M2:** Encrypted store round-trip and mock-daemon `smoke.py`.
- **M3:** Attachment verification and optional Autonomi encrypted backup pointers.
