#!/system/bin/sh
# Magisk late_start service script for the HTC HOGP test module.
#
# This is a one-shot boot guard, not a resident monitor. On each boot while
# guard.armed exists it waits for Android and the Bluetooth app process, checks
# that the process stays alive, and then exits. If Bluetooth fails to stay up,
# it creates this module's "disable" marker so the next manual reboot uses the
# untouched original library. It never restarts Bluetooth and never reboots.

STATE_ROOT=/data/adb/htc_hogp_lifecycle_v4_20261229
MODDIR=${0%/*}
ARMED="$STATE_ROOT/guard.armed"
LOG_DIR="$STATE_ROOT/logs"
LOG="$LOG_DIR/boot-guard.log"
FAIL_FILE="$STATE_ROOT/boot-guard-failure.txt"

mkdir -p "$LOG_DIR" 2>/dev/null || exit 0

log_line() {
    printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >> "$LOG" 2>/dev/null
}

guard_fail() {
    reason=$1
    : > "$MODDIR/disable" 2>/dev/null
    {
        printf 'timestamp=%s\n' "$(date '+%Y-%m-%d %H:%M:%S')"
        printf 'reason=%s\n' "$reason"
        printf 'action=module disable marker written; no automatic reboot\n'
        printf 'next_step=run rollback script and reboot manually\n'
    } > "$FAIL_FILE" 2>/dev/null
    log_line "ROLLBACK_ARMED reason=$reason module_disable_marker=$MODDIR/disable"
    exit 0
}

cpu_ticks_of() {
    awk '{print $14 + $15}' "/proc/$1/stat" 2>/dev/null
}

anr_event_count() {
    logcat -d -b events -s am_anr 2>/dev/null | wc -l | tr -d ' '
}

log_line "--- boot guard start pid=$$ ---"

[ -e "$ARMED" ] || {
    log_line "guard not armed; exit"
    exit 0
}
[ -e "$MODDIR/disable" ] && {
    log_line "module already disabled; exit"
    exit 0
}

waited=0
while [ "$(getprop sys.boot_completed 2>/dev/null)" != "1" ] && [ "$waited" -lt 180 ]; do
    sleep 1
    waited=$((waited + 1))
done
if [ "$(getprop sys.boot_completed 2>/dev/null)" != "1" ]; then
    log_line "boot_completed not observed within 180s; guard leaving module enabled for manual recovery analysis"
    exit 0
fi

bt_on=$(settings get global bluetooth_on 2>/dev/null)
case "$bt_on" in
    1)
        ;;
    0)
        log_line "Bluetooth setting is off; guard skipped without changing module state"
        exit 0
        ;;
    *)
        log_line "Bluetooth setting unavailable or unexpected ($bt_on); guard skipped without changing module state"
        exit 0
        ;;
esac

waited=0
pid=""
while [ "$waited" -lt 90 ]; do
    pid=$(pidof com.android.bluetooth 2>/dev/null)
    [ -n "$pid" ] && break
    sleep 1
    waited=$((waited + 1))
done

if [ -z "$pid" ]; then
    guard_fail "com.android.bluetooth did not start within 90s while bluetooth_on=1"
fi

# Observe the whole stability + CPU window, not only the final CPU sample.
anr_before=$(anr_event_count)

sample=0
while [ "$sample" -lt 3 ]; do
    sleep 10
    current=$(pidof com.android.bluetooth 2>/dev/null)
    if [ -z "$current" ] || [ "$current" != "$pid" ]; then
        guard_fail "com.android.bluetooth process unstable (initial=$pid current=$current)"
    fi
    sample=$((sample + 1))
done

# v4.3 freeze audit: the old guard only checked that the process existed.  The
# Bluetooth btu thread spun for ~72s at 88% CPU while the process stayed alive,
# so the guard falsely reported HEALTHY.  Measure actual CPU consumption over a
# 10s window (kernel HZ=100; 1000 ticks = 100% of one core) and observe ANR
# events reported while the guard is running.
cpu_before=$(cpu_ticks_of "$pid")
if [ -z "$cpu_before" ]; then
    guard_fail "cannot read /proc/$pid/stat for CPU check"
fi

sleep 10

current=$(pidof com.android.bluetooth 2>/dev/null)
cpu_after=$(cpu_ticks_of "$pid")
anr_after=$(anr_event_count)
if [ -z "$current" ] || [ "$current" != "$pid" ]; then
    guard_fail "com.android.bluetooth disappeared during CPU check (initial=$pid current=$current)"
fi
if [ -z "$cpu_after" ]; then
    guard_fail "cannot read /proc/$pid/stat after CPU check"
fi

cpu_delta=$((cpu_after - cpu_before))
if [ "$cpu_delta" -lt 0 ]; then
    cpu_delta=0
fi
if [ "$cpu_delta" -ge 600 ]; then
    guard_fail "com.android.bluetooth high CPU: cpu_ticks_10s=$cpu_delta (>=60% of one core)"
fi

case "$anr_before" in ''|*[!0-9]*) anr_before=0 ;; esac
case "$anr_after" in ''|*[!0-9]*) anr_after=0 ;; esac
if [ "$anr_after" -gt "$anr_before" ]; then
    guard_fail "new am_anr events during guard window: before=$anr_before after=$anr_after"
fi

log_line "HEALTHY com.android.bluetooth pid=$pid stable=40s cpu_ticks_10s=$cpu_delta anr_events=$anr_after; module remains enabled for testing"
exit 0
