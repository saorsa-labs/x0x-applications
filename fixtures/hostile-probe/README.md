# hostile-probe (Sandbox Containment Test Fixture)

Non-shipping Blood test binary used by `x0x_base.sandbox` integration tests on macOS and Linux to
prove that OS sandboxing (`sandbox-exec` Seatbelt on macOS, `bubblewrap` on Linux) actually denies:

- Reading a marker file in host `$HOME`
- Reading `~/.x0x/api-token`
- Reading another app's private data directory
- Writing inside its own installed app directory
- Connecting to a live loopback TCP listener on `127.0.0.1`
- Opening an outbound network socket (`192.0.2.1:80`)
- Signalling the parent process (`kill(parent_pid, 0)`)
- Inheriting forbidden host/x0x/wallet/display environment variables

Each denial is paired with an unsandboxed control run proving the probe succeeds outside the
sandbox and is denied inside the sandbox.

Build manually:

```bash
(cd fixtures/hostile-probe && blood build hostile_probe.main -o ../../dist/fixtures/hostile.probe)
```
