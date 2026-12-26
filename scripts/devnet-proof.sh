#!/usr/bin/env bash
# Reproducible local devnet E2E proof harness for x0x App Store on studio1 (macOS arm64).
#
# Safety invariants:
# - Refuses to run unless X0X_DEVNET_PROOF_OPT_IN=1 is explicitly set.
# - Strictly local devnet (--evm-network local with --devnet-manifest + --allow-loopback).
#   Zero mainnet (arbitrum-one) calls and zero real spend.
# - Completely isolated from any pre-existing x0xd on studio1: uses temporary data dirs,
#   a unique top-level network_id, mdns_enabled=false, port_mapping_enabled=false,
#   --no-hard-coded-bootstrap, ephemeral loopback ports, and kills ONLY PIDs/PGIDs it recorded.
# - NEVER uses pkill/killall by name.
# - NEVER prints, logs, or copies devnet-manifest.json, wallet keys, or api-token values into
#   evidence; all copied logs are scrubbed.
# - Trap-based teardown on EXIT/INT/TERM kills recorded process groups, checks all allocated
#   ports are closed, removes temporary dirs, and fails the run if any leftover remains.
#
# Required opt-in:
#   X0X_DEVNET_PROOF_OPT_IN=1
#
# Optional environment overrides (defaults tuned for studio1):
#   ANT_BIN            Path to ant CLI (default: ~/x0x-review/app-store-gates/bin/ant)
#   DEVNET_START_BIN   Path to start-local-devnet (default: ~/x0x-review/app-store-gates/ant-target/release/examples/start-local-devnet)
#   X0XD_BIN           Path to x0xd daemon (default: ~/.local/bin/x0xd)
#   ANVIL_BIN          Path to anvil (default: /opt/homebrew/bin/anvil)
#   BLOOD              Path to blood compiler (optional if DEVNET_RUNNER, TOY_BIN, TOY_CALC_BIN, TOY_NOTES_BIN, HOSTILE_PROBE_BIN, and UPGRADE_PROBE_BIN are prebuilt)
#   DEVNET_RUNNER      Path to prebuilt app-store-devnet-runner binary (from Mac or built via BLOOD)
#   TOY_BIN            Path to prebuilt toy.hello binary (from Mac or built via BLOOD)
#   TOY_CALC_BIN       Path to prebuilt toy.calc binary (from Mac or built via BLOOD)
#   TOY_NOTES_BIN      Path to prebuilt toy.notes binary (from Mac or built via BLOOD)
#   HOSTILE_PROBE_BIN  Path to prebuilt hostile.probe binary (from Mac or built via BLOOD)
#   UPGRADE_PROBE_BIN  Path to prebuilt upgrade.probe binary (from Mac or built via BLOOD; packaged into macOS .app probe bundles)
#   APP_STORE_BIN      Required packaged App Store binary (default: dist/App Store.app/Contents/MacOS/app-store if present; verified in passive --help/--picture and brief normal mode with fake override env vars and stripped wallet keys)
#   GIT_SHA            Optional explicit 40-hex git commit SHA (validated & cross-checked vs .git)
#   EVIDENCE_DIR       Output directory outside git (default: ~/x0x-review/app-store-gates/slice11d/devnet-evidence/<run-id>)
#   SYNC_TIMEOUT_SECS  Catalog sync timeout in seconds (default: 90)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HELPERS="$ROOT/scripts/devnet/helpers.py"

if [[ "${X0X_DEVNET_PROOF_OPT_IN:-0}" != "1" ]]; then
  echo "ERROR: refusing to run devnet-proof.sh without explicit opt-in: set X0X_DEVNET_PROOF_OPT_IN=1" >&2
  echo "Run ONLY on an isolated local devnet host (e.g. studio1), never on mainnet." >&2
  exit 2
fi

# Refuse if caller explicitly asks for mainnet or supplies non-local EVM overrides.
if [[ "${EVM_NETWORK:-local}" != "local" ]]; then
  echo "ERROR: devnet-proof.sh refuses non-local EVM_NETWORK='${EVM_NETWORK}'" >&2
  exit 2
fi

ANT_BIN="${ANT_BIN:-$HOME/x0x-review/app-store-gates/bin/ant}"
DEVNET_START_BIN="${DEVNET_START_BIN:-$HOME/x0x-review/app-store-gates/ant-target/release/examples/start-local-devnet}"
X0XD_BIN="${X0XD_BIN:-$HOME/.local/bin/x0xd}"
X0X_BIN="${X0X_BIN:-$(dirname "$X0XD_BIN")/x0x}"
ANVIL_BIN="${ANVIL_BIN:-/opt/homebrew/bin/anvil}"
BLOOD="${BLOOD:-}"
DEVNET_RUNNER="${DEVNET_RUNNER:-}"
TOY_BIN="${TOY_BIN:-}"
TOY_CALC_BIN="${TOY_CALC_BIN:-}"
TOY_NOTES_BIN="${TOY_NOTES_BIN:-}"
HOSTILE_PROBE_BIN="${HOSTILE_PROBE_BIN:-}"
UPGRADE_PROBE_BIN="${UPGRADE_PROBE_BIN:-}"
APP_STORE_BIN="${APP_STORE_BIN:-}"
GIT_SHA="${GIT_SHA:-}"
SYNC_TIMEOUT_SECS="${SYNC_TIMEOUT_SECS:-90}"

RUN_ID="$(date -u +%Y%m%dt%H%M%Sz)-$$"
EVIDENCE_BASE="${EVIDENCE_DIR:-$HOME/x0x-review/app-store-gates/slice11d/devnet-evidence/$RUN_ID}"

# Validate GIT_SHA (Fable 6 / PR #9 Fable 5): resolve from git when unset, require exact 40 lowercase hex,
# cross-check against `git rev-parse HEAD`, and refuse a dirty tracked working tree whenever .git exists.
if [[ -z "$GIT_SHA" ]]; then
  if [[ -e "$ROOT/.git" ]]; then
    GIT_SHA="$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || true)"
  fi
fi
if [[ ! "$GIT_SHA" =~ ^[0-9a-f]{40}$ ]]; then
  echo "ERROR: GIT_SHA must be a valid 40-character lowercase hex commit SHA (got '${GIT_SHA:-<empty>}')" >&2
  exit 2
fi
if [[ -e "$ROOT/.git" ]]; then
  HEAD_SHA="$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || true)"
  if [[ "$GIT_SHA" != "$HEAD_SHA" ]]; then
    echo "ERROR: GIT_SHA='$GIT_SHA' does not match git rev-parse HEAD ('$HEAD_SHA')" >&2
    exit 2
  fi
  if [[ -n "$(git -C "$ROOT" status --porcelain --untracked-files=no 2>/dev/null || true)" ]]; then
    echo "ERROR: refusing devnet proof from a dirty git working tree; commit or stash tracked changes first" >&2
    exit 2
  fi
fi

