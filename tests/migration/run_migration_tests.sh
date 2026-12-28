#!/bin/sh
# Host-only tests for the Magisk install/uninstall migration logic.
# All module paths are redirected below temporary directories; nothing under
# /data/adb, /dev, /proc or the real Magisk installation is modified.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MODULE_SRC="$ROOT/module"
BUILD=$(mktemp -d /tmp/stadia-htchub-migration-tests.XXXXXX)
trap 'chmod -R u+rwX "$BUILD" 2>/dev/null || true; rm -rf "$BUILD"' EXIT HUP INT TERM

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

pass() {
    echo "PASS: $*"
}

assert_eq() {
    [ "$1" = "$2" ] || fail "$3: got '$1', expected '$2'"
}

assert_file() {
    [ -f "$1" ] || fail "$2: missing file $1"
}

assert_no_file() {
    [ ! -e "$1" ] || fail "$2: unexpected path $1"
}

assert_contains() {
    grep -q -- "$2" "$1" || fail "$3: '$2' not found in $1"
}

new_case() {
    CASE="$BUILD/$1"
    ADB="$CASE/adb"
    PROC="$CASE/proc"
    STAGING="$CASE/staging"
    mkdir -p "$ADB/modules" "$PROC"
    : > "$PROC/modules"
    cp -a "$MODULE_SRC" "$STAGING"
    export STADIA_HTCHUB_TEST_ADB_ROOT="$ADB"
    export STADIA_HTCHUB_TEST_PROC_ROOT="$PROC"
    export STADIA_TEST_INVOKED_LOG="$CASE/invoked"
}

make_old() {
    OLD="$ADB/modules/xbox_bt_ff_htc"
    mkdir -p "$OLD/META-INF/com/google/android"
    cat > "$OLD/module.prop" <<'EOF'
id=xbox_bt_ff_htc
name=Xbox BT Rumble (HTC 4.14.83)
version=v1.3-test10
versionCode=10
author=local
description=legacy test fixture
EOF
    printf '%s\n' '#!/system/bin/sh' 'echo legacy service' > "$OLD/service.sh"
    printf '%s\n' 'legacy-listener-fixture' > "$OLD/xboxbt-uevent"
    printf '%s\n' 'legacy-kernel-module-fixture' > "$OLD/xboxbt.ko"
    printf '%s\n' 'legacy-log-fixture' > "$OLD/xboxbt.log"
    printf '%s\n' 'updater-placeholder' > "$OLD/META-INF/com/google/android/update-binary"
    printf '%s\n' '#MAGISK' > "$OLD/META-INF/com/google/android/updater-script"
    chmod 755 "$OLD/service.sh" "$OLD/xboxbt-uevent" "$OLD/META-INF/com/google/android/update-binary"
}

snapshot_old_content() {
    (
        cd "$1" || exit 1
        find . -type f ! -name disable -exec sha256sum {} + | sort -k2
    ) > "$2"
}

backup_count() {
    find "$ADB/stadia-htchub-migration/backups" -mindepth 1 -maxdepth 1 \
        -type d -name 'xbox_bt_ff_htc-*' 2>/dev/null | wc -l | tr -d ' '
}

verify_backup() {
    _backup=$(cat "$ADB/stadia-htchub-migration/backup_path")
    [ -d "$_backup/module" ] || fail "backup module missing: $_backup"
    (
        cd "$_backup/module" || exit 1
        sha256sum -c "$_backup/SHA256SUMS.txt" >/dev/null
    ) || fail "backup manifest verification failed"
    printf '%s\n' "$_backup"
}

run_customize() {
    (
        MODPATH="$STAGING"
        ui_print() { printf '%s\n' "$1"; }
        # Magisk's real abort prints, removes $MODPATH, and exits 1.
        abort() { printf 'ABORT: %s\n' "$1" >&2; exit 1; }
        set_perm_recursive() {
            printf 'set_perm_recursive %s %s %s %s %s\n' "$@" >> "$CASE/perms.log"
            return 0
        }
        set_perm() {
            printf 'set_perm %s %s %s %s %s\n' "$@" >> "$CASE/perms.log"
            return 0
        }
        . "$MODPATH/customize.sh"
    )
}

install_new_tree() {
    NEWMOD="$ADB/modules/stadia_xbox_htchub"
    cp -a "$MODULE_SRC" "$NEWMOD"
    chmod -R u+w "$NEWMOD"
    rm -f "$NEWMOD/customize.sh" "$NEWMOD/README.md"
}

