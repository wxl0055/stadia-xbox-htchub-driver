# Manual load and boot-load testing notes

## v1.0.0-rc1 candidate status (2026-12-28)

The current candidate **Stadia Xbox HtcHub Driver v1.0.0-rc1** has been built
and verified offline only. It has **not** been installed, loaded, unloaded,
rebound, or vibration-tested on the Hub. The current stage forbids all of
those operations and forbids rebooting the Hub.

The procedures below are retained as historical v1.3-test10 and manual-test
instructions. Do not treat them as authorization or as evidence for the
rc1 candidate. Candidate evidence is in `docs/`, and the frozen rollback
baseline is the original v1.3-test10 package plus the persistent backup
under `HTC5G-Hub/backups/xbox-rumble-v1.3-test10-frozen-20261228/`.

**Do not run the commands in this file against the Hub without separate
explicit authorization for the candidate.**

The previous manual test package (`v1.3-test9-manual.zip`) was archived with
the superseded test9 build. The active verified package is the automatic
v1.3-test10.

Magisk 31.1 removed the old "Superuser access" setting. Root for ADB shell is
granted in the Superuser tab by searching for `shell` and enabling
`com.android.shell` (shown as Shell / SharedUID).

**Do not use the v1.0, v1.1, or v1.2 test packages. Use v1.3-test10 or later.**
v1.0 vibrated but the Hub froze. v1.1 fixed the
driver-data and timer lifetime bugs and vibrated, but unloading the module
double-freed the FF helper state and froze the Hub. v1.2 fixes the double free
but still relies on the missing 4.14 synchronous FF teardown fix. v1.3 adds
that workaround.

The diagnostic build (v1.3 code plus init/exit logging) and the production v1.3
binary have both been loaded, bound to the controller, checked for `FF`, and
unloaded without vibration; the Hub stayed online and the controller was
restored to `hid-generic`. See `README.md` for details. The v1.3-test5 Magisk
test package's automatic boot service was fixed into v1.3-test6 and
auto-loaded on the first boot test (`insmod attempt=1 rc=0`). The late-reconnect
audit found that the failed connection stalled before the HID report descriptor
was sent to uhid, so no kernel HID device or `xboxbt` probe existed; after one
Bluetooth off/on the descriptor was sent and `hid-generic` claimed the device.
v1.3-test8 was a deferred-load polling variant; it was never installed and is
superseded. v1.3-test9 uses a native listener blocked on kernel
`NETLINK_KOBJECT_UEVENT`: one startup scan, then only `SUBSYSTEM=hid` bind
events for `0005:045E:0B13.*` trigger work. It loads `xboxbt` on first use and
rebinds the controller; the module stays loaded across reconnects. There is no
timer or polling loop. The listener parser passes host unit tests on the
builder. The automatic test9 module path was installed and boot-tested; see
the update below. The manual Action button has not yet been run with v1.3.

Update 2026-12-28 02:35: v1.3-test9 was installed and rebooted. The listener
started and blocked idle on netlink, `xboxbt` was not loaded, and no HID device
was present. The controller's auto-connect failed before UHID_CREATE: HID
Host's GATT search returned an empty result from the local cache
(`bta_hh_gattc_callback event = 6` with no `event = 7`), while another GATT
client populated the cache later and found the HID over GATT service
`0x1812`. The HID Host did not retry. The module was then uninstalled at the
user's request and the Hub rebooted. This time the stock stack's HID Host
search found the cached HID service, read the 283-byte Report Map, created
UHID, and the kernel bound `0005:045E:0B13.0001` to `hid-generic`
(`/dev/input/event8`, no FF capability). This locates the intermittent
handshake failure in the Android Bluetooth HID Host/GATT cache path rather
than in the `xboxbt` driver.

Update 2026-12-28 03:04: v1.3-test10 changes only the driver remove path: when
both motor strengths are zero it skips the stop HID report; active rumble still
sends the normal stop report. After the first test10 boot, the listener loaded
and bound test10 at 03:00:24. A host reboot with test10 bound then produced
automatic controller reconnection at 03:01:34 and HID bind/rebind at 03:01:36,
without the user touching the controller. The controller stayed online and
`/dev/input/event8` exposed `FF` / `FF_RUMBLE`. A one-second maximum rumble
test (`65535/65535`, 1000 ms) returned 0 and the user confirmed actual
vibration; no `xboxbt` error appeared and the controller stayed connected. The
test9 automatic and manual packages are archived under
`../backups/xbox-rumble-v1.3-test9-superseded/`.

