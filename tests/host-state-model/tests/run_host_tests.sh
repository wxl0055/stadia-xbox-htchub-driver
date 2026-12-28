#!/bin/sh
# Host-only tests for the sandbox state-machine and resource-ownership models.
# These do not compile kernel code, load a module, or access any device.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CC=${CC:-gcc}
TMPROOT=${TMPDIR:-/tmp}
BUILD=$(mktemp -d "$TMPROOT/stadia_htchub-sandbox-tests.XXXXXX")
trap 'rm -rf "$BUILD"' EXIT HUP INT TERM

COMMON="-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror"

echo "=== normal host model tests ==="
$CC $COMMON -O2 -pthread -I"$ROOT/model" \
    "$ROOT/model/xb_model.c" "$ROOT/tests/test_xb_model.c" \
    -o "$BUILD/test_xb_model"
"$BUILD/test_xb_model"

echo "=== probe ownership model tests ==="
$CC $COMMON -O2 "$ROOT/tests/test_probe_cleanup.c" \
    -o "$BUILD/test_probe_cleanup"
"$BUILD/test_probe_cleanup"

if [ "${SANITIZE:-0}" = "1" ]; then
    echo "=== ASan+UBSan host model tests ==="
    $CC $COMMON -O1 -g -pthread -fsanitize=address,undefined \
        -fno-omit-frame-pointer -I"$ROOT/model" \
        "$ROOT/model/xb_model.c" "$ROOT/tests/test_xb_model.c" \
        -o "$BUILD/test_xb_model_asan"
    ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
        "$BUILD/test_xb_model_asan"
    $CC $COMMON -O1 -g -fsanitize=address,undefined \
        -fno-omit-frame-pointer "$ROOT/tests/test_probe_cleanup.c" \
        -o "$BUILD/test_probe_cleanup_asan"
    "$BUILD/test_probe_cleanup_asan"

    echo "=== TSan host model tests ==="
    $CC $COMMON -O1 -g -pthread -fsanitize=thread \
        -fno-omit-frame-pointer -I"$ROOT/model" \
        "$ROOT/model/xb_model.c" "$ROOT/tests/test_xb_model.c" \
        -o "$BUILD/test_xb_model_tsan"
    TSAN_OPTIONS=halt_on_error=1 "$BUILD/test_xb_model_tsan"
fi

echo "HOST TEST RUN COMPLETE"