add_fake_process() {
    mkdir -p "$PROC/4242"
    printf '%s\n' 'xboxbt-uevent' > "$PROC/4242/comm"
}

add_fake_driver() {
    printf '%s\n' 'xboxbt 20480 0 - Live 0x0000000000000000 (OE)' > "$PROC/modules"
}

setup_fake_service() {
    NEWMOD="$ADB/modules/stadia_xbox_htchub"
    cp -a "$MODULE_SRC" "$NEWMOD"
    chmod -R u+w "$NEWMOD"
    rm -f "$NEWMOD/customize.sh" "$NEWMOD/README.md"
    : > "$NEWMOD/stadia_htchub.ko"
    : > "$NEWMOD/stadia-htchub-uevent"
    chmod 755 "$NEWMOD/stadia-htchub-uevent"
    cat > "$CASE/fake-busybox" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "--list" ]; then
    printf '%s\n' setsid insmod
    exit 0
fi
if [ "${1:-}" = "setsid" ]; then
    shift
    printf '%s\n' "$@" >> "$STADIA_TEST_INVOKED_LOG"
    exit 0
fi
exit 1
EOF
    chmod 755 "$CASE/fake-busybox"
    rm -f "$CASE/invoked"
}

run_service() {
    if STADIA_HTCHUB_TEST_BUSYBOX="$CASE/fake-busybox" \
        sh "$ADB/modules/stadia_xbox_htchub/service.sh"; then
        _service_rc=0
    else
        _service_rc=$?
    fi
    # The script detaches a short-lived fake BusyBox in the background.
    sleep 0.1
    return "$_service_rc"
}

run_uninstall() {
    sh "$ADB/modules/stadia_xbox_htchub/uninstall.sh"
}

# ---------------------------------------------------------------------------
echo "=== fresh install: no legacy module ==="
new_case fresh_install
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "fresh customize exit"
assert_contains "$CASE/out" "No legacy xbox_bt_ff_htc module is installed" "fresh install output"
assert_no_file "$ADB/stadia-htchub-migration" "fresh install migration state"
assert_eq "$(grep -c '^set_perm ' "$CASE/perms.log")" 3 "executable file set_perm count"
pass "fresh install path and permission hook"

# ---------------------------------------------------------------------------
echo "=== migration: enabled legacy module, backup, disable, repeated install, uninstall ==="
new_case migration_enabled
make_old
snapshot_old_content "$ADB/modules/xbox_bt_ff_htc" "$CASE/old-before.sha"
mkdir -p "$ADB/stadia-htchub-migration/backups/historical-sentinel"
printf '%s\n' 'must-survive' > "$ADB/stadia-htchub-migration/backups/historical-sentinel/data"
add_fake_driver
add_fake_process
if run_customize > "$CASE/out1" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "first migration customize exit"
assert_file "$ADB/modules/xbox_bt_ff_htc/disable" "legacy disable marker"
assert_file "$ADB/stadia-htchub-migration/backup_path" "backup path index"
assert_eq "$(cat "$ADB/stadia-htchub-migration/old_was_enabled")" 1 "old_was_enabled"
assert_eq "$(backup_count)" 1 "completed backup count"
backup_path=$(verify_backup)
assert_contains "$CASE/out1" "Complete backup created:" "backup message"
assert_contains "$CASE/out1" "Legacy listener xboxbt-uevent is running" "legacy listener report"
assert_contains "$CASE/out1" "Legacy driver xboxbt is loaded" "legacy driver report"
assert_contains "$CASE/out1" "Reboot required" "reboot message"
snapshot_old_content "$ADB/modules/xbox_bt_ff_htc" "$CASE/old-after.sha"
cmp -s "$CASE/old-before.sha" "$CASE/old-after.sha" || fail "legacy files changed beyond disable marker"

# Repeat installer while old is disabled.  The old active process/driver
# fixture may still exist in this boot; installer should report but not kill it.
if run_customize > "$CASE/out2" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "repeat migration customize exit"
assert_eq "$(backup_count)" 1 "backup count after repeat install"
assert_eq "$(cat "$ADB/stadia-htchub-migration/backup_path")" "$backup_path" "backup path stable"
assert_eq "$(cat "$ADB/stadia-htchub-migration/old_was_enabled")" 1 "old_was_enabled stable"
assert_file "$ADB/stadia-htchub-migration/backups/historical-sentinel/data" "historical sentinel"
verify_backup >/dev/null

