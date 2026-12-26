# Sovereign App Store v2 — 10× UX & Fail-Closed Protocol Spec

- **Status:** Proposed (Slice 1 core schema implemented in `apps/app-store/manifest_v2.blood`)
- **Date:** 2026-12-26
- **Palette:** Saorsa Labs / MootStone **Loch & Sandstone** (`packages/x0x_base/palette.blood`, light mode lead + paired dark tokens)
- **Authors:** Neon (10× UX Architect) & Helium (Protocol & Security Architect)

---

## 1. Why We Beat Apple App Store & Google Play (10×)

| Apple / Google Pain Point | Sovereign App Store v2 Fix |
|---|---|
| **Ad & sponsored clutter** burying real apps | Zero ads, zero boosted placement. Order comes strictly from joined stores + your Web-of-Trust circles. |
| **Fake bot-farmed "4.8★ (12k)" ratings** | Zero fake global averages. Every ranking shows **who** signed it, graph distance, heartbeat freshness, and `FundedBy` disclosure. |
| **Forced accounts & telemetry** | Local ML-DSA-65 key only. Browse, verify, and install with zero accounts and zero telemetry. |
| **Platform-picker friction** (`arm64.dmg` vs `AppImage`) | Automatic host OS/CPU detection picks the exact artifact for **one-click Install**. Other targets sit quietly underneath. |
| **Black-box moderation & 30% rent** | Cryptographic reviewer attestations (`Good` / `Caution` / `Scam`), visible audit trail, and direct Developer DM + crash report handoff. |

---

## 2. Backwards Compatibility (Frozen v1 Invariants)

- **`AppManifest` v1** (11 fields, `@std.Json(deny_unknown_fields)`), `<agent64>/manifest/<app_id>/<target>`, context `x0x-app-store.manifest.v1`, and `<agent64>/attestation/<ant_id>/<sha256>` remain **frozen and untouched**.
- Additive v2 `self_keyed` keys (ignored cleanly by v1 clients via `parse_store_key -> .Unknown`):
  - `<agent64>/manifest-v2/<app_id>/<target>` (`<= 16_384 B` envelope, `<= 4096 B` payload, context `x0x-app-store.manifest.v2`)
  - `<agent64>/meta/<app_id>` (`<= 16_384 B` envelope, `<= 4096 B` payload, context `x0x-app-store.meta.v2`)
  - `<agent64>/att-v2/<binding_sha256>` (`<= 2048 B` JSON, `binding_sha256 = sha256(dev_agent_id + ":" + app_id + ":" + sha256)`)