# Ensure evidence directory is outside this git checkout.
case "$EVIDENCE_BASE" in
  "$ROOT"|"$ROOT"/*)
    echo "ERROR: EVIDENCE_DIR must be outside the git repository ($ROOT)" >&2
    exit 2
    ;;
esac

for bin in "$ANT_BIN" "$DEVNET_START_BIN" "$X0XD_BIN" "$X0X_BIN" "$ANVIL_BIN"; do
  if [[ ! -x "$bin" ]]; then
    echo "ERROR: required executable missing or not executable: $bin" >&2
    exit 1
  fi
done
command -v python3 >/dev/null 2>&1 || { echo "ERROR: python3 required" >&2; exit 1; }

# Ensure anvil's directory is on PATH for start-local-devnet without altering user environment.
ANVIL_DIR="$(dirname "$ANVIL_BIN")"
export PATH="$ANVIL_DIR:$PATH"

# Unset any inherited EVM_*, wallet keys, or X0X_HOME case-insensitively (bash 3.2 safe)
# so nothing can touch mainnet or host ~/.x0x.
while IFS='=' read -r k _; do
  ku="$(printf '%s' "$k" | tr '[:lower:]' '[:upper:]')"
  case "$ku" in
    EVM_*|AUTONOMI_EVM_*|SECRET_KEY|AUTONOMI_WALLET_KEY|X0X_API_TOKEN|X0X_HOME)
      unset "$k" || true
      ;;
  esac
done < <(env)

sha256_file() {
  local f="$1"
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$f" | awk '{print $1}'
  elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$f" | awk '{print $1}'
  else
    python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$f"
  fi
}

mkdir -p "$EVIDENCE_BASE"
RUN_DIR="$(mktemp -d "${TMPDIR:-/tmp}/x0x-devnet-proof.XXXXXX")"

DEVNET_PID=""
X0XD_DEV_PID=""
X0XD_REV_PID=""
X0XD_CON_PID=""
X0XD_DEV_STARTED=0
X0XD_REV_STARTED=0
X0XD_CON_STARTED=0
ALLOCATED_PORTS=()
DEVNET_MANIFEST=""
DEVNET_MANIFEST_SNAP=""
REPORT_FILE="$EVIDENCE_BASE/runner-report.json"
PROOF_EXIT=0
CLEANUP_RAN=0
REDACTION_OK=true

stop_pgrp() {
  local pid="$1"
  local first_sig="$2"
  local wait_secs="$3"
  if [[ -z "$pid" ]]; then
    return 0
  fi
  # Send first signal to the process (or its group for non-SIGINT) so graceful handlers run.
  if [[ "$first_sig" == "INT" ]]; then
    kill -INT "$pid" 2>/dev/null || true
  else
    kill -TERM -- "-$pid" 2>/dev/null || kill -TERM "$pid" 2>/dev/null || true
  fi
  local waited=0
  while (( waited < wait_secs * 4 )); do
    if ! kill -0 "$pid" 2>/dev/null && ! kill -0 -- "-$pid" 2>/dev/null; then
      return 0
    fi
    sleep 0.25
    waited=$((waited + 1))
  done
  kill -TERM -- "-$pid" 2>/dev/null || kill -TERM "$pid" 2>/dev/null || true
  sleep 1
  kill -KILL -- "-$pid" 2>/dev/null || kill -KILL "$pid" 2>/dev/null || true
  sleep 0.5
}

cleanup() {
  local orig_exit=$?
  if (( CLEANUP_RAN == 1 )); then
    return
  fi
  CLEANUP_RAN=1
  trap - EXIT INT TERM

  set +e
  # 1. Collect secret files BEFORE stopping devnet (SIGINT removes devnet-manifest.json).
  # PR #10 Fable 9: if DEVNET_MANIFEST_SNAP was already captured as soon as the manifest appeared,
  # preserve it untouched so a later devnet failure still leaves scrubbed diagnostic logs in evidence.
  # Otherwise snapshot atomically now if possible; stay fail-closed if no snapshot was ever possible.
  if [[ -z "$DEVNET_MANIFEST_SNAP" || ! -s "$DEVNET_MANIFEST_SNAP" ]]; then
    if [[ -n "$DEVNET_MANIFEST" && -f "$DEVNET_MANIFEST" && -d "$RUN_DIR/work" ]]; then
      local snap_tmp="$RUN_DIR/work/.devnet-manifest.snapshot.tmp.$$"
      if cp "$DEVNET_MANIFEST" "$snap_tmp" 2>/dev/null && chmod 600 "$snap_tmp" 2>/dev/null && mv -f "$snap_tmp" "$RUN_DIR/work/.devnet-manifest.snapshot.json" 2>/dev/null; then
        DEVNET_MANIFEST_SNAP="$RUN_DIR/work/.devnet-manifest.snapshot.json"
      else
        rm -f "$snap_tmp" 2>/dev/null || true
      fi
    fi
  fi
  local secret_files=()
  if [[ -n "$DEVNET_MANIFEST_SNAP" ]]; then
    secret_files+=("$DEVNET_MANIFEST_SNAP")
  elif [[ -n "$DEVNET_MANIFEST" || -n "$DEVNET_PID" ]]; then
    secret_files+=("$RUN_DIR/work/.devnet-manifest.snapshot.json")
  fi
  if (( X0XD_DEV_STARTED == 1 )) || [[ -f "$RUN_DIR/x0x-dev/api-token" ]]; then
    secret_files+=("$RUN_DIR/x0x-dev/api-token")
  fi
  if (( X0XD_REV_STARTED == 1 )) || [[ -f "$RUN_DIR/x0x-rev/api-token" ]]; then
    secret_files+=("$RUN_DIR/x0x-rev/api-token")
  fi
  if (( X0XD_CON_STARTED == 1 )) || [[ -f "$RUN_DIR/x0x-con/api-token" ]]; then
    secret_files+=("$RUN_DIR/x0x-con/api-token")
  fi

  # 2. Stop recorded x0xd processes cleanly first, then start-local-devnet (SIGINT removes manifest + stops anvil).
  stop_pgrp "$X0XD_CON_PID" TERM 5
  stop_pgrp "$X0XD_REV_PID" TERM 5
  stop_pgrp "$X0XD_DEV_PID" TERM 5
  stop_pgrp "$DEVNET_PID" INT 15

  # 3. Copy and redact logs + runner-report.json into evidence BEFORE removing temp dirs.
  # Fail closed (Fable 7): if redaction fails, DELETE any unredacted destination file and fail the run.
  # Bash 3.2 safe empty-array expansion under set -u.
  for name in devnet x0xd-dev x0xd-rev x0xd-con; do
    if [[ -f "$RUN_DIR/logs/$name.log" ]]; then
      if ! python3 "$HELPERS" redact-file "$RUN_DIR/logs/$name.log" "$EVIDENCE_BASE/$name.log" ${secret_files[@]+"${secret_files[@]}"}; then
        rm -f "$EVIDENCE_BASE/$name.log"
        REDACTION_OK=false
        PROOF_EXIT=1
        echo "ERROR: fail-closed redaction failed for $name.log; removed destination file" >&2
      fi
    fi
  done
  if [[ -f "$REPORT_FILE" ]]; then
    if ! python3 "$HELPERS" redact-file "$REPORT_FILE" "$REPORT_FILE" ${secret_files[@]+"${secret_files[@]}"}; then
      rm -f "$REPORT_FILE"
      REDACTION_OK=false
      PROOF_EXIT=1
      echo "ERROR: fail-closed redaction failed for runner-report.json; deleted unredacted report" >&2
    fi
  fi

  # 4. Verify zero surviving recorded PIDs/PGIDs.
  local surviving=()
  for pid in "$DEVNET_PID" "$X0XD_DEV_PID" "$X0XD_REV_PID" "$X0XD_CON_PID"; do
    if [[ -n "$pid" ]]; then
      if kill -0 "$pid" 2>/dev/null || kill -0 -- "-$pid" 2>/dev/null; then
        surviving+=("$pid")
      fi
    fi
  done

  # 5. Verify all allocated loopback ports are closed.
  local ports_ok=0
  local ports_json='{"open_ports":[]}'
  if (( ${#ALLOCATED_PORTS[@]} > 0 )); then
    ports_json="$(python3 "$HELPERS" check-ports-closed ${ALLOCATED_PORTS[@]+"${ALLOCATED_PORTS[@]}"})" || ports_ok=1
  fi

  # 6. Remove temporary run directory (removes keys, tokens, devnet-manifest.json + snapshot).
  local temp_removed=true
  if [[ -n "$RUN_DIR" && -d "$RUN_DIR" ]]; then
    rm -rf "$RUN_DIR" || temp_removed=false
    [[ -d "$RUN_DIR" ]] && temp_removed=false
  fi

  local teardown_ok=true
  if (( ${#surviving[@]} > 0 || ports_ok != 0 )) || [[ "$temp_removed" != "true" ]] || [[ "$REDACTION_OK" != "true" ]]; then
    teardown_ok=false
  fi

  local surv_csv=""
  if (( ${#surviving[@]} > 0 )); then
    surv_csv="$(IFS=,; echo "${surviving[*]}")"
  fi

  cat > "$EVIDENCE_BASE/teardown.json" <<JSON
{
  "ok": $teardown_ok,
  "redaction_ok": $REDACTION_OK,
  "surviving_pids": "$surv_csv",
  "ports_check": $ports_json,
  "temp_dir_removed": $temp_removed
}
JSON

  if [[ "$teardown_ok" != "true" ]]; then
    echo "ERROR: teardown check failed (see $EVIDENCE_BASE/teardown.json)" >&2
    exit 1
  fi
  if (( PROOF_EXIT != 0 )); then
    exit "$PROOF_EXIT"
  fi
  exit "$orig_exit"
}
trap cleanup EXIT INT TERM

mkdir -p \
  "$RUN_DIR/logs" \
  "$RUN_DIR/work" \
  "$RUN_DIR/devnet-home" \
  "$RUN_DIR/x0x-dev/identity" "$RUN_DIR/x0x-dev/x0x-home" "$RUN_DIR/x0x-dev/home" "$RUN_DIR/x0x-dev/xdg-config" "$RUN_DIR/x0x-dev/xdg-data" \
  "$RUN_DIR/x0x-rev/identity" "$RUN_DIR/x0x-rev/x0x-home" "$RUN_DIR/x0x-rev/home" "$RUN_DIR/x0x-rev/xdg-config" "$RUN_DIR/x0x-rev/xdg-data" \
  "$RUN_DIR/x0x-con/identity" "$RUN_DIR/x0x-con/x0x-home" "$RUN_DIR/x0x-con/home" "$RUN_DIR/x0x-con/xdg-config" "$RUN_DIR/x0x-con/xdg-data"

# Determine host target string. Slice 7b/11d live macOS proofs (Slice 7b packages and codesigns
# macOS .app bundles via plutil + codesign + MacAppBundle swap unit; Slice 11d proves live macOS
# WKWebView + WebContent renderer crash) run on macOS arm64 (studio1) only; Linux and Windows are
# covered by real-process CI tests.
TARGET=""
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64|Darwin-aarch64) TARGET="macos-aarch64" ;;
  *) echo "ERROR: devnet-proof.sh Slice 7b live self-upgrade proof supports macOS arm64 (studio1) only (got $(uname -s)-$(uname -m)); Linux/Windows use CI real-process swap tests" >&2; exit 1 ;;
esac

# Step 1: Build or validate prebuilt toy.hello, toy.calc, toy.notes, hostile.probe, upgrade.probe, and app-store-devnet-runner binaries.
if [[ -z "$TOY_BIN" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither TOY_BIN nor BLOOD is set; pass prebuilt TOY_BIN, HOSTILE_PROBE_BIN, UPGRADE_PROBE_BIN, and DEVNET_RUNNER or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  TOY_BIN="$RUN_DIR/work/toy.hello"
  (cd "$ROOT/fixtures/toy-hello" && "$BLOOD" build toy_hello.main -o "$TOY_BIN")
fi
if [[ -z "$TOY_CALC_BIN" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither TOY_CALC_BIN nor BLOOD is set; pass prebuilt TOY_CALC_BIN or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  TOY_CALC_BIN="$RUN_DIR/work/toy.calc"
  (cd "$ROOT/fixtures/toy-calc" && "$BLOOD" build toy_calc.main -o "$TOY_CALC_BIN")
fi
if [[ -z "$TOY_NOTES_BIN" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither TOY_NOTES_BIN nor BLOOD is set; pass prebuilt TOY_NOTES_BIN or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  TOY_NOTES_BIN="$RUN_DIR/work/toy.notes"
  (cd "$ROOT/fixtures/toy-notes" && "$BLOOD" build toy_notes.main -o "$TOY_NOTES_BIN")
fi
if [[ -z "$HOSTILE_PROBE_BIN" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither HOSTILE_PROBE_BIN nor BLOOD is set; pass prebuilt HOSTILE_PROBE_BIN or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  HOSTILE_PROBE_BIN="$RUN_DIR/work/hostile.probe"
  (cd "$ROOT/fixtures/hostile-probe" && "$BLOOD" build hostile_probe.main -o "$HOSTILE_PROBE_BIN")
fi
if [[ -z "$UPGRADE_PROBE_BIN" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither UPGRADE_PROBE_BIN nor BLOOD is set; pass prebuilt UPGRADE_PROBE_BIN or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  UPGRADE_PROBE_BIN="$RUN_DIR/work/upgrade.probe"
  (cd "$ROOT/fixtures/upgrade-probe" && "$BLOOD" build upgrade_probe.main -o "$UPGRADE_PROBE_BIN")
fi
if [[ -z "$DEVNET_RUNNER" ]]; then
  if [[ -z "$BLOOD" ]]; then
    if command -v blood >/dev/null 2>&1; then
      BLOOD="$(command -v blood)"
    else
      echo "ERROR: neither DEVNET_RUNNER nor BLOOD is set; pass prebuilt DEVNET_RUNNER or set BLOOD=/path/to/blood" >&2
      exit 1
    fi
  fi
  DEVNET_RUNNER="$RUN_DIR/work/app-store-devnet-runner"
  (cd "$ROOT" && "$BLOOD" build x0x_app_store.devnet_runner.main -o "$DEVNET_RUNNER")
fi
[[ -x "$TOY_BIN" ]] || { echo "ERROR: TOY_BIN not executable: $TOY_BIN" >&2; exit 1; }
[[ -x "$TOY_CALC_BIN" ]] || { echo "ERROR: TOY_CALC_BIN not executable: $TOY_CALC_BIN" >&2; exit 1; }
[[ -x "$TOY_NOTES_BIN" ]] || { echo "ERROR: TOY_NOTES_BIN not executable: $TOY_NOTES_BIN" >&2; exit 1; }
[[ -x "$HOSTILE_PROBE_BIN" ]] || { echo "ERROR: HOSTILE_PROBE_BIN not executable: $HOSTILE_PROBE_BIN" >&2; exit 1; }
[[ -x "$UPGRADE_PROBE_BIN" ]] || { echo "ERROR: UPGRADE_PROBE_BIN not executable: $UPGRADE_PROBE_BIN" >&2; exit 1; }
[[ -x "$DEVNET_RUNNER" ]] || { echo "ERROR: DEVNET_RUNNER not executable: $DEVNET_RUNNER" >&2; exit 1; }

# Negative control: devnet_runner MUST refuse to execute without X0X_DEVNET_PROOF_OPT_IN=1.
if env -u X0X_DEVNET_PROOF_OPT_IN "$DEVNET_RUNNER" >/dev/null 2>&1; then
  echo "ERROR: NEGATIVE CHECK FAILED: devnet_runner exited 0 without X0X_DEVNET_PROOF_OPT_IN=1" >&2
  exit 1
fi

if [[ -z "$APP_STORE_BIN" && -x "$ROOT/dist/App Store.app/Contents/MacOS/app-store" ]]; then
  APP_STORE_BIN="$ROOT/dist/App Store.app/Contents/MacOS/app-store"
fi
if [[ -z "$APP_STORE_BIN" || ! -x "$APP_STORE_BIN" ]]; then
  echo "ERROR: APP_STORE_BIN is required and must be executable (build/package app-store first or set APP_STORE_BIN)" >&2
  exit 1
fi
TOY_BIN_SHA="$(sha256_file "$TOY_BIN")"
TOY_CALC_BIN_SHA="$(sha256_file "$TOY_CALC_BIN")"
TOY_NOTES_BIN_SHA="$(sha256_file "$TOY_NOTES_BIN")"
HOSTILE_PROBE_BIN_SHA="$(sha256_file "$HOSTILE_PROBE_BIN")"
UPGRADE_PROBE_BIN_SHA="$(sha256_file "$UPGRADE_PROBE_BIN")"
DEVNET_RUNNER_SHA="$(sha256_file "$DEVNET_RUNNER")"
APP_STORE_BIN_SHA="$(sha256_file "$APP_STORE_BIN")"
TOY_OUT="$("$TOY_BIN")"
TOY_CALC_OUT="$("$TOY_CALC_BIN")"
echo "toy-hello output: $TOY_OUT"
echo "toy-calc output: $TOY_CALC_OUT"

# Step 2: Deterministically package toy.hello (bin/toy.hello), toy.calc (bin/toy.calc),
# toy.notes (bin/toy.notes), hostile.probe (bin/hostile.probe), scam negative-control archive,
# and Slice 7b macOS .app probe bundles (v1, v2-good, v2-crash, v2-hang, v2-scam) as plain
# USTAR .tar.gz archives (zero PAX / AppleDouble entries).
TOY_ARCHIVE="$RUN_DIR/work/toy-hello-0.1.0-$TARGET.tar.gz"
python3 "$HELPERS" pack-ustar "$TOY_BIN" "bin/toy.hello" "$TOY_ARCHIVE" "0755" > "$EVIDENCE_BASE/toy-archive.json"

TOY_CALC_ARCHIVE="$RUN_DIR/work/toy-calc-0.1.0-$TARGET.tar.gz"
python3 "$HELPERS" pack-ustar "$TOY_CALC_BIN" "bin/toy.calc" "$TOY_CALC_ARCHIVE" "0755" > "$EVIDENCE_BASE/toy-calc-archive.json"

TOY_NOTES_ARCHIVE="$RUN_DIR/work/toy-notes-0.1.0-$TARGET.tar.gz"
python3 "$HELPERS" pack-ustar "$TOY_NOTES_BIN" "bin/toy.notes" "$TOY_NOTES_ARCHIVE" "0755" > "$EVIDENCE_BASE/toy-notes-archive.json"

HOSTILE_ARCHIVE="$RUN_DIR/work/hostile-probe-0.1.0-$TARGET.tar.gz"
python3 "$HELPERS" pack-ustar "$HOSTILE_PROBE_BIN" "bin/hostile.probe" "$HOSTILE_ARCHIVE" "0755" > "$EVIDENCE_BASE/hostile-archive.json"

SCAM_PAYLOAD="$RUN_DIR/work/scam-fixture.txt"
printf 'scam negative control fixture %s\n' "$RUN_ID" > "$SCAM_PAYLOAD"
SCAM_ARCHIVE="$RUN_DIR/work/toy-scam-0.1.0-$TARGET.tar.gz"
python3 "$HELPERS" pack-ustar "$SCAM_PAYLOAD" "README.txt" "$SCAM_ARCHIVE" "0644" > "$EVIDENCE_BASE/scam-archive.json"

build_probe_mac_bundle() {
  local bundle_dir="$1"
  local cf_ver="$2"
  local ver_tag="$3"
  rm -rf "$bundle_dir"
  mkdir -p "$bundle_dir/Contents/MacOS" "$bundle_dir/Contents/Resources"
  cp "$UPGRADE_PROBE_BIN" "$bundle_dir/Contents/MacOS/upgrade.probe"
  chmod 755 "$bundle_dir/Contents/MacOS/upgrade.probe"
  printf '%s\n' "$ver_tag" > "$bundle_dir/Contents/Resources/version.txt"
  cat > "$bundle_dir/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleExecutable</key><string>upgrade.probe</string>
  <key>CFBundleIdentifier</key><string>com.saorsalabs.appstore.probe</string>
  <key>CFBundleName</key><string>App Store Probe</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$cf_ver</string>
  <key>CFBundleVersion</key><string>$cf_ver</string>
</dict>
</plist>
PLIST
  plutil -lint "$bundle_dir/Contents/Info.plist" >/dev/null
  codesign --force --options runtime --sign - "$bundle_dir" >/dev/null 2>&1
  codesign --verify --strict "$bundle_dir"
}

SU_V1_BUNDLE="$RUN_DIR/work/su-bundles/v1/App Store Probe.app"
SU_V2_GOOD_BUNDLE="$RUN_DIR/work/su-bundles/v2-good/App Store Probe.app"
SU_V2_CRASH_BUNDLE="$RUN_DIR/work/su-bundles/v2-crash/App Store Probe.app"
SU_V2_HANG_BUNDLE="$RUN_DIR/work/su-bundles/v2-hang/App Store Probe.app"
SU_V2_SCAM_BUNDLE="$RUN_DIR/work/su-bundles/v2-scam/App Store Probe.app"

build_probe_mac_bundle "$SU_V1_BUNDLE" "1.0.0" "v1"
build_probe_mac_bundle "$SU_V2_GOOD_BUNDLE" "2.0.0" "v2-good"
build_probe_mac_bundle "$SU_V2_CRASH_BUNDLE" "3.0.0" "v2-crash"
build_probe_mac_bundle "$SU_V2_HANG_BUNDLE" "4.0.0" "v2-hang"
build_probe_mac_bundle "$SU_V2_SCAM_BUNDLE" "2.0.0-scam" "v2-scam"

SU_V2_GOOD_ARCHIVE="$RUN_DIR/work/su-v2-good-$TARGET.tar.gz"
SU_V2_CRASH_ARCHIVE="$RUN_DIR/work/su-v2-crash-$TARGET.tar.gz"
SU_V2_HANG_ARCHIVE="$RUN_DIR/work/su-v2-hang-$TARGET.tar.gz"
SU_V2_SCAM_ARCHIVE="$RUN_DIR/work/su-v2-scam-$TARGET.tar.gz"
python3 "$HELPERS" pack-dir-ustar "$SU_V2_GOOD_BUNDLE" "App Store Probe.app" "$SU_V2_GOOD_ARCHIVE" > "$EVIDENCE_BASE/su-v2-good-archive.json"
python3 "$HELPERS" pack-dir-ustar "$SU_V2_CRASH_BUNDLE" "App Store Probe.app" "$SU_V2_CRASH_ARCHIVE" > "$EVIDENCE_BASE/su-v2-crash-archive.json"
python3 "$HELPERS" pack-dir-ustar "$SU_V2_HANG_BUNDLE" "App Store Probe.app" "$SU_V2_HANG_ARCHIVE" > "$EVIDENCE_BASE/su-v2-hang-archive.json"
python3 "$HELPERS" pack-dir-ustar "$SU_V2_SCAM_BUNDLE" "App Store Probe.app" "$SU_V2_SCAM_ARCHIVE" > "$EVIDENCE_BASE/su-v2-scam-archive.json"

# Slice 11d: Deterministically package fixtures/wasm-web-toy/ (v1 and v2) as flat plain USTAR
# .tar.gz archives (wasm-app.json, index.html, app.js, app.wasm at archive root; zero PAX / AppleDouble).
WASM_WEB_FIXTURE_DIR="$ROOT/fixtures/wasm-web-toy"
for req_f in wasm-app.json index.html app.js app.wasm; do
  if [[ ! -f "$WASM_WEB_FIXTURE_DIR/$req_f" ]]; then
    echo "ERROR: missing required wasm-web-toy fixture file: $WASM_WEB_FIXTURE_DIR/$req_f" >&2
    exit 1
  fi
done
WASM_WEB_ARCHIVE="$RUN_DIR/work/wasm-web-toy-0.1.0-wasm-web.tar.gz"
WASM_WEB_V2_STAGE="$RUN_DIR/work/wasm-web-toy-v2"
mkdir -p "$WASM_WEB_V2_STAGE"
cp "$WASM_WEB_FIXTURE_DIR/wasm-app.json" "$WASM_WEB_V2_STAGE/wasm-app.json"
cp "$WASM_WEB_FIXTURE_DIR/app.js" "$WASM_WEB_V2_STAGE/app.js"
cp "$WASM_WEB_FIXTURE_DIR/app.wasm" "$WASM_WEB_V2_STAGE/app.wasm"
cat > "$WASM_WEB_V2_STAGE/index.html" <<'HTML'
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>x0x Wasm Web Toy v2</title>
</head>
<body>
  <h1>x0x Wasm Web Toy v2</h1>
  <p id="status">Loading WebAssembly module (v2)...</p>
  <script src="./app.js"></script>
</body>
</html>
HTML
WASM_WEB_V2_ARCHIVE="$RUN_DIR/work/wasm-web-toy-0.2.0-wasm-web.tar.gz"
pack_flat_wasm_ustar() {
  local src_dir="$1"
  local out_path="$2"
  python3 - "$src_dir" "$out_path" <<'PY'
import gzip, hashlib, io, json, os, sys, tarfile

src_dir, out_path = sys.argv[1], sys.argv[2]
files = ["app.js", "app.wasm", "index.html", "wasm-app.json"]
with open(out_path, "wb") as raw_f:
    with gzip.GzipFile(filename="", mode="wb", fileobj=raw_f, compresslevel=9, mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tf:
            for fname in files:
                full = os.path.join(src_dir, fname)
                if os.path.islink(full) or not os.path.isfile(full):
                    print(f"pack_flat_wasm_ustar: invalid fixture file {full}", file=sys.stderr)
                    sys.exit(1)
                with open(full, "rb") as in_f:
                    data = in_f.read()
                info = tarfile.TarInfo(name=fname)
                info.type = tarfile.REGTYPE
                info.size = len(data)
                info.mode = 0o644
                info.mtime = 0
                info.uid = 0
                info.gid = 0
                info.uname = ""
                info.gname = ""
                tf.addfile(info, io.BytesIO(data))
with open(out_path, "rb") as out_f:
    sha = hashlib.sha256(out_f.read()).hexdigest()
print(json.dumps({"path": out_path, "sha256": sha, "byte_size": os.path.getsize(out_path)}))
PY
}
pack_flat_wasm_ustar "$WASM_WEB_FIXTURE_DIR" "$WASM_WEB_ARCHIVE" > "$EVIDENCE_BASE/wasm-web-archive.json"
pack_flat_wasm_ustar "$WASM_WEB_V2_STAGE" "$WASM_WEB_V2_ARCHIVE" > "$EVIDENCE_BASE/wasm-web-v2-archive.json"
WASM_WEB_ARCHIVE_SHA="$(sha256_file "$WASM_WEB_ARCHIVE")"
WASM_WEB_V2_ARCHIVE_SHA="$(sha256_file "$WASM_WEB_V2_ARCHIVE")"

# Step 3: Start local Autonomi devnet with isolated HOME (never touches user ant data dir).
echo "Starting isolated local Autonomi devnet..."
DEVNET_PID="$(HOME="$RUN_DIR/devnet-home" XDG_DATA_HOME="$RUN_DIR/devnet-home/data" \
  python3 "$HELPERS" spawn-pgrp "$RUN_DIR/logs/devnet.log" "$DEVNET_START_BIN")"

DEVNET_MANIFEST_CAND_MAC="$RUN_DIR/devnet-home/Library/Application Support/ant/devnet-manifest.json"
DEVNET_MANIFEST_CAND_LINUX="$RUN_DIR/devnet-home/data/ant/devnet-manifest.json"
waited=0
while (( waited < 120 )); do
  if ! kill -0 "$DEVNET_PID" 2>/dev/null; then
    echo "ERROR: start-local-devnet exited early (see $EVIDENCE_BASE/devnet.log)" >&2
    exit 1
  fi
  if [[ -f "$DEVNET_MANIFEST_CAND_MAC" ]]; then
    DEVNET_MANIFEST="$DEVNET_MANIFEST_CAND_MAC"
    break
  fi
  if [[ -f "$DEVNET_MANIFEST_CAND_LINUX" ]]; then
    DEVNET_MANIFEST="$DEVNET_MANIFEST_CAND_LINUX"
    break
  fi
  sleep 1
  waited=$((waited + 1))
done
if [[ -z "$DEVNET_MANIFEST" ]]; then
  echo "ERROR: timed out waiting for devnet-manifest.json" >&2
  exit 1
fi
# Snapshot manifest atomically inside RUN_DIR (mode 0600; deleted by cleanup) AS SOON AS it exists
# (PR #10 Fable 9), so secret values stay available for redaction even if a later failure kills
# start-local-devnet and removes the manifest.
SNAP_TMP="$RUN_DIR/work/.devnet-manifest.snapshot.tmp.$$"
cp "$DEVNET_MANIFEST" "$SNAP_TMP"
chmod 600 "$SNAP_TMP"
mv -f "$SNAP_TMP" "$RUN_DIR/work/.devnet-manifest.snapshot.json"
DEVNET_MANIFEST_SNAP="$RUN_DIR/work/.devnet-manifest.snapshot.json"
echo "Local Autonomi devnet ready (manifest present and snapshotted; redacted from logs)."

# Step 4: Allocate 6 ephemeral loopback ports and start 3 isolated x0xd nodes.
read -r DEV_API DEV_P2P REV_API REV_P2P CON_API CON_P2P < <(python3 "$HELPERS" pick-ports 6)
ALLOCATED_PORTS=("$DEV_API" "$DEV_P2P" "$REV_API" "$REV_P2P" "$CON_API" "$CON_P2P")
NET_ID="app-store-devnet-$RUN_ID"

cat > "$RUN_DIR/x0x-dev.toml" <<TOML
network_id = "$NET_ID"
instance_name = "devnet-dev"
mdns_enabled = false
port_mapping_enabled = false
bind_address = "127.0.0.1:$DEV_P2P"
api_address = "127.0.0.1:$DEV_API"
data_dir = "$RUN_DIR/x0x-dev"
identity_dir = "$RUN_DIR/x0x-dev/identity"
log_level = "info"
bootstrap_peers = []
TOML

cat > "$RUN_DIR/x0x-rev.toml" <<TOML
network_id = "$NET_ID"
instance_name = "devnet-rev"
mdns_enabled = false
port_mapping_enabled = false
bind_address = "127.0.0.1:$REV_P2P"
api_address = "127.0.0.1:$REV_API"
data_dir = "$RUN_DIR/x0x-rev"
identity_dir = "$RUN_DIR/x0x-rev/identity"
log_level = "info"
bootstrap_peers = ["127.0.0.1:$DEV_P2P"]
TOML

cat > "$RUN_DIR/x0x-con.toml" <<TOML
network_id = "$NET_ID"
instance_name = "devnet-con"
mdns_enabled = false
port_mapping_enabled = false
bind_address = "127.0.0.1:$CON_P2P"
api_address = "127.0.0.1:$CON_API"
data_dir = "$RUN_DIR/x0x-con"
identity_dir = "$RUN_DIR/x0x-con/identity"
log_level = "info"
bootstrap_peers = ["127.0.0.1:$DEV_P2P", "127.0.0.1:$REV_P2P"]
TOML

echo "Creating isolated per-node owner keys (user.key) inside RUN_DIR..."
for role in dev rev con; do
  X0X_HOME="$RUN_DIR/x0x-$role/x0x-home" HOME="$RUN_DIR/x0x-$role/home" \
    XDG_CONFIG_HOME="$RUN_DIR/x0x-$role/xdg-config" XDG_DATA_HOME="$RUN_DIR/x0x-$role/xdg-data" \
    "$X0X_BIN" user-id create "$RUN_DIR/x0x-$role/identity/user.key" --json >/dev/null
done

echo "Starting 3 isolated x0xd nodes (network_id=$NET_ID)..."
X0XD_DEV_PID="$(X0X_HOME="$RUN_DIR/x0x-dev/x0x-home" HOME="$RUN_DIR/x0x-dev/home" \
  XDG_CONFIG_HOME="$RUN_DIR/x0x-dev/xdg-config" XDG_DATA_HOME="$RUN_DIR/x0x-dev/xdg-data" \
  python3 "$HELPERS" spawn-pgrp "$RUN_DIR/logs/x0xd-dev.log" \
  "$X0XD_BIN" --config "$RUN_DIR/x0x-dev.toml" --no-hard-coded-bootstrap --disable-peer-cache --skip-update-check)"
python3 "$HELPERS" wait-x0xd "$RUN_DIR/x0x-dev" 30 >/dev/null
X0XD_DEV_STARTED=1

X0XD_REV_PID="$(X0X_HOME="$RUN_DIR/x0x-rev/x0x-home" HOME="$RUN_DIR/x0x-rev/home" \
  XDG_CONFIG_HOME="$RUN_DIR/x0x-rev/xdg-config" XDG_DATA_HOME="$RUN_DIR/x0x-rev/xdg-data" \
  python3 "$HELPERS" spawn-pgrp "$RUN_DIR/logs/x0xd-rev.log" \
  "$X0XD_BIN" --config "$RUN_DIR/x0x-rev.toml" --no-hard-coded-bootstrap --disable-peer-cache --skip-update-check)"
python3 "$HELPERS" wait-x0xd "$RUN_DIR/x0x-rev" 30 >/dev/null
X0XD_REV_STARTED=1

X0XD_CON_PID="$(X0X_HOME="$RUN_DIR/x0x-con/x0x-home" HOME="$RUN_DIR/x0x-con/home" \
  XDG_CONFIG_HOME="$RUN_DIR/x0x-con/xdg-config" XDG_DATA_HOME="$RUN_DIR/x0x-con/xdg-data" \
  python3 "$HELPERS" spawn-pgrp "$RUN_DIR/logs/x0xd-con.log" \
  "$X0XD_BIN" --config "$RUN_DIR/x0x-con.toml" --no-hard-coded-bootstrap --disable-peer-cache --skip-update-check)"
python3 "$HELPERS" wait-x0xd "$RUN_DIR/x0x-con" 30 >/dev/null
X0XD_CON_STARTED=1

STORE_TOPIC="x0x/app-store/devnet-$RUN_ID"
python3 "$HELPERS" setup-cluster "$RUN_DIR/x0x-dev" "$RUN_DIR/x0x-rev" "$RUN_DIR/x0x-con" "$STORE_TOPIC" \
  > "$EVIDENCE_BASE/cluster.json"

# Step 5: Query public loopback Anvil RPC URL + public wallet address (zero private keys)
# and write RunnerSpec JSON (contains paths and public addresses only — zero tokens or wallet keys).
ANVIL_INFO_JSON="$(python3 "$HELPERS" anvil-info "$DEVNET_MANIFEST")"
ANVIL_RPC_URL="$(python3 -c 'import json,sys; print(json.loads(sys.argv[1])["rpc_url"])' "$ANVIL_INFO_JSON")"
ANVIL_WALLET_ADDR="$(python3 -c 'import json,sys; print(json.loads(sys.argv[1])["wallet_addr"])' "$ANVIL_INFO_JSON")"

SPEC_FILE="$RUN_DIR/work/spec.json"
python3 - "$SPEC_FILE" "$ANT_BIN" "$DEVNET_MANIFEST" "$STORE_TOPIC" "$TARGET" \
  "$RUN_DIR/x0x-dev" "$RUN_DIR/x0x-rev" "$RUN_DIR/x0x-con" \
  "$TOY_ARCHIVE" "$TOY_CALC_ARCHIVE" "$TOY_NOTES_ARCHIVE" "$HOSTILE_ARCHIVE" "$SCAM_ARCHIVE" \
  "$TOY_BIN_SHA" "$TOY_CALC_BIN_SHA" "$TOY_NOTES_BIN_SHA" "$TOY_OUT" "$RUN_DIR/work" "$SYNC_TIMEOUT_SECS" \
  "$SU_V1_BUNDLE" "$SU_V2_GOOD_ARCHIVE" "$SU_V2_CRASH_ARCHIVE" "$SU_V2_HANG_ARCHIVE" "$SU_V2_SCAM_ARCHIVE" \
  "$APP_STORE_BIN" "$ANVIL_RPC_URL" "$ANVIL_WALLET_ADDR" \
  "$WASM_WEB_ARCHIVE" "$WASM_WEB_V2_ARCHIVE" <<'PY'
import json, sys
spec = {
    "ant_bin": sys.argv[2],
    "devnet_manifest": sys.argv[3],
    "topic": sys.argv[4],
    "target": sys.argv[5],
    "dev_data_dir": sys.argv[6],
    "rev_data_dir": sys.argv[7],
    "con_data_dir": sys.argv[8],
    "toy_archive_path": sys.argv[9],
    "toy_calc_archive_path": sys.argv[10],
    "toy_notes_archive_path": sys.argv[11],
    "hostile_archive_path": sys.argv[12],
    "scam_archive_path": sys.argv[13],
    "expected_binary_sha256": sys.argv[14],
    "expected_calc_binary_sha256": sys.argv[15],
    "expected_notes_binary_sha256": sys.argv[16],
    "expected_toy_output": sys.argv[17],
    "work_dir": sys.argv[18],
    "sync_timeout_secs": int(sys.argv[19]),
    "su_v1_bundle_path": sys.argv[20],
    "su_v2_good_archive_path": sys.argv[21],
    "su_v2_crash_archive_path": sys.argv[22],
    "su_v2_hang_archive_path": sys.argv[23],
    "su_v2_scam_archive_path": sys.argv[24],
    "app_store_bin": sys.argv[25],
    "anvil_rpc_url": sys.argv[26],
    "anvil_wallet_addr": sys.argv[27],
    "wasm_web_archive_path": sys.argv[28],
    "wasm_web_v2_archive_path": sys.argv[29],
}
with open(sys.argv[1], "w", encoding="utf-8") as f:
    json.dump(spec, f, indent=2)
PY

echo "Running x0x_app_store.devnet_runner (Phase 1: online 4b/5b/6a/6b/7b/8b/11d proofs)..."
if ! python3 "$HELPERS" run-runner "$DEVNET_RUNNER" "$SPEC_FILE" "$REPORT_FILE" "$DEVNET_MANIFEST"; then
  PROOF_EXIT=1
  echo "ERROR: devnet_runner Phase 1 failed (see $REPORT_FILE)" >&2
  exit 1
fi

echo "Stopping developer x0xd by recorded PID ($X0XD_DEV_PID) for Slice 6b offline queued-send cancel proof..."
stop_pgrp "$X0XD_DEV_PID" TERM 5
if kill -0 "$X0XD_DEV_PID" 2>/dev/null || kill -0 -- "-$X0XD_DEV_PID" 2>/dev/null; then
  PROOF_EXIT=1
  echo "ERROR: developer x0xd PID $X0XD_DEV_PID survived stop_pgrp before offline-cancel phase" >&2
  exit 1
fi
X0XD_DEV_PID=""

echo "Running x0x_app_store.devnet_runner (Phase 2: --offline-cancel queued DM cancel proof)..."
if ! python3 "$HELPERS" run-runner "$DEVNET_RUNNER" "$SPEC_FILE" "$REPORT_FILE" "$DEVNET_MANIFEST" --offline-cancel; then
  PROOF_EXIT=1
  echo "ERROR: devnet_runner Phase 2 (--offline-cancel) failed (see $REPORT_FILE)" >&2
  exit 1
fi

# Redact runner-report.json immediately as well as in cleanup(); fail closed (delete on failure).
if ! python3 "$HELPERS" redact-file "$REPORT_FILE" "$REPORT_FILE" \
  "$DEVNET_MANIFEST_SNAP" "$RUN_DIR/x0x-dev/api-token" "$RUN_DIR/x0x-rev/api-token" "$RUN_DIR/x0x-con/api-token"; then
  rm -f "$REPORT_FILE"
  REDACTION_OK=false
  PROOF_EXIT=1
  echo "ERROR: fail-closed redaction failed for runner-report.json; deleted unredacted report" >&2
  exit 1
fi

# Step 6: Verify every Slice 7b/8b/11d (and carried-over Slice 4b/5b/6a/6b) assertion in runner-report.json.
# The installed toy is NEVER executed unsandboxed here.
if ! python3 "$HELPERS" verify-report "$REPORT_FILE"; then
  PROOF_EXIT=1
  echo "ERROR: runner-report.json core verification failed" >&2
  exit 1
fi
if ! python3 - "$REPORT_FILE" "$(uname -s)" <<'PY'
import json, sys

with open(sys.argv[1], "r", encoding="utf-8") as rf:
    rep = json.load(rf)
host_os = sys.argv[2]

required = (
    "wasm_web_published_and_discovered_ok",
    "wasm_web_auto_apply_off",
    "wasm_web_downloaded_verified_installed_ok",
    "wasm_web_disclosure_and_gate_ok",
    "wasm_web_serve_helper_origin_and_headers_ok",
    "wasm_web_host_selftest_and_v2_isolation_ok",
    "wasm_web_crash_reload_and_reset_ok",
    "wasm_web_zero_leak_teardown_ok",
)
failed = [k for k in required if rep.get(k) is not True]
if failed:
    print(
        f"runner-report.json failed Slice 11d wasm-web assertions: {', '.join(failed)} "
        f"(error={rep.get('error')!r})",
        file=sys.stderr,
    )
    sys.exit(1)

host_status = rep.get("wasm_web_host_status", "")
renderer_crash_ok = rep.get("wasm_web_renderer_crash_ok")
if host_os == "Darwin" and host_status != "wkwebview-verified":
    print(
        "runner-report.json failed Slice 11d macOS proof honesty check: "
        f"expected wasm_web_host_status=='wkwebview-verified' on Darwin, got {host_status!r} "
        f"(skipped hosts never count as PASS; error={rep.get('error')!r})",
        file=sys.stderr,
    )
    sys.exit(1)
if host_status == "wkwebview-verified" and renderer_crash_ok is not True:
    print(
        "runner-report.json failed Slice 11d renderer-crash proof honesty check: "
        "wasm_web_host_status=='wkwebview-verified' requires wasm_web_renderer_crash_ok==true "
        f"(got {renderer_crash_ok!r}; error={rep.get('error')!r})",
        file=sys.stderr,
    )
    sys.exit(1)

print(
    "PASS: Slice 11d wasm-web E2E verified "
    f"(ant_id_v1={rep.get('wasm_web_ant_id_v1', '')[:12]}..., "
    f"ant_id_v2={rep.get('wasm_web_ant_id_v2', '')[:12]}..., "
    f"persisted_port={rep.get('wasm_web_persisted_port', 0)}, "
    f"host_status={host_status}, "
    f"renderer_crash_ok={renderer_crash_ok})"
)
PY
then
  PROOF_EXIT=1
  echo "ERROR: Slice 11d wasm-web runner-report.json verification failed" >&2
  exit 1
fi

# Step 7 (optional): Run packaged App Store binary in passive --picture mode against consumer node
# and verify zero payout-pins.json file was created.
UI_PICTURE_CAPTURED=false
if [[ -n "$APP_STORE_BIN" && -x "$APP_STORE_BIN" ]]; then
  if "$APP_STORE_BIN" "$RUN_DIR/x0x-con" --picture "$EVIDENCE_BASE/consumer-app-store.png"; then
    [[ -f "$EVIDENCE_BASE/consumer-app-store.png" ]] && UI_PICTURE_CAPTURED=true
  fi
  if [[ -e "$RUN_DIR/x0x-con/app-store/payout-pins.json" ]]; then
    PROOF_EXIT=1
    echo "ERROR: passive --picture mode unexpectedly created payout-pins.json" >&2
    exit 1
  fi
fi

# Step 8: Write redacted summary metadata with validated GIT_SHA and binary SHA-256 hashes (Fable 6).
cat > "$EVIDENCE_BASE/summary.json" <<JSON
{
  "run_id": "$RUN_ID",
  "git_sha": "$GIT_SHA",
  "host": "$(hostname)",
  "target": "$TARGET",
  "network": "local",
  "zero_real_spend": true,
  "store_topic": "$STORE_TOPIC",
  "toy_binary_sha256": "$TOY_BIN_SHA",
  "toy_calc_binary_sha256": "$TOY_CALC_BIN_SHA",
  "toy_notes_binary_sha256": "$TOY_NOTES_BIN_SHA",
  "hostile_probe_binary_sha256": "$HOSTILE_PROBE_BIN_SHA",
  "upgrade_probe_binary_sha256": "$UPGRADE_PROBE_BIN_SHA",
  "devnet_runner_binary_sha256": "$DEVNET_RUNNER_SHA",
  "app_store_binary_sha256": "$APP_STORE_BIN_SHA",
  "wasm_web_archive_sha256": "$WASM_WEB_ARCHIVE_SHA",
  "wasm_web_v2_archive_sha256": "$WASM_WEB_V2_ARCHIVE_SHA",
  "runner_refused_without_opt_in": true,
  "consumer_joined_store_verified": true,
  "cross_writer_refused_http_403": true,
  "reviewer_ui_path_good_trusted": true,
  "reviewer_dev_funded_good_excluded_auto_apply": true,
  "reviewer_replace_good_with_scam_flagged": true,
  "installed_binary_output_matched": true,
  "sandboxed_toy_launch_ok": true,
  "hostile_sandbox_denied_ok": true,
  "hostile_sandbox_denied_real_con_token_and_port": true,
  "crash_history_verified": true,
  "dm_consumer_to_dev_delivered_and_receipt_ok": true,
  "dm_dev_reply_read_via_history": true,
  "incident_report_delivered_verbatim_clean": true,
  "neg_stranger_gating_honest": true,
  "neg_accept_once_leaves_not_trusted": true,
  "neg_reused_logical_id_409": true,
  "neg_queued_offline_send_cancels": true,
  "su_neg_shipped_unpinned_noop": true,
  "su_v2_uploaded_and_readback_matched": true,
  "su_neg_bad_signature_rejected": true,
  "su_neg_unpinned_key_rejected": true,
  "su_neg_cross_context_listing_replay_rejected": true,
  "su_neg_seq_not_above_installed_rejected": true,
  "su_neg_expired_manifest_rejected": true,
  "su_neg_wrong_sha256_rejected": true,
  "su_neg_scam_veto_rejected": true,
  "su_neg_readonly_install_dir_rejected": true,
  "su_neg_unconfirmed_apply_noop": true,
  "su_pos_v2_applied_and_confirmed": true,
  "su_rollback_crash_restores_v1_and_blocks_retry": true,
  "su_rollback_crash_restores_prior_and_blocks_retry": true,
  "su_rollback_hang_aborts_and_restores": true,
  "su_cleanup_artifacts_verified": true,
  "s8b_inspect_and_bound_quote_ok": true,
  "s8b_anvil_unchanged_across_quote_and_tip": true,
  "s8b_toys_uploaded_readback_and_published": true,
  "s8b_toys_discovered_installed_and_launched_sandboxed": true,
  "s8b_simulated_tip_ok_and_no_side_effects": true,
  "s8b_payout_change_warn_block_and_ack_ok": true,
  "s8b_negative_controls_ok": true,
  "s8b_shipped_passive_and_env_stripped_ok": true,
  "wasm_web_published_and_discovered_ok": true,
  "wasm_web_auto_apply_off": true,
  "wasm_web_downloaded_verified_installed_ok": true,
  "wasm_web_disclosure_and_gate_ok": true,
  "wasm_web_serve_helper_origin_and_headers_ok": true,
  "wasm_web_host_selftest_and_v2_isolation_ok": true,
  "wasm_web_host_status": "wkwebview-verified",
  "wasm_web_renderer_crash_ok": true,
  "wasm_web_crash_reload_and_reset_ok": true,
  "wasm_web_zero_leak_teardown_ok": true,
  "ui_picture_captured": $UI_PICTURE_CAPTURED,
  "runner_report": "runner-report.json",
  "teardown_report": "teardown.json"
}
JSON

echo "PASS: local devnet E2E proof succeeded. Evidence at: $EVIDENCE_BASE"
