#!/usr/bin/env bash
# Runs the packaged app's own smoke test, on the package itself. Usage: scripts/smoke.sh APP
# shellcheck source=scripts/lib.sh
source "$(dirname "$0")/lib.sh"
OUT="$DIST/pictures"
case "$OS" in
  macos) python3 "$ROOT/apps/$APP/smoke.py" "$DIST/$APP_NAME.app/Contents/MacOS/$APP_BIN" "$OUT" ;;
  windows) python "$ROOT/apps/$APP/smoke.py" "$DIST/$NAME/$APP_BIN.exe" "$OUT" ;;
  linux)
    # Prove that the package finds the libwgpu_native.so it carries, not one in /usr/local.
    LINKED="$(ldd "$DIST/$NAME/$APP_BIN")"
    grep -q "$DIST/$NAME/lib/libwgpu_native.so" <<<"$LINKED" || { echo "$LINKED"; echo "the package does not use its own libwgpu_native.so" >&2; exit 1; }
    RUN=()
    [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] || RUN=(xvfb-run -a -s "-screen 0 1280x900x24")
    "${RUN[@]}" python3 "$ROOT/apps/$APP/smoke.py" "$DIST/$NAME/$APP_BIN" "$OUT" ;;
esac