install_new_tree
if run_uninstall > "$CASE/uninstall.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "uninstall exit"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "restored legacy disable marker"
assert_eq "$(backup_count)" 1 "backup retained after uninstall"
assert_file "$ADB/stadia-htchub-migration/backups/historical-sentinel/data" "historical sentinel after uninstall"
assert_contains "$CASE/uninstall.out" "restored to enabled state" "uninstall restore message"
verify_backup >/dev/null
pass "migration backup, idempotent repeat install, uninstall restore, backup retention"

# ---------------------------------------------------------------------------
echo "=== uninstall restores a missing legacy module from verified backup ==="
new_case restore_missing
make_old
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "migrate for missing restore"
backup_path=$(verify_backup)
rm -rf "$ADB/modules/xbox_bt_ff_htc"
install_new_tree
if run_uninstall > "$CASE/uninstall.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "uninstall missing-restore exit"
assert_file "$ADB/modules/xbox_bt_ff_htc/module.prop" "restored module.prop"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "restored module enabled"
snapshot_old_content "$backup_path/module" "$CASE/backup-source.sha"
snapshot_old_content "$ADB/modules/xbox_bt_ff_htc" "$CASE/restored.sha"
cmp -s "$CASE/backup-source.sha" "$CASE/restored.sha" || fail "restored files differ from backup"
verify_backup >/dev/null
assert_contains "$CASE/uninstall.out" "restored from verified backup" "uninstall missing restore message"
pass "missing legacy module restored from verified backup"

# ---------------------------------------------------------------------------
echo "=== legacy module already disabled before migration stays disabled ==="
new_case pre_disabled
make_old
: > "$ADB/modules/xbox_bt_ff_htc/disable"
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "pre-disabled customize exit"
assert_eq "$(cat "$ADB/stadia-htchub-migration/old_was_enabled")" 0 "pre-disabled old_was_enabled"
assert_file "$ADB/modules/xbox_bt_ff_htc/disable" "pre-disabled marker retained"
install_new_tree
if run_uninstall > "$CASE/uninstall.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "pre-disabled uninstall exit"
assert_file "$ADB/modules/xbox_bt_ff_htc/disable" "pre-disabled remains disabled after uninstall"
assert_contains "$CASE/uninstall.out" "left disabled" "pre-disabled uninstall message"
pass "pre-existing disabled state preserved"

# ---------------------------------------------------------------------------
echo "=== ambiguous legacy states abort before any change ==="
new_case pending_abort
make_old
mkdir -p "$ADB/modules_update/xbox_bt_ff_htc"
cp "$ADB/modules/xbox_bt_ff_htc/module.prop" "$ADB/modules_update/xbox_bt_ff_htc/module.prop"
if run_customize > "$CASE/out_pending" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 1 "pending legacy abort exit"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "pending abort disable"
assert_no_file "$ADB/stadia-htchub-migration" "pending abort state"
assert_contains "$CASE/out_pending" "pending" "pending abort message"
pass "pending legacy install blocks migration"

new_case update_abort
make_old
: > "$ADB/modules/xbox_bt_ff_htc/update"
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 1 "legacy update marker abort exit"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "update abort disable"
assert_no_file "$ADB/stadia-htchub-migration" "update abort state"
assert_contains "$CASE/out" "update marker" "update abort message"
pass "legacy update marker blocks migration"

new_case remove_abort
make_old
: > "$ADB/modules/xbox_bt_ff_htc/remove"
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 1 "legacy remove marker abort exit"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "remove abort disable"
assert_no_file "$ADB/stadia-htchub-migration" "remove abort state"
assert_contains "$CASE/out" "remove marker" "remove abort message"
pass "legacy remove marker blocks migration"

# ---------------------------------------------------------------------------
echo "=== backup directory failure leaves legacy module enabled ==="
new_case backup_failure
make_old
mkdir -p "$ADB/stadia-htchub-migration"
: > "$ADB/stadia-htchub-migration/backups"   # file blocks mkdir -p
if run_customize > "$CASE/out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 1 "backup failure exit"
assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "backup failure disable"
assert_no_file "$ADB/stadia-htchub-migration/backup_path" "backup failure path index"
assert_contains "$CASE/out" "Migration check failed" "backup failure message"
pass "backup failure aborts and leaves legacy enabled"

