# Xbox BT Rumble (Manual Test)

This is a Magisk test package for HTC 5G Hub, Android 9, kernel
`4.14.83-perf-gd2779062ad3c`.

**v1.3-test9** contains the v1.3 kernel driver, which fixes force-feedback
lifetime bugs found during testing:
the old ff-memless destroy callback was freeing the driver data, the timer was
not stopped during teardown, and a test build mistakenly freed the helper
state that the input core already frees. It also performs FF teardown
synchronously during driver removal, working around the missing upstream
input-unregistration fix in the HTC 4.14 kernel.

The v1.3 driver has been loaded, bound to the controller, checked for `FF`,
and confirmed for one-second vibration, and unloaded without vibration on the
Hub; the Hub stayed online. The manual Action button itself has not yet been
run with v1.3.

This package includes `customize.sh`, which explicitly sets `action.sh` and
`ff_rumble_test` to mode 0755 during Magisk installation.

**This package never loads the driver at boot.** There is no `service.sh`.
The kernel driver is loaded only when you tap **Action** on this module in the
Magisk app. That makes it safe to test: if something goes wrong, reboot and
the driver will not be loaded.

## Test

1. Install this ZIP in Magisk and reboot once (nothing will load).
2. Pair the Xbox Bluetooth controller (`045e:0b13`) to the Hub.
3. In Magisk -> Modules -> Xbox BT Rumble (Manual Test), tap **Action**.
   The Action loads the driver, rebinds the controller, and sends one 1-second
   rumble test. The result is written to `/data/local/tmp/xboxbt-action.log`.
4. Check `getevent -p /dev/input/eventX` for `FF` / `FF_RUMBLE`.
5. Test with NetherSX2.

The driver stays loaded until reboot. If you need to remove it immediately:

```sh
su -c 'rmmod xboxbt'
```

The separate automatic package is
`xbox_bt_ff_htc-v1.3-test9.zip`. Remove this manual package before installing
the automatic one.

Do not treat the manual package as the final automatic solution.
