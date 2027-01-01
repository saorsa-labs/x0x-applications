# x0x App Store

> **PRE-ALPHA / PRE-LAUNCH TEST**
>
> This package is an early desktop client for the decentralized x0x App Store written in Blood.
> It connects read-only to a local `x0xd` daemon for catalog discovery and Web-of-Trust reads,
> wires pre-window startup journal recovery and post-render health confirmation, runs pin-gated
> `x0x` auto-install / stopped-daemon startup on normal launches (failing closed on
> `ChecksumPin.UnsetPreAlpha` with zero network requests), offers one-click on-demand `ant`
> bootstrap when downloads are requested while `ant` is missing, and supports explicit
> user-triggered **Download & Verify** and **Install Verified** actions for live store listings
> (with a fallback catalog of 3 invented first-party toy apps when no live listings are present).
> There are **no automatic app downloads, no automatic app installs, no auto-launched apps, no
> automatic uploads, and no active payments** in this pre-alpha build.

Developers listing an existing app that is not written in Blood: see [docs/developers/listing-a-non-blood-app.md](../../docs/developers/listing-a-non-blood-app.md).

> **v1.1 WebAssembly (`wasm-web`) & Quarantined External Directory (`LinkListing`):** Slices 11a–11e are implemented, and Slice 11f read-only live ingestion is implemented per [docs/WASM-IN-APP-SPEC.md](docs/WASM-IN-APP-SPEC.md) (`wasm-web` install with auto-apply off, archive-bound `--wasm-serve-helper`, `--wasm-host-helper` on macOS 14+ WKWebView and Windows WebView2 with zero link-time WebView dependency, parent launch orchestrator `wasm_launch.blood` with confirmed-host-mode `WasmLaunchAck` and `WasmSessionResetGate` launch/reset mutual exclusion, live off-UI-thread `*.localhost` headless browser isolation probe recording the exact passing browser binary path for direct-argv launch with zero OS default-handler fallback, UI disclosures/controls, target-bound Reset App Storage, `app-store`-only macOS hardened-runtime media entitlements and Windows `WebView2Loader.dll` + `LICENSE-WebView2.txt` packaging, separate host-helper and live `WebContent` renderer-crash proofs, Windows WebView2 host proofs in CI `blood test` + packaged `smoke.py`, Slice 11d `studio1` devnet E2E proof gated on `wkwebview-verified`, and Slice 11f quarantined `LinkListing` External Directory in `link_listing.blood`, `link_wot.blood`, `link_open.blood`, `live.blood`, and the separate External Directory tab with strict 7-field schema, exact lowercase `https://` only, host/IP hygiene including 6to4 `2002::/16` & Teredo `2001::/32` IPv6 blocking, derived `canonical_origin`, `<= 90d` expiry, distinct `x0x-app-store.link-listing.v1` context & `<64-lower-hex-agent>/link/<link_id>` store key grammar, live read-only `live.blood` discovery failing closed when `/identity/revocations` is incomplete (`!revocations_ok`), selecting trusted-contact links before non-contacts under separate `16 KiB` GET, `MAX_LINKS_PER_PUBLISHER = 16` distinct-`store_key` (reserving `self_keyed` keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores so a junk-filled non-`self_keyed` store cannot starve genuine links), `MAX_LINK_COPIES_PER_KEY = 8` multi-store copy (`self_keyed` first), and hard `MAX_LINKS_PER_SCAN = 128` GET budgets and `CatalogCache.links` map, deduplicating authentic higher-`seq` links across mirrored stores before expiry filtering to block older-`seq` resurrection (including via newer authentic expired revisions), routed via `LiveCatalogResult.links` into `view.apply_catalog_update` -> `ExternalDirectoryState.links` with `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection` quarantine, negative-only WoT with zero `good` votes and `(dev_agent_id, canonical_origin)` binding, honest `"Catalog"` (seeded) / `"Verified Apps"` (live) primary tab label, contacts-only default External Directory tab excluded from default catalog/install/launch/wasm paths, two-step interstitial opening only in the OS default system browser (with `"Launching system browser..."` / `"Launched system browser"` status text in `main.blood`) and zero shell interpolation, zero favicon/preview/liveness fetches, display-only CTA, and `RecShell` rendered-scene tests in `link_view_tests.blood`; **remaining Slice 11f gaps / not yet done:** no link publish path in the app yet (read-only ingestion only), no signed link-attestation wire format or live attestation ingestion yet (`external_directory.attestations` stays local/in-memory), and no `studio1` live devnet run executed for Slice 11f — unit tests are verified locally on Mac and await 4-OS CI on PR #36). Every pre-alpha safety hold remains active: `FIRST_PARTY_DEV_AGENTS_COUNT = 0`, `ReleaseKeyPin.UnsetPreAlpha`, `AppManifest` v1 frozen at 11 fields, `wasm-web` auto-apply off, `wasm-wasi` and `connectivity: "x0x"` refused, zero real funds/mainnet spend (no Autonomi upload/pinning/payment in Slice 11f), and public third-party apps remain held.

## What is live

- **Startup journal recovery, health confirmation & App Store self-upgrade (`packages/x0x_base/upgrade.blood`, `packages/x0x_base/archive.blood`, `apps/app-store/startup.blood`, `apps/app-store/self_upgrade.blood`, `view.blood`, `main.blood`):**
  - App Store resolves its atomic swap unit once at startup from `std.sys.Process.self_path()` + OS
    (macOS `.app` bundle, refusing App Translocation paths; Linux package dir ONLY when the parent
    is not a shared dir like `~/.local/bin`, contains `lib/libwgpu_native.so`, and its directory
    entries are strictly a subset of the packaged set, otherwise falling back to single binary;
    Windows `.exe`) and validates the self-upgrade journal at
    `<x0x-data-dir>/app-store/self-upgrade.journal.json` against that resolved swap unit. When no
    journal exists, both recovery and confirmation are pure no-ops that create nothing on disk and
    do not list the install folder (leftover `.stale-<nonce>` cleanup runs only when a journal
    exists, which any rollback leaves behind).
  - On normal launches, `upgrade.recover_startup_journal` runs synchronously **before** opening
    the window (immediately restoring `.previous -> live` when `live` is missing during
    `pending_health`, even before the 60 s deadline). Recovery errors disable self-upgrade and
    display a warning banner while still opening the window; rollbacks display a restart-required
    banner (without mislabeling the restored build with the failed build's version), and on the
    next launch of the restored build both the recovery banner and the Self-Upgrade panel
    honestly surface the prior rollback once (`rollback_notice_seen` prevents repeating the warning
    on every subsequent launch while `seq <= N` stays recorded bad and refused afterwards).
  - After the first rendered frame (independent of `x0xd` availability), `upgrade.confirm_startup_health`
    validates paths/seq/deadline/`sha256_hex` (refusing `seq <= bad_seq` floor or membership in
    `bad_seqs` even if the wall clock steps backwards) and atomically transitions a matching
    `pending_health` journal for the running build sequence to `applied` while preserving `bad_seq`
    floor + `bad_seqs` history and cleaning up superseded stage dirs and downloads. Note: the
    `bad_seq` floor (`seq <= bad_seq`) also applies to third-party app upgrades, and a transient
    rename failure during `staged -> live` burns that `seq` in `bad_seq`/`bad_seqs`.
  - **App Store self-upgrade engine + UI panel (Slice 7a + 7b — wired end-to-end; inactive in shipped builds until release key is pinned):**
    - `apps/app-store/self_upgrade.blood` implements distinct `SelfUpgradeManifest` (`deny_unknown_fields`,
      <= 4096 B) signed under context `"x0x-app-store.self-upgrade.v1"`, discovery at
      `<release_agent64>/self-upgrade/<target>` across joined `self_keyed` `x0x/app-store/*` stores
      (ignored by `live.parse_store_key`, refusing conflicting digests at the same `seq`), exact
      3309 B ML-DSA-65 verification + local `agent_id` derivation + complete revocation check,
      Scam veto on exact `(ant_id, sha256)` from joined `self_keyed` `x0x/app-store/*` stores
      (matching `live.blood`), 24 h local `first_seen_at` soak, plain-ustar single-root `.tar.gz`/`.zip`
      unwrap into an app-scoped sibling staging directory (`.x0x-upgrade-stage-<leaf>@<seq>-<nonce>`),
      macOS `codesign --verify --strict`, parent writability preflight (never elevates),
      exclusive non-blocking `<data_dir>/app-store/self-upgrade.lock`, pre-quit and post-close
      discovery and trust re-verification, `swap_staged_for_restart` (Windows running-`.exe` rename
      + `.stale-<nonce>` rename-aside rollback), and a 60 s v1 watchdog via detached
      `std.sys.spawn_io` (forwarding custom `data-dir` CLI arguments to v2). Note: on Windows, if
      the App Store is launched inside an enclosing kill-on-close Job Object, v2 dies when v1 exits
      and is then rolled back cleanly by startup recovery.
    - The **App Store Self-Upgrade** panel shows honest state-driven status text for unpinned/pre-alpha,
      checking, up to date, staged, soaking, Scam-blocked, trust incomplete, expired, bad seq,
      revoked release key, rolled back, not writable, and unsupported host (supported v1 targets:
      `macos-aarch64`, `linux-x86_64`, `linux-aarch64`, `windows-x86_64`; unsupported host targets
      such as `macos-x86_64` / `windows-aarch64` fail closed).
      When a release key is pinned (reachable only via test policy in tests / non-shipping
      `devnet_runner`), a background worker automatically checks, downloads, verifies, and stages
      off the UI thread (reusing an already-staged release with a candidate-derived nonce across
      polls without re-downloading or dismissing an open preview while still re-running discovery
      and trust checks every poll); the user gets an explicit two-step preview (new version & seq,
      shortened release signer, `ant_id`, `sha256`, soak status — soaking is displayed but does not
      block a user-confirmed apply, reviewer Scam veto result, and install-folder writability;
      invalidated on any candidate/trust/selection/agent change) and ONE **Apply & Restart** confirm
      button. On confirm, the worker re-verifies discovery, trust, writability, lock, and staged
      files BEFORE closing the window (showing any refusal in the panel without exiting); after the
      window closes, a final re-check runs right before swap, and on any pre-swap failure the reason
      is persisted for display and v1 relaunches automatically so the user is never left with a
      closed app.
    - In shipped builds, the compiled-in release key pin stays `ReleaseKeyPin.UnsetPreAlpha`
      (`"App Store self-upgrade is inactive until the release key is pinned"` — zero env/CLI/file
      override; zero join, download, stage, or disk write while unset). Mandatory auto-upgrade is
      **wired end-to-end** (automatic check/download/verify/stage, confirmed Apply & Restart) and
      only waits on the real launch release-key pin for unattended apply. Linux (`linux-x86_64` and
      `linux-aarch64`) and Windows (`windows-x86_64`) have real-process CI swap/detach/rollback
      tests across all 4 legs, while the live `studio1` devnet proof is macOS arm64 only.
  - `--help` / `-h` prints usage and exits with zero filesystem, network, journal, window, or
    daemon work. `--picture <png>` (CI smoke) is strictly passive and offline (no journal writes
    or recovery, no auto-install, no daemon start, no `ant` bootstrap, no self-upgrade worker or
    UI actions; loopback GET-only probes).
- **Hardened local `x0xd` probe, auto-install, and stopped-daemon startup (`packages/x0x_base/daemon.blood`, `packages/x0x_base/bootstrap.blood`, `apps/app-store/main.blood`):**
  - Classifies installation strictly by `x0x` CLI binary presence (user bin dir first, then
    `PATH`, matching `locate_x0x_binary`) so an existing data directory (or `x0xd` alone without
    the `x0x` CLI) reports `NotInstalled` rather than `NotRunning`.
  - Discovers `api.port` and `api-token` in `x0xd`'s data directory, enforces loopback `127.0.0.1`
    only, sends bare unauthenticated `GET /health` first (and re-verifies bare `/health` before
    each catalog scan) before sending `Authorization: Bearer` to `GET /agent` or store routes.
  - On normal launches, when `x0x` is missing, automatically triggers `bootstrap.auto_install_cancellable`
    once per launch off the UI thread (with monotonic-generation Cancel/Retry controls so a new
    Retry never un-cancels an in-flight run or lets stale results overwrite UI state, plus a
    per-run random staging nonce). While release checksums remain `ChecksumPin.UnsetPreAlpha`, it
    fails closed **before any network request** and surfaces the honest pre-alpha notice with no
    override anywhere.
  - When `x0x` is installed but `x0xd` is stopped (default data dir), attempts `x0x start` once per
    launch off the UI thread with a 20 s start timeout and bounded `/health` + `/agent` poll
    (never leaking or logging the bearer token). If `x0xd` is in a `Trouble` state, it never
    installs over it or starts a second daemon. If `x0xd` stops mid-session, it offers an explicit
    **Start x0xd** button with no silent restart.
- **On-demand `ant` bootstrap (`packages/x0x_base/ant_bootstrap.blood`, `apps/app-store/startup.blood`, `view.blood`):**
  - Passive at startup (`ant --version` probe only; never auto-downloads `ant`).
  - When the user clicks **Download & Verify** on an installable live listing while `ant` is
    missing, displays a one-click **Install ant** confirmation prompt (with Cancel/Retry).
  - Mirrors `bootstrap.blood` with HTTPS-only production fetch and compiled-in SHA-256 pins as
    the sole authenticity gate (`ChecksumPin.UnsetPreAlpha` fails closed before any network call).
- **Live `x0xd` store & WoT client (`packages/x0x_base/stores.blood`, `apps/app-store/live.blood`):**
  - When local `x0xd` is running and has `x0x/app-store/*` stores, reads `GET /stores`,
    `GET /stores/:topic/keys`, `GET /stores/:topic/:key`, `GET /contacts`, and
    `GET /identity/revocations` (strict percent-encoding, canonical `<agent64>/...` key grammar,
    pre-GET trust filtering across all key rows, Tier-1 tasks enqueued strictly from
    `self_keyed` app-store topics with a 512 network-GET cap not counting cache hits so larger
    trusted sets converge cleanly while marking `trust_complete = false` on overflow or
    non-UTF-8 Tier-1 replies, content-only negative caching so writer-state rejections never
    hide a later valid Scam/Caution vote under the same `content_hash`,
    `(topic, policy, key, content_hash)` verification caching, `self_keyed` key-implied writer
    provenance for heartbeats/attestations when `x0xd` omits `x0x.writer.*` marks outside
    `x0x/group/`, `is_self_keyed || writer_verified` + ML-DSA-65 + `agent_id` verification via
    `POST /agent/verify` for signed manifests, and strict `writer.verified == true` for raw
    unsigned manifests).
  - Transient `/stores` or `/health` scan errors keep the last live catalog and selection visible
    while marking `trust_complete = false` (blocking downloads/installs until the next clean scan).
- **Subjective Web-of-Trust evaluator (`packages/x0x_base/wot.blood`):** no global scores. Counts
  only verified, non-revoked, user-selected trusted contacts, binds strictly to exact
  `(ant_id, sha256)`, deduplicates per contact, excludes `funded_by: "developer"` and developer
  self-votes from auto-apply eligibility, and binds heartbeat freshness per reviewer (<= 24h for
  `good` votes; `scam` and `caution` warnings survive regardless of freshness).
- **Read-only / verified `ant` CLI adapter (`packages/x0x_base/ant.blood`):** enforces the
  `--evm-network` allowlist (`arbitrum-one` in production), scrubs `EVM_*` and wallet env vars,
  downloads into a fresh sibling `.part` file (preserving any pre-existing destination on failure),
  and verifies bounded byte size + constant-time SHA-256 before renaming into place.
- **Manual Download & Verify + Explicit Install Verified (`apps/app-store/actions.blood`, `view.blood`, `main.blood`):**
  - **Download & Verify (PRE-ALPHA):** user-triggered off the UI thread (with guaranteed result
    delivery so full channels never strand the UI in `Working`), pre-read `lstat` regular-file/size
    guard, constant-time SHA-256 check, and pure-Blood archive inspection (`inspect_archive_bytes`).
  - **Install Verified (PRE-ALPHA):** requires a second explicit click after verification, reads
    the verified archive once into memory, re-verifies byte size and SHA-256, extracts into a
    unique-nonce sibling staging dir (`.stage-seq-<seq>-<pid>-<seed>-<attempt>`), refuses to
    clobber an existing install, and atomically moves into `<x0x-data-dir>/app-store/installed/<dev_agent_id>/<target>/<app_id>/seq-<seq>`.
    Installed apps are **never auto-launched**.
  - **Fail-closed blocking:** `Scam` listings, incomplete trust data, unsupported hosts, host
    target mismatches (with distinct messages for unsupported host vs target mismatch), and seeded
    pre-alpha toy fixtures are all blocked before spawning `ant`.
- **Signed publishing library & pre-alpha POC Publish panel (`packages/x0x_base/identity.blood`, `apps/app-store/publish.blood`, `view.blood`, `actions.blood`, `main.blood`):**
  - `x0x_base.identity.sign_payload` calls loopback `POST /agent/sign` with the durable bearer
    token and context `"x0x-app-store.manifest.v1"`, enforces bounded response size, validates
    `ok: true`, `algorithm == x0x.agent-sign.v2.ml-dsa-65`, echoed `context`, 1952-byte pubkey,
    3309-byte signature, and constant-time `agent_id` derivation, and self-verifies via
    `POST /agent/verify` before returning.
  - `apps/app-store/publish.blood` builds canonical 11-field `AppManifest` v1 JSON, signs and
    publishes `SignedManifestEnvelope` at `<agent64>/manifest/<app_id>/<target>` via
    `stores.put_signed_envelope`, builds exact previews and publishes reviewer attestations
    (`<agent64>/attestation/<ant_id>/<sha256>`, <= 2048 B) and manual heartbeats
    (`<agent64>/heartbeat`, <= 512 B) via `stores.put_value`, requires `PutOutcome.Published`
    (reporting `SavedNotPublished` honestly as a failure: `"saved locally, not published"`), and
    runs read-only `ant file cost` quotes.
  - The GUI **Publish (PRE-ALPHA POC)** panel lets a developer optionally specify a validated
    public `payout_addr` (`0x` + 40 hex; zero-echo refusal for zero address, private keys, WIF,
    and mnemonics, immediately clearing refused private-key/mnemonic input from the field) and a
    `recovery_key` (<= 128 Unicode scalars; values `> 128` chars or changed by cleaning, including
    surrounding whitespace, control, or bidi chars, are **refused** at publish — display cleaning
    via `clean_recovery_key` is for display only), run an off-UI-thread **Inspect Archive**
    action to fill `sha256` and `byte_size` (leaving `ant_id` manual), request a read-only
    `ant file cost` quote formatted with exact integer ANT/ETH (`payments.format_atto_ant` /
    `format_wei_eth`, 0 ANT listing fee, 0% store cut, `"Estimate only"`, bound to
    `(path, sha256, byte_size)` with a 5-minute expiry), read a display-only external upload
    notice (`"upload with your own wallet outside the App Store"` — never executed; note that the
    POSIX-quoted display-only CLI command example is intentionally omitted for Windows paths
    containing backslashes while the notice text still renders), and after explicit preview +
    confirmation off the UI thread sign and publish a listing to a joined store on local `x0xd`
    for an archive **already** on Autonomi. It has **zero Autonomi upload capability**, holds no
    wallet keys, spends nothing, and is completely disabled in `--picture` and `--help` passive
    modes.
- **Tip Developer POC (`apps/app-store/payments.blood`, `view.blood`, `actions.blood`, `main.blood`):**
  - Replaces the old Donations stub with a strictly simulated-only **Tip Developer (PRE-ALPHA
    POC)** panel bound to the selected live listing's validated `payout_addr` (never rendering the
    raw untrusted `AppListing` field; `recovery_key` cleaned and bounded).
  - Refuses seeded fixtures (`SeededPreAlpha`), listings without `payout_addr` (`"None declared"`),
    invalid payout addresses (using consumer-facing `"this listing declares an invalid payout
    address"` wording without echoing input), Scam/Flagged listings, revoked developers, and
    incomplete trust data.
  - Parses exact decimal ANT amounts with zero floats (`payments.parse_tip_amount`), requires
    two-step **Preview -> Confirm**, rebuilds the preview from current listing/trust/pin state
    right before confirm, and produces an in-memory `SimulatedTipReceipt` marked
    `"PRE-ALPHA POC / SIMULATION: nothing sent"` with 0% store cut, hidden totals, and no tx
    hash, copy button, QR code, or payment link.
  - Detects changed payout addresses via local bounded atomic `<data_dir>/app-store/payout-pins.json`,
    recording seen addresses ONLY on explicit user confirmation (never on passive viewing), tying
    changed-payout acknowledgements to the exact `(previous, current)` address pair, and failing
    closed on corrupt/unreadable pin files without overwriting them. Strictly inert in `--picture`
    and `--help` (zero pin file IO).
- **Reviewer attestation & manual heartbeat UI (`apps/app-store/publish.blood`, `actions.blood`, `view.blood`, `main.blood`, `catalog.blood`, `live.blood`):**
  - Each live catalog listing carries its discovered `source_topic` and `source_policy`
    (preferring `self_keyed` on equal `seq` across multiple joined stores; replacements/retractions
    write to the same source topic).
  - For a selected live listing in normal mode, the **Reviewer Attestation & Heartbeat** panel
    lets the user choose rating (`Good` / `Caution` / `Scam`), `funded_by` (`Independent` /
    `Community` / `Developer`), and an optional sanitized note (<= 256 chars), strictly bound to
    the listing's exact `(ant_id, sha256)`.
  - Provenance is **key-prefix-implied** via `stores.put_value` (no ML-DSA-65 envelope): the UI
    explicitly states **"published under your agent ID"** (never "signed").
  - Two-step **Preview -> Confirm** off the UI thread: Preview displays the exact JSON bytes,
    store key, topic, and writer `agent_id`; pending confirmation is cleared on any edit (rating,
    `funded_by`, note), selection change, agent change, or change to the target listing's
    identity, trust, digest, revocation, or source topic/policy.
  - Before any `PUT`, the action worker re-checks confirmation, passive mode, preview freshness
    (refusing previews older than 5 minutes), `preview.topic == app.source_topic`, bare
    unauthenticated `GET /health`, local `GET /agent` matching the previewed writer `agent_id`,
    `GET /stores` confirming the target topic has exact `policy == "self_keyed"`, and exact
    preview/key equality.
  - `PutOutcome.Published` is required; `SavedNotPublished` is reported honestly as a failure
    (`"saved locally, not published"`), never as published.
  - Developer self-votes on one's own listing display a warning without blocking (and remain
    excluded from auto-apply eligibility in WoT evaluation).
  - Reviewer heartbeats use a separate manual Preview + Confirm button and are **never automatic**.
  - Seeded fixtures are never attestable (controls hidden and worker refuses); everything is
    hidden, ignored, and refused in `--picture` and `--help` passive modes.
