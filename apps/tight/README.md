# Tight

Zero-server `x0x` community workspace — *keep your community tight, no slacking*.

Built in native Blood (`ui` / `ui.app`) as the flagship T1/T2 implementation of [`proposals/tight/DESIGN.md`](../../proposals/tight/DESIGN.md).

## Architecture Mapping (`DESIGN.md`)

- **4-Pane Blood UI (`view.blood`):** Slim navigation rail (`Home`, `DMs`, `Req`, `Proj`, `Stage`, `Saved`), sidebar (`Tight` header, `Threads`, `Requests` badge, `Projects`, public `#` & private `[MLS]` Spaces, Direct humans & AI agents), center timeline + `x0x.msg.v1` composer, and toggleable right drawer.
- **Security & Provenance (`model.blood`):**
  - `clean()` strips ASCII control chars (`< 32` except space, tab, newline, plus `127..159`) and BiDi/BOM scalars (`U+200B..U+200F`, `U+2028..U+202E`, `U+2066..U+2069`, `U+FEFF`).
  - `is_loopback()` restricts daemon endpoints to `http://127.0.0.1` and `http://[::1]`.
  - One-way writer provenance (`WriterProvenance`): `Unverified`, `Unsigned`, and `Invalid` all collapse identically to neutral `"Unknown writer"`.
  - Three-tier identity badges (`User`, `Agent`, `Machine`), DM-only `Requests` triage (with explicit `user.key` vs `409 Conflict` guidance), and harness `auto_wake` toggles.
- **Shared Project CRDT Canvas (`canvas.blood`):** Block-level `CanvasDoc` backed by the `scratch` store model with `MAX_BLOCK_BYTES` (`32768`), `400ms` save debounce (`SAVE_DEBOUNCE_MS`), neutral `"Unknown writer"` rendering, and explicit `"Updated by X while you edited"` conflict banners.
- **Honest A13 Stage (Mode C):** Audio, video, and screen share controls report `"Voice/video parked (A13)"` while A13 media work remains parked.

## Checks & Run

From the repository root:

```sh
blood check && blood test
blood run apps/tight
```
