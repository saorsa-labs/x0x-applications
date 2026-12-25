# shellcheck shell=bash disable=SC2034
# Shared by the scripts here. Source it with the app's folder name as $1.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP="${1:?usage: $0 APP}"
[[ "$APP" =~ ^[a-z][a-z0-9_-]*$ && -f "$ROOT/apps/$APP/bundle/app.env" ]] || { echo "no such app: $APP" >&2; exit 1; }
# shellcheck disable=SC1090
source "$ROOT/apps/$APP/bundle/app.env"
VERSION="$(sed -nE 's/^ *version: "([0-9]+\.[0-9]+\.[0-9]+)".*/\1/p' "$ROOT/apps/$APP/package.blood")"
[[ -n "$VERSION" ]] || { echo "no version in apps/$APP/package.blood" >&2; exit 1; }
DIST="$ROOT/dist"
EXE=""
case "$(uname -s)" in
  Darwin) OS=macos ;;
  Linux) OS=linux ;;
  MINGW*|MSYS*|CYGWIN*) OS=windows; EXE=.exe ;;
  *) echo "unsupported system" >&2; exit 1 ;;
esac
case "$(uname -m)" in arm64|aarch64) ARCH=arm64 ;; *) ARCH=x64 ;; esac
# The package's folder and archive name.
NAME="$APP-$VERSION-$OS-$ARCH"
