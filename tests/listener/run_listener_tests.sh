#!/bin/sh
# Host-only listener unit and compiled-main tests.  No Android or Hub access.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
CC=${CC:-gcc}
PYTHON=${PYTHON:-python3}
BUILD=$(mktemp -d /tmp/stadia-htchub-listener-tests.XXXXXX)
trap 'rm -rf "$BUILD"' EXIT HUP INT TERM

# The listener source and the test flock wrapper define _GNU_SOURCE
# themselves; passing -D_GNU_SOURCE here would trigger -Wmacro-redefined.
COMMON="-std=c11 -Wall -Wextra -Werror -O2"

echo "=== parser/event-filter tests ==="
$CC $COMMON "$ROOT/tools/test_listener_parser.c" \
    -o "$BUILD/test_listener_parser"
"$BUILD/test_listener_parser"

echo "=== lock helper, errno, fd and fork/exit tests ==="
$CC $COMMON "$ROOT/tests/listener/test_listener_lock.c" \
    -Wl,--wrap=flock -o "$BUILD/test_listener_lock"
"$BUILD/test_listener_lock"

PRIMARY="$BUILD/primary.lock"
LEGACY="$BUILD/legacy.lock"
MISSING_PRIMARY="$BUILD/no-primary/primary.lock"
MISSING_LEGACY="$BUILD/no-legacy/legacy.lock"
DUMMY_KO="$BUILD/dummy.ko"
LOG="$BUILD/listener.log"
NO_LEGACY_DRIVER="$BUILD/no-legacy-driver-dir"
FAKE_LEGACY_DRIVER="$BUILD/fake-legacy-driver"
: > "$DUMMY_KO"

# Compile the real listener main with test-only compile-time lock paths and a
# test-only flock wrapper.  Production uses the defaults in the source.
$CC $COMMON \
    -DLOCK_PATH="\"$PRIMARY\"" -DLEGACY_LOCK_PATH="\"$LEGACY\"" \
    -DLEGACY_DRIVER_DIR="\"$NO_LEGACY_DRIVER\"" \
    "$ROOT/src/stadia_htchub_uevent.c" \
    "$ROOT/tests/listener/flock_fail_wrap.c" \
    -Wl,--wrap=flock -o "$BUILD/listener_host"
$CC $COMMON \
    -DLOCK_PATH="\"$MISSING_PRIMARY\"" -DLEGACY_LOCK_PATH="\"$LEGACY\"" \
    -DLEGACY_DRIVER_DIR="\"$NO_LEGACY_DRIVER\"" \
    "$ROOT/src/stadia_htchub_uevent.c" -o "$BUILD/listener_open_primary_fail"
$CC $COMMON \
    -DLOCK_PATH="\"$PRIMARY\"" -DLEGACY_LOCK_PATH="\"$MISSING_LEGACY\"" \
    -DLEGACY_DRIVER_DIR="\"$NO_LEGACY_DRIVER\"" \
    "$ROOT/src/stadia_htchub_uevent.c" -o "$BUILD/listener_open_legacy_fail"
mkdir -p "$FAKE_LEGACY_DRIVER"
$CC $COMMON \
    -DLOCK_PATH="\"$PRIMARY\"" -DLEGACY_LOCK_PATH="\"$LEGACY\"" \
    -DLEGACY_DRIVER_DIR="\"$FAKE_LEGACY_DRIVER\"" \
    "$ROOT/src/stadia_htchub_uevent.c" -o "$BUILD/listener_legacy_driver_fail"

run_holder() {
    path=$1
    ready=$2
    "$PYTHON" "$ROOT/tests/listener/hold_lock.py" "$path" "$ready" &
    HOLDER=$!
    n=0
    while [ ! -f "$ready" ]; do
        n=$((n + 1))
        [ "$n" -lt 200 ] || {
            echo "holder did not become ready" >&2
            kill "$HOLDER" 2>/dev/null || true
            wait "$HOLDER" 2>/dev/null || true
            exit 1
        }
        sleep 0.02
    done
}

