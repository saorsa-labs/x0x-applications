# x0x App Store v1.1: In-App WebAssembly Architecture and Slice Plan

> **PRE-ALPHA / PRE-LAUNCH TEST.** Slices 11a (core policy), 11b (`--wasm-serve-helper`
> loopback server and browser command/probe contract), 11c (`packages/x0x_wasm_host/`
> runtime-probed macOS WKWebView shim and `--wasm-host-helper`), 11d (UI install &
> launch wiring, archive-bound `--wasm-serve-helper`, parent launch orchestrator
> `wasm_launch.blood`, live off-UI-thread `*.localhost` headless browser isolation probe,
> badges/WebRTC/per-launch media/host-selector/Open-Stop-Focus-Reload/target-bound Reset
> App Storage UI, Slice 11c C shim & `app-store`-only hardened-runtime entitlements carryovers,
> separate live `WebContent` renderer-crash and host-helper crash-reload proofs, and strict
> `studio1` local devnet E2E proof), **11e** (Windows WebView2 native in-app host shim
> `packages/x0x_wasm_host/c/wasm_host_win.c` with vendored `WebView2.h` v`1.0.4443.33`,
> pinned runtime-loaded `WebView2Loader.dll` with zero link-time WebView2 dependency,
> per-`ant_id` user-data folders under `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>`,
> kill-on-close Job Object, navigation/popup/download/media gates, clean browser fallback when
> the runtime is absent, `windows-2025` CI WebView2 proofs in workspace `blood test` + packaged
> `smoke.py` (failing loudly when `X0X_WEBVIEW2_LOADER_DLL` is set yet `--probe` reports
> unsupported), and Slice 11d cleanups) are implemented, and **11f** read-only live ingestion
> (`LinkListing` / quarantined External Directory in `link_listing.blood`, `link_wot.blood`,
> `link_open.blood`, `live.blood`, and the separate External Directory tab in
> `view.blood`/`main.blood`: strict 7-field schema with `deny_unknown_fields`, exact lowercase
> `https://` only, host/IP hygiene including 6to4 (`2002::/16`) and Teredo (`2001::/32`) IPv6
> blocking, derived `canonical_origin`, `<= 90d` expiry, distinct signature context
> `x0x-app-store.link-listing.v1` and `<64-lower-hex-agent>/link/<link_id>` store key grammar,
> live read-only discovery in `live.blood` via `classify_link_store_key` /
> `link_listing.parse_link_store_key` with `live.parse_store_key` still returning `.Unknown`
> for link keys, failing closed when `/identity/revocations` is incomplete (`!revocations_ok`),
> selecting trusted-contact links before non-contacts under bounded `16 KiB` GET and separate
> per-publisher (`MAX_LINKS_PER_PUBLISHER = 16` distinct `store_key`s, reserving `self_keyed`
> keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores so a
> junk-filled non-`self_keyed` store cannot starve genuine links), per-key multi-store copy
> (`MAX_LINK_COPIES_PER_KEY = 8`, preferring `self_keyed` copies first), and hard per-scan
> (`MAX_LINKS_PER_SCAN = 128` GETs) budgets plus a separate `CatalogCache.links` map that
> never consumes manifest budgets or touches `apps` / `live_mode`, same `self_keyed` /
> `writer.verified` provenance rules as manifests, `link_listing.verify_signed_link_envelope`
> producing sealed `VerifiedLinkRecord`, deduplicating authentic higher-`seq` links by
> `store_key` across mirrored stores before expiry filtering (keeping highest `seq` with
> `self_keyed` preferred on tie, blocking resurrection of older `seq` including via newer
> authentic expired revisions), routing through `LiveCatalogResult.links` into
> `view.apply_catalog_update` -> `ExternalDirectoryState.links` (preserving links,
> `stores_scanned`, and `catalog_truncated` while clearing all confirmation previews
> consistently on transient scan errors in both live and seeded modes, stale-interstitial
> clearing, confirm-time WoT warning refresh), and quarantine
> enforced by `external_directory_blocks_app_action` /
> `external_directory_quarantines_clear_selection`, negative-only WoT with zero `good` votes
> and `(dev_agent_id, canonical_origin)` binding, honest `"Catalog"` (seeded) / `"Verified
> Apps"` (live) tab label alongside the contacts-only default External Directory tab excluded
> from default catalog/install/launch/wasm paths, two-step interstitial opening only in the OS
> default system browser (with `main.blood` emitting `"Launching system browser..."` /
> `"Launched system browser"` status text), zero shell interpolation, and a strictly
> allowlisted child environment, zero favicon/preview/liveness fetches, display-only `"Pin on
> Autonomi to unlock WoT rankings"` CTA, and `RecShell` rendered-scene assertions in
> `link_view_tests.blood`; **remaining Slice 11f gaps / not yet done:** no link publish path in
> the app yet (read-only ingestion only), no signed link-attestation wire format or live
> attestation ingestion yet (`external_directory.attestations` stays local/in-memory), and no
> `studio1` live devnet run executed for Slice 11f — unit tests are verified locally on Mac and
> await 4-OS CI on PR #36) is implemented.
> Every shipped safety hold stays in place: the compiled-in first-party allowlist stays empty
> (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`), the release-key pin stays `ReleaseKeyPin.UnsetPreAlpha`
> with no runtime override, `AppManifest` v1 stays frozen at 11 fields, `wasm-web` auto-apply
> stays off, `wasm-wasi` and `connectivity: "x0x"` stay refused, the App Store spends nothing
> (zero real funds / zero mainnet spend, with no Autonomi upload, pinning, or payment in Slice
> 11f), and neither `x0x` nor `ant` core changes.
> Shipping these slices does not lift the hold on public third-party apps.

- **Status:** Locked by 2-of-3 majority consensus.
- **Date:** 2026-12-25 (London).
- **Question from David:** "if some apps are webassembly can they run directly in the app store itself?"
- **Consensus team:** Opus 5.6, Neon, and Helium, run through the ACP harness on `macbook-pro-m5-128gb`.
- **Rounds:** 2 (Round 1 independent proposals, Round 2 adversarial cross-critique and final vote). All 6 outputs returned `rc=0`.
- **Rule:** a decision locks on a 2-of-3 majority. No decision split three ways.
- **Base:** `origin/main` at `d1a1ea1` (Slice 10, PR #17).
- **Builds on:** the 2026-12-24 Wasm-over-WebRTC research consensus and David's three v1.1 calls: hold the quarantined `LinkListing` External Directory until v1.1, refuse browsers that fail `*.localhost` isolation, and give each new `ant_id` fresh storage with explicit export/import.

## 1. Short answer

Yes. A pinned `wasm-web` app can run in a window the App Store opens itself, with no trip to Chrome or Firefox.

- The window is a separate native top-level window owned by a helper process. The helper is the App Store binary re-executed in a helper mode, so there is no second binary to sign or notarise.
- The window is not drawn inside the App Store's own Blood canvas. Blood 0.0.22 has no public way to attach a foreign native view (see section 2).
- The system browser stays available as a fallback and as a user choice. It is the Linux path in v1.1.

## 2. Grounding facts

### Blood 0.0.22 UI and FFI

- `pkg/ui` is a native GPU toolkit: Metal on macOS, D3D12 on Windows, wgpu on Linux. It draws its own widgets. The App Store drives it through `ui.app.Runner`.
- The public API exposes no native window pointer. `Runner.window_handle(id)` and `Window.host_handle()` return an opaque, generation-tagged host handle, not an `NSWindow*`, `HWND`, or `GtkWindow*`.
- `View.surface(key, slot_id, w, h)` is documented as "a native subview placeholder slot (`WKWebView`, `NSView`, etc.)". It resolves a rectangle into `Scene.surface(slot_id)`. But the host ABI has no public call to attach or position a foreign subview, and `ui.app.Runner` does not hand the `ui.Scene` to app code. In-canvas embedding is therefore unavailable in Blood 0.0.22. Revisit only if Blood adds host surface attachment.
- `packages/x0x_win_sandbox/` already proved the C shim pattern: `ffi: Ffi { symbols, c_sources, libs }` with a stub on the other OSes. It compiled and passed on all four CI legs (`macos-arm64`, `linux-x64`, `linux-arm64`, `windows-x64`). `packages/x0x_wasm_host/` reuses that pattern.
- Only plain C `c_sources` are proven in this repo. The macOS shim is C calling the Objective-C runtime through `objc_msgSend`, not a `.m` file.

### CI runners and WebView runtimes

| Leg | Runner | WebView runtime | Build rule |
|---|---|---|---|
| `macos-arm64` | `macos-15` | `WebKit.framework` ships with macOS | C + `libobjc`; `dlopen` WebKit at runtime |
| `windows-x64` | `windows-2025` | Evergreen WebView2 ships with Windows 11; not guaranteed on Windows Server | Pinned vendored `WebView2.h`; explicit loader strategy; probe at runtime |
| `linux-x64` | `ubuntu-24.04` | WebKitGTK not guaranteed, and distro builds lack WebRTC | Host stub only in v1.1 |
| `linux-arm64` | `ubuntu-24.04-arm` | Same as `linux-x64` | Host stub only in v1.1 |

### Engine facts that shape the design

- **macOS:** `WKWebsiteDataStore(forIdentifier:)` (macOS 14+) gives a persistent data store per UUID. Camera and microphone requests go to `WKUIDelegate webView(_:requestMediaCapturePermissionFor:...)`, so the host decides. WebRTC works in WKWebView on macOS.
- **Windows:** WebView2 supports a per-app user data folder and a `PermissionRequested` event. Its process model has a browser process plus renderer processes; a renderer crash raises `ProcessFailed`.
- **Linux:** distribution builds of WebKitGTK (Debian/Ubuntu, Fedora, Arch, the GNOME runtime) ship without WebRTC, which sits behind an experimental build flag. An embedded Linux WebView could not run WebRTC apps.
- **Custom URL schemes:** `WKURLSchemeHandler` responses do not enable cross-origin isolation even with COOP/COEP (WebKit bug 314080), and custom schemes have had origin quirks.
- **WASI engines:** Wasmtime sandboxes Wasm by design and adds guard regions. Wasmi is an interpreter with no JIT. Engine bugs still happen, so untrusted Wasm belongs in a separate OS-sandboxed process that holds no `x0xd` token.

## 3. Locked decisions

| # | Decision | Vote | Locked choice |
|---|---|---|---|
| D1 | Hosting model | 3/3 | Hybrid. A helper-process native WebView window is the default on macOS 14+ and, once Slice 11e lands, on Windows. The `*.localhost` system browser is the fallback and a user option. No in-canvas child view, and no WebView inside the App Store process. |
| D2 | Serving, origin, storage | 3/3 | One hardened loopback server at `http://<52-char-base32-ant-id>.localhost:<persisted-port>/`, plus a dedicated storage container per `ant_id` in the WebView. No custom schemes, no `SetVirtualHostNameToFolderMapping` as the primary path, never `127.0.0.1`. |
| D3 | Process isolation | 2/3 (Opus, Neon) | Two tokenless self-re-exec helper modes: `--wasm-serve-helper` (read-only server) and `--wasm-host-helper` (WebView window). Both branch before Blood UI starts and before any `x0xd` token is loaded. No JavaScript bridge. Helium preferred one helper that also serves. |
| D4 | Permission gating | 3/3 | Default deny. Camera and microphone only when declared in `wasm-app.json` and approved by the user on each launch. Screen capture, geolocation, notifications, clipboard read, popups, downloads, and off-origin navigation are denied. |
| D5 | Linux and missing runtimes | 3/3 on no WebKitGTK | No WebKitGTK shim in v1.1. Linux uses the verified `*.localhost` system browser. A missing WebView runtime on macOS or Windows falls back to the browser. Browsers that fail `*.localhost` isolation are refused, and the user is prompted to use Chrome or Firefox. |
| D6 | WASI phasing | 3/3 | v1.1 ships `wasm-web` only. `target: "wasm-wasi"` is refused at parse time. Revisit in v1.2. |
| D7 | Manifest and bundle contract | 3/3 | `AppManifest` v1 stays frozen at 11 fields with `target: "wasm-web"`. All policy lives in the hashed `wasm-app.json`. The field name `media` won 2/3 (Neon, Helium) over `permissions` (Opus). |
| D8 | `LinkListing` | 3/3 | Quarantined External Directory as David approved: negative-only WoT, 90-day expiry or less, excluded from default search. Added: `https://` only, and links always open in the system browser, never in the in-app host. |
| D9 | CI and build | 3/3 | Plain C shims with no link-time WebView dependency, runtime probes, and a Linux stub. A skipped WebView test prints `SKIPPED` and never counts as acceptance proof. |
| D10 | Slice breakdown | 2/3 (Neon, Helium) | Six slices, 11a to 11f, with 11f able to run in parallel. Opus preferred five slices, folding the `LinkListing` record into 11a and its tab into 11d. |

## 4. Architecture

### 4.1 Processes

1. **App Store process.** Owns the Blood UI, catalog, WoT reads, and `x0xd` access. It never loads a WebView engine. It starts helpers, watches their exit status, and shows crash or close state.
2. **`--wasm-serve-helper`.** A read-only loopback static server shared by the in-app WebView and the system-browser path. It holds no `x0xd` token, gets an allowlisted environment, and inherits no descriptors except its control pipe.
3. **`--wasm-host-helper`.** One per running app. It owns the native WebView window, applies the permission and navigation gates, and holds no `x0xd` token. It exits when its control pipe closes; on Windows a kill-on-close Job Object backs that up.

Both helper modes are the App Store binary re-executed with a mode flag. They branch at the very start of `main`, before `ui.app.Runner` opens and before any `x0xd` configuration or token is read.

The page's security boundary is the engine's renderer sandbox. The helper itself is trusted store code running as the user. The spec does not claim a stronger boundary than that.

### 4.2 Server sandbox caveat

Windows AppContainer and LPAC block loopback traffic by default (and `packages/x0x_win_sandbox/` actively verifies that the AppContainer SID is not loopback-exempt), and `bwrap --unshare-net` cuts the server off from the host loopback. So the server must not be placed in those sandboxes without proof. **Slice 11b decision:** `--wasm-serve-helper` runs as a tokenless helper process relying on loopback-only dual-stack bind (`127.0.0.1` + `::1`), strict exact `Host` allowlist, read-only load-time-verified file table, HTTP hardening, and parent-death stdin EOF exit (backed by Blood's kill-on-close Job Object when spawned via `std.sys.spawn_io` on Windows). Stronger Windows OS containment for the server (such as a restricted token + dedicated Job Object without AppContainer loopback blocking) is deferred to Slice 11e alongside the Windows native host shim. Never claim AppContainer containment for the server. On every OS the loopback-only bind (plus peer-address checks where available without FFI) and exact `Host` allowlist enforce "loopback only".

### 4.3 Serving and origin

- Origin: `http://<52-char-base32-ant-id>.localhost:<persisted-port>/`, where `<52-char-base32-ant-id>` is RFC 4648 lowercase unpadded base32 (`a-z2-7`) of the 32-byte `ant_id`. The port is persisted per install. If another process holds it, the launch is refused; the port never moves, because a new port would orphan storage.
- Bind both `127.0.0.1` and `::1`, so another local process cannot squat the `::1` side and serve into an app's origin. Open the window only after the server reports ready over its pipe.
- At bundle load time the server verifies every entry (path safety, symlink/hardlink/setuid refusal, bounded file count, per-file byte cap, total byte cap, and — when archive bytes and `expected_sha256` are supplied — constant-time archive SHA-256 and per-file cross-check against the archive contents including `wasm-app.json`), records the immutable verified `(rel_path, size, sha256)` table without holding bundle file bytes in memory, and serves only paths present in that table. On every request it performs a bounded no-follow re-read and constant-time SHA-256 re-verification against the recorded digest so post-load tampering fails closed (`403`) without exhausting RAM.
- HTTP hardening carried over unchanged: loopback-only peer address; exact `Host` allowlist (anti DNS rebinding); `GET`/`HEAD` only; `Sec-Fetch-Site` of `none` or `same-origin`; reject `Service-Worker: script`; `Referrer-Policy: no-referrer`; `frame-ancestors 'none'`; COOP/COEP only when `wasm-app.json` opts in.
- **CSP amendment (recorded explicitly).** The earlier research CSP, `default-src 'none'; script-src 'self' 'wasm-unsafe-eval'`, blocks styles, images, fonts, workers, and `fetch()` of the app's own `.wasm`. v1.1 uses:

  ```
  default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self';
  img-src 'self' data: blob:; font-src 'self'; media-src 'self' blob:;
  worker-src 'self'; connect-src 'self' <declared https/wss endpoints>;
  base-uri 'none'; form-action 'none'; frame-ancestors 'none'
  ```

- **macOS origin probe (Slice 11c outcome: Option 1 — `*.localhost` works).** Slice 11c tested whether WKWebView resolves `*.localhost` and treats it as a secure context with cross-origin isolation. Three candidate outcomes were defined:
  1. It works: use `*.localhost` everywhere.
  2. It fails: embedded macOS may use `http://localhost:<persisted-port>/`, only inside WKWebView with that `ant_id`'s own `WKWebsiteDataStore(forIdentifier:)`. In that case "Open in Browser" is disabled on macOS 14+ in-app hosts, because browsers share cookies across ports. For macOS older than 14 or missing the WebView runtime, section 4.7 wins and the app uses the `*.localhost` system-browser path (with isolation verification) even when `macos_origin_probe` is `LocalhostFallback`.
  3. Secure context or cross-origin isolation also fails there: macOS uses the browser path.

  **Recorded Slice 11c probe results (macOS 27.3.1 arm64 local AND macOS 15.8.3 arm64 CI):**
  - On **macOS 27.3.1 arm64**, `mDNSResponder` natively resolves arbitrary `*.localhost` subdomains to loopback (`::1` / `127.0.0.1`), and **Outcome (1) passed directly**: `http://<52-char-base32>.localhost:<port>/` loaded in `WKWebView` with `location.host == <52-char-base32>.localhost:<port>`, `window.isSecureContext === true`, `self.crossOriginIsolated === true`, and `window.__x0xWasmToyReady === true`.
  - On **macOS 15.8.3 arm64** (GitHub Actions `macos-15` runner), direct loading initially failed in CI run `51854681633` with `NSURLErrorDomain:-1003` (`A server with the specified hostname could not be found`) because macOS 15's system resolver (`mDNSResponder`) does not synthesize loopback records for arbitrary `*.localhost` subdomains (only bare `localhost` via `/etc/hosts`).
  - **Process-local resolution fix (keeping D2 unchanged):** `packages/x0x_wasm_host/c/wasm_host_mac.c` attaches a per-process, loopback-only (`127.0.0.1:0`), RFC 1929-credentialed (128-bit `arc4random_buf`) SOCKS5 forwarder to the app's `WKWebsiteDataStore` via the **public macOS 14+** APIs `WKWebsiteDataStore.proxyConfigurations` and `dlopen`'d `Network.framework` (`nw_proxy_config_create_socksv5`, `nw_proxy_config_set_username_and_password`, `nw_proxy_config_add_match_domain(<52-char-label>.localhost)`, `nw_proxy_config_set_failover_allowed(false)`). The forwarder accepts ONLY `127.0.0.1` peers, exact `ATYP=DOMAINNAME` `<52-char-label>.localhost`, and exact `<port>`, forwarding solely to loopback `<port>` without changing the URL/origin, without touching `/etc/hosts`, and without affecting any other host.
  - **Verified macOS 15.8.3 CI result:** GitHub Actions CI run `51857921982` on commit `649b975` passed all 38/38 legs (including `app-store macos-arm64` on `macos-15` / macOS `15.8.3`, 418/418 tests and packaged `App Store.app` smoke). The packaged self-test printed `WASM_HOST_SELFTEST ok=1 probe=supported macos=15.8.3` with `store_id_match=1`, `host_match=1`, `secure_context=1`, `cross_origin_isolated=1`, `wasm_ready=1`, `storage_rw=1`, `ext_nav_blocked=1`, `popup_blocked=1`, `camera_denied=1`, `camera_delegate_denied=1` (`camera_delegate_via=native_hook` on the camera-less runner), `display_native_deny=1`, `display_denied=1`, `display_err=Unavailable`, `display_denied_iframe=1`, `display_iframe_err=Unavailable`, and `proxy_hits=3`, persisted `storage_prev=store:ed2c3645-6278-5443-a6b1-05f45a9820a3` across restart (A2), and kept store B (`69009000-4ad1-5954-b258-b06433e3a72d`) isolated (`storage_prev=none`, `proxy_hits=3`). Decision remains **use `*.localhost` everywhere** (`MacOsOriginProbe.Works`); never switch origins at runtime and never use `127.0.0.1` as an origin.
  - **Packaging and entitlements (Slices 11c + 11d):** inside a packaged macOS `.app` bundle with `Info.plist`, App Transport Security (ATS) blocks cleartext `http://*.localhost` subdomains by default (even though bare `localhost` is exempt). `scripts/package.sh` adds the narrow domain-scoped ATS exception `NSAppTransportSecurity -> NSExceptionDomains -> localhost -> { NSIncludesSubdomains: true, NSExceptionAllowsInsecureHTTPLoads: true }` (exact key sets asserted by `apps/app-store/smoke.py`, with no `NSAllowsArbitraryLoads` or `NSAllowsLocalNetworking`) plus `NSCameraUsageDescription` and `NSMicrophoneUsageDescription` keys to `App Store.app/Contents/Info.plist` only (leaving `constellation` and other apps byte-identical). In Slice 11d, `scripts/package.sh` and `scripts/sign-mac.sh` also apply `app-store`-only macOS hardened-runtime entitlements (`com.apple.security.device.camera` and `com.apple.security.device.audio-input`) while keeping `constellation` untouched, and `apps/app-store/smoke.py` verifies the bundle plist, entitlements, and live `WKWebView` `*.localhost` loading directly on the packaged `App Store.app` binary. `packages/x0x_wasm_host/c/wasm_host_mac.c` also includes the Slice 11d carryovers: SOCKS5 `u2c` ordering guard, `typeof navigator.mediaDevices.getUserMedia === 'function'` display check, normal-mode `WASM_HOST_LOADED`, `WASM_HOST_WEB_PID pid=<pid>` emission on `webView:didFinishNavigation:` (via `_webProcessIdentifier`, enabling live OS-level `com.apple.WebKit.WebContent` termination proofs), fail-closed `X0X_WASM_ERR_LOAD_FAILED` (exit 5), and `x0x_wasm_host_reset_store` using heap-allocated refcounted generation-tagged requests with a `cancelled` flag and monotonic 5 s wait (`pthread_cond_timedwait_relative_np`)—never passing a stack address to `dispatch_async_f`, checking `cancelled`/generation before calling `removeDataStoreForIdentifier:`, and ignoring stale completions from timed-out calls.

### 4.4 Storage

- macOS: `WKWebsiteDataStore(forIdentifier:)`, with the UUID derived from a domain-separated hash of the `ant_id`. macOS older than 14 uses the browser path.
- Windows: one WebView2 user data folder per `ant_id` at `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>` (honouring `LOCALAPPDATA` when set, else `SHGetKnownFolderPath(FOLDERID_LocalAppData)`), where `<uuid>` is derived by the same domain-separated RFC 4122 v5-style hash of `ant_id`.
- System browser: isolation comes from the `*.localhost` origin.
- A new version has a new `ant_id`, so it starts with fresh storage. Users move data with explicit export/import. Engines offer no portable profile dump, so export/import is user-driven through a file save/open flow on the app's own origin. Non-extractable keys cannot be exported, and the UI says so. A "Reset App Storage" action is provided: it binds the exact target listing (`app.id` and short `ant_id`) from the card that opened the confirmation dialog, displays that target `app.id` and short `ant_id` in the confirmation prompt, closes the confirmation dialog if selection changes, re-checks running state and mutual exclusion via `WasmSessionResetGate` / UI `reset_in_flight_ant_id` against the bound target (preventing concurrent launch vs storage reset races), and resets only that bound target via `--wasm-host-helper --reset-store --ant-id <64-hex>` (heap-refcounted generation-tagged `x0x_wasm_host_reset_store` on macOS; direct per-UUID folder deletion under `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>` on Windows). When app uninstall is implemented, uninstall will delete the store.
- In-app and browser storage are separate. The UI warns before switching hosts.

### 4.5 Permissions and WebRTC

- Camera and microphone: denied unless `media` in `wasm-app.json` declares them, then prompted on every launch. macOS also needs camera and microphone usage strings in the packaged app.
- Denied outright in v1.1: screen capture (`getDisplayMedia`), geolocation, notifications, clipboard read, popups, and downloads, except the user-started storage export.
  - **macOS screen-capture denial (Slice 11c):** enforced natively via `WKPreferences._setScreenCaptureEnabled:NO` (requiring both setter and `_screenCaptureEnabled` getter readback `0`, failing closed before creating or loading the `WKWebView` in both normal launches and self-test if either selector is missing or reads back non-zero) and `WKUIDelegatePrivate._webView:requestDisplayCapturePermissionForOrigin:initiatedByFrame:withSystemAudio:decisionHandler:` (plus 4-arg fallback) returning `WKDisplayCapturePermissionDecisionDeny` (`0`), backed by a mandatory document-start `WKUserScript` defence-in-depth patch that captures `Promise`, `DOMException`, and `Object.defineProperty` at document start (failing closed if installation fails). The self-test probes `getDisplayMedia` both in the main frame (`display_denied=1`) and in a fresh src-less `<iframe>` realm (`display_denied_iframe=1`) and requires the native-only signal `display_err=Unavailable` and `display_iframe_err=Unavailable` alongside `display_native_deny=1` (whereas the JS user-script fallback rejects with `NotAllowedError`, so `Unavailable` discriminates genuine native WebKit enforcement).
  - **Headless / camera-less CI self-test fallbacks (labelled explicitly, not acceptance substitutes):**
    - `camera_delegate_via=native_hook`: on camera-less CI runners where WebKit rejects `getUserMedia` with `NotFoundError` before calling `UIDelegate`, the self-test invokes the live `UIDelegate`'s `webView:requestMediaCapturePermissionForOrigin:...` directly with the real captured `WKSecurityOrigin` and asserts `WKPermissionDecisionDeny`. This is a **labelled fallback**, not the WebKit-routed proof (`camera_delegate_via=webkit`, which is required for the recorded local acceptance run).
    - `DeferredHidden` / `UnavailableHeadless`: `DeferredHidden` is accepted ONLY when `document.visibilityState === "hidden"` on an occluded/headless CI display (where W3C Page Visibility forbids granting capture) alongside `camera_delegate_denied=1`; `UnavailableHeadless` is accepted ONLY alongside `camera_err=Unavailable`, `secure_context=1`, `display_native_deny=1`, and `camera_delegate_denied=1` (enforced in `wasm_host_mac.c`, `wasm_host_tests.blood`, `smoke.py`, and `devnet_runner.blood`); any other state (`"visible"`, `"unknown"`, empty) fails closed.
- Top-level navigation outside the app's own origin is blocked. External links open in the system browser only after the user confirms.
- The mandatory pre-launch WebRTC warning stays for apps with `connectivity != "none"`, as previously agreed. Opus argued for showing it on every app; that is a minority view and is not locked.
- For `connectivity: "none"`, removing `RTCPeerConnection` at document start is defence in depth only. CSP cannot restrict WebRTC, a dead HTTP proxy does not stop STUN/TURN UDP, and WKWebView has no public switch to disable WebRTC. The docs say this plainly.
- On the browser path the browser controls permission prompts. The UI says so.

### 4.6 Crash containment

- A renderer crash (`webViewWebContentProcessDidTerminate` on macOS, `ProcessFailed` on Windows) is reported by the helper, which fails closed with a dedicated renderer-crashed exit code (`X0X_WASM_ERR_RENDERER_CRASHED`, exit `8`; load failures exit `5` via `HOST_EXIT_LOAD_FAILED`, timeouts exit `6` via `HOST_EXIT_TIMEOUT`).
- In Slice 11d, the App Store parent (`apps/app-store/wasm_launch.blood`, `view.blood`, `main.blood`) supervises both `--wasm-serve-helper` and `--wasm-host-helper` and distinguishes `.HostCrashed` (helper process termination) from `.RendererCrashed` (WebContent renderer termination):
  - On macOS, both `wasm_launch_tests.blood` and `devnet_runner.blood` prove `.HostCrashed` (killing the `--wasm-host-helper` PID) and `.RendererCrashed` separately by killing the live `com.apple.WebKit.WebContent` PID emitted via `WASM_HOST_WEB_PID pid=<pid>`, proving `webViewWebContentProcessDidTerminate:` -> exit `8` -> `.RendererCrashed`.
  - On Linux and Windows, the macOS `WebContent` renderer-crash test is skipped honestly and never counted as macOS proof.
  - On renderer crash, helper crash, or load failure, the App Store stays running, tears down `--wasm-serve-helper` immediately (zero orphan processes or leaked ports), reports the failure in the UI, and offers **Reload** (reusing the exact same persisted loopback port) or **Stop**.

### 4.7 Linux and missing runtimes

- No WebKitGTK shim in v1.1.
- Linux launches `wasm-web` apps in the verified browser on the same `*.localhost` server, after the live `*.localhost` isolation probe. In Slice 11d, `wasm_browser.blood` implements this live probe against two distinct `*.localhost` origins (`PROBE_ANT_ID_A`, `PROBE_ANT_ID_B`) using a bounded headless Chromium-family browser (no GUI window; temporary `--user-data-dir` using an independent random directory nonce cleaned up on exit), verifying every field of `LocalhostIsolationObservation` (`probe_completed`, `!timed_out`, `both_secure_context`, `distinct_origins_reported`, `storage_isolated`, `cross_origin_read_blocked`) and recording the exact passing browser binary path in `BrowserIsolationProbe`.
  - **Exact probed binary launch (zero OS default-handler fallback):** `wasm_launch.blood` launches **that exact probed browser binary directly** via direct argv (zero shell interpolation; Windows `CreateProcessW` argv quoting without `cmd.exe`), re-verifying executability at both gate and launch time. App Store **never** falls back to OS default URL handlers (`open`, `xdg-open`, `rundll32.exe`) and refuses fail-closed if the probed binary is missing or unavailable at launch time.
  - **Probe environment hygiene and token-free argv:** the headless probe child runs with an explicit strictly allowlisted environment (an empty env snapshot fails closed to an empty env, never inherit-all; secrets such as `X0X_*`, tokens, and keys are never forwarded; Windows allows safe runtime vars such as `SystemRoot`/`WINDIR`/`TEMP`/`TMP`/`USERPROFILE`/`LOCALAPPDATA`/`APPDATA`/`COMSPEC`/system dirs). The per-run 128-bit random probe token is **not** passed in browser `argv` or `--user-data-dir`: the browser opens a static tokenless one-shot `/probe-a` endpoint (consumed on first fetch; subsequent requests return `410 Gone`), which embeds the token in the served HTML/JS for `/probe-b`, `/secret`, and `/report`, while `--user-data-dir` uses an independent random directory nonce.
  - **Probe loopback server hardening:** the ephemeral probe loopback server retries dual-stack `127.0.0.1` + `[::1]` binding on `EADDRINUSE` and multiplexes concurrent accepted client sockets with a 2 s read deadline so Windows headless Chrome/Edge preconnect/Happy-Eyeballs sockets do not block probe delivery under load.
  - `main.blood` runs the probe off the UI thread in normal mode (never during `--picture`/`--help`) and wires the result into `wasm_ui.browser_isolation`. If no probeable headless Chromium-family browser is installed on the host (for example, a Firefox-only machine or minimal CI runner) or on timeout/error, the probe fails closed to `.Unknown` (never inventing `.Pass`) and refuses browser launch with Chrome/Firefox guidance.
- A Chromium `--app=` window with a per-`ant_id` profile is optional, not required. If offered, it must be probed (Snap/Flatpak confinement can redirect `--user-data-dir`), refused when isolation cannot be proven, and labelled as an external app window.
- If the WebView runtime is missing on macOS or Windows, or the host is older than macOS 14, the app uses the browser path (subject to the same live `*.localhost` isolation probe).

## 5. Manifest and bundle contract

### 5.1 `AppManifest` v1

Frozen at its 11 fields: `app_id`, `dev_agent_id`, `version`, `seq`, `target`, `ant_id`, `sha256`, `byte_size`, `recovery_key`, `payout_addr`, `expiry`. `target: "wasm-web"` is the v1.1 target. `target: "wasm-wasi"` and any unknown target are refused.

### 5.2 `wasm-app.json` (inside the hashed bundle)

```json
{
  "format_version": 1,
  "entry": "index.html",
  "connectivity": "none | manual | external | x0x",
  "declared_endpoints": ["wss://...", "stun:..."],
  "cross_origin_isolated": false,
  "media": []
}
```

- `media` is a subset of `["camera", "microphone"]` and defaults to `[]`.
- `wasm-app.json` is capped at 16,384 bytes (enforced before parsing); unknown fields, duplicate keys, unknown `format_version`, and unknown enum values fail closed.
- `none`, `manual`, and `x0x` require empty `declared_endpoints` (a manual-signalling app that uses public STUN/TURN must declare `external` so the Third-Party Servers badge and WebRTC warning apply). `external` requires at least one.
- `declared_endpoints` accepts only `https`/`wss` for network endpoints (canonically re-serialised before CSP `connect-src` emission) and RFC 7064/7065 `stun`/`turn`/`turns` for WebRTC disclosure (never emitted in CSP; `stuns:` is rejected). All declared endpoints (including `stun`/`turn`/`turns` disclosure entries) reject query strings (e.g. `?transport=udp|tcp`) and fragments in v1.1. Loopback, private, link-local, and all IPv4-mapped IPv6 (`::ffff:0:0/96`) literal hosts are rejected. Public IPv4/IPv6 literal `https`/`wss` endpoints pass host hygiene and are emitted in canonical form, though CSP3 host-source grammar does not match IPv6 literals and engines vary on IPv4 literals (failing closed); apps should use public DNS hostnames for `https`/`wss`. Host hygiene is not the security boundary: a public hostname can still resolve to a loopback address. The real boundary is that the helper holds no `x0xd` token and `x0xd` checks `Origin`/`Host`.
- `entry` path safety is validated via `x0x_base.archive.validate_path` at parse time (Slice 11a); verifying that `entry` exists as a regular file inside the verified bundle happens at bundle load time (Slice 11b).
- `connectivity: "x0x"` parses but refuses to launch in v1.1, because the signalling bridge is v2.
- No `hosting` field and no `window` field. The bundle never picks the host, and the window title comes from the manifest, so a bundle cannot spoof it.
- Because `wasm-app.json` is inside the archive, the `(ant_id, sha256)` WoT attestations bind the declared servers and media permissions too.
- `wasm-web` keeps `good`/`caution`/`scam` WoT on `(ant_id, sha256)`, the "Pinned Web App" badge, the "Third-Party Servers" badge when `connectivity == "external"`, and auto-apply off.

### 5.3 `LinkListing`

`LinkListing { link_id, dev_agent_id, title, summary, url, seq, expiry <= 90d }` (`deny_unknown_fields`, payload `<= 4096` B) is a separate record signed under distinct context `x0x-app-store.link-listing.v1` and stored under `<64-lower-hex-agent>/link/<link_id>`. Rules: exact lowercase `https://` only with host/IP hygiene (including 6to4 `2002::/16` and Teredo `2001::/32` IPv6 blocking) and derived `canonical_origin`; negative-only `caution`/`scam` WoT bound to `(dev_agent_id, canonical_origin)` with zero `good` votes (flags against other publishers sharing a host surface via a separate neutral notice without smearing); contacts-only default in a separate quarantined External Directory tab alongside the honest `"Catalog"` (seeded) / `"Verified Apps"` (live) primary tab; excluded from default catalog, search, install, launch, and `wasm-web` paths (quarantine enforced via the pure exported predicate `external_directory_blocks_app_action`); zero favicon, preview, or liveness fetches; two-step confirmation interstitial opening only in the OS default system browser (with `main.blood` emitting `"Launching system browser..."` / `"Launched system browser"` status text) via direct argv without shell interpolation and with a strictly allowlisted child environment; display-only `"Pin on Autonomi to unlock WoT rankings"` CTA with zero Autonomi upload, pinning, or payment; never loaded in the in-app host.

Live read-only ingestion is wired in `live.blood`: it fails closed when `/identity/revocations` is incomplete (`!revocations_ok`), discovers `<64-lower-hex-agent>/link/<link_id>` keys via `classify_link_store_key` / `link_listing.parse_link_store_key` (while `live.parse_store_key` still returns `.Unknown` for link keys so kind confusion is impossible), selects trusted-contact link publishers before non-contacts, caps each publisher at `MAX_LINKS_PER_PUBLISHER = 16` distinct `store_key`s (reserving `self_keyed` keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores so a junk-filled non-`self_keyed` store cannot starve genuine links), schedules up to `MAX_LINK_COPIES_PER_KEY = 8` multi-store copies per selected key (preferring `self_keyed` copies first) within the hard `MAX_LINKS_PER_SCAN = 128` bounded `16 KiB` GET cap and a separate `CatalogCache.links` map (never consuming manifest budgets or touching `apps` / `live_mode`), enforces the same `self_keyed` / `writer.verified` provenance rules as manifests, verifies with `link_listing.verify_signed_link_envelope` (`x0x-app-store.link-listing.v1`, sealed `VerifiedLinkRecord`), deduplicates authentic higher-`seq` links by `store_key` across mirrored stores before expiry filtering (keeping highest `seq` with `self_keyed` preferred on tie, blocking resurrection of older `seq` including via newer authentic expired revisions), and routes verified links through `LiveCatalogResult.links` into `view.apply_catalog_update` -> `ExternalDirectoryState.links` (preserving links, `stores_scanned`, and `catalog_truncated` while clearing all confirmation previews consistently across transient scan errors in both live and seeded modes, clearing stale interstitials on change/disappearance, and refreshing WoT warnings at confirm time).

**Not yet done in Slice 11f:**
- **No link publish path** in the app yet (read-only ingestion from scanned app-store stores).
- **No signed link-attestation wire format or live attestation ingestion** yet (`external_directory.attestations` stays local/in-memory; negative warnings on external links can only appear from network data once a signed link-attestation wire format is defined and ingested).
- **No `studio1` live devnet run** has been executed for Slice 11f (unit tests, including `RecShell` rendered-scene assertions in `link_view_tests.blood`, are verified locally on Mac and await 4-OS CI on PR #36).

## 6. WASI (v1.2 candidate)

v1.1 refuses `wasm-wasi`. A later design must guarantee:

- a separate OS-sandboxed worker process with no `x0xd` token and a cleared environment;
- no network and no preopened directories by default, with each capability declared in hashed metadata and granted by the user;
- memory, CPU, wall-time, and output limits;
- an interpreter-first evaluation (Wasmi) for untrusted code, with Wasmtime only if its hardening and a pinned version with a security-update policy justify it;
- the same `(ant_id, sha256)` WoT binding.

## 7. CI and build rules

- `packages/x0x_wasm_host/` declares `ffi` like `packages/x0x_win_sandbox/`, with a stub C file on legs that have no host.
- No link-time dependency on WebKit, WebView2, WebKitGTK, or GTK. Engines are loaded at runtime and probed.
- Windows (Slice 11e):
  - **Vendored SDK & provenance:** official `Microsoft.Web.WebView2` NuGet package v`1.0.4443.33` (BSD-3-Clause), downloaded from `https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4443.33/microsoft.web.webview2.1.0.4443.33.nupkg`:
    - `.nupkg` SHA-256: `a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b`
    - `build/native/include/WebView2.h` (raw CRLF in `.nupkg`) SHA-256: `730fa7bf0c90f0f3caebff4a2fd3827afa894c67bbc8fe06ffff0037183c9198`
    - `packages/x0x_wasm_host/c/vendor/WebView2.h` (LF-normalized) SHA-256: `b38cd0c04bbbb379b595869f285be8f2e88997b5ad384e0a8df5ccb77de6078b`
    - `build/native/x64/WebView2Loader.dll` SHA-256: `dd047a017443d2464760e48a135908e95a87d4b2a08e12e2b60ce54d94596044`
    - `LICENSE-WebView2.txt` SHA-256: `0af8f1b807512aae39c2ac1aa4d0cae65cabecb6fd554b8439a5162a0d6eca55`
  - **Proven loader strategy (zero link-time WebView2 dependency):** `packages/x0x_wasm_host/c/wasm_host_win.c` includes the vendored C-interface `WebView2.h` (no hand-written COM vtables, no undocumented runtime entry points) and dynamically loads the official `WebView2Loader.dll` at runtime via `LoadLibraryExW` (`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32`) strictly from `<exe_dir>` (never CWD, `PATH`, or env DLL planting), resolving `GetAvailableCoreWebView2BrowserVersionString` and `CreateCoreWebView2EnvironmentWithOptions` via `GetProcAddress`. `scripts/package.sh` packages `WebView2Loader.dll` and `LICENSE-WebView2.txt` beside `app-store.exe` (and in `<dir>.zip`) for `app-store` only (`constellation` untouched); `apps/app-store/smoke.py` verifies both packaged files and parses the PE import + delay-import tables in pure Python to prove zero link-time WebView2 dependency. `wasm_dev_cache.blood` stages `WebView2Loader.dll` beside cached `wasm-host.exe` when `X0X_WEBVIEW2_LOADER_DLL` is set.
  - **CI proof pipeline (`.github/workflows/build.yml` on `windows-2025` for `app-store`):**
    1. `scripts/setup-ci.sh` downloads and SHA-256-verifies the pinned `WebView2Loader.dll` and exports `X0X_WEBVIEW2_LOADER_DLL`.
    2. `scripts/prebuild-wasm-helpers.sh` stages `WebView2Loader.dll` beside the cached `wasm-host.exe`.
    3. The workspace `Test` step (`blood test`) runs `x0x_app_store.wasm_host` and `x0x_app_store.wasm_launch`, proving real Windows WebView2 `--probe`, `--self-test` (including `bridge_absent=1`, `job_assigned=1`, `store_id_match=1`, `perm_saves_in_profile_ok=1`, `download_native_deny=1`, and `display_native_deny=1`), EOF/QUIT lifecycle, `HOST_EXIT_LOAD_FAILED`, `--reset-store`, and `taskkill /F` crash-reload with zero surviving `msedgewebview2.exe` orphans — failing loudly if `X0X_WEBVIEW2_LOADER_DLL` is set yet `--probe` reports unsupported, and printing explicit `SKIPPED: WebView2 runtime absent` locally when unset.
    4. `scripts/package.sh app-store` SHA-256-verifies and bundles `WebView2Loader.dll` + `LICENSE-WebView2.txt`.
    5. `scripts/smoke.sh app-store` (`apps/app-store/smoke.py`) verifies the packaged directory/zip, PE import/delay-import zero-WebView2 check, and `--wasm-host-helper --probe` (failing loudly with non-zero exit if `X0X_WEBVIEW2_LOADER_DLL` is set yet `--probe` reports unsupported).
- Parser, CSP, origin, server, and launch-planner tests run on all four legs. Real WebView tests run where the runtime probe succeeds; otherwise they print `SKIPPED: WebView2 runtime absent` (never a silent skip). A skip is not proof. Each native host slice needs one recorded real run.

## 8. Slice plan

| Slice | Scope | Acceptance proof |
|---|---|---|
| **11a** Core policy | `apps/app-store/` only: strict `wasm-app.json` parser and validator (`format_version`, `media`, endpoint checks, `connectivity: "x0x"` launch refusal), CSP builder with the amended policy, base32 `*.localhost` origin formatter, launch planner (pure decision: in-app, browser, or refuse, from host facts), and refusal of `wasm-wasi`. `AppManifest` v1 unchanged. Nothing launches. Plus this spec. | Golden and hostile-input unit tests on all four CI legs; `wasm-web` install stays refused until the later slices enable it. |
| **11b** Server and browser path | `--wasm-serve-helper`; HTTP hardening; dual-stack bind and port-conflict refusal; bundle size cap and hash check; server sandbox decision (section 4.2); browser launch command builder and `*.localhost` isolation probe decision contract (`packages/x0x_wasm_host/` skeleton moves to **11c** alongside `wasm_host_mac.c`). | HTTP hardening, traversal, service-worker, squatted-port, and no-token/real-process helper tests on all four legs (live browser CSP load and two-`ant_id` browser storage isolation proof move to **11d** alongside the UI/browser integration). |
| **11c** macOS host | `wasm_host_mac.c` (C + `objc_msgSend`, `dlopen` WebKit + `Network.framework`); `--wasm-host-helper`; per-`ant_id` `WKWebsiteDataStore(forIdentifier:)`; process-local SOCKS5 exact-host loopback mapping via `WKWebsiteDataStore.proxyConfigurations`; permission, navigation, popup, and download gates; origin probe first. | Recorded real runs on macOS 15.8.3 CI (run `51857921982` on `649b975`: 38/38 legs green, packaged `ok=1`, `proxy_hits=3`, `host_match=1`, `secure_context=1`, `cross_origin_isolated=1`, storage persistence across restart, isolated store B) + local macOS 27.3.1: Wasm fixture renders over `*.localhost`, two `ant_id` stores are isolated, undeclared camera and screen capture (fail-closed native `_setScreenCaptureEnabled:NO` proven via `display_err=Unavailable` and `display_iframe_err=Unavailable` in main frame + fresh src-less iframe) are denied; `webViewWebContentProcessDidTerminate:` is registered and wired to fail closed with `X0X_WASM_ERR_RENDERER_CRASHED` (the live renderer-kill test exercising that path and verifying the App Store parent stays alive moves to **11d** alongside parent supervision). |
| **11d** UI and `studio1` E2E (**implemented**) | `wasm-web` install enabled with auto-apply off (`manifest.blood`, `publish.blood`, `actions.blood`); archive-bound `--wasm-serve-helper` + parent launch orchestrator (`wasm_launch.blood`); live off-UI-thread `*.localhost` browser isolation probe (`wasm_browser.blood` via bounded headless Chromium-family browser across two distinct `*.localhost` origins, recording the exact passing browser binary path in `BrowserIsolationProbe`, strictly allowlisted child env failing closed on empty snapshot with zero secrets/`X0X_*`, tokenless one-shot `/probe-a` returning `410 Gone` after first fetch and embedding the 128-bit token only in served HTML/JS for `/probe-b`/`/secret`/`/report`, independent random `--user-data-dir` nonce, dual-stack `127.0.0.1` + `[::1]` `EADDRINUSE` retry + concurrent socket multiplexing with 2 s read deadline, failing closed to `.Unknown` with Chrome/Firefox guidance when no probeable browser is installed — never inventing `.Pass`); exact-probed-binary direct-argv launch (zero shell interpolation, Windows `CreateProcessW` argv quoting without `cmd.exe`, executability re-verified at gate and launch time, **never** falling back to OS default URL handlers `open`/`xdg-open`/`rundll32.exe`, failing closed if unavailable); UI badges (`Pinned Web App`, `Third-Party Servers`), WebRTC warning (`connectivity != "none"`), per-launch unchecked camera/microphone approvals, In-App vs System Browser selector with host-switch storage warning, Open/Stop/Focus/Reload, target-bound Reset App Storage (explicit `app.id` + short `ant_id` in confirmation dialog, dismissed on selection change, backed by heap-refcounted generation-tagged `x0x_wasm_host_reset_store` with cancellation and monotonic 5 s wait), storage export/import & non-extractable keys guidance; Slice 11c C shim (`WASM_HOST_WEB_PID pid=<pid>` emission, heap-safe reset) & `app-store`-only hardened-runtime entitlements carryovers (`constellation` untouched); `studio1` local devnet E2E scenario (`devnet_runner.blood`, `scripts/devnet-proof.sh`). | Headless UI screenshots on all four CI legs; `UnavailableHeadless` display-capture fallback gated on `camera_err=Unavailable`, `secure_context=1`, `display_native_deny=1`, and `camera_delegate_denied=1`; parallel macOS WebKit tests use dedicated per-test `ant_id`/store UUIDs so concurrent `reset_store` calls cannot collide; separate `.HostCrashed` (host-helper kill) and live macOS `.RendererCrashed` (`com.apple.WebKit.WebContent` kill via `WASM_HOST_WEB_PID` -> `webViewWebContentProcessDidTerminate:` -> exit `8`) + Reload reusing exact persisted port + zero-leak teardown proofs (Linux/Windows skip the macOS renderer test honestly without counting a skip as macOS proof); live `studio1` local devnet E2E run where `scripts/devnet-proof.sh` refuses to print `PASS` (exits non-zero) on macOS unless `wasm_web_host_status == "wkwebview-verified"` and `wasm_web_renderer_crash_ok == true` (publish -> discover -> download -> verify -> install -> archive-bound `--wasm-serve-helper` -> `WKWebView` self-test -> fresh storage on v2 `ant_id` -> separate host-helper and live `WebContent` renderer crash & reload -> Reset App Storage -> clean teardown) with zero mainnet spend and `FIRST_PARTY_DEV_AGENTS_COUNT = 0` preserved in shipped builds. |
| **11e** Windows host (**implemented**) | `packages/x0x_wasm_host/c/wasm_host_win.c`; vendored `WebView2.h` (`Microsoft.Web.WebView2` v`1.0.4443.33`, BSD-3-Clause) and pinned runtime-loaded `WebView2Loader.dll` (loaded strictly from `<exe_dir>`, packaged with `LICENSE-WebView2.txt` for `app-store` only, zero link-time WebView2 dependency verified by PE import inspection in `smoke.py`); per-`ant_id` user data folder at `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>`; kill-on-close Job Object; `ProcessFailed` renderer-crash reporting; navigation/popup/download/media gates; clean browser fallback when WebView2 runtime is absent (`LaunchPlanInput.windows_host_landed` defaults to `true`); OS-neutral `ProbeResult`/`ParsedHostProbe` (`major`/`minor`/`patch`, all 3 required on `status=supported`); Slice 11d cleanups (`WasmLaunchAck` binding confirmed host mode to refuse silent In-App <-> Browser switches, `WasmSessionResetGate` + UI `reset_in_flight_ant_id` mutual exclusion for launch vs storage reset, isolated temp `HOME`/`LOCALAPPDATA` in reset tests). | `.github/workflows/build.yml` on `windows-2025` for `app-store`: `scripts/setup-ci.sh` downloads and SHA-256-verifies `WebView2Loader.dll` (`X0X_WEBVIEW2_LOADER_DLL`), `scripts/prebuild-wasm-helpers.sh` stages `WebView2Loader.dll` beside cached `wasm-host.exe`, the workspace `Test` step (`blood test`) runs `x0x_app_store.wasm_host` and `x0x_app_store.wasm_launch` (proving real Windows WebView2 `--probe`, `--self-test` including origin, secure context, cross-origin isolation, storage persistence across restarts, two-`ant_id` store isolation, `bridge_absent=1`, `job_assigned=1`, `store_id_match=1`, `perm_saves_in_profile_ok=1`, `download_native_deny=1`, `display_native_deny=1`, external nav/popup/camera/display denial, EOF/QUIT lifecycle, `HOST_EXIT_LOAD_FAILED`, `--reset-store` directory removal, and `taskkill /F` crash-reload with zero surviving `msedgewebview2.exe` orphans), `scripts/package.sh app-store` verifies SHA-256 and bundles `WebView2Loader.dll` + `LICENSE-WebView2.txt`, and `scripts/smoke.sh app-store` (`apps/app-store/smoke.py`) verifies the packaged directory/zip, PE import/delay-import zero-WebView2 check, and `--wasm-host-helper --probe` (both `blood test` and `smoke.py` fail loudly with non-zero exit if `X0X_WEBVIEW2_LOADER_DLL` is set yet `--probe` reports unsupported; clean browser fallback and `SKIPPED: WebView2 runtime absent` locally when unset). A CI `SKIPPED` does not count. |
| **11f** `LinkListing` (parallel; **read-only live ingestion implemented**) | Strict 7-field `LinkListing` parser & validator (`link_listing.blood`: `deny_unknown_fields`, payload `<= 4096` B, exact lowercase `https://` only, host/IP hygiene including 6to4 `2002::/16` & Teredo `2001::/32` IPv6 blocking, derived `canonical_origin`, `<= 90d` expiry, distinct signature context `x0x-app-store.link-listing.v1`, sealed `VerifiedLinkRecord` via `verify_signed_link_envelope`, and `<64-lower-hex-agent>/link/<link_id>` store key grammar); live read-only store discovery in `live.blood` failing closed when `/identity/revocations` is incomplete (`!revocations_ok`), discovering keys via `classify_link_store_key` / `link_listing.parse_link_store_key` (`live.parse_store_key` still returns `.Unknown` for link keys so kind confusion is impossible), selecting trusted-contact links before non-contacts under bounded `16 KiB` GET, separate per-publisher (`MAX_LINKS_PER_PUBLISHER = 16` distinct `store_key`s, reserving `self_keyed` keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores so a junk-filled non-`self_keyed` store cannot starve genuine links), per-key multi-store copy (`MAX_LINK_COPIES_PER_KEY = 8`, preferring `self_keyed` copies first), and hard per-scan (`MAX_LINKS_PER_SCAN = 128` GETs) budgets, and a separate `CatalogCache.links` map (never consuming manifest budgets or touching `apps` / `live_mode`), enforcing the same `self_keyed` / `writer.verified` provenance rules as manifests, deduplicating authentic higher-`seq` links by `store_key` across mirrored stores before expiry filtering (keeping highest `seq`, `self_keyed` preferred on tie, blocking resurrection of older `seq` including via newer authentic expired revisions), and routing through `LiveCatalogResult.links` into `view.apply_catalog_update` -> `ExternalDirectoryState.links` (preserving links, `stores_scanned`, and `catalog_truncated` while clearing all confirmation previews consistently on transient scan errors in both live and seeded modes, clearing stale interstitials on change/disappearance, refreshing WoT warnings at confirm time, and enforcing quarantine via the pure exported predicates `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection`); negative-only WoT & visibility filter (`link_wot.blood`: `Caution`/`Scam` only, zero `good` votes, `(dev_agent_id, canonical_origin)` binding with separate neutral shared-host notice, contacts-only default); two-step interstitial & OS default system-browser opener (`link_open.blood`: direct argv with zero shell interpolation, strictly allowlisted child env, never loaded in the in-app host, display-only `"Pin on Autonomi to unlock WoT rankings"` CTA with zero Autonomi upload/pinning/payment); quarantined External Directory tab alongside honest `"Catalog"` (seeded) / `"Verified Apps"` (live) tab label in `view.blood`/`main.blood` (with `main.blood` emitting `"Launching system browser..."` / `"Launched system browser"` status text and enforcing `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection` guards), excluded from default catalog/search/install/launch/wasm paths; zero favicon/preview/liveness fetches; `RecShell` rendered-scene assertions in `link_view_tests.blood`. | Unit tests on all four legs (`good` rejected, expiry enforced, absent from default search); `studio1` run. **Status:** Live read-only ingestion into External Directory is wired and verified by unit tests (including `RecShell` rendered-scene and ingestion-to-view tests) locally on Mac; 4-OS CI awaits PR #36. **Remaining follow-ups / not yet done:** no `studio1` live devnet run has been executed for Slice 11f, no link publish path exists in the app yet (read-only ingestion only), and no signed link-attestation wire format or live attestation ingestion exists yet (`external_directory.attestations` stays local/in-memory; negative warnings on external links can only appear from network data once a signed link-attestation wire format is defined and ingested). |

## 9. Slice 11a brief

- **Branch:** `feat/app-store-wasm-core-policy` from `origin/main`.
- **Files:** new `apps/app-store/wasm_policy.blood` and `apps/app-store/wasm_policy_tests.blood`. Touch `apps/app-store/manifest.blood` only if a test needs to confirm the frozen 11-field schema; do not add fields. Do not edit `packages/x0x_base/`, `packages/x0x_win_sandbox/`, `apps/constellation/`, or any other app.
- **Build:**
  1. Parse `wasm-app.json` with unknown fields denied. Require `format_version == 1`. Validate `entry` as a safe relative archive path using the existing `x0x_base.archive` path rules. Validate `connectivity`, `declared_endpoints`, `cross_origin_isolated`, and `media`.
  2. Build the amended CSP string from the validated policy.
  3. Format the origin `http://<52-char-base32-ant-id>.localhost:<port>/` from the canonical 64-hex `ant_id`.
  4. Write a pure launch planner that takes host facts (OS, macOS version, WebView runtime present, `*.localhost` isolation result, browser isolation result) and returns in-app WebView, system browser, or refuse with a reason. Linux always plans the browser path in v1.1. `connectivity: "x0x"` always refuses.
  5. Keep `wasm-web` refused for install and auto-apply in this slice, and refuse `wasm-wasi`.
- **Proof:** golden fixtures plus hostile inputs (unknown fields, bad versions, loopback/private endpoints, undeclared media values, path traversal in `entry`, oversized JSON) on all four CI legs. No network, no process launch, no spend.
- **Gate:** green 4-OS CI plus exact-head Fable 5.2 and blind Helium `APPROVE`.

## 10. Open probes (not decisions)

- **Does WKWebView resolve `*.localhost` as a secure context?** **Resolved in Slice 11c (Outcome 1 — works, with macOS 14/15 process-local host mapping):** on macOS 27.3.1 `mDNSResponder` resolves `*.localhost` directly, whereas on macOS 15.8.3 (`macos-15` CI) direct lookup failed in run `51854681633` with `NSURLErrorDomain -1003`. `wasm_host_mac.c` maps ONLY the exact validated `<52-char-label>.localhost:<port>` to loopback inside its own process via the public macOS 14+ `WKWebsiteDataStore.proxyConfigurations` + `Network.framework` SOCKS5 API (no `/etc/hosts` edits, no origin change). Verified on macOS 15.8.3 in CI run `51857921982` on `649b975` (`ok=1`, `proxy_hits=3`, `host_match=1`, `secure_context=1`, `cross_origin_isolated=1`, storage persistence across restart, isolated second store) and locally on macOS 27.3.1. Use `*.localhost` everywhere; never switch origins at runtime and never use `127.0.0.1`.
- **Can the loopback server run inside a Windows sandbox that still reaches loopback?** **Resolved in Slice 11b (section 4.2):** `--wasm-serve-helper` runs as a tokenless helper process (not inside AppContainer/LPAC, which blocks loopback); stronger Windows server containment without loopback blocking is deferred to Slice 11e.
- **Which WebView2 loader strategy works without undocumented entry points?** **Resolved in Slice 11e:** vendor `WebView2.h` from official `Microsoft.Web.WebView2` v`1.0.4443.33` (BSD-3-Clause, SHA-256 pinned in section 7), package the official `x64` `WebView2Loader.dll` + `LICENSE-WebView2.txt` beside `app-store.exe` (and in `<dir>.zip`, `app-store` only), and load it at runtime via `LoadLibraryExW` (`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32`) strictly from `<exe_dir>` with zero link-time WebView2 dependency (verified by PE import/delay-import inspection in `smoke.py`).
- **Is the WebView2 runtime present on the `windows-2025` runner?** Proved and recorded on `windows-2025` in `.github/workflows/build.yml` via `scripts/setup-ci.sh` (`X0X_WEBVIEW2_LOADER_DLL`), `scripts/prebuild-wasm-helpers.sh` (staging `WebView2Loader.dll` beside cached `wasm-host.exe`), workspace `Test` (`blood test` running `x0x_app_store.wasm_host` and `x0x_app_store.wasm_launch`), `scripts/package.sh app-store`, and `scripts/smoke.sh app-store` (`apps/app-store/smoke.py` `--probe`) — both `blood test` and `smoke.py` fail loudly with non-zero exit when `X0X_WEBVIEW2_LOADER_DLL` is set yet `--probe` reports unsupported; locally when unset they print `SKIPPED`, and a skip never counts as proof.
