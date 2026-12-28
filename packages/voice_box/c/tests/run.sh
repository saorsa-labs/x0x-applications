#!/usr/bin/env bash
# Builds and runs the C tests on macOS, with sanitizers. No microphone and no speaker: device_mac.c is left out.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

build() {
    local name="$1"
    shift
    /usr/bin/clang -std=c11 -Wall -Wextra -Werror -g -O1 "$@" engine.c opus_mac.c tests/engine_test.c \
        -framework AudioToolbox -framework CoreFoundation -o "$OUT/$name"
}
build plain &
build address -fsanitize=address,undefined -fno-sanitize-recover=all &
build thread -fsanitize=thread &
wait

"$OUT/address" sound
"$OUT/plain" leaks 10000
RUNS=()
"$OUT/address" fuzz "${FUZZ:-300000}" & RUNS+=($!)
"$OUT/address" troubles & RUNS+=($!)
"$OUT/thread" troubles & RUNS+=($!)
"$OUT/thread" crowd 15 & RUNS+=($!)
"$OUT/address" crowd 15 & RUNS+=($!)
for RUN in "${RUNS[@]}"; do wait "$RUN"; done
# The guard of malloc also watches what the system's own Opus does.
DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib "$OUT/plain" fuzz 5000 2>&1 | grep -v GuardMalloc
echo "all passed"
