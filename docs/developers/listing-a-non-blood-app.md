# Listing a non-Blood app

This guide is for developers who want to list an existing desktop app that is not written in Blood, for example a Flutter, Electron or native bundle. It describes what the App Store accepts today, read from the code on `main`.

> **Pre-alpha.** The App Store is a pre-alpha, pre-launch test. Public third-party launches are held. Download and install need a live-store listing, complete trust data and no scam flag from trusted reviewers. Even then, the launcher will not start a listed app for anyone yet. See [Third-party launches are held](#third-party-launches-are-held).

## What you need to ship

1. One archive per target, stored on Autonomi. The manifest's `ant_id` is the Autonomi address of that archive.
2. A signed AppManifest v1 listing for each target.
3. An archive layout the launcher can start: the program at `bin/<app_id>` (`bin/<app_id>.exe` on Windows).

The app does not have to be written in Blood. It does have to be a command-line style program that runs with no display, no network and a fixed environment, because that is all the current sandbox allows. GUI apps are not supported yet. See [Not supported yet](#not-supported-yet).

## Manifest v1

AppManifest v1 has exactly 11 fields and rejects any other field (`apps/app-store/manifest.blood`).

| Field | Rule |
|---|---|
| `app_id` | 1 to 64 characters, lowercase ASCII letters, digits, `-`, `_` and `.`. No `..`, and no leading or trailing `.`. Not a Windows reserved name such as `con` or `nul`. |
| `dev_agent_id` | Your developer agent ID, 64 lowercase hex characters. |
| `version` | 1 to 64 characters from ASCII letters, digits, `.`, `-` and `+`. |
| `seq` | Sequence number, 1 or higher. Raise it for every new listing. |
| `target` | One of `macos-aarch64`, `linux-x86_64`, `linux-aarch64`, `windows-x86_64`, or `wasm-web`. |
| `ant_id` | Autonomi address of the archive, 64 lowercase hex characters. An `ant::` prefix is accepted and stripped. |
| `sha256` | SHA-256 of the archive file, 64 lowercase hex characters. |
| `byte_size` | Size of the archive file in bytes, at least 1. Downloads refuse a listing above 512 MiB. |
| `recovery_key` | Optional. May be omitted or `null`. If present, it must not be empty. |
| `payout_addr` | Optional. May be omitted or `null`. If present, it must not be empty. |
| `expiry` | Unix time in seconds, greater than 0. The listing drops out of the catalog once this time has passed. |

The manifest parser accepts JSON up to 65,536 bytes, but a signed listing published to a store carries a manifest payload of at most 4,096 bytes.

A native listing installs only on a host with the same target. `wasm-web` installs on any supported host, but it is a web bundle, not a native app, and it is outside this guide.

Android and Intel Mac (`macos-x86_64`) are not native targets. For now those users are best served by a link listing (`LinkListing`) in the External Directory. There is no supported way to publish a link listing yet. Wait for the in-app Publish panel that is part of the App Store v2 work.

## Archive format

The App Store detects the format from the file's leading bytes, so the file name does not matter. It accepts:

- gzip-compressed tar (`.tar.gz` or `.tgz`), plain USTAR
- zip (`.zip`), stored or deflated entries only

It refuses encrypted zip entries, zip entries that use streaming data descriptors, other zip compression methods, and ZIP64. In tar it refuses PAX headers, GNU long-name headers and sparse entries, so every path must fit the plain USTAR name fields.

The archive is extracted as it is. A single top-level folder is not unwrapped, so `bin/` must be at the root of the archive.

## Archive limits

These limits are enforced when the app is installed (`packages/x0x_base/archive.blood`). An archive that breaks any of them is refused.

| Limit | Value |
|---|---|
| Entries, counting files and directories | 4096 |
| Size of one file, uncompressed | 256 MiB (268,435,456 bytes) |
| Total size, uncompressed | 512 MiB (536,870,912 bytes) |
| Size of the archive file itself | 512 MiB, because downloads are capped at the same 512 MiB |
| Symlinks | None allowed |
| Hard links | None allowed |
| Paths | ASCII only |

**No symlinks.** Any symlink in the archive makes the install fail. Hard links, device files and FIFOs are refused too. This matters most for macOS `.app` bundles that use frameworks, because those frameworks normally contain symlinks such as `Versions/Current`. Such a bundle cannot be installed as it is. Ship real copies of the files instead, or wait until a later format supports links.

Other path rules:

- Paths must be relative. No leading `/`, no backslashes, and no colons, which also rules out Windows drive letters.
- No `.` or `..` path components, and no empty components such as `a//b`.
- No control characters, and none of `< > " | ? *`.
- No path component may end in a dot or a space.
- No path component may be a Windows reserved name (`CON`, `PRN`, `AUX`, `NUL`, `COM1` to `COM9`, `LPT1` to `LPT9`, `CONIN$`, `CONOUT$`), with or without an extension.
- Two paths that differ only by ASCII case count as a collision and are refused.
- A file and a directory cannot share a name, so `a` and `a/b` cannot both exist.
- setuid, setgid and sticky bits are refused.

Extracted files get fixed permissions. A file with any execute bit in the archive becomes `0755`. Every other file becomes `0644`, and directories become `0755`. A zip that carries no Unix permissions extracts every file as `0644`, so on macOS and Linux the program would not be executable. Prefer `.tar.gz`, or a zip built with Unix permissions.

## Launcher contract

The launcher always runs one fixed path inside the installed app (`apps/app-store/launch.blood`):

- macOS and Linux: `bin/<app_id>`
- Windows: `bin/<app_id>.exe`

There is no manifest field for a different entry point today.

Before launch, the launcher checks `bin/` and the program file:

- `bin` must be a real directory, and the program must be a real file. Neither may be a symlink.
- On macOS and Linux the program needs at least one execute bit.
- The program must not be setuid or setgid, and must not be a hard link.
- The resolved program path must stay inside the install directory.

Before each launch the App Store also re-checks the kept archive against the listing's size and SHA-256, and checks that the installed files still match that archive. Extra, missing, changed or symlinked files block the launch.

At run time:

- The working directory is the app's private data directory, not the install directory.
- The install directory is read-only. The app can write only inside its private data directory. On Linux it also gets a private `/tmp` that disappears when the app exits.
- The App Store starts the program with no command-line arguments (`apps/app-store/main.blood`). Keep configuration in files the app writes to its data directory, or use defaults.

### Sandbox and environment

The sandbox is built for command-line apps and denies everything else by default (`packages/x0x_base/sandbox.blood`). It uses macOS Seatbelt, Linux bubblewrap (`bwrap`) and Windows LPAC or AppContainer.

- Network is denied, including loopback to `127.0.0.1`.
- Host files are denied, including the user's home directory, `~/.x0x`, SSH keys and wallets.
- Other processes, D-Bus, Mach services and the display are denied.
- On macOS and Linux the environment contains only `HOME` and `TMPDIR` (both inside the private data directory), `PATH=/usr/bin:/bin`, `LANG=C.UTF-8`, `TERM=dumb` and `NO_COLOR=1`. Nothing is inherited from the user.
- On Windows the environment contains only `HOME`, `LANG`, `LOCALAPPDATA`, `NO_COLOR`, `PATH`, `SystemRoot`, `TEMP`, `TERM`, `TMP`, `USERPROFILE` and `WINDIR`.

So an app must not expect `DISPLAY`, `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, the user's locale, or any network access.

## Third-party launches are held

The shipped launcher only starts apps whose developer is on a compiled-in first-party allowlist. That list is empty (`FIRST_PARTY_DEV_AGENTS_COUNT = 0`), so every launch is held with "first-party apps only". This applies to first-party and third-party apps alike until the list is pinned, and public third-party launches stay held until secure sandboxing is signed off on all three operating systems.

Launch also requires a live catalog listing, complete trust data, a developer who is not revoked, and no scam flag from trusted reviewers. Listings marked caution or unranked need a visible warning and the user's confirmation.

## Not supported yet

These are planned, and none of them has shipped:

- **Entry point field.** Bundles that find their files relative to an executable at the bundle root, such as Flutter Linux with its `lib/` and `data/` folders, do not fit the fixed `bin/<app_id>` path. The plan is an optional root-relative entry-point field in the v2 manifest only, defaulting to `bin/<app_id>`. The v1 manifest stays at 11 fields.
- **GUI apps.** Display access (Wayland or X11 socket), GPU access (`/dev/dri`, VA-API or NVDEC) and the matching environment variables are planned as separate opt-in capabilities, each with its own sandbox sign-off.
- **Network.** In-process loopback inside an isolated network namespace, and outbound network such as QUIC to Autonomi peers, are planned as opt-in capabilities. Outbound network access would be disclosed to the user at install time.
- **Link listings.** Publishing a `LinkListing` waits for the in-app Publish panel in App Store v2.

Once the secure sandboxes and these capabilities land, any app that meets the manifest rules will be able to be listed, with its bundle stored directly on Autonomi, so users get exactly the app that was listed. Progress is tracked in [issue #48](https://github.com/saorsa-labs/x0x-applications/issues/48).
