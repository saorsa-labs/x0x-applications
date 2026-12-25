# toy-notes (First-Party App Store Fixture)

Minimal private-data-directory notes Blood binary used by CI sandbox tests and
`scripts/devnet-proof.sh`. Writes and reads back `note.txt` strictly inside its current working
directory (the sandboxed per-app `0700` data directory on macOS Seatbelt and Linux `bwrap`).

It lives under top-level `fixtures/` (outside `apps/*`) so CI's `Find apps` matrix does not treat
it as a shipping desktop application. It requests only `.Fs` and `.Stdio` (no network, no env, no
process capabilities).

Build manually (packaged inside archives at fixed entrypoint `bin/toy.notes`):

```bash
(cd fixtures/toy-notes && blood check && blood build toy_notes.main -o ../../dist/fixtures/toy.notes)
```
