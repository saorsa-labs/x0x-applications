#!/usr/bin/env bash
# Builds and runs the C tests on macOS, with sanitizers, in about a minute. No camera and no screen: all pictures are made up,
# and what reaches a device is only compiled, never run.
# FUZZ is how many pictures of real streams, a third of them damaged, are given to the decoder; the parser alone gets 100 times more.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

build() {
    local name="$1" test="$2"
    shift 2
    /usr/bin/clang -std=c11 -Wall -Wextra -Werror -g -O1 "$@" pattern.c parse.c convert.c encoder.c decoder.c $test \
        -framework Accelerate -framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework VideoToolbox -o "$OUT/$name"
}
build plain tests/engine_test.c &
build address tests/engine_test.c -fsanitize=address,undefined -fno-sanitize-recover=all &
build thread tests/engine_test.c -fsanitize=thread &
build large tests/engine_test.c -DENCODED_MOST=3000 -fsanitize=address,undefined -fno-sanitize-recover=all &
SHUTTER="source.c tests/source_test.c"
build shutter "$SHUTTER" -DSTILL_MS=1000 -fsanitize=address,undefined -fno-sanitize-recover=all &
build shutters "$SHUTTER" -DSTILL_MS=1000 -fsanitize=thread &
for ONE in camera_mac.m screen_mac.m; do /usr/bin/clang -Wall -Wextra -Wno-unused-parameter -Werror -fobjc-arc -c "$ONE" -o "$OUT/$ONE.o"; done
/usr/bin/clang -std=c11 -Wall -Wextra -Werror -c away.c -o "$OUT/away.o"
/usr/bin/clang -std=c11 -Wall -Wextra -Werror -g -O1 convert_c.c tests/convert_c_test.c -o "$OUT/convert_c_test" &
/usr/bin/clang -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all convert_c.c tests/convert_c_test.c -o "$OUT/convert_c_test_asan" &
wait

# Runs all its arguments at once, each a program with what it is to do, and fails if one of them does.
together() {
    local runs=() run
    for run in "$@"; do
        # shellcheck disable=SC2086
        "$OUT"/$run & runs+=($!)
    done
    for run in "${runs[@]}"; do wait "$run"; done
}

# Pure C11 limited-range NV12 <-> RGBA converter round-trip test.
"$OUT/convert_c_test"
"$OUT/convert_c_test_asan"

# Alone, because it measures.
"$OUT/plain" timing
"$OUT/plain" leaks 400
together "shutter pictures" "shutter troubles" "shutters troubles" "shutter crowd 8" "shutters crowd 8"
together "shutter screen rests" "shutters screen rests" "shutter screen troubles" "shutters screen troubles" "shutter screen crowd 8" "shutters screen crowd 8"
PART=$((${FUZZ:-60000} / 4))
together "address fuzz $PART 1" "address fuzz $PART 2" "address fuzz $PART 3" "address fuzz $PART 4" "address pictures" "plain rates"
together "thread crowd 8" "address crowd 8" "large large"
# The guard of malloc also watches what the system's own decoder does with what is damaged.
DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib "$OUT/plain" fuzz 400 5 2>&1 | grep -v GuardMalloc
echo "all passed"