stop_holder() {
    kill "$HOLDER" 2>/dev/null || true
    wait "$HOLDER" 2>/dev/null || true
}

echo "=== compiled main: primary-lock contention exits 0 and releases legacy ==="
rm -f "$PRIMARY" "$LEGACY" "$BUILD/ready-primary"
run_holder "$PRIMARY" "$BUILD/ready-primary"
set +e
"$BUILD/listener_host" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
stop_holder
[ "$rc" -eq 0 ]
grep -q 'another listener is already running; exiting' "$LOG"
! grep -q 'listener started' "$LOG"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$LEGACY"

echo "=== compiled main: legacy-lock contention exits 0 without touching primary ==="
rm -f "$PRIMARY" "$LEGACY" "$BUILD/ready-legacy" "$LOG"
run_holder "$LEGACY" "$BUILD/ready-legacy"
set +e
"$BUILD/listener_host" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
stop_holder
[ "$rc" -eq 0 ]
grep -q 'another listener is already running; exiting' "$LOG"
! grep -q 'listener started' "$LOG"
[ ! -e "$PRIMARY" ]

echo "=== compiled main: flock ENOLCK on legacy lock is fail-closed ==="
rm -f "$PRIMARY" "$LEGACY" "$BUILD/ready-bad-legacy" "$LOG"
set +e
STADIA_TEST_FLOCK_FAIL_AT=1 STADIA_TEST_FLOCK_ERRNO=37 \
    "$BUILD/listener_host" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'cannot lock ' "$LOG"
grep -q 'No locks available' "$LOG"
! grep -q 'listener started' "$LOG"
[ ! -e "$PRIMARY" ]

echo "=== compiled main: EIO on primary lock is fail-closed and releases legacy ==="
rm -f "$PRIMARY" "$LEGACY" "$BUILD/ready-bad-primary" "$LOG"
set +e
STADIA_TEST_FLOCK_FAIL_AT=2 STADIA_TEST_FLOCK_ERRNO=5 \
    "$BUILD/listener_host" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'cannot lock ' "$LOG"
grep -q 'Input/output error' "$LOG"
! grep -q 'listener started' "$LOG"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$LEGACY"

echo "=== compiled main: primary open failure exits 1 and releases legacy ==="
rm -f "$PRIMARY" "$LEGACY" "$LOG"
set +e
"$BUILD/listener_open_primary_fail" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'cannot open lock ' "$LOG"
grep -q 'No such file or directory' "$LOG"
! grep -q 'listener started' "$LOG"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$LEGACY"

echo "=== compiled main: legacy open failure exits 1 without touching primary ==="
rm -f "$PRIMARY" "$LEGACY" "$LOG"
set +e
"$BUILD/listener_open_legacy_fail" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'cannot open lock ' "$LOG"
grep -q 'No such file or directory' "$LOG"
! grep -q 'listener started' "$LOG"
[ ! -e "$PRIMARY" ]

echo "=== compiled main: post-lock error closes both lock FDs ==="
rm -f "$PRIMARY" "$LEGACY" "$LOG"
set +e
"$BUILD/listener_host" "$BUILD/missing.ko" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'cannot read ' "$LOG"
! grep -q 'listener started' "$LOG"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$LEGACY"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$PRIMARY"

echo "=== compiled main: registered legacy driver blocks startup and releases locks ==="
rm -f "$PRIMARY" "$LEGACY" "$LOG"
set +e
"$BUILD/listener_legacy_driver_fail" "$DUMMY_KO" "$LOG" /bin/true
rc=$?
set -e
[ "$rc" -eq 1 ]
grep -q 'legacy driver xboxbt is still registered' "$LOG"
! grep -q 'listener started' "$LOG"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$LEGACY"
"$PYTHON" "$ROOT/tests/listener/try_lock.py" "$PRIMARY"

echo "LISTENER TEST RUN COMPLETE"
