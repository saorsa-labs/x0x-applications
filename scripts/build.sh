#!/usr/bin/env bash
# Builds one app into dist/. Usage: scripts/build.sh APP
# shellcheck source=scripts/lib.sh
source "$(dirname "$0")/lib.sh"
mkdir -p "$DIST"
cd "$ROOT" || exit 1
blood build "$APP_ENTRY" -o "dist/$APP_BIN$EXE"
if [[ "$OS" == windows ]]; then
  python "$ROOT/scripts/windows_gui.py" "$DIST/$APP_BIN.exe"
fi
echo "built dist/$APP_BIN$EXE"
