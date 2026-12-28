#!/usr/bin/env bash
# Tries the real camera or the real screen, for a person who is there. Run one of these in Terminal:
#   packages/picture_box/c/tests/try-real.sh --open-my-camera
#   packages/picture_box/c/tests/try-real.sh --share-my-screen
# With --only-build it is only built, and nothing is opened.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FRAMEWORKS=()
for ONE in Accelerate AppKit ApplicationServices AVFoundation CoreFoundation CoreMedia CoreVideo Foundation IOKit ScreenCaptureKit VideoToolbox; do FRAMEWORKS+=(-framework "$ONE"); done
/usr/bin/clang -Wall -Wextra -Wno-unused-parameter -Werror -O2 -fobjc-arc pattern.c parse.c convert.c encoder.c decoder.c source.c away.c camera_mac.m screen_mac.m tests/try_real.m "${FRAMEWORKS[@]}" -o "$OUT/try"
[ "${1:-}" = --only-build ] || "$OUT/try" "$@"
