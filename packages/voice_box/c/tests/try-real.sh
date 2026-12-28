#!/usr/bin/env bash
# Tries the real microphone and speaker, for a person who is there. Run it in Terminal:
#   packages/voice_box/c/tests/try-real.sh --open-my-microphone [MICROPHONE [SPEAKER]]
# Both are ids from the list that it prints first. Whether macOS takes a microphone and a speaker that do not belong
# together is not known yet: when it does not, this says so and goes on with the system's own.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FRAMEWORKS=()
for ONE in ApplicationServices AudioToolbox AVFoundation CoreAudio CoreFoundation IOKit; do FRAMEWORKS+=(-framework "$ONE"); done
/usr/bin/clang -std=c11 -Wall -Wextra -Werror -O2 engine.c opus_mac.c device_mac.c tests/try_real.c "${FRAMEWORKS[@]}" -lobjc -o "$OUT/try"
"$OUT/try" "$@"
