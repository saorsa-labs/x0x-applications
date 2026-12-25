# toy-calc (First-Party App Store Fixture)

Minimal deterministic stdio-only calculator Blood binary used by CI sandbox tests and
`scripts/devnet-proof.sh`.

It lives under top-level `fixtures/` (outside `apps/*`) so CI's `Find apps` matrix does not treat
it as a shipping desktop application. It requests only the `.Stdio` capability.

Build manually (packaged inside archives at fixed entrypoint `bin/toy.calc`):

```bash
(cd fixtures/toy-calc && blood check && blood build toy_calc.main -o ../../dist/fixtures/toy.calc)
```
