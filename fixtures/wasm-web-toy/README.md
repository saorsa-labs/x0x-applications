# wasm-web-toy

Minimal first-party `wasm-web` fixture bundle for Slice 11b verification.

- `app.wasm`: minimal valid 8-byte WebAssembly module (`00 61 73 6d 01 00 00 00`).
- `index.html`: loads `app.js` via `<script src="./app.js">` (no inline script, matching the amended v1.1 CSP `script-src 'self' 'wasm-unsafe-eval'`).
- `app.js`: fetches `./app.wasm` and instantiates it with `WebAssembly.instantiate`.
- `wasm-app.json`: `format_version: 1`, `entry: "index.html"`, `connectivity: "none"`, `declared_endpoints: []`, `cross_origin_isolated: true` (enabling COOP/COEP headers), `media: []`.
