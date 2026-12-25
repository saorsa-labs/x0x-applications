# x0x-applications

Blood apps that talk to a local `x0xd` over HTTP. One package per folder in `apps/`; shared
Blood library packages live in `packages/` (starting with `packages/x0x_base`).

- Blood syntax: `blood guide`, `blood guide std`, `blood guide list`.
- After an edit: `blood check && blood test`. For a UI change, also `scripts/build.sh APP`,
  `scripts/package.sh APP` and `scripts/smoke.sh APP`, then look at `dist/pictures/`.
- Every app in this repository MUST implement safe, verified auto-upgrade and MUST auto-install
  `x0x`/`x0xd` on startup if missing (building on `packages/x0x_base`). Constellation's
  auto-upgrade and `x0x` auto-install are a tracked follow-up; in App Store, `packages/x0x_base`'s
  `bootstrap.auto_install` and `upgrade` library pipelines are implemented (failing closed on
  `ChecksumPin.UnsetPreAlpha`) but not yet wired into startup, and the UI shows pre-alpha status
  notices for both.
- The Blood version is pinned in `workspace.blood` and `scripts/toolchain.env`; change both, then
  run `blood pkg update`.
- Pictures committed here come from `smoke.py`, never from a live network: real agent and space
  names are private.
- Names from the network are untrusted. Pass them through `sky.clean` (or `x0x_base.text.clean`)
  before drawing them.
- Secrets are used only by jobs in the `release` environment in `release.yml`.
