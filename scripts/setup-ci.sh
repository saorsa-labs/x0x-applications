#!/usr/bin/env bash
# Installs the pinned Blood compiler, and on Linux the libraries its UI needs, on a CI runner.
set -euo pipefail
cd "$(dirname "$0")/.."
# shellcheck source=scripts/toolchain.env
source scripts/toolchain.env
grep -q "toolchain: \"$BLOOD_VERSION\"" workspace.blood || { echo "scripts/toolchain.env and workspace.blood name different Blood versions" >&2; exit 1; }
WORK="$(mktemp -d)"

fetch() { # URL SHA256 FILE
  curl -fsSL --proto '=https' --retry 3 -o "$3" "$1"
  local got
  got="$( (sha256sum "$3" 2>/dev/null || shasum -a 256 "$3") | cut -d' ' -f1 | tr -d '\134')"
  [[ "$got" == "$2" ]] || { echo "checksum mismatch for $1: $got" >&2; exit 1; }
}

EXT=tar.gz
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64) PLATFORM=macos-arm64 ;;
  Linux-x86_64) PLATFORM=linux-x86_64 ;;
  Linux-aarch64) PLATFORM=linux-arm64 ;;
  MINGW*-x86_64|MSYS*-x86_64) PLATFORM=windows-x86_64; EXT=zip ;;
  *) echo "no Blood release for this runner" >&2; exit 1 ;;
esac
SUM="BLOOD_SHA256_${PLATFORM//-/_}"
fetch "https://github.com/anomalyco/blood/releases/download/v$BLOOD_VERSION/blood-$BLOOD_VERSION-$PLATFORM.$EXT" "${!SUM}" "$WORK/blood.$EXT"
mkdir "$WORK/blood"
if [[ "$EXT" == zip ]]; then 7z x -bso0 "-o$WORK/blood" "$WORK/blood.zip"; else tar -xzf "$WORK/blood.tar.gz" -C "$WORK/blood"; fi
BIN="$(dirname "$(find "$WORK/blood" -maxdepth 3 -type f \( -name blood -o -name blood.exe \) | head -1)")"
if [[ "$EXT" == zip ]]; then cygpath -w "$BIN" >> "$GITHUB_PATH"; else echo "$BIN" >> "$GITHUB_PATH"; fi

if [[ "$(uname -s)" == Linux ]]; then
  sudo apt-get update -q
  sudo apt-get install -qy --no-install-recommends clang-19 lld-19 libwayland-dev libfreetype-dev libharfbuzz-dev libfontconfig-dev \
    libxkbcommon-dev libxcb1-dev libxcb-randr0-dev mesa-vulkan-drivers xvfb xauth imagemagick fonts-dejavu-core
  SUM="WGPU_SHA256_$(uname -m)"
  fetch "https://github.com/gfx-rs/wgpu-native/releases/download/v$WGPU_VERSION/wgpu-linux-$(uname -m)-release.zip" "${!SUM}" "$WORK/wgpu.zip"
  unzip -q "$WORK/wgpu.zip" -d "$WORK/wgpu"
  sudo cp -R "$WORK/wgpu/include/." /usr/local/include/
  sudo cp "$WORK/wgpu/lib/libwgpu_native.so" /usr/local/lib/
  # The package carries its own copy of libwgpu_native.so in lib/.
  cat > "$WORK/cc" <<'CC'
#!/bin/sh
# Blood bans inline assembly in C, but these files of its own UI package use it to name
# the libraries to link.
case "$*" in
  */linux/*_linux.c*)
    for a in "$@"; do
      shift
      [ "$a" = -fno-gnu-inline-asm ] || set -- "$@" "$a"
    done ;;
esac
exec clang-19 -DUI_LINUX_HAS_WGPU=1 -Wno-unused-command-line-argument "-Wl,-rpath,\$ORIGIN/lib" "$@"
CC
  chmod +x "$WORK/cc"
  echo "BLOOD_CC=$WORK/cc" >> "$GITHUB_ENV"
fi