- **Developer DM panel & opt-in incident reports (`packages/x0x_base/dm.blood`, `apps/app-store/incident.blood`, `actions.blood`, `view.blood`, `main.blood`):**
  - Loopback-only (`127.0.0.1`) `x0x_base.dm` client talking to local `x0xd`: durable-by-default
    `POST /direct/send` (`{agent_id, base64 payload, logical_id}`), receipt lookup
    `GET /direct/receipts/:logical_id?agent_id=`, queued-send cancel `DELETE` on the same path,
    inbound/outbound history via `GET /history?scope=dm:<dev_agent_id>&limit=50` (no SSE;
    bounded 6 s polling ONLY while the DM panel is open, plus refresh on open, after send, and
    on manual Refresh; stops immediately when closed), and held stranger replies via
    `GET /direct/requests?sender_agent_id=<dev>` with **Accept Once** (`trust_sender: false,
    accept_all_from_sender: false`) and **Drop** (`block_sender: false`). Both a successful DM
    send and an **Accept Once** create a local contact record for the peer in `x0xd` at trust
    level `Unknown` — contact trust is **never** raised from the DM panel (in x0x, `trusted`
    also makes an agent a WoT reviewer). Held replies (and therefore **Accept Once**) can only
    appear when owner identity has been announced on both sides (via `POST /announce` with owner
    identity); otherwise `x0xd` may refuse unverified senders with `reject_unverified_sender`,
    so stranger replies never appear as held. `POST /agents/connect` is never called automatically.
  - Zero local DM thread storage in App Store; if local `x0xd` history is disabled/ephemeral
    (HTTP 503), the panel reports that honestly. The thread view shows the latest 8 messages and
    displays a `"Showing latest 8 of N messages"` hint when more than 8 exist (or `"Showing latest
    8 of at least 50 fetched messages"` when the 50-message fetch cap is reached).
  - Recipient is locked to the selected live listing's verified `dev_agent_id` (no free-form
    recipient; disabled for seeded fixtures, revoked developers, and self).
  - Two-step **Preview -> Confirm** off the UI thread: Preview shows verbatim message bytes
    (<= 4096 UTF-8 bytes; rejects NUL bytes, reserved `x0x-*`/`X0X*` daemon protocol prefixes,
    and control/newline/hidden Unicode direction or zero-width characters so previewed text
    always matches the sent bytes verbatim), recipient `agent_id`, `logical_id` (fixed at
    preview, reused on retry and unchanged re-preview after Queued/Held/504, fresh after edit,
    recipient change, delivery, cancellation, or 409 conflict), and explicitly discloses that
    sending reveals your `agent_id`, that a successful send or accept-once creates a local
    contact record at `Unknown` trust (never raising trust), and that the developer's `x0xd`
    may hold or refuse stranger DMs. Pending confirmation, draft message text, and prior receipt
    status are cleared on selection change (and receipt/preview/thread state are cleared on local
    agent change); worker re-checks confirmation, 5-minute preview freshness, bare `GET /health`,
    live `/agent` matching the preview's `sender_agent_id`, live `/identity/revocations`, and
    parsed incident report fields matching the selected listing before sending.
  - Honest delivery statuses: HTTP 200 delivered to recipient's `x0xd`; HTTP 202 queued locally
    (not delivered yet, cancellable); HTTP 403 `queued_pending_approval` held by stranger gate
    (do not resend); HTTP 403 `reject_unverified_sender` refused; HTTP 409 `idempotency_conflict`;
    HTTP 504 or transport/timeout error reported as delivery outcome unknown (Check Receipt or
    retry with the same `logical_id`).
  - **Opt-in incident reports (`x0x-app-store.incident.v1`):** sent strictly as a confirmed DM
    (never a public store key, never gossip, never Autonomi, zero WoT rank effect) to either the
    listing's developer or a chosen trusted contact already reported by local `x0xd` (read-only;
    never promotes trust). Prefilled from a matching local crash record in already-loaded
    `launch-records.jsonl` ONLY on explicit user click (never auto-sent, never written back to
    `launch-records.jsonl`). Builder takes explicit fields (`schema`, `kind`, `app_id`,
    `dev_agent_id`, `seq`, `target`, `ant_id`, `sha256`, `exit_kind`, `exit_value`, `os`,
    `os_arch`, optional `note` <= 256 chars), excludes `backend`, `duration_ms`, timestamps,
    stdout/stderr, env, host paths, tokens, and wallet keys, enforces `<= 2048` B +
    `deny_unknown_fields`, and **fails closed** before preview if any multi-segment absolute POSIX
    path (such as `/Users/...` or `/etc/passwd`), `~`, Windows drive (`C:\...`) or UNC (`\\...`)
    path, URL containing a path, bearer token, `0x`/bare 32+-hex wallet key, or secret marker is
    detected (single-segment POSIX paths such as `/etc` and driveless rooted Windows paths such as
    `\Users\name\x` are not refused by the note path detector).
  - Hidden, ignored, and worker-refused in `--picture` and `--help` passive modes (zero
    `/direct/*` or `/history` calls in `--picture`).
