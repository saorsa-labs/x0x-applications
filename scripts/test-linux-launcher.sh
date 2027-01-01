#!/usr/bin/env bash
# Tests scripts/linux-launch.sh.in across desktop/display env combinations and
# verifies every app's bundle/app.env renders a clean launcher + .desktop Exec=.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TEMPLATE="$ROOT/scripts/linux-launch.sh.in"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

PASS=0
FAIL=0

make_fixture() {
  local app_bin="$1" dir="$2"
  rm -rf "$dir"
  mkdir -p "$dir"
  cat > "$dir/$app_bin" <<'EOF'
#!/bin/sh
if [ "${WAYLAND_DISPLAY+set}" = "set" ]; then
  printf 'WAYLAND_DISPLAY=%s\n' "$WAYLAND_DISPLAY"
else
  printf 'WAYLAND_DISPLAY=<unset>\n'
fi
printf 'ARGS=%s\n' "$*"
EOF
  chmod 755 "$dir/$app_bin"
  sed "s/@APP_BIN@/$app_bin/g" "$TEMPLATE" > "$dir/$app_bin-launch"
  chmod 755 "$dir/$app_bin-launch"
}

check_case() {
  local name="$1" expected_wl="$2" expected_args="$3"
  shift 3
  local out got_wl got_args
  out="$(env -i PATH="/usr/bin:/bin" "$@" "$TMP/pkg/tight-launch" "hello world" "--flag=1")"
  got_wl="$(printf '%s\n' "$out" | sed -n 's/^WAYLAND_DISPLAY=//p')"
  got_args="$(printf '%s\n' "$out" | sed -n 's/^ARGS=//p')"
  if [[ "$got_wl" == "$expected_wl" && "$got_args" == "$expected_args" ]]; then
    echo "PASS: $name"
    PASS=$((PASS + 1))
  else
    echo "FAIL: $name (expected WL='$expected_wl' ARGS='$expected_args', got WL='$got_wl' ARGS='$got_args')" >&2
    FAIL=$((FAIL + 1))
  fi
}

make_fixture "tight" "$TMP/pkg"

# GNOME + Wayland + XWayland -> unset WAYLAND_DISPLAY
check_case "GNOME + Wayland + XWayland" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "ubuntu:GNOME + Wayland + XWayland" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=ubuntu:GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "GNOME:GNOME-Classic + Wayland + XWayland" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME:GNOME-Classic WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "ubuntu:gnome (lowercase) + Wayland + XWayland" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=ubuntu:gnome WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "GNOME + opt-out=0" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=:0 X0X_APPS_NATIVE_WAYLAND=0

# GNOME + Wayland + no DISPLAY -> keep WAYLAND_DISPLAY
check_case "GNOME + Wayland + no DISPLAY" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME WAYLAND_DISPLAY=wayland-0
check_case "GNOME + Wayland + empty DISPLAY" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=

# GNOME + opt-out=1 -> keep WAYLAND_DISPLAY
check_case "GNOME + Wayland + XWayland + opt-out=1" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=:0 X0X_APPS_NATIVE_WAYLAND=1

# Other desktops -> keep WAYLAND_DISPLAY
check_case "KDE + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=KDE WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "sway + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=sway WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "empty XDG_CURRENT_DESKTOP + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP= WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "unset XDG_CURRENT_DESKTOP + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "non-token notgnome + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=notgnome WAYLAND_DISPLAY=wayland-0 DISPLAY=:0
check_case "non-token GNOME-Fake + Wayland + XWayland" "wayland-0" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME-Fake WAYLAND_DISPLAY=wayland-0 DISPLAY=:0

# Plain X11 -> WAYLAND_DISPLAY remains unset
check_case "plain X11 on GNOME" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=GNOME DISPLAY=:0
check_case "plain X11 on KDE" "<unset>" "hello world --flag=1" \
  XDG_CURRENT_DESKTOP=KDE DISPLAY=:0

# Verify every app's bundle/app.env produces a valid launcher script and safe name.
app_count=0
for env_file in "$ROOT"/apps/*/bundle/app.env; do
  app="$(basename "$(dirname "$(dirname "$env_file")")")"
  APP_BIN=""
  # shellcheck disable=SC1090
  source "$env_file"
  if [[ ! "$APP_BIN" =~ ^[a-z][a-z0-9_-]*$ ]]; then
    echo "FAIL: unexpected APP_BIN '$APP_BIN' in $env_file" >&2
    FAIL=$((FAIL + 1))
    continue
  fi
  app_dir="$TMP/app-$app"
  make_fixture "$APP_BIN" "$app_dir"
  sh -n "$app_dir/$APP_BIN-launch"
  out="$(env -i PATH="/usr/bin:/bin" XDG_CURRENT_DESKTOP=ubuntu:GNOME WAYLAND_DISPLAY=wayland-0 DISPLAY=:0 "$app_dir/$APP_BIN-launch")"
  if [[ "$out" == $'WAYLAND_DISPLAY=<unset>\nARGS=' ]]; then
    echo "PASS: app $app ($APP_BIN-launch)"
    PASS=$((PASS + 1))
  else
    echo "FAIL: app $app ($APP_BIN-launch): got '$out'" >&2
    FAIL=$((FAIL + 1))
  fi
  app_count=$((app_count + 1))
done

if [[ "$app_count" -eq 0 ]]; then
  echo "FAIL: no apps discovered under apps/*/bundle/app.env" >&2
  FAIL=$((FAIL + 1))
fi

echo "Summary: $PASS passed, $FAIL failed"
[[ "$FAIL" -eq 0 ]]