# ---------------------------------------------------------------------------
echo "=== failure after backup before disable can be retried without second backup ==="
if [ "$(id -u)" -eq 0 ]; then
    echo "SKIP: retry-after-disable-failure test needs a non-root host (permission denial)"
else
    new_case disable_retry
    make_old
    chmod 0555 "$ADB/modules/xbox_bt_ff_htc"
    if run_customize > "$CASE/out_fail" 2>&1; then rc=0; else rc=$?; fi
    if [ "$rc" -ne 1 ]; then
        echo "--- customize output (rc=$rc) ---" >&2
        cat "$CASE/out_fail" >&2
        echo "--- end ---" >&2
    fi
    assert_eq "$rc" 1 "disable failure exit"
    assert_no_file "$ADB/modules/xbox_bt_ff_htc/disable" "disable failure marker"
    assert_eq "$(backup_count)" 1 "backup after disable failure"
    first_backup=$(cat "$ADB/stadia-htchub-migration/backup_path")
    second_backup=$(verify_backup)
    assert_eq "$second_backup" "$first_backup" "verified backup path after failure"
    chmod 0755 "$ADB/modules/xbox_bt_ff_htc"
    if run_customize > "$CASE/out_retry" 2>&1; then rc=0; else rc=$?; fi
    assert_eq "$rc" 0 "retry customize exit"
    assert_file "$ADB/modules/xbox_bt_ff_htc/disable" "disable marker after retry"
    assert_eq "$(backup_count)" 1 "backup count after retry"
    assert_eq "$(cat "$ADB/stadia-htchub-migration/backup_path")" "$first_backup" "backup pointer after retry"
    pass "partial state after backup failure is safely reused on retry"
fi

# ---------------------------------------------------------------------------
echo "=== uninstall without migration state is a no-op ==="
new_case uninstall_no_state
install_new_tree
if run_uninstall > "$CASE/uninstall.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "no-state uninstall exit"
assert_contains "$CASE/uninstall.out" "No Stadia HtcHub migration state" "no-state message"
pass "uninstall no-op"

# ---------------------------------------------------------------------------
echo "=== service guard allows clean new start ==="
new_case service_allowed
setup_fake_service
if run_service > "$CASE/service.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "service clean exit"
assert_file "$CASE/invoked" "service listener invocation"
assert_contains "$CASE/invoked" "stadia-htchub-uevent" "new listener path launched"
assert_contains "$CASE/invoked" "stadia_htchub.ko" "new ko path passed"
assert_contains "$ADB/modules/stadia_xbox_htchub/stadia-htchub.log" "migration guard passed" "guard log"
pass "service guard passes with no legacy component"

echo "=== service guard allows legacy module when disabled ==="
new_case service_old_disabled
make_old
: > "$ADB/modules/xbox_bt_ff_htc/disable"
setup_fake_service
if run_service > "$CASE/service.out" 2>&1; then rc=0; else rc=$?; fi
assert_eq "$rc" 0 "disabled legacy service exit"
assert_file "$CASE/invoked" "disabled legacy start invocation"
pass "disabled legacy module permits new start"

for scenario in enabled process driver pending noproc; do
    echo "=== service guard blocks: $scenario ==="
    new_case "service_block_$scenario"
    setup_fake_service
    case "$scenario" in
        enabled)
            make_old
            want="still enabled"
            ;;
        process)
            add_fake_process
            want="legacy listener xboxbt-uevent is running"
            ;;
        driver)
            add_fake_driver
            want="legacy kernel driver xboxbt is loaded"
            ;;
        pending)
            mkdir -p "$ADB/modules_update/xbox_bt_ff_htc"
            want="pending in modules_update"
            ;;
        noproc)
            rm -f "$PROC/modules"
            want="cannot read"
            ;;
    esac
    if run_service > "$CASE/service.out" 2>&1; then rc=0; else rc=$?; fi
    assert_eq "$rc" 1 "service block $scenario exit"
    assert_no_file "$CASE/invoked" "service block $scenario invocation"
    assert_contains "$ADB/modules/stadia_xbox_htchub/stadia-htchub.log" \
        "migration guard refused startup" "service block $scenario log"
    assert_contains "$ADB/modules/stadia_xbox_htchub/stadia-htchub.log" \
        "$want" "service block $scenario reason"
    pass "service guard blocks $scenario"
done

echo "MIGRATION TEST RUN COMPLETE"