- **Fail-closed OS-sandboxed CLI launcher (`packages/x0x_base/sandbox.blood`, `packages/x0x_win_sandbox/`, `apps/app-store/launch.blood`, `view.blood`, `main.blood`):**
  - Cross-OS `SandboxBackend` abstraction:
    - **macOS:** `/usr/bin/sandbox-exec` by absolute path with a static compiled-in `(deny default)`
      Seatbelt profile passed via `-p` (zero network including loopback, zero Mach services, zero
      display, scoped `file-read-metadata` only on allowed subpaths and fixed system ancestors so
      host paths such as `~/.x0x/api-token` cannot be `stat`ed, zero access to host `$HOME`,
      `~/.x0x`, `<data_dir>`, SSH keys, wallets, or other apps' data), canonical resolved paths
      passed exclusively via `-D` argv entries, and a live self-test denial probe.
    - **Linux:** `bwrap` resolved strictly by fixed absolute paths (`/usr/bin/bwrap`, `/bin/bwrap`),
      `--unshare-all --unshare-user --disable-userns --die-with-parent --new-session --cap-drop ALL --clearenv`,
      private `/tmp`, minimal read-only system binds, app install dir read-only at `/app`, private
      `0700` per-app data dir read-write at `/data`, `--chdir /data`, and a live canary isolation
      probe (failing closed on missing `bwrap` or Ubuntu 24.04+ AppArmor userns restrictions, with
      targeted `/usr/bin/bwrap` AppArmor profile guidance rather than disabling system restrictions).
    - **Windows:** statically linked C11 Win32 AppContainer/LPAC shim in `packages/x0x_win_sandbox/`
      (`packages/x0x_base` stays 100% FFI-free; zero sidecar `.exe`). Runs a live canary self-test
      (`x0x_win_sandbox.probe`, ephemeral `x0x.probe.*` profile + stock `System32\findstr.exe`
      invoked with host-verified ASCII relative paths from the UTF-16 probe `data` CWD so
      Latin/CJK/non-ASCII user profile directories are independent of the Windows ANSI/OEM code
      page) before every launch: tries **LPAC** (`windows-lpac`) first, falls back ONLY to verified
      zero-capability plain **AppContainer** (`windows-appcontainer`) if LPAC fails its canary AND
      plain AppContainer passes positive, outside-negative, and `S-1-15-2-1` canaries, and fails
      closed if neither passes (NEVER unsandboxed). `spawn` requires a verified `ProbeOutcome`,
      uses deterministic per-app profiles (`x0x.app.<32-hex>`), applies handle-based protected
      DACLs (`SetSecurityInfo`, RX on install dir, RWX+DELETE with zero `WRITE_DAC`/`WRITE_OWNER`
      on private data dir), pre-creates `<data>\home\AppData\Local\Packages\<profile>\AC\Temp`
      inside the private data dir (long-path-safe via `\\?\` up to 512 WCHARs, reparse-checked and
      ACL-protected, failing closed if exceeded) for Windows' rewritten AppContainer
      `LOCALAPPDATA`/`TEMP`/`TMP`, symmetrically refuses reparse points/junctions at or above both
      `install_dir` and `data_dir` (including redirected profiles using NTFS junctions) as well as
      hard links (`nNumberOfLinks > 1`) in managed trees, preserves non-ASCII UTF-8 host paths,
      fails closed on loopback exemptions, verifies the suspended child token (AppContainer, exact
      SID, zero capabilities, `S-1-15-2-1` policy), confines the child in a `KILL_ON_JOB_CLOSE`
      Job Object (`ACTIVE_PROCESS=1`, 1 GiB, full CLI UI limits, no breakaway), and records full
      32-bit Windows `DWORD` exit codes (two's-complement `i32` in `LaunchRecord.exit_value`,
      emitting `exit_kind: "ntstatus"` for codes `>= 0x80000000` so a failure with zero low byte
      never records as clean `0`, accepted by opt-in incident reports). Note: if a sandboxed app
      creates hard links or exceeds the 4096-node / depth-16 safety caps inside its own private
      data directory, subsequent launches fail closed with a clear diagnostic until the user
      manually cleans up that directory (no destructive in-app data-dir reset is shipped in
      pre-alpha).
      In shipped pre-alpha builds, Windows launches run through the same empty compiled-in
      first-party allowlist (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`) and remain held by policy.
      *LPAC network evidence note:* under LPAC, Blood 0.0.22's `wsa_ensure()` fails (`errno=5`)
      because LPAC denies Winsock2 catalog access; LPAC network denial (loopback and outbound) is
      therefore inferred from the plain AppContainer kernel WFP denial (`WSAEACCES`) plus the
      verified zero-capability token check (and backed independently by the live zero-accept
      loopback listener check), rather than observed directly at `connect()`.
  - Exact 6-variable child environment allowlist (`HOME`, `TMPDIR` inside per-app private data dir,
    `PATH=/usr/bin:/bin`, `LANG=C.UTF-8`, `TERM=dumb`, `NO_COLOR=1`); never inherits host env.
  - Fixed CLI entrypoint `bin/<app_id>` (`bin/<app_id>.exe` on Windows) with per-component `lstat`,
    symlink/non-file/setuid/setgid/hardlink rejection, POSIX exec-bit enforcement, and canonical
    real-path containment inside the install dir.
  - Pre-launch in-place tamper check: re-verifies the kept archive's exact size + constant-time
    SHA-256 against the current listing and verifies the entire installed tree matches the
    verified archive entries (no extra, missing, modified, or symlinked files).
  - Strict launch gate: verified installed + live-store listing + `trust_complete` + developer not
    revoked + `WoT != Flagged` + installed seq present in the current clean live scan +
    compiled-in empty first-party allowlist (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`,
    `default_launch_policy()`; fails closed like `ChecksumPin.UnsetPreAlpha` so the shipped UI
    launches nothing until first-party developer agent IDs are pinned; tests pass an explicit
    `LaunchPolicy`). Seeded fixtures are never launchable; `Caution`/`Unranked` require a visible
    warning and explicit confirmation verified against the card acknowledgement inside the worker.
  - Launch opens a Sandbox & Permission Summary Card (kept open across unchanged catalog polls;
    invalidated immediately whenever the target listing's trust, version, sequence, digest,
    revocation status, or availability changes, with worker-side acknowledgement re-check as
    backstop), requires a second explicit click on **Confirm Launch**, runs on a dedicated
    `launch_worker` via direct `std.sys.spawn_io` with `own_group: true` (never a shell),
    supports **Stop** (process-group abort), displays bounded cleaned output (never persisted)
    and full multiline OS troubleshooting instructions (including the valid multiline Ubuntu 24.04+
    AppArmor `bwrap` profile without truncation), and records local bounded JSONL audit entries
    (`launch-records.jsonl`, last 50; IDs/digests/backend/timestamps/exit only, never output, env,
    host paths, or tokens). Completely disabled in `--picture`/`--help` modes and never auto-launches.
- **Store directory joining (`packages/x0x_base/stores.blood`, `apps/app-store/actions.blood`, `view.blood`, `main.blood`):**
  - The **Join Store Directory** panel provides a curated pre-alpha picker (currently empty until
    a real first-party `x0x/app-store/...` topic is pinned; picker suggestions only fill the topic
    field and never auto-join) plus a topic input strictly validated by `publish.validate_topic`
    (`x0x/app-store/` prefix, bounded length, safe ASCII alphabet, no control chars, no `..`, no
    `//`, no trailing `/`).
  - Requires an explicit confirmation step stating that joining syncs listings, writes nothing on
    the user's behalf, and trusts no reviewers.
  - Runs off the UI thread on `action_worker` after a bare `/health` re-check, calling
    `POST /stores/<topic>/join` with `JoinPolicy.SelfKeyed` (`policy: "self_keyed"`) ONLY.
  - Immediately verifies via `GET /stores` (`stores.join_self_keyed_store_verified`) that the
    joined topic appears with `policy == "self_keyed"`. If absent, mismatched, or `GET /stores`
    fails (or after `POST /join` fails — never on a transient pre-POST `/health` failure), it
    reports the failure clearly, blocks that topic from being scanned **for this session** (in
    memory only, bumping catalog generation immediately), and never claims the store was left
    (`x0xd` exposes no leave route). On verified success, it unblocks the topic if previously
    blocked and bumps the catalog generation to trigger an immediate rescan. Completely disabled
    in `--picture`/`--help` modes.
- **Local crash history warnings (`apps/app-store/launch.blood`, `view.blood`, `main.blood`):**
  - Reads the bounded local `<data_dir>/app-store/launch-records.jsonl` fail-quietly (tolerating
    missing, corrupt, symlinked, or oversized files with no crash) and counts non-zero exit codes
    and signal terminations per `(dev_agent_id, app_id, seq)`.
  - Surfaces local-only crash warnings as a badge on the app listing card, a warning line in the
    listing detail panel, and a warning on the pre-launch Sandbox & Permission Summary (Confirm)
    card. Strictly warning-only: no auto-rollback, no launch blocking, never transmitted anywhere.
- **In-App WebAssembly (`wasm-web`) & Quarantined External Directory (`LinkListing`) (Slices 11a–11f; `apps/app-store/wasm_policy.blood`, `wasm_bundle.blood`, `wasm_browser.blood`, `wasm_server.blood`, `wasm_host.blood`, `wasm_launch.blood`, `link_listing.blood`, `link_wot.blood`, `link_open.blood`, `live.blood`, `packages/x0x_wasm_host/`, `actions.blood`, `view.blood`, `main.blood`):**
  - `AppManifest` v1 stays frozen at 11 fields; `target: "wasm-web"` is installable on all supported hosts with `allows_auto_apply() == false` (auto-apply permanently off in v1.1). `target: "wasm-wasi"` and `connectivity: "x0x"` stay strictly refused.
  - Install verifies the archive digest and `wasm-app.json` policy inside the bundle; launch re-verifies the installed bundle and binds `--wasm-serve-helper` to the verified archive (`--archive` + `--expected-sha256`), serving over dual-stack `127.0.0.1` + `::1` at `http://<52-char-base32-ant-id>.localhost:<persisted-port>/` with amended v1.1 CSP and conditional COOP/COEP.
  - Live `*.localhost` browser isolation probe (`wasm_browser.blood`, wired off the UI thread in `main.blood` during normal launches only — never during `--picture`/`--help`): verifies two distinct `*.localhost` origins (`PROBE_ANT_ID_A`, `PROBE_ANT_ID_B`) via a bounded headless Chromium-family browser (no GUI window; temporary `--user-data-dir` using an independent random directory nonce cleaned up on exit) across every `LocalhostIsolationObservation` property (`probe_completed`, `!timed_out`, `both_secure_context`, `distinct_origins_reported`, `storage_isolated`, `cross_origin_read_blocked`), and records the exact passing browser binary path in `BrowserIsolationProbe`. The headless probe child runs with an explicit strictly allowlisted environment (an empty env snapshot fails closed to an empty env, never inherit-all; secrets such as `X0X_*`, tokens, and keys are never forwarded; Windows allows safe runtime vars such as `SystemRoot`/`WINDIR`/`TEMP`/`TMP`/`USERPROFILE`/`LOCALAPPDATA`/`APPDATA`/`COMSPEC`/system dirs). The per-run 128-bit random probe token is never passed in browser `argv` or `--user-data-dir`: the browser opens a static tokenless one-shot `/probe-a` endpoint (consumed on first fetch; subsequent requests return `410 Gone`), which embeds the token in the served HTML/JS for `/probe-b`, `/secret`, and `/report`. The ephemeral probe loopback server retries dual-stack `127.0.0.1` + `[::1]` binding on `EADDRINUSE` and multiplexes concurrent accepted client sockets with a 2 s read deadline so Windows headless Chrome/Edge preconnect/Happy-Eyeballs sockets do not block probe delivery under load. If no probeable headless browser is installed on the host (e.g., Firefox-only or minimal CI) or on timeout/error, it fails closed to `.Unknown` (never inventing `.Pass`) and refuses the system-browser path with Chrome/Firefox guidance.
  - Parent launch orchestrator (`wasm_launch.blood`) probes host facts (`probe_host_facts`, requiring all three `major`/`minor`/`patch` tokens when `status=supported`), runs the same fail-closed first-party launch gate (`FIRST_PARTY_DEV_AGENTS_COUNT = 0` in shipped builds), binds the user's confirmed host mode via `WasmLaunchAck` (refusing any silent In-App WebView <-> System Browser switch after confirmation), manages In-App WebView (macOS 14+ `WKWebView` and Windows WebView2 via `--wasm-host-helper`, dynamically loading pinned `WebView2Loader.dll` v`1.0.4443.33` strictly from `<exe_dir>` with per-`ant_id` user-data folders at `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>` and zero link-time WebView2 dependency) vs System Browser (live `*.localhost` isolation-verified path on Linux, Windows/macOS fallback when WebView runtime is absent, or user choice — launching **that exact probed browser binary directly** via direct argv with zero shell interpolation and Windows `CreateProcessW` argv quoting without `cmd.exe`, re-verifying executability at both gate and launch time, **never** falling back to OS default URL handlers such as `open`, `xdg-open`, or `rundll32.exe`, and refusing fail-closed if the probed binary is missing or unavailable at launch time), supervises helper exit codes (`HOST_EXIT_LOAD_FAILED = 5`, `HOST_EXIT_TIMEOUT = 6`, `HOST_EXIT_RENDERER_CRASHED = 8`), distinguishes `.HostCrashed` (host-helper termination) from `.RendererCrashed` (proven live on macOS by killing the `com.apple.WebKit.WebContent` PID reported via `WASM_HOST_WEB_PID pid=<pid>`, exercising `webViewWebContentProcessDidTerminate:` -> exit `8`; Windows `ProcessFailed` maps to exit `8`), keeps the App Store alive on renderer/host crash with immediate server teardown (zero orphan processes/ports), and supports **Open**, **Stop**, **Focus**, **Reload** (reusing the exact same persisted port), and target-bound **Reset App Storage** (binds exact `app.id` + short `ant_id` in the confirm dialog, closes the dialog on selection change, enforces mutual exclusion against active launches via `WasmSessionResetGate` and UI `reset_in_flight_ant_id`, and resets only that target via `--wasm-host-helper --reset-store --ant-id <64-hex>`).
  - UI surfaces `"Pinned Web App"` and `"Third-Party Servers"` (`connectivity == "external"`) badges, mandatory WebRTC warning when `connectivity != "none"`, per-launch unchecked camera/microphone approval checkboxes (only for capabilities declared in `wasm-app.json`), In-App (`WKWebView` on macOS / `WebView2` on Windows) vs System Browser selector with explicit host-switch storage separation warning, fresh-storage-per-`ant_id` export/import & non-extractable keys guidance, `app-store`-only macOS hardened-runtime entitlements (`com.apple.security.device.camera`, `com.apple.security.device.audio-input`; `constellation` untouched), and `app-store`-only Windows `WebView2Loader.dll` + `LICENSE-WebView2.txt` packaging (`constellation` untouched).
  - Quarantined `LinkListing` External Directory (Slice 11f read-only live ingestion; `link_listing.blood`, `link_wot.blood`, `link_open.blood`, `live.blood`, and the separate External Directory tab in `view.blood`/`main.blood`): strict 7-field schema (`deny_unknown_fields`, payload `<= 4096` B) under distinct signature context `x0x-app-store.link-listing.v1` and `<64-lower-hex-agent>/link/<link_id>` store key grammar; exact lowercase `https://` only with host/IP hygiene (including 6to4 `2002::/16` and Teredo `2001::/32` IPv6 blocking) and derived `canonical_origin`; `<= 90d` expiry; live read-only discovery in `live.blood` failing closed when `/identity/revocations` is incomplete (`!revocations_ok`), discovering keys via `classify_link_store_key` / `link_listing.parse_link_store_key` (while `live.parse_store_key` still returns `.Unknown` for link keys so kind confusion is impossible), selecting trusted-contact links before non-contacts, capping each publisher at `MAX_LINKS_PER_PUBLISHER = 16` distinct `store_key`s (reserving `self_keyed` keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores so a junk-filled non-`self_keyed` store cannot starve genuine links), scheduling up to `MAX_LINK_COPIES_PER_KEY = 8` multi-store copies per selected key (preferring `self_keyed` copies first) within the hard `MAX_LINKS_PER_SCAN = 128` bounded `16 KiB` GET cap and a separate `CatalogCache.links` map (never consuming manifest budgets or touching `apps` / `live_mode`), enforcing the same `self_keyed` / `writer.verified` provenance rules as manifests, verifying with `link_listing.verify_signed_link_envelope` (`x0x-app-store.link-listing.v1`, sealed `VerifiedLinkRecord`), deduplicating authentic higher-`seq` links by `store_key` across mirrored stores before expiry filtering (keeping highest `seq`, `self_keyed` preferred on tie, blocking resurrection of older `seq` including via newer authentic expired revisions), and routing verified links through `LiveCatalogResult.links` into `view.apply_catalog_update` -> `ExternalDirectoryState.links` (preserving links, `stores_scanned`, and `catalog_truncated` while clearing all confirmation previews consistently on transient scan errors in both live and seeded modes, clearing stale interstitials on change/disappearance, refreshing WoT warnings at confirm time, and enforcing quarantine via the pure exported predicates `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection`); negative-only WoT (`Caution`/`Scam` only, zero `good` votes, bound strictly to `(dev_agent_id, canonical_origin)` with a separate neutral shared-host notice); honest `"Catalog"` (seeded) / `"Verified Apps"` (live) primary tab label alongside the contacts-only default External Directory tab, strictly excluded from default catalog, search, install, launch, and `wasm-web` paths; zero favicon, preview, or liveness fetches; two-step interstitial opening only in the OS default system browser (with `main.blood` emitting `"Launching system browser..."` / `"Launched system browser"` status text) via direct argv with zero shell interpolation and a strictly allowlisted child environment (never loaded in the in-app WebView host); display-only `"Pin on Autonomi to unlock WoT rankings"` CTA with zero Autonomi upload, pinning, or payment; verified by unit tests including `RecShell` rendered-scene assertions in `link_view_tests.blood`. **Not yet done in Slice 11f:** (1) no link publish path in the app yet (read-only ingestion from scanned app-store stores); (2) no signed link-attestation wire format or live attestation ingestion yet (`external_directory.attestations` stays local/in-memory; negative warnings on external links can only appear from network data once a signed link-attestation wire format is defined and ingested); and (3) no `studio1` live devnet run has been executed for Slice 11f (unit tests are verified locally on Mac and await 4-OS CI on PR #36).
- **Reproducible local devnet E2E harness (`fixtures/toy-hello/`, `fixtures/toy-calc/`, `fixtures/toy-notes/`, `fixtures/hostile-probe/`, `fixtures/upgrade-probe/`, `fixtures/wasm-web-toy/`, `apps/app-store/devnet_runner.blood`, `scripts/devnet-proof.sh`):**
  - Non-shipping devnet runner (`x0x_app_store.devnet_runner.main`, unreachable from the shipped
    `x0x_app_store.main` binary, which remains strictly `--evm-network arbitrum-one` only) plus
    `fixtures/toy-hello/`, `fixtures/toy-calc/` (deterministic stdio-only calculator),
    `fixtures/toy-notes/` (writes/reads one note inside its sandboxed private data dir),
    `fixtures/hostile-probe/` (including `--exit-code <N>` crash mode), `fixtures/upgrade-probe/`
    (packaged into real ad-hoc-codesigned macOS `.app` probe bundles as plain ustar `.tar.gz`
    archives: `v1`, `v2-good`, `v2-crash`, `v2-hang`, `v2-scam`), `fixtures/wasm-web-toy/`
    (packaged into v1 and v2 `wasm-web` plain ustar `.tar.gz` bundles), and `scripts/devnet-proof.sh`
    for isolated 3-node `x0xd` + local Autonomi devnet verification on `studio1` (macOS arm64).
    Note: shipped builds cannot launch even toy fixtures while the compiled-in first-party
    allowlist stays empty (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`); sandboxed CLI and `wasm-web`
    launches are proven only via an explicit test `LaunchPolicy` in CI tests and the non-shipping
    devnet runner.
  - Proves end-to-end: all Slice 4b/5b/6a/6b/7b/8b proofs PLUS the Slice 11d `wasm-web` E2E
    scenario (deterministic `fixtures/wasm-web-toy/` v1/v2 packaging; local-devnet upload,
    read-back, signed `AppManifest` v1 `target: "wasm-web"` publish, reviewer `good` attestation,
    and consumer catalog sync with `auto_apply_eligible == false`; consumer download, verify,
    install, `wasm_launch.inspect_installed_wasm_disclosure` check, and shipped empty-allowlist
    refusal; live archive-bound `--wasm-serve-helper` `*.localhost` origin + `GET /` &
    `GET /app.wasm` CSP/COOP/COEP check; real macOS `WKWebView` `--wasm-host-helper --self-test --headless`
    proof with storage persistence and isolated fresh storage on v2 `ant_id_v2` + `reset_store`
    cleanup; separate `wasm_launch.execute_wasm_launch` host-helper crash (`.HostCrashed`) and
    live `com.apple.WebKit.WebContent` renderer-crash (`.RendererCrashed`, `wasm_web_renderer_crash_ok: true`)
    + reload preserving the exact persisted port; and zero-leak helper/port teardown without
    disturbing any pre-existing host `x0xd`). On macOS (`Darwin`), `scripts/devnet-proof.sh`
    refuses to print `PASS` (and exits non-zero) unless `wasm_web_host_status == "wkwebview-verified"`
    and `wasm_web_renderer_crash_ok == true` — a skipped host never counts as PASS.
- **Untrusted text sanitization (`view.blood`):** every rendered app and status field is passed
  through `x0x_base.text.clean` before drawing.

## What comes in next slices

- **Production launch release-key pin & unattended App Store auto-apply:** App Store self-upgrade
  is wired end-to-end (background check/download/verify/stage, explicit two-step preview +
  "Apply & Restart" confirm, pre-apply trust re-verification, post-close swap + 60 s v1 watchdog,
  rollback surfacing, 4-leg CI swap tests across `macos-aarch64`, `linux-x86_64`, `linux-aarch64`,
  and `windows-x86_64`, and `studio1` macOS arm64 live devnet proof), while shipped builds remain
  inactive (`ReleaseKeyPin.UnsetPreAlpha`, zero runtime override) until the real launch
  release-key pin is set for unattended auto-apply. Linux and Windows have CI swap tests but no
  live-network proof; unsupported host targets (e.g. `macos-x86_64`, `windows-aarch64`) fail
  closed cleanly (`host_target_for` returns `""`). Recovery-key rotation and Tier-1 equivocation
  notices come later.
- **Cross-OS sandboxing & app launching (remaining before public/third-party gate):** fail-closed
  macOS Seatbelt, Linux `bwrap`, and Windows AppContainer/LPAC CLI sandboxing, `join_store` UI,
  local crash-history warnings, and the `studio1` sandboxed devnet E2E harness are wired, gated
  behind an empty compiled-in first-party allowlist (`FIRST_PARTY_DEV_AGENTS_COUNT = 0` /
  `default_launch_policy()`). Lifting the first-party-only gate still requires Linux Landlock +
  seccomp, GUI display containment, a durable-token broker, a typed capability proxy, and a
  hostile-app suite across all three OSes including GUI.
- **Pinned production checksums, official store topics, signed attestations, Slice 11f follow-ups, mainnet uploads & donations/tips:**
  release SHA-256 pins for `x0x` and `ant` remain `ChecksumPin.UnsetPreAlpha`, the curated
  first-party store picker ships empty (`curated_store_suggestions() == []`) until official
  `x0x/app-store/...` topics are pinned, reviewer attestations use key-prefix-implied writes
  (signed attestations come later), Slice 11f External Directory still needs an in-app link
  publish path, a signed link-attestation wire format + live attestation ingestion into
  `external_directory.attestations`, and a `studio1` live devnet run (unit tests are verified
  locally on Mac and await 4-OS CI on PR #36), and the shipped App Store binary never invokes
  `ant file upload` and holds no wallet keys. Optional Arbitrum One tips come later.

## Local devnet E2E proof (`studio1` only)

Never run this on mainnet or a developer's primary workstation. On an isolated macOS arm64 host
with local Autonomi devnet binaries (`studio1`):

1. Build the non-shipping fixtures and devnet runner on a machine with Blood 0.0.22 (or pass
   `BLOOD=/path/to/blood` on `studio1`):

```bash
mkdir -p dist/fixtures
(cd fixtures/toy-hello && blood check && blood build toy_hello.main -o ../../dist/fixtures/toy.hello)
(cd fixtures/toy-calc && blood check && blood build toy_calc.main -o ../../dist/fixtures/toy.calc)
(cd fixtures/toy-notes && blood check && blood build toy_notes.main -o ../../dist/fixtures/toy.notes)
(cd fixtures/hostile-probe && blood check && blood build hostile_probe.main -o ../../dist/fixtures/hostile.probe)
(cd fixtures/upgrade-probe && blood check && blood build upgrade_probe.main -o ../../dist/fixtures/upgrade.probe)
blood build x0x_app_store.devnet_runner.main -o dist/app-store-devnet-runner
```

2. Run the isolated proof harness on `studio1` (zero real spend, isolated temp dirs, strict
   `trap` teardown of recorded PIDs only):

```bash
X0X_DEVNET_PROOF_OPT_IN=1 \
GIT_SHA="$(git rev-parse HEAD)" \
TOY_BIN=/path/to/toy.hello \
TOY_CALC_BIN=/path/to/toy.calc \
TOY_NOTES_BIN=/path/to/toy.notes \
HOSTILE_PROBE_BIN=/path/to/hostile.probe \
UPGRADE_PROBE_BIN=/path/to/upgrade.probe \
DEVNET_RUNNER=/path/to/app-store-devnet-runner \
APP_STORE_BIN="/path/to/App Store.app/Contents/MacOS/app-store" \
scripts/devnet-proof.sh
```

Evidence (redacted logs, redacted `runner-report.json`, `summary.json`, `teardown.json`) is
written outside git to `EVIDENCE_DIR` (default
`~/x0x-review/app-store-gates/slice11d/devnet-evidence/<run-id>`).

## Run

Build, package, and smoke-test from the repository root (prebuild the Wasm dev test helpers before `blood test` so real-process tests stay strictly bounded under Blood's 30 s per-test cap):

```bash
blood check && scripts/prebuild-wasm-helpers.sh && blood test
scripts/build.sh app-store
scripts/package.sh app-store
scripts/smoke.sh app-store
```

Options: `app-store [data-dir] [--picture file.png]` (or `app-store --help` / `-h`, or zero-token helper modes `--wasm-serve-helper` / `--wasm-host-helper`)

- `data-dir` overrides the default `x0xd` data directory.
- `--picture file.png` runs in passive offline mode: renders the window, saves a screenshot, and exits.
- `-h`, `--help` prints the pre-alpha usage text to stdout and exits `0` with no side effects.
- `--wasm-serve-helper --bundle-dir <dir> --ant-id <64-lower-hex> [--port <0..65535>] [--target <wasm-web>] [--archive <path> --expected-sha256 <64-lower-hex>]`: zero-token early-dispatch hardened loopback static server (Slice 11b; exits on stdin EOF or `QUIT`).
- `--wasm-host-helper --origin http://<52-char-base32-ant-id>.localhost:<port>/ [--allow-camera] [--allow-microphone] [--self-test] [--headless] [--timeout-ms <1000..=25000>]` (or `--probe`, or `--reset-store --ant-id <64-lower-hex>`): zero-token early-dispatch native WebView host helper (Slices 11c/11e; runtime-probed macOS 14+ `WKWebView` with per-`ant_id` `WKWebsiteDataStore` and Windows WebView2 with pinned runtime-loaded `WebView2Loader.dll` and per-`ant_id` `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>` store; fail-closed unsupported exit on Linux or when runtime is absent; exits on window close, stdin EOF, or `QUIT`).

## Code

| File | Holds |
|---|---|
| `startup.blood` | CLI option parsing (`--help`, `--picture`, normal), swap-unit `live_path` resolution, pre-window startup journal recovery, post-render health confirmation, and deterministic `x0x`/`ant` bootstrap state machines |
| `startup_tests.blood` | offline cross-platform tests for swap-unit resolution, recovery ordering, confirmation, once-per-launch guards, Cancel/Retry, and `--picture`/`--help` passivity |
| `self_upgrade.blood` | App Store self-upgrade engine (wired end-to-end with UI panel; inactive in shipped builds with `ReleaseKeyPin.UnsetPreAlpha`): `SelfUpgradeManifest` under `x0x-app-store.self-upgrade.v1`, discovery in joined `self_keyed` stores, exact 3309 B ML-DSA-65 + revocation + Scam veto (reading joined `self_keyed` stores only) + 24 h soak gates, plain-ustar single-root unwrap + `codesign --verify --strict`, exclusive lock, writability preflight, pre-apply discovery & trust re-verification, swap-for-restart, 60 s v1 watchdog, and download/stage cleanup |
| `self_upgrade_tests.blood` | offline/stubbed unit tests for manifest/envelope/pin/soak/Scam/equivocation/Linux-arm64 fail-closed gates plus real-process CI tests across all 4 legs (`fixtures/upgrade-probe`: detached child survival, cross-process lock & writability preflight, real OS swap + health confirm + crash/timeout rollback) |
| `manifest.blood` | `AppManifest` v1 parser, 64 KiB cap, strict field/hex validation, Windows reserved name rejection, canonical bare-hex `ant_id`, and host-aware fail-closed `decide_install` / `decide_auto_apply` |
| `manifest_tests.blood` | unit tests for v1 manifest schema, field rules, reserved names, and host-aware target decisions |
| `catalog.blood` | `AppListing` types, canonical bare-hex `ant_id` validation + `"ant::"` display helpers, and seeded pre-alpha fallback toy apps |
| `catalog_tests.blood` | unit tests for seeded fixtures and canonical `ant_id` helpers |
| `live.blood` | live `x0xd` store discovery, pre-GET trust filtering across all key rows, Tier-1 budget + negative cache + non-UTF-8 fail-closed, verification cache, writer + ML-DSA-65 verification, subjective WoT evaluation, and read-only Slice 11f `<64-lower-hex-agent>/link/<link_id>` discovery (failing closed when `/identity/revocations` is incomplete (`!revocations_ok`), `classify_link_store_key` / `link_listing.parse_link_store_key` with `parse_store_key` returning `.Unknown`, trusted-contact link selection before non-contacts, bounded `16 KiB` GET under separate `MAX_LINKS_PER_PUBLISHER = 16` distinct-`store_key` (reserving `self_keyed` keys ahead of non-`self_keyed`-only keys round-robined across non-`self_keyed` stores), `MAX_LINK_COPIES_PER_KEY = 8` multi-store copy (`self_keyed` first), and hard `MAX_LINKS_PER_SCAN = 128` GET budgets and `CatalogCache.links`, `self_keyed`/`writer.verified` provenance, `link_listing.verify_signed_link_envelope` sealed `VerifiedLinkRecord`, authentic higher-`seq` `store_key` dedup across mirrored stores before expiry filtering to block older-`seq` resurrection (including via newer authentic expired revisions) with `self_keyed` tiebreak, routed via `LiveCatalogResult.links`) |
| `live_tests.blood` | offline and loopback e2e tests for live store loading, junk-key flood resistance, Tier-1 budget/negative cache/non-UTF-8, caching, WoT evaluation, and Slice 11f link-listing discovery/budget/cache/provenance/dedup isolation |
| `actions.blood` | off-UI-thread manual Download & Verify (`ant` read-only, pre-read `lstat` guard), explicit single-read Install Verified (namespaced paths, unique staging nonce, no clobber, never auto-launched), confirmed `self_keyed` `join_store` + post-join `GET /stores` verification, Publish POC local archive inspect, 5-minute bound read-only cost quote, confirmed store publish, `payout-pins.json` recording on confirmed simulated tip, confirmed reviewer attestation/heartbeat & DM actions, Scam/seeded/incomplete-trust/target gates, and pre-alpha pin check |
| `actions_tests.blood` | unit tests for Scam/seeded/incomplete-trust/target blocking, two-developer path isolation, staging nonce isolation, existing-install preservation, verified download/install flows, and confirmed `join_store` + `GET /stores` policy verification |
| `launch.blood` | fail-closed CLI app launcher across macOS Seatbelt, Linux `bwrap`, and Windows AppContainer/LPAC (`packages/x0x_win_sandbox`, probing LPAC first with verified plain-AppContainer fallback only): fixed `bin/<app_id>` (`bin/<app_id>.exe` on Windows) entrypoint validation, pre-launch archive + installed-tree tamper check, strict launch gate + empty compiled-in first-party allowlist (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`), direct `spawn_io` / `x0x_win_sandbox.spawn` execution with Stop abort, full 32-bit Windows exit-code encoding, bounded cleaned output, local bounded JSONL launch records, and fail-quiet local crash-history warnings |
| `launch_tests.blood` | unit and real OS sandboxed-launch tests across macOS, Linux (`x86_64` & `aarch64`), and Windows (`windows-x64`) covering empty allowlist, entrypoint checks, tamper verification, every gate row, full 32-bit Windows exit-code/crash mapping, bounded records, local crash-history reader/warnings, Stop abort, and real sandboxed `toy.hello`, `toy.calc`, `toy.notes`, and `hostile.probe` execution |
| `publish.blood` | canonical 11-field `AppManifest` v1 builder (with strict optional `payout_addr` and `recovery_key` validation refusing >128 chars or chars changed by cleaning), `POST /agent/sign` + self-verify `SignedManifestEnvelope` publishing (`put_signed_envelope`), attestation/heartbeat publishing (`put_value`, requiring `Published`), 5-minute preview freshness check, and read-only `ant file cost` quotes (zero upload) |
| `publish_tests.blood` | offline unit tests for canonical manifest round-trip, topic/key validation, confirmation gate, `SavedNotPublished` failure handling, 300-char note cap, empty policy check, preview expiry, and read-only cost quotes |
| `payments.blood` | strict zero-echo EVM `payout_addr` validation (accepts any-case `0x` + 40 hex; refuses zero address, 64-hex keys, WIF, mnemonics, malformed), strict publish `recovery_key` validation + display-only `clean_recovery_key`, fail-closed bounded atomic `payout-pins.json` change detection, pair-bound `PayoutChangeAck`, pure-integer ANT/ETH formatting and tip amount parsing (no floats), 5-minute `BoundCostQuote`, local archive inspection, display-only external upload notice (omitting POSIX command example on Windows backslash paths), and simulation-only Tip Developer POC types (`rebuild_and_confirm_simulated_tip`) |
| `payments_tests.blood` | offline and temp-FS unit tests for payout validation (zero echo), payout-pin persistence & corrupt-file non-overwrite, pair-bound change ack, rebuild-before-confirm Scam/revocation/rotation checks, exact integer ANT/ETH formatting & tip parsing, archive inspect, bound quote expiry/mutation, and display-command metacharacter filtering |
| `incident.blood` | opt-in incident report (`x0x-app-store.incident.v1`) builder from explicit fields, strict `deny_unknown_fields` parser (<= 2048 B, note <= 256 chars), explicit local crash prefill extractor, and fail-closed host-path/secret detector |
| `incident_tests.blood` | offline unit tests for incident report round-trip, unknown-field denial, 300-char note cap, fail-closed secret/path rejection, and crash prefill extraction |
| `devnet_runner.blood` | non-shipping `x0x_app_store.devnet_runner.main` CLI called by `scripts/devnet-proof.sh` on `studio1` (opt-in gated, `--evm-network local` + `--devnet-manifest` only, proving 4b/5b/6a/6b, Slice 7b macOS `.app` self-upgrade positive/rollback/negative controls, Slice 8b payments/quote/tip/toy.calc/toy.notes proofs, and Slice 11d `wasm-web` publish/discover/download/verify/install/archive-bound serve/WKWebView isolation/v2 fresh storage/separate host-helper + live `WebContent` renderer crash-reload (`wasm_web_renderer_crash_ok`)/Reset App Storage/zero-leak teardown; never packaged) |
| `view.blood` | pure Blood UI layout, pre-alpha banner, startup recovery banners, `x0xd` + `ant` status bar with Cancel/Retry/Start controls, incomplete-trust warning, sanitized catalog cards + local crash badges, on-demand `ant` confirm box, Join Store (`self_keyed`) panel, pre-alpha POC Publish panel (payout/recovery validation, archive inspect, bound cost quote, display-only upload notice), Tip Developer (PRE-ALPHA POC simulation) panel with pair-bound changed-payout ack and pin-save warnings, App Store Self-Upgrade panel, Developer DM & Incident Report panel, Sandbox Launch Summary Card (macOS Seatbelt / Linux `bwrap` / Windows LPAC/AppContainer, crash history, multiline AppArmor instructions), `wasm-web` badges/disclosures/media/host-selector/target-bound Reset App Storage confirm dialog, honest `"Catalog"` (seeded) / `"Verified Apps"` (live) primary tab label alongside the quarantined External Directory tab (`LinkListing`, `apply_catalog_update` -> `ExternalDirectoryState.links` preserving links, `stores_scanned`, and `catalog_truncated` while clearing all confirmation previews consistently on transient scan errors in both live and seeded modes, stale-interstitial clearing, confirm-time WoT warning refresh, `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection` quarantine predicates, contacts-only default, negative-only WoT warnings, two-step system-browser interstitial, display-only CTA), and action controls |
| `view_tests.blood` | unit tests for status formatting, selection preservation & transient `/stores` preservation, recovery/bootstrap rendering, seeded/incomplete-trust button hiding, Join Store UI, Publish POC & Tip Developer POC UI (including catalog-update tip/target invalidation, selection reset, pin-save warning surfacing, and stale self-upgrade probe matching), crash-history warnings, target-bound Reset App Storage dialog state, and ConfirmCard invalidation/preservation |
| `main.blood` | early zero-token `--wasm-serve-helper` and `--wasm-host-helper` dispatch, CLI options (`--help`/`-h`, `--picture`), pre-window recovery, fast `x0xd`/`ant` probe worker, off-UI-thread live `*.localhost` browser isolation probe (normal mode only; skipped in `--picture`/`--help`), `/health`-re-verified cached live-store worker, guaranteed-delivery action worker (downloads/installs, local archive inspect, bound cost quotes, `payout-pins.json` load/record, confirmed publish/attestation/heartbeat/DM, session-only blocked-topic `join_store`), dedicated cross-OS `launch_worker` (providing `x0x_win_sandbox.WinSandboxFfi`), off-UI confirmed External Directory system-browser open worker (emitting `"Launching system browser..."` / `"Launched system browser"` status text) and `external_directory_blocks_app_action` / `external_directory_quarantines_clear_selection` quarantine guard calls, off-UI bootstrap & self-upgrade workers, and window runner |
| `main_tests.blood` | wiring tests for session-only `blocked_topics`, generation refresh, pre-POST `/health` vs post-POST `InvalidJoinPolicy` handling, and catalog scan skipping |
| `wasm_policy.blood` / `wasm_policy_tests.blood` | Slice 11a strict `wasm-app.json` parser, declared-endpoint canonicaliser, amended v1.1 CSP builder, RFC 4648 base32 `*.localhost` origin formatter, pure launch planner, and `wasm-wasi` / `connectivity: "x0x"` refusals |
| `wasm_bundle.blood` / `wasm_bundle_tests.blood` | Slice 11b bundle tree verifier, archive SHA-256 cross-check, no-follow per-request SHA-256 tamper re-verification, and file/byte limits |
| `wasm_browser.blood` / `wasm_browser_tests.blood` | Slice 11b/11d canonical origin validator, exact-probed-binary direct-argv launch command builder (zero shell interpolation, Windows `CreateProcessW` argv quoting without `cmd.exe`, no OS default-handler fallback to `open`/`xdg-open`/`rundll32.exe`, executability re-verified at gate and launch time), `*.localhost` isolation probe decision contract (`BrowserIsolationProbe` recording exact passing binary path), and live bounded headless Chromium-family two-origin isolation probe (strictly allowlisted child env failing closed on empty snapshot with zero secrets/`X0X_*` forwarded; tokenless one-shot `/probe-a` returning `410 Gone` after first fetch and embedding the 128-bit token only in served HTML/JS for `/probe-b`/`/secret`/`/report`; independent random `--user-data-dir` nonce cleaned up on exit; dual-stack `127.0.0.1` + `[::1]` `EADDRINUSE` retry and concurrent client-socket multiplexing with 2 s read deadline; fail-closed `.Unknown` when no probeable browser is installed) |
| `wasm_server.blood` / `wasm_serve_entry.blood` / `wasm_server_tests.blood` | Slice 11b hardened dual-stack loopback server and `--wasm-serve-helper` zero-token helper mode |
| `wasm_host.blood` / `wasm_host_entry.blood` / `wasm_host_tests.blood` | Slices 11c/11d/11e `--wasm-host-helper` zero-token CLI parser/entrypoint (`--origin`, `--probe` requiring all three `major`/`minor`/`patch` tokens on `status=supported`, `--reset-store --ant-id`, exit codes `HOST_EXIT_LOAD_FAILED = 5`, `HOST_EXIT_TIMEOUT = 6`, `HOST_EXIT_RENDERER_CRASHED = 8`, normal-mode `WASM_HOST_WEB_PID pid=<pid>`) and cross-platform + real macOS WKWebView & Windows WebView2 tests (dedicated per-test `ant_id`/store UUIDs and isolated `HOME`/`LOCALAPPDATA` so parallel tests never collide; `UnavailableHeadless` display-capture fallback gated on `camera_err=Unavailable`, `secure_context=1`, `display_native_deny=1`, and `camera_delegate_denied=1`) |
| `wasm_launch.blood` / `wasm_launch_tests.blood` | Slices 11d/11e parent launch orchestrator (`probe_host_facts`, `inspect_installed_wasm_disclosure`, `check_wasm_launch_gate`, `verify_wasm_acknowledgement` with `WasmLaunchAck` binding confirmed host mode, `WasmSessionResetGate` launch/reset mutual exclusion, `execute_wasm_launch`, `reset_app_storage_with_gate`), persisted-port tracking, helper supervision, separate `.HostCrashed` (host-helper kill) and live macOS `.RendererCrashed` (`WebContent` kill -> exit `8`, honestly skipped on Linux/Windows) crash/reload proofs, and In-App WebView (macOS WKWebView / Windows WebView2) vs exact-probed-binary System Browser coordination (no OS default-handler fallback; fail-closed if probed binary is missing/unavailable) |
| `link_listing.blood` / `link_listing_tests.blood` | Slice 11f strict 7-field `LinkListing` schema (`deny_unknown_fields`, payload `<= 4096` B), exact lowercase `https://` URL validation & host/IP hygiene (including 6to4 `2002::/16` & Teredo `2001::/32` IPv6 blocking), derived `canonical_origin`, `<= 90d` expiry enforcement, `<64-lower-hex-agent>/link/<link_id>` store key grammar (`parse_link_store_key`), and ML-DSA-65 signed envelope verification under distinct context `x0x-app-store.link-listing.v1` producing sealed `VerifiedLinkRecord` (`verify_signed_link_envelope`) |
| `link_wot.blood` / `link_wot_tests.blood` | Slice 11f negative-only Web-of-Trust evaluator (`Caution`/`Scam` only, zero `good` votes, scoped strictly to `(dev_agent_id, canonical_origin)` with separate neutral shared-host notice and zero native-app WoT carry-over; `external_directory.attestations` stays local/in-memory until a signed link-attestation wire format and live ingestion land) and fail-closed External Directory visibility filter (`ContactsOnly` default, expiry/revocation/signature checks) |
| `link_open.blood` / `link_open_tests.blood` | Slice 11f External Directory two-step confirmation interstitial builder (`prepare_interstitial`, display-only `"Pin on Autonomi to unlock WoT rankings"` CTA) and fail-closed OS default system-browser opener (`plan_system_browser_open`, `open_confirmed_link_detached`: direct argv with zero shell interpolation, strictly allowlisted child env stripping `X0X_*`/`ANT_*`/tokens/keys, never loaded in the in-app WebView host) |
| `link_view_tests.blood` | Slice 11f External Directory UI quarantine (`external_directory_blocks_app_action`), honest `"Catalog"` / `"Verified Apps"` tab label, ingestion-to-view wiring (`LiveCatalogResult.links` -> `ExternalDirectoryState.links`, transient-error link/`stores_scanned`/`catalog_truncated` retention and consistent confirmation-preview clearing in live and seeded modes, stale-interstitial clearing, confirm-time WoT warning refresh), contacts-only default, negative-only WoT badges, two-step interstitial confirmation binding, long origin/URL non-truncation, and `RecShell` rendered-scene assertions |
| `smoke.py` | runs the packaged app against a fake loopback `x0xd`, verifies bare `/health`, auth on other GET routes, GET-only browse, zero passive state writes, non-blank PNG output, macOS `Info.plist` ATS/usage keys & `app-store`-only hardened-runtime entitlements, Windows `WebView2Loader.dll` + `LICENSE-WebView2.txt` package dir/zip presence, pure-Python PE import/delay-import inspection proving zero link-time WebView2 dependency, packaged `--wasm-serve-helper` (with `--archive`/`--expected-sha256`), packaged `--wasm-host-helper` (real macOS WKWebView self-test + isolation + QUIT; Windows `--probe` with fail-loud `X0X_WEBVIEW2_LOADER_DLL` CI guard and local runtime-absent refusal; Linux unsupported refusal), and unwritable-HOME early-dispatch guards |
| `../../packages/x0x_base/` | shared 100% FFI-free Blood library (`daemon`, `stores`, `wot`, `identity`, `ant`, `archive`, `sandbox`, `dm`, `bootstrap`, `ant_bootstrap`, `upgrade`, `text`, `places`) |
| `../../packages/x0x_win_sandbox/` | statically linked C11 Win32 AppContainer/LPAC sandbox shim (`c/win_sandbox_win.c`, `c/win_sandbox_stub.c`, `c/win_sandbox_abi.h`) + Blood supervision wrapper & `windows-x64` containment tests |
| `../../packages/x0x_wasm_host/` | plain C11 runtime-probed native WebView host shim: macOS WKWebView (`c/wasm_host_mac.c`, `dlopen` WebKit/AppKit/Network, per-`ant_id` `WKWebsiteDataStore.dataStoreForIdentifier:`, heap-refcounted generation-tagged `x0x_wasm_host_reset_store` with cancellation and monotonic 5 s wait, macOS 14+ `WKWebsiteDataStore.proxyConfigurations` exact-host loopback SOCKS5 mapping, `WASM_HOST_LOADED`, `WASM_HOST_WEB_PID pid=<pid>`, native `_setScreenCaptureEnabled:NO` + UI delegate display-capture deny + document-start `WKUserScript`), Windows WebView2 (`c/wasm_host_win.c`, vendored `c/vendor/WebView2.h` v`1.0.4443.33` BSD-3-Clause, runtime `LoadLibraryExW` of pinned `WebView2Loader.dll` strictly from `<exe_dir>`, per-`ant_id` `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>`, kill-on-close Job Object, `ProcessFailed` renderer-crash reporting, navigation/popup/download/media gates, zero link-time WebView2 dependency), shared C11 policy (`c/wasm_host_policy.c`), Linux fail-closed stub (`c/wasm_host_stub.c`), and `c/wasm_host_abi.h` + Blood wrapper & cross-platform tests |
