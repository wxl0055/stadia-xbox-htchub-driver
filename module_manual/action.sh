#!/system/bin/sh

MODDIR=${0%/*}
LOG="$MODDIR/xboxbt.log"
STATUS=/data/local/tmp/xboxbt-action.log
DRIVER=xboxbt
KO="$MODDIR/xboxbt.ko"
TESTBIN="$MODDIR/ff_rumble_test"

echo "=== $(date) manual action ===" >> "$LOG"
: > "$STATUS"
chmod 644 "$STATUS"
echo "=== $(date) manual action ===" >> "$STATUS"
echo "Xbox BT Rumble (manual test)"
[ -f "$TESTBIN" ] && chmod 755 "$TESTBIN" 2>/dev/null

if [ ! -e "/sys/bus/hid/drivers/$DRIVER" ]; then
    insmod "$KO" >> "$LOG" 2>&1
    rc=$?
    echo "insmod rc=$rc" >> "$LOG"
    echo "insmod rc=$rc" >> "$STATUS"
    echo "insmod rc=$rc"
fi

if [ ! -e "/sys/bus/hid/drivers/$DRIVER" ]; then
    echo "driver directory missing after insmod" >> "$LOG"
    echo "driver directory missing after insmod" >> "$STATUS"
    echo "ERROR: driver not loaded; see $LOG"
    sleep 3
    exit 1
fi

found=0
for dev in /sys/bus/hid/devices/0005:045E:0B13.*; do
    [ -e "$dev" ] || continue
    found=1
    id=${dev##*/}
    cur=$(readlink -f "$dev/driver" 2>/dev/null)
    cur=${cur##*/}
    echo "found $id current_driver=$cur" >> "$LOG"
    echo "found $id current_driver=$cur" >> "$STATUS"
    echo "controller: $id driver=$cur"

    if [ "$cur" = "$DRIVER" ]; then
        continue
    fi

    if [ "$cur" = "hid-generic" ]; then
        echo "$id" > /sys/bus/hid/drivers/hid-generic/unbind
        echo "unbound $id from hid-generic rc=$?" >> "$LOG"
    fi

    echo "$id" > "/sys/bus/hid/drivers/$DRIVER/bind"
    echo "bound $id to $DRIVER rc=$?" >> "$LOG"
    echo "bound $id to $DRIVER rc=$?" >> "$STATUS"
done

if [ "$found" = "0" ]; then
    echo "no 045e:0b13 HID device is connected" >> "$LOG"
    echo "no 045e:0b13 HID device is connected" >> "$STATUS"
    echo "No 045e:0b13 controller connected; connect it and run Action again."
    sleep 3
    exit 0
fi

# Wait for the new input device to appear, then find it by vendor/product.
sleep 2
EVENT=
for e in /sys/class/input/event*; do
    [ -e "$e" ] || continue
    v=$(cat "$e/device/id/vendor" 2>/dev/null)
    p=$(cat "$e/device/id/product" 2>/dev/null)
    if [ "$v" = "045e" ] && [ "$p" = "0b13" ]; then
        EVENT="/dev/input/${e##*/}"
        break
    fi
done

if [ -n "$EVENT" ] && [ -f "$TESTBIN" ]; then
    chmod 755 "$TESTBIN" 2>/dev/null
    echo "controller_event=$EVENT" >> "$STATUS"
    "$TESTBIN" "$EVENT" 65535 65535 1000 >> "$STATUS" 2>&1
    echo "ff_test_rc=$?" >> "$STATUS"
    echo "Rumble test sent (1 second). Result: /data/local/tmp/xboxbt-action.log"
else
    echo "controller_event=not found or test binary missing" >> "$STATUS"
    echo "Driver loaded, but the controller event node was not found."
fi

sleep 3
