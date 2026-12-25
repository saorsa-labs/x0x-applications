# toy-hello (First-Party App Store Fixture)

Minimal headless Blood binary used exclusively by `scripts/devnet-proof.sh` to prove the
end-to-end build -> package (deterministic USTAR `.tar.gz`) -> quote -> local devnet upload ->
read-back -> sign -> publish -> Web-of-Trust discovery -> verified download -> verified install
pipeline on `studio1`.

It lives under top-level `fixtures/` (outside `apps/*`) so CI's `Find apps` matrix does not treat
it as a shipping desktop application. It requests only the `.Stdio` capability.

Build manually on macOS arm64 (packaged inside archives at fixed entrypoint `bin/toy.hello`):

```bash
(cd fixtures/toy-hello && blood build toy_hello.main -o ../../dist/fixtures/toy.hello)
```
