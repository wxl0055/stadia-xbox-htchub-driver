# Stadia Xbox HtcHub Driver v1.0.0

Magisk module for Bluetooth Xbox force feedback on the HTC 5G Hub
(Android 9, Linux 4.14.83, HTC `045e:0b13`, Stadia Xbox v2.3 firmware).

## Installed components

| File | Role |
|---|---|
| `stadia_htchub.ko` | HID driver `stadia_htchub`, Report ID 3, 9-byte Xbox Bluetooth rumble report, two motors |
| `stadia-htchub-uevent` | Static AArch64 event listener; moves the controller from built-in `hid-generic` to `stadia_htchub` |
| `service.sh` | Magisk late-start entry point |
| `migration_lib.sh` | Shared migration guard, backup, restore, and uninstall helpers |
| `uninstall.sh` | Restores the legacy module enable state when appropriate; never deletes backups |
| `customize.sh` | Installation migration and permissions |

The primary single-instance lock is
`/dev/stadia-htchub-uevent.lock`. During migration the listener also holds
`/dev/xboxbt-uevent.lock` as a compatibility lock. This ensures the frozen
legacy listener and v1.0.0 cannot both run, even if the old binary is started
manually.

## Safety properties

- `open()` failure on either lock: logs the path/errno and exits 1.
- `flock()` conflict: logs `another listener is already running; exiting`
  and exits 0 without HID operations.
- Other `flock()` errors: logs the path/errno, closes both lock FDs, exits 1.
- No HID, sysfs, netlink, or module-loading action occurs until both locks are
  held.
- The listener also refuses to start (after acquiring and then releasing both
  locks) if `/sys/bus/hid/drivers/xboxbt` is still registered, protecting
  against a manually invoked new listener while the legacy driver is loaded.
- No polling loop, timer, extra daemon, or Supervisor.
- Only Bluetooth `045e:0b13` is matched. Vendor/product matching is not
  expanded by v1.0.0.

## Migration from `xbox_bt_ff_htc`

Magisk stages a new module in `/data/adb/modules_update/stadia_xbox_htchub`
and activates it on the next reboot. During install, `customize.sh`:

1. Validates the staged files and permissions.
2. Aborts before changing the old module if the legacy module has pending
   `update`/`remove` state or exists in `modules_update`.
3. Copies the complete legacy module to
   `/data/adb/stadia-htchub-migration/backups/` and verifies source/copy
   SHA-256 manifests.
4. Records whether the legacy module was enabled before migration.
5. Creates only the legacy module's `disable` marker as the last mutating
   step, so it will not start after the required reboot.
6. Leaves the running legacy process/driver untouched until reboot and prints
   a reboot-required message.

The new `service.sh` refuses to start if the legacy module is still enabled
or pending, the legacy driver `xboxbt` is loaded, or a process named
`xboxbt-uevent` is running. At the same time, the new listener's compatibility
flock prevents old/new simultaneous listener execution.

All backups, manifests, and migration state are retained. Repeated installation
reuses an existing verified backup. If installation fails before the final
disable step, the legacy module remains enabled and usable.

## Removal and rollback

`uninstall.sh` runs when Magisk removes this module. If this installer disabled
an originally enabled `xbox_bt_ff_htc`, it removes the `disable` marker (or
restores the complete legacy module from the verified backup if the old
directory no longer exists). Backups are never automatically deleted.

Manual recovery data:

- State and backups: `/data/adb/stadia-htchub-migration`
- Original legacy module: `/data/adb/modules/xbox_bt_ff_htc`
- The legacy module's disabled marker can be inspected as
  `/data/adb/modules/xbox_bt_ff_htc/disable`.

Do not remove backups or start `stadia-htchub-uevent` manually while a legacy
listener/driver is active. A reboot is required to activate a newly installed
or restored module.

## Scope

This module intentionally keeps the verified rc1 driver architecture:
standard 9-byte Report ID 3 protocol, both motor enable bits always set,
Linux 4.14 `ff-memless`, D1/D2/D3 lifecycle/state fixes, no xpadneo native FF,
no shadow deduplication, no trigger rumble, no profile/paddle/battery
extensions, and no new VID/PID.

**v1.0.0 was built and offline-tested only. Installation or execution on the
Hub requires separate authorization; this package must not be treated as
device-validated until that acceptance has actually been performed.**