## 0. Diagnostic build reference

The diagnostic module is
`diagnostics/xboxbt-v1.3-diag.ko` (SHA-256
`20247d1624a212d0174c745188796e6ab37bc390ddb5b41c8b69a0dfbca34c4b`).
It is not installed in Magisk. It has the same functionality as v1.3 and only
adds `pr_info` calls around `hid_register_driver()`. It was already loaded
successfully once; the commands are kept for reference.

```sh
adb push diagnostics/xboxbt-v1.3-diag.ko /data/local/tmp/xboxbt-diag.ko
adb shell su -c 'sha256sum /data/local/tmp/xboxbt-diag.ko'
adb shell su -c 'insmod /data/local/tmp/xboxbt-diag.ko'
adb shell su -c 'dmesg | grep -E "xboxbt.*DIAG|module_layout|Unknown symbol|version magic" | tail -20'
adb shell ls /sys/bus/hid/drivers/xboxbt
```

If `EPERM` is returned again, the diagnostic messages show whether module init
was entered and what `hid_register_driver()` returned. If no diagnostic message
appears, the loader rejected the image before init. Do not install the Magisk
ZIP or modify SELinux to work around the failure.

Prerequisite: ADB shell must be allowed to use root in Magisk. Check:

```sh
adb shell su -c id
```

It must print `uid=0(root)`.

## 1. Push and load only the kernel module

```sh
adb push module/xboxbt.ko /data/local/tmp/xboxbt.ko
adb shell su -c 'insmod /data/local/tmp/xboxbt.ko'
adb shell su -c 'dmesg | tail -30'
adb shell ls /sys/bus/hid/drivers/xboxbt
```

Expected: the driver directory exists and dmesg has no module-layout,
vermagic, or unknown-symbol error.

## 2. Move the already-connected controller to the new driver

```sh
adb shell su -c 'id=$(basename $(ls -d /sys/bus/hid/devices/0005:045E:0B13.* | head -1)); echo $id; echo $id > /sys/bus/hid/drivers/hid-generic/unbind; echo $id > /sys/bus/hid/drivers/xboxbt/bind'
```

## 3. Read-only verification

```sh
adb shell getevent -p | grep -A12 XboxTZ86
adb shell dumpsys input | grep -i -A12 XboxTZ86
```

Expected: the capability list includes `FF` / `FF_RUMBLE`, and Android lists
the controller as a vibrator. The event node may change after rebinding.

## 4. Direct motor test

`tools/ff_rumble_test` is a static AArch64 diagnostic binary. It uploads one
`FF_RUMBLE` effect, plays it for one second, stops it, and erases it. It
produced a confirmed one-second vibration on the v1.0 and v1.1 drivers. The
production v1.3 build also produced a user-confirmed one-second vibration:
the test returned 0, there were no send errors, and the Hub stayed online for
about 3.5 minutes with the driver left loaded.

```sh
adb push tools/ff_rumble_test /data/local/tmp/ff_rumble_test
adb shell su -c 'chmod 755 /data/local/tmp/ff_rumble_test'
adb shell su -c '/data/local/tmp/ff_rumble_test /dev/input/event8 65535 65535 1000'
```

Replace `event8` with the controller's current event node. A short rumble
should occur. If it does not, check `dmesg` for `failed to send rumble report`
and check that the driver is bound to `045e:0b13`.

The binary's SHA-256 is
`44bde31b0a0e6c8e9dce6d2fd7bc984ae9984ee8788a12bc6ccec46f4f5c6768`.

## 5. Test in the emulator

Install NetherSX2, enable `Settings -> Controller Settings -> Enable Game
Vibration`, select the controller for Port 1, and bind Large Motor / Small
Motor. If the motors appear but a game does not vibrate, test another game
that supports controller rumble.

## Rollback

The module is not installed in Magisk at this stage.

```sh
adb shell su -c 'rmmod xboxbt'
```

If the controller disappears, turn Bluetooth off/on or reboot. If the module
itself cannot be unloaded, reboot: it will not auto-load because no Magisk
module has been installed.
