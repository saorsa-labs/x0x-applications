# upgrade.probe (non-shipping CI fixture)

Minimal pure-Blood CLI fixture built into `dist/fixtures/upgrade.probe[.exe]` before `blood test`
on all 4 CI legs (`macos-arm64`, `linux-x64`, `linux-arm64`, `windows-x64`).

Lives under `fixtures/` (outside `apps/*`) so it is never packaged as a shipping app.
Used by `apps/app-store/self_upgrade_tests.blood` to prove real-process behaviour on every OS:

- Detached child survival after parent exit (`--spawn-detached-and-exit` + `--detached-worker`).
- Cross-process exclusive non-blocking lock contention (`--hold-lock`).
- Real executable / macOS `.app` bundle / Linux package-dir / Windows running-`.exe` self-swap,
  health confirmation (`--v2-confirm`), early-crash rollback (`--crash-exit`), timeout/hang
  rollback (`--hang` with `--hold-ms`), and detached relaunch of the restored build (`--relaunch-marker`).