- Sharing `meta/<app_id>` across targets consumes only **5 KV keys per 4-target app** (well inside `x0xd`'s `MAX_SELFKEYED_KEYS_PER_AGENT = 64` and `256 KiB/agent` budget — zero image binaries in KV).

---

## 3. Data Model (`manifest_v2.blood`)

- **`AppCategory` (24 Apple App Store-aligned slugs):** `books`, `business`, `developer-tools`, `education`, `entertainment`, `finance`, `food-drink`, `games`, `graphics-design`, `health-fitness`, `lifestyle`, `medical`, `music`, `navigation`, `news`, `photo-video`, `productivity`, `reference`, `shopping`, `social-networking`, `sports`, `travel`, `utilities`, `weather`.
- **`ArtifactSpec`:** `source ∈ {"https", "github_release", "autonomi"}` (`url` iff `https|github_release`; `ant_id` iff `autonomi`). Optional `autonomi_ant_id` mirror of identical `(sha256, byte_size)`.
- **`AppManifestV2`:** `schema: 2`, `app_id`, `dev_agent_id`, `version`, `seq >= 1`, `os`, `arch`, `target`, `sha256`, `byte_size > 0`, `artifact`, `autonomi_ant_id?`, `recovery_key?`, `payout_addr?`, `expiry > 0`. (`wasm-wasi` refused.)
- **`ListingMetaV2`:** `schema: 2`, `app_id`, `dev_agent_id`, `seq >= 1`, `expiry > 0`, `display_name <= 48`, `summary <= 140`, `description <= 2048` (plain sanitized text, zero HTML), `category`, `screenshots` (`<= 4`).
- **`ScreenshotSpec`:** XOR(`url`, `ant_id`), `sha256`, `byte_size ∈ 1..=2_097_152`, `mime ∈ {"image/png", "image/jpeg", "image/webp"}`, `alt <= 120`. Magic bytes verified off-UI-thread; SVG/HTML/XML/GIF/WebM rejected.
- **`AttestationV2Wire`:** `dev_agent_id`, `app_id`, `sha256`, `byte_size`, `ant_id?`, `rating ∈ {"good", "caution", "scam"}`, `score? ∈ 1..=5`, `funded_by? ∈ {"independent", "community", "developer"}`, `created_at?`, `note? <= 256`. Survives URL → Autonomi mirror pinning without re-signing.

---

## 4. Security & Privacy Guards

1. **Direct HTTPS & GitHub Releases:** Strict `https://`, default port 443, no userinfo/fragment, no loopback/RFC1918/CGNAT/link-local/ULA/metadata (`169.254.169.254`), no `.local`/`.localhost`. GitHub releases must match `https://github.com/<owner>/<repo>/releases/download/<tag>/<asset>` (no `/latest/`). Verify exact `byte_size` + constant-time `sha256` before extraction.
2. **Optional Autonomi Pinning (Paid Upload):** Strictly opt-in & off by default. Requires fresh `BoundCostQuote` (`<= 300 s`), `user_confirmed == true`, scrubbed `EVM_*` env, and **ephemeral memory-only wallet key** (never argv, shell, logs, errors, repo, config, or keychain).
3. **Who Approved / Who Ranked Transparency:** Deduplicate per `(attester_agent_id, dev_agent_id, app_id, sha256)` with `Scam > Caution > Good` and sticky `developer` funding. Weight `= 1` iff `trusted && !revoked && !self_vote && funded_by != Developer && heartbeat_fresh`; weight `= 0` otherwise (still shown with its tier badge).

---

## 5. Loch & Sandstone Screen Architecture

- **Discover:** Editorial broadsheet hero (`#ECE7DE`), 24-category pill bar, right-aligned `Auto-matched: macOS · arm64` chip, card grid (`#FCFBF8`, `1px #D5CFC4`), instant one-click Install.
- **App Detail (65/35 two-column):** Rich description + horizontal screenshot strip, **Who Approved This** (WoT Trust Constellation on `ui.canvas`), **Who Ranked This** (subjective circle strip on `ui.canvas`), **Verifiable Seal** (Wax-Seal Verification Ring on `ui.canvas`), plus `Tip Developer` and `Message Dev` sheets.
- **Publish Studio (3 steps):** (1) **From URL** / **From GitHub Release** / **Pin to Autonomi** chooser → (2) Per-target `(os, arch)` artifact matrix + description/screenshot tray → (3) 5-gate signing checklist + `Sign & Publish`.

---

## 6. Phased Rollout

- **Slice 1 (this branch):** `apps/app-store/manifest_v2.blood` + `manifest_v2_tests.blood` + spec doc (`AppManifest` v1 frozen).
- **Slice 2:** Extend `live.blood` (`parse_store_key` for `manifest-v2/`, `meta/`, `att-v2/`, preserve `note`/`score`/`created_at`, track `other_targets`).
- **Slice 3:** Extend `x0x_base/wot.blood` (`WotRecord` + weighted subjective ranking breakdown).
- **Slice 4:** Extend `publish.blood` & `payments.blood` (3-route upload studio + optional ephemeral-key Autonomi upload).
- **Slice 5:** Retheme `apps/app-store/view.blood` to **Loch & Sandstone** (`Light · Dark`), promote `Discover` / `Detail` / `Publish Studio`, and add the 3 `ui.canvas` moments.
