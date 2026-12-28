#!/bin/sh
# Run the complete host-side, non-device test suite.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

echo "=== host FF state model and probe ownership tests ==="
SANITIZE=1 "$ROOT/tests/host-state-model/tests/run_host_tests.sh"

echo "=== listener parser, lock and compiled-main tests ==="
"$ROOT/tests/listener/run_listener_tests.sh"

echo "=== Magisk install/uninstall migration tests ==="
"$ROOT/tests/migration/run_migration_tests.sh"

echo "OFFLINE TEST SUITE COMPLETE"
