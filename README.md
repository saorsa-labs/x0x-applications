# x0x applications

Desktop apps for [x0x](https://github.com/saorsa-labs/x0x), written in Blood. Each one talks to
the `x0xd` daemon on your own machine.

| App | What it does |
|---|---|
| [Constellation](apps/constellation) | A live, view-only map of your x0x network, with traffic and spaces |
| [App Store](apps/app-store) | Pre-alpha desktop catalog for x0x apps: live `x0xd` store discovery, subjective Web-of-Trust badges, manual read-only `ant` Download & Verify and explicit Install Verified into namespaced local paths (blocking Scam/incomplete-trust/non-host listings; seeded toy fallback is non-downloadable; no automatic installs, launches, or payments) |

Shared Blood packages live under `packages/`:

- `packages/x0x_base` (100% FFI-free): loopback `x0xd` discovery and daemon startup, untrusted-text
  sanitization, agent identity signing (`POST /agent/sign`) and ML-DSA-65 verification
  (`POST /agent/verify`), typed `x0xd` store/WoT reads and `put_signed_envelope`/`put_value`,
  read-only verified `ant` CLI downloads/cost quotes/probing, pure-Blood archive
  validation/extraction/tree-verification, cross-OS fail-closed CLI sandboxing primitives
  (`sandbox-exec` Seatbelt on macOS, `bwrap` on Linux, pure Windows path/env/profile helpers),
  pin-gated `bootstrap.auto_install` and `ant_bootstrap`, and `upgrade`
  stage/apply/recovery/health-confirmation primitives.
- `packages/x0x_win_sandbox`: statically linked C11 Win32 AppContainer/LPAC sandbox shim
  (`c/win_sandbox_win.c`, `userenv`/`advapi32`/`kernel32`; clean no-op stub on macOS/Linux)
  and Blood supervision wrapper wired into `apps/app-store` for fail-closed Windows CLI launching
  (LPAC first, falling back only to verified zero-capability plain AppContainer, never unsandboxed;
  shipped launches remain held by the empty first-party allowlist in pre-alpha).

First-class v1 native targets are `macos-aarch64`, `linux-x86_64`, `linux-aarch64`, and
`windows-x86_64` (`wasm-web` stays refused).

## Mandatory app requirements

Every app in this repository must:

- Implement safe, verified auto-upgrade (monotonic sequence numbers, expiry checks, and signature
  verification before applying updates).
- Auto-install `x0x`/`x0xd` on startup if it is missing from the user's machine.

Constellation's auto-upgrade and `x0x` auto-install are a tracked follow-up. In App Store,
startup journal recovery (`upgrade.recover_startup_journal`), post-render health confirmation
(`upgrade.confirm_startup_health`), once-per-launch pin-gated `x0x` auto-install / stopped-daemon
startup, on-demand `ant` bootstrap (`ant_bootstrap`), and App Store self-upgrade (automatic
background check/download/verify/stage, explicit two-step preview + "Apply & Restart" confirm,
post-close swap + 60 s v1 watchdog, rollback surfacing) are wired end-to-end into normal launches,
staying inactive in shipped builds while `ChecksumPin.UnsetPreAlpha` and
`ReleaseKeyPin.UnsetPreAlpha` remain active (`--picture` and `--help` remain strictly passive and
offline) and waiting only on the real launch release-key pin for unattended apply.

## Build an app

You need [Blood](https://github.com/anomalyco/blood) 0.0.22, and Xcode Command Line Tools 16.3 or
newer on a Mac. `scripts/setup-ci.sh` lists what Linux needs.
After cloning, fetch the packages once:

```bash
blood pkg fetch
```

Then build and package:

```bash
scripts/build.sh constellation
```

```bash
scripts/package.sh constellation
```

The result is in `dist/`: `Constellation.app` on a Mac, a zip on Windows, a tar.gz on Linux.
Run `blood test` for the tests and `scripts/smoke.sh constellation` to try the package against
a made-up daemon.

## Add an app

Make `apps/<name>/` with a Blood package, a `README.md`, a `smoke.py` and
`bundle/{app.env,icon.png}`. Copy Constellation's to start. CI finds it by itself.

## Release an app

1. Set `version` in `apps/<name>/package.blood` and merge it to `main`.
2. Push a tag: `<name>-v<version>`, such as `constellation-v0.1.0`.
3. Approve the `release` environment when GitHub asks.
4. Check the draft release, then publish it.

Run the Release workflow by hand to rehearse all of it without making a release.

Every file gets a GPG signature (`.asc`) and an ML-DSA-65 signature (`.sig`, context
`x0x-applications-v1`). The Mac disk image is also signed with Developer ID and notarized.
The Windows program has no Authenticode signature, because the organization has no
certificate for it.

## License

MIT or Apache-2.0, at your choice.
