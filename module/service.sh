#!/system/bin/sh

MODDIR=${0%/*}
LOG="$MODDIR/stadia-htchub.log"
LISTENER="$MODDIR/stadia-htchub-uevent"
KO="$MODDIR/stadia_htchub.ko"
MIGRATION_LIB="$MODDIR/migration_lib.sh"
BUSYBOX=

if [ ! -r "$MIGRATION_LIB" ]; then
    echo "=== $(date) ERROR: migration_lib.sh missing; refusing to start ===" >> "$LOG"
    exit 1
fi
. "$MIGRATION_LIB"
stadia_migration_init

# Never let a new and legacy listener/driver run together.  The new listener
# additionally holds the legacy lock, closing the race if old binaries are
# started manually while this service is running.
if ! stadia_migration_service_guard; then
    echo "=== $(date) ERROR: migration guard refused startup: $STADIA_MIGRATION_BLOCK_REASON ===" >> "$LOG"
    exit 1
fi
echo "=== $(date) migration guard passed (no active legacy component) ===" >> "$LOG"

# A small native listener blocks on the kernel uevent netlink socket. It does
# not poll sysfs or use a timer. Magisk's BusyBox is only used to start a
# detached session and, on the first controller bind event, to run insmod.
for bb in ${STADIA_HTCHUB_TEST_BUSYBOX:-} \
          /data/adb/magisk/busybox /system/bin/busybox; do
    [ -n "$bb" ] || continue
    if [ -x "$bb" ] &&
       "$bb" --list 2>/dev/null | grep -qx setsid &&
       "$bb" --list 2>/dev/null | grep -qx insmod; then
        BUSYBOX="$bb"
        break
    fi
done

if [ -z "$BUSYBOX" ]; then
    echo "=== $(date) ERROR: no BusyBox with setsid and insmod applets ===" >> "$LOG"
    exit 1
fi

if [ ! -x "$LISTENER" ] || [ ! -r "$KO" ]; then
    echo "=== $(date) ERROR: listener or stadia_htchub.ko missing ===" >> "$LOG"
    exit 1
fi

echo "=== $(date) late_start service starting detached listener ===" >> "$LOG"

# late_start module scripts run sequentially. Keep this script short so later
# modules are not delayed: setsid detaches the long-running listener and this
# script exits immediately.
"$BUSYBOX" setsid "$LISTENER" "$KO" "$LOG" "$BUSYBOX" \
    </dev/null >>"$LOG" 2>&1 &

exit 0
