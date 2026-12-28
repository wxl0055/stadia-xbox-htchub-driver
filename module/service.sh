#!/system/bin/sh

MODDIR=${0%/*}
LOG="$MODDIR/xboxbt.log"
LISTENER="$MODDIR/xboxbt-uevent"
KO="$MODDIR/xboxbt.ko"
BUSYBOX=

# A small native listener blocks on the kernel uevent netlink socket. It does
# not poll sysfs or use a timer. Magisk's BusyBox is only used to start a
# detached session and, on the first controller bind event, to run insmod.
for bb in /data/adb/magisk/busybox /system/bin/busybox; do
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
    echo "=== $(date) ERROR: listener or xboxbt.ko missing ===" >> "$LOG"
    exit 1
fi

echo "=== $(date) late_start service starting detached listener ===" >> "$LOG"

# late_start module scripts run sequentially. Keep this script short so later
# modules are not delayed: setsid detaches the long-running listener and this
# script exits immediately.
"$BUSYBOX" setsid "$LISTENER" "$KO" "$LOG" "$BUSYBOX" \
    </dev/null >>"$LOG" 2>&1 &

exit 0
