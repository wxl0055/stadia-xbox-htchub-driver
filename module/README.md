# Xbox BT Rumble (HTC 4.14.83)

Test Magisk module for the HTC 5G Hub running Android 9 and kernel
`4.14.83-perf-gd2779062ad3c`.

**v1.3-test10** is a diagnostic build containing the v1.3 kernel driver plus an
event-driven native uevent listener. It differs from test9 only in the driver
remove path: when both rumble motor strengths are already zero, it does not
send a stop report to the controller. Active rumble still sends the normal
stop report. This test checks whether the extra report during host shutdown
causes the controller to power itself off. The v1.3 driver fixes
force-feedback lifetime bugs found during testing:
the old ff-memless destroy callback was freeing the driver data, the timer was
not stopped during teardown, and a test build mistakenly freed the helper
state that the input core already frees. It also performs FF teardown
synchronously during driver removal, working around the missing upstream
input-unregistration fix in the HTC 4.14 kernel.

The v1.3 kernel module was tested manually on the Hub: `FF` and one-second
vibration were confirmed, and unloading without vibration kept the Hub online.
`customize.sh` explicitly sets `service.sh` and `xboxbt-uevent` to mode 0755
during installation.

## What it does

The stock kernel's Microsoft HID driver predates the Xbox Series controller
and has no force feedback. `xboxbt.ko` binds only to Bluetooth device
`045e:0b13`, registers `EV_FF` / `FF_RUMBLE`, and sends the standard nine-byte
Xbox Bluetooth rumble report (report ID `0x03`).

It does not change controller key layouts, audio, trigger rumble, or the rest
of the kernel.

## Event-driven binding

The 4.14 HID bus tries drivers in registration order. Built-in `hid-generic`
is registered before the late-loaded `xboxbt`, so it claims a controller that
connects after boot. A one-time boot script is therefore not enough.

`service.sh` starts `xboxbt-uevent` in a detached session through Magisk's
BusyBox `setsid` and exits immediately, so later Magisk `late_start` scripts
are not blocked. The listener:

1. Opens `NETLINK_KOBJECT_UEVENT` group 1 and blocks waiting for kernel
   uevents. There is no timer and no periodic sysfs scan.
2. Performs one startup scan for an already-present
   `/sys/bus/hid/devices/0005:045E:0B13.*` device.
3. Handles a `bind` uevent only when `SUBSYSTEM=hid` and the device basename
   matches `0005:045E:0B13.*`.
4. On the first matching event, runs Magisk BusyBox `insmod` for `xboxbt.ko`,
   unbinds the current driver (`hid-generic`), and binds `xboxbt`. If that bind
   fails, it tries to restore the previous driver.
5. On controller disconnect and reconnect, `xboxbt.ko` is still loaded; the new
   HID device's bind event causes only the unbind/rebind sequence. Reconnecting
   does not require another `insmod`.

When idle, the listener is blocked in the netlink receive. It does not read or
write sysfs, does not wake on a timer, and does not write log entries for
unrelated uevents.

The listener is a static AArch64 binary built from `src/xboxbt_uevent.c` in the
project. It is not an App and adds no Java service. Magisk's BusyBox is used
only for `setsid` at startup and `insmod` on the first controller event.

Test9 was installed on the Hub. With a populated GATT cache the listener
started, received the HID bind event, loaded `xboxbt.ko`, rebound the
controller from `hid-generic` to `xboxbt`, and exposed `FF` / `FF_RUMBLE`.
Test9 also showed a host-reboot regression reported by the user: when
`xboxbt` was bound before a host reboot, the controller powered itself off at
shutdown and had to be restarted manually, while stock `hid-generic` allowed
the controller to wait and reconnect. Test10 has not yet been installed. It
is a controlled test of the remove-path HID report and does not yet fix any
other suspected cause.

## Test

1. Install this ZIP in Magisk, then reboot once.
2. Check `/data/adb/modules/xbox_bt_ff_htc/xboxbt.log` for the listener start
   message and that `xboxbt` is not loaded before a controller HID device
   appears.
3. Connect the controller. The log should show the controller bind event,
   `insmod`/load (first time), unbind from `hid-generic`, and bind to `xboxbt`.
4. Check that Android exposes force feedback:

   ```sh
   su -c 'getevent -p /dev/input/eventX'
   ```

   The capability list should contain `FF` and `FF_RUMBLE`.
5. In NetherSX2, open Settings -> Controller Settings, enable
   `Enable Game Vibration`, select the controller for Port 1, and bind
   `Large Motor` / `Small Motor`.

If the driver does not load or the controller does not reappear, disable the
Magisk module and reboot. The stock kernel and `hid-generic` binding are not
modified. The module stays loaded across controller reconnects; it is unloaded
by reboot or explicit `rmmod`.
