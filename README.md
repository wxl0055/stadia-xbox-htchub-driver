# Stadia Xbox HtcHub Driver

> **Candidate branch:** `v1.0.0-rc1` (offline build and verification only;
> **not installed or device-validated**). The historical validated baseline
> remains `v1.3-test10`, frozen under
> `HTC5G-Hub/backups/xbox-rumble-v1.3-test10-frozen-20261228/`.
> The internal driver name `xboxbt` and module ID `xbox_bt_ff_htc` are
> intentionally unchanged.
>
> Candidate engineering report and rollback details:
> [docs/工程报告-v1.0.0-rc1-20261228.md](<docs/工程报告-v1.0.0-rc1-20261228.md>).

Goal: make the Bluetooth Stadia controller running the v2.3 Xbox firmware
(`045e:0b13`) expose force feedback on the HTC 5G Hub, so NetherSX2 can bind
the controller's motors.

## Verified device facts

- Model: HTC 5G Hub, Android 9 (API 28)
- Kernel: `4.14.83-perf-gd2779062ad3c`
- Controller: `XboxTZ86-b9f7`, bus `0005`, vendor `045e`, product `0b13`
- Input node while testing: `/dev/input/event8`
- Bound driver: `hid-generic`
- `getevent -p`: no `FF` capability
- Kernel config:
  - `CONFIG_HID_MICROSOFT=y` (but the HTC 4.14.83 driver has no FF code)
  - `CONFIG_UHID=y`, `CONFIG_INPUT_UINPUT=y`
  - `CONFIG_INPUT_FF_MEMLESS` not set
  - `CONFIG_HIDRAW` not set
  - `CONFIG_BT_HIDP` not set
  - `CONFIG_MODULES=y`, `CONFIG_MODVERSIONS=y`, `CONFIG_MODULE_SIG=y`,
    `CONFIG_MODULE_SIG_FORCE` not set

Because HIDRAW is absent, a userspace Bluetooth report bridge cannot work.
The only viable route is a kernel HID driver that binds `045e:0b13` and
implements force feedback. Because the stock kernel has no FF helper, the
module carries a renamed copy of the Linux 4.14 `ff-memless` helper.

## Driver

`src/xboxbt_hid.c`:

- HID driver name `xboxbt`
- matches only `HID_BLUETOOTH_DEVICE(0x045e, 0x0b13)`
- registers `EV_FF` / `FF_RUMBLE` in `input_configured`
- uses the standard nine-byte Bluetooth Xbox output report, report ID `0x03`
- sends strong/weak magnitudes on a workqueue through `hid_hw_output_report`
- v1.0.0-rc1: uses requested / host-last-submitted / output-may-be-active
  state to avoid losing a required stop report while keeping the validated
  v1.3-test10 behavior that a truly idle remove sends no extra report
- v1.0.0-rc1: adds a probe-only cleanup for the `hid_hw_start()` failure
  path so the extra input reference and FF object are not leaked
- v1.0.0-rc1: the worker snapshots all shared state under the same lock used
  by the FF callback; HID output is submitted outside that lock
- **host submission is not controller confirmation**: a successful
  `hid_hw_output_report()` return means the HID core accepted the report,
  not that the Bluetooth controller acknowledged or executed it

`src/ff-memless.c` is a renamed copy of the Linux 4.14 helper because
`CONFIG_INPUT_FF_MEMLESS` is disabled in the HTC kernel.

The detailed incident history below belongs to the v1.3-test10 and earlier
test builds. It is retained for traceability and is not evidence that the
new v1.0.0-rc1 candidate has been accepted on a Hub. Candidate-specific
offline verification and limitations are recorded in `docs/`.

## Build

Build host: `builder@192.168.100.250` (Debian 13), output at
`/srv/build/htc5g-hub-rumble`.

- Kernel source: HTC `rtx-4.14.83-perf-gd2779062ad3c`
- Compiler: AOSP clang-4691093 (`clang-6.0.2`), plus AOSP GNU binutils 4.9
- Config: the device's own `.config`, with only these intentional differences:
  - `CONFIG_LOCALVERSION="-perf-gd2779062ad3c"`
  - `# CONFIG_LOCALVERSION_AUTO is not set`
- Build-only host compatibility fixes:
  - `HOSTCFLAGS` adds `-fcommon` for the old DTC parser under GCC 14
  - `security/selinux/include/classmap.h` adds `xdp_socket` and `mctp_socket`
    so the old SELinux genheaders tool compiles against the host glibc
  - toolchain Python wrappers rewritten to `#!/usr/bin/env python3`
  - `libtinfo5` extracted locally for AOSP clang

The generated `Module.symvers` must come from a full `vmlinux` build, not only
from `make modules`, because the module imports built-in symbols such as
`input_ff_create`, `hid_hw_output_report`, and `module_layout`.

The automatic-binding listener is a separate userspace build from
`src/xboxbt_uevent.c`:

- Compiler: Debian `aarch64-linux-gnu-gcc` 14.2.0
- Flags: `-O2 -static -s -Wall -Wextra -Werror`
- Output: static AArch64 ELF, no dynamic interpreter, 729,128 bytes
- Listener SHA-256:
  `530c3c08fe1b16e9e56b4234c05563cffbb22faa1aa73fcf1279fcdf281275a8`
- Host parser tests: `tools/test_listener_parser.c`, compiled with host
  `gcc -O2 -Wall -Wextra -Werror`; all cases passed on the builder.

The `.ko` was not rebuilt for test9; the validated SHA-256 above is unchanged.

## Test incidents and fixes

**v1.0:** The module loaded, bound `045e:0b13`, exposed `FF_RUMBLE`, and a
one-second direct test made the controller vibrate. The Hub froze afterwards.
A power cycle recovered it. No pstore or last-kmsg record survived.

Review of the v1.0 source found two real lifetime bugs:

1. The driver passed its own `xboxbt_data` to `input_ff_create_memless`. The
   HTC 4.14 helper's destroy callback does `kfree(ml->private)`, which would
   free that driver data on input-device teardown.
2. The same 4.14 helper did not stop its timer in the destroy callback, so a
   timer could fire after the input device was gone.

**v1.1** fixed those two issues and also serialized removal against a new
`schedule_work()` from the FF timer with a spinlock. On 2026-12-28 v1.1 was
loaded and bound; the direct one-second rumble again worked. But `rmmod
xboxbt` froze the Hub. Source inspection of `drivers/input/ff-core.c` shows
that `input_ff_destroy()` already does `kfree(ff->private)` (i.e. frees the
`ml_device`). The v1.1 test build had added a second `kfree(ml)` in
`ml_ff_destroy()`, a guaranteed double free. This was a bug in the test
module, not a device failure.

**v1.2-test3** removes that double free. It keeps `del_timer_sync()` and
restores the upstream ownership split: the helper does not free `ml`; the
input FF core frees it after the destroy callback. The driver still passes
`NULL` and owns its HID data through devres. v1.2 is compiled and packaged
but was never loaded after the prior incidents.

**Research finding / v1.3:** The remaining `rmmod` risk is a known
upstream issue. Linux commit `2ae35f090d029d2d8491b0a7f98a04c5c05d0a44`
("Input: destroy force-feedback device on input unregistration") moves
`input_ff_destroy()` into input unregistration because it previously ran from
`input_dev_release()` after the parent driver had unbound or the module had
been unloaded. HTC's 4.14.83 input core still has the old ordering. Separately,
the force-feedback memless context UAF fixed in current kernels is
CVE-2026-98645; the safe pattern is `input_ff_create_memless(..., NULL, ...)`.
v1.3 adds a module-side workaround for the 4.14 ordering: the HID data
holds an extra input-device reference, and `xboxbt_remove()` calls
`input_ff_destroy()` synchronously after `hid_hw_stop()` (input handlers are
already disconnected) and before dropping that reference. This runs FF
teardown while the module is still loaded.

### Earlier load anomaly: v1.3 `insmod` returned EPERM once

After the v1.1 `rmmod` freeze and a reboot, loading v1.3 with
`insmod /data/local/tmp/xboxbt.ko` returned `Operation not permitted`. The
driver was not registered (`/sys/bus/hid/drivers/xboxbt` did not appear) and
the module was not loaded. There was no `module_layout`, vermagic, unknown
symbol, signature, or SELinux denial message in dmesg.

The following were checked on the Hub:

- `su` has full `CapEff` including `CAP_SYS_MODULE`; `modules_disabled=0`;
  SELinux is Enforcing with no AVC for the load.
- `/sys/module/kernel/parameters/module_blacklist` is `(null)` and the kernel
  command line has no module-blacklist option.
- `insmod` of a non-module ELF in `/data/local/tmp` returns `Exec format
  error`; `insmod` of the already-loaded vendor modules `texfat` and `wlan`
  returns `File exists` and leaves the loaded module list unchanged. The
  general module loader path therefore works.
- v1.3 has no signature section (same as v1.1), has the correct vermagic, and
  its `__versions` CRCs match this kernel's `Module.symvers`:
  `module_layout=0x2b0e1c8b`, `input_ff_destroy=0x35448ecc`,
  `get_device=0x7ea255d0`, `put_device=0x2fca398a`,
  `input_ff_create=0x4eec8e31`, `__hid_register_driver=0xc434a970`.

The exact rejection stage of that attempt is unresolved. A diagnostic build,
`diagnostics/xboxbt-v1.3-diag.ko` (SHA-256
`20247d1624a212d0174c745188796e6ab37bc390ddb5b41c8b69a0dfbca34c4b`), is
identical to v1.3 except that it logs around `hid_register_driver()` in its
init and exit functions. It is not a Magisk package. It was later loaded
successfully; see below.

### Diagnostic load result

Later on the same boot the user approved loading only the diagnostic build.
The load succeeded:

```text
insmod_exit=0
xboxbt: DIAG init entered hid_register_driver
xboxbt: DIAG hid_register_driver returned 0
Loaded xboxbt: module init layout addresses range: ...
```

`/sys/bus/hid/drivers/xboxbt` appeared and the module was listed as loaded.
The controller was left bound to `hid-generic`; no binding, rumble test, or
Magisk installation was performed.

The earlier `EPERM` was therefore not reproduced. The original v1.3 `.init.text`
and `.exit.text` sections are byte-for-byte identical to v1.1 (which did load in
the previous boot), and both the original and diagnostic builds import the same
new symbols (`get_device`, `put_device`, `input_ff_destroy`), so those exports
are present in the running kernel. The single `EPERM` remains unexplained; a
boot-time/timing condition is possible but not proven. The production v1.3
binary also loaded successfully later in the same boot. The v1.3-test6 boot
service logs and retries a failed `insmod`; it auto-loaded successfully on its
first boot test.

### Diagnostic teardown test result

After approval, the diagnostic module was bound to the controller and then
unloaded without sending any vibration:

- Driver log: `xboxbt 0005:045E:0B13.0001: Xbox Bluetooth rumble enabled`
- `getevent -p` showed `FF (0015)` and Android reported input class
  `0x80000341` (vibrator input mapper).
- No FF effect was played. `rmmod xboxbt` returned 0 immediately.
- Exit logs showed `DIAG exit entered hid_unregister_driver`, `DIAG exit
  finished`, and `Unloaded xboxbt`.
- 10 seconds and about 50 seconds after unloading, the Hub remained reachable, the
  module and `/sys/bus/hid/drivers/xboxbt` were gone, and no panic/oops was
  logged.
- The controller HID device remained present but unbound after driver removal.
  It was then bound back to `hid-generic`; the event node returned and `FF` was
  absent again.

This was the first successful run of the v1.3 synchronous FF teardown path on
the device. It used the diagnostic build, and the module was unloaded rather
than kept loaded.

### Production v1.3 validation

The user later approved loading the production v1.3 binary (SHA-256
`12cde042841f31fe5959f937ee428c9bdc9fa22f2330883ff3eb32b01f099c67`).
`insmod` returned 0 and `/sys/bus/hid/drivers/xboxbt` appeared. The controller
was bound to `xboxbt`, `getevent -p` showed `FF`, and Android reported input
class `0x80000341`. No FF effect was played. `rmmod xboxbt` returned 0
immediately and dmesg showed `Unloaded xboxbt` at uptime 1089.46 seconds.

10 seconds and about 50 seconds after unloading, the Hub was still reachable,
the module and driver directory were gone, and no panic/oops was logged. The
controller was then rebound to `hid-generic`; its event node returned and
`FF` disappeared. This validates the production binary's direct load and
synchronous FF teardown without vibration. The emulator game test still needs
legal PS2 BIOS and game files.

#### Production one-second vibration test

The user then requested one 1-second vibration. The production v1.3 module was
loaded again (SHA-256
`12cde042841f31fe5959f937ee428c9bdc9fa22f2330883ff3eb32b01f099c67`) and the
controller was bound to `xboxbt`. `/data/local/tmp/ff_rumble_test
/dev/input/event8 65535 65535 1000` returned 0, and the user confirmed the
controller vibrated. `dmesg` had no `failed to send rumble report` or panic.

The module was left loaded and bound for observation. The Hub was checked at
30-second intervals for about 3.5 minutes after the vibration: it stayed
online, the module and controller binding stayed intact, and there was no
panic/oops or freeze. During that observation the module was loaded only in
RAM and no auto-load Magisk module was installed. It was later installed as
v1.3-test6 and the Hub was rebooted.

### Boot auto-load validation (v1.3-test6)

The v1.3-test5 package was installed with `magisk --install-module`, but
Magisk extracted `service.sh` with mode 0644. The package was upgraded to
v1.3-test6 with a `customize.sh` that explicitly sets module permissions
during installation. After reinstalling v1.3-test6, the reinstall printed
`Setting executable permissions` and the staged `service.sh` was mode 0755.

The Hub was rebooted normally with ADB. After boot:

- `/data/adb/modules/xbox_bt_ff_htc` contained `module.prop` (version
  v1.3-test6), executable `service.sh`, `xboxbt.ko` (SHA-256
  `12cde042841f31fe5959f937ee428c9bdc9fa22f2330883ff3eb32b01f099c67`), and
  `xboxbt.log`; `/data/adb/modules_update` was gone.
- `xboxbt.log` contained:
  `=== Mon Dec 28 01:50:01 CST 2026 boot completed ===` and
  `insmod attempt=1 rc=0`.
- `lsmod` showed `xboxbt` loaded, and `/sys/bus/hid/drivers/xboxbt` existed.
- dmesg showed `Loaded xboxbt`; no panic, oops, or other kernel error was
  logged.

The controller was disconnected at that boot (Bluetooth was ON and the device
was bonded as `XboxTZ86-b9f7`, but the connection state was DISCONNECTED).
Automatic binding and FF exposure after an auto-load therefore still need to be
checked after the controller reconnects. The boot auto-load itself passed.

### Late-reconnect failure and audit

Correction: Android `BluetoothProfile.STATE_CONNECTED` is 2. The HID Host log
`0 -> 2` and the Bluetooth UI both meant CONNECTED; the earlier description of
that state as "connecting" was wrong.

At the failed late connection, `/sys/bus/hid/devices` had no `045E:0B13` HID
device. The native Bluetooth log (pid 1849) shows:

- `01:54:54.705 bta_hh_co_open: uhid fd = 93` (opens the uhid fd)
- `01:54:54.707 BTA_HH_API_GET_DSCP_EVT`
- no `BTA_HH_GET_DSCP_EVT` and no `bta_hh_co_send_hid_info` afterwards; the
  HID host stayed in `BTA_HH_CONN_ST` with repeated GATT callbacks
- `01:59:05 BTA_HH_API_CLOSE_EVT` and `uhid_write: Cannot write to uhid:
  Invalid argument`, closing a uhid device that had never been created

After the authorized Bluetooth off/on cycle, the Bluetooth stack restarted
(new pid 7419), the controller re-bonded, and the same HID path completed:

- `01:59:15.516 BTA_HH_GET_DSCP_EVT: len = 283`
- `bta_hh_co_send_hid_info: fd = 195, name = [XboxTZ86-b9f7], dscp_len = 283`
- `wrote descriptor to fd = 195, dscp_len = 283, result = 0`
- `UHID_START` / `UHID_OPEN`; then the kernel HID device appeared and bound to
  `hid-generic`

The failure therefore occurred before `UHID_CREATE`, while the Bluetooth HID
host was waiting for the HID report descriptor. The kernel HID device did not
exist, so no HID driver (including `xboxbt`) was probed. The module was idle,
has no Bluetooth/uhid/GATT hooks, and was still loaded when the next connection
succeeded. Current evidence does not support "loaded too early" as the cause of
that failed handshake; the exact reason the report descriptor was not retrieved
inside the Bluetooth stack is not fully determined.

The no-FF state after the HID device did appear is a separate issue: Linux's
driver core tries matching drivers in registration order, and built-in
`hid-generic` is registered before `xboxbt`, so `hid-generic` claimed the late
reconnect. The installed test6 service had already finished its one-time
controller check. This driver-selection gap is real.

To remove the early-load variable, v1.3-test8 was prepared with a deferred
loading and polling script. It was never installed and is superseded. The
v1.3-test9 package replaces it with an event-driven native listener:

- `service.sh` starts `xboxbt-uevent` in a detached session through Magisk
  BusyBox `setsid`, then exits immediately. A never-exiting Magisk
  `late_start` module script would block later module scripts.
- `xboxbt-uevent` blocks on a `NETLINK_KOBJECT_UEVENT` group 1 socket. It has
  no timer, no periodic wakeup, and no polling loop. It performs one startup
  scan for an already-present `0005:045E:0B13.*` HID device.
- It ignores every uevent except `ACTION=bind`, `SUBSYSTEM=hid` and a device
  basename matching `0005:045E:0B13.*`.
- On the first matching bind, it runs BusyBox `insmod` for `xboxbt.ko`, unbinds
  the current driver (normally `hid-generic`), and binds `xboxbt`. If that bind
  fails it tries to restore the previous driver.
- After the first load, the module stays loaded. Controller disconnect removes
  the HID device and runs `xboxbt` remove; reconnect creates a new HID device
  whose bind event triggers only the unbind/rebind path. No second `insmod` is
  required.

Magisk 1.36.1.1's BusyBox `uevent` applet was inspected as an alternative. Its
no-argument stdout mode uses ordinary buffered stdio without an event flush, so
a FIFO reader can miss or delay a bind event; the device has no `stdbuf`.
The native listener avoids that buffering and does not fork a helper for every
unrelated kernel event. The listener's parser passes host unit tests for bind
action, HID subsystem, exact device prefix, and truncated-message rejection.
The automatic test9 path was installed and its boot behavior was tested; see
the isolation test below.

### test9 boot test and stock isolation test

At 02:27 on 2026-12-28, v1.3-test9 was installed and the Hub was rebooted.
The module files, hashes, and 0755 permissions were verified before the
reboot. After boot:

- The listener started as PID 1199, with parent 1, and was blocked at
  `__skb_wait_for_more_packets`. It had one thread, about 4 KB RSS, and
  `utime=0 stime=0` while idle.
- No `045E:0B13` HID device was present, and `xboxbt` was not loaded. This is
  the intended test9 boot state: the driver waits for a controller HID bind.
- The controller auto-connected at 02:28:17.842. HID Host reported
  `0 -> 2` (CONNECTED), and `bta_hh_co_open` opened `uhid fd = 203`, but the
  handshake stopped at `BTA_HH_API_GET_DSCP_EVT`; no HID device appeared.

The failed handshake was examined in the Android Bluetooth log:

- At 02:28:18.203 the HID Host called `bta_gattc_search: conn_id=4`, then
  received only `bta_hh_gattc_callback event = 6`
  (`BTA_GATTC_SEARCH_CMPL_EVT`) in the same millisecond. There was no
  `event = 7` (`SEARCH_RES`) and no `bta_hh_le_search_hid_chars` entry.
- A different GATT client completed full service discovery at 02:28:18.720
  through 19.410. Its cache additions included handle 60, service
  `00001812-0000-1000-8000-00805f9b34fb` (HID over GATT). HID Host did not
  retry its empty local-cache search after those services became available.
- Because HID Host had no HID service, it never read the Report Map
  (`read_hid_report_map_cb` absent), never emitted
  `BTA_HH_GET_DSCP_EVT: len = 283`, and never called
  `bta_hh_co_send_hid_info` / `UHID_CREATE`. The kernel therefore had no HID
  device to bind.
- At 02:29:58 the controller emitted `service changed` indications. After the
  controller was power-cycled and reconnected at 02:30:03, HID Host again
  completed its local-cache search before the new discovery arrived, and
  failed in the same way. At 02:30:04.485 the other client again found the
  full service set, including `0x1812`.

Android 9 `bta_gattc_act.cc` confirms the mechanism: `bta_gattc_search()`
searches only the local server cache and still sends
`BTA_GATTC_SEARCH_CMPL_EVT` when that cache is empty. The HID Host
`bta_hh_le_pri_service_discovery()` path in Android 9 starts a primary HID
service search once; it does not retry when that search completes before the
general GATT discovery has populated the cache. The local-cache contents at
these failure moments therefore explain the intermittent handshake failure.

To isolate the kernel driver, the user requested uninstalling the module.
At 02:33 a `remove` marker was placed only in `xbox_bt_ff_htc`; the other
module was untouched, and the Hub was rebooted. After the reboot:

- `/data/adb/modules/xbox_bt_ff_htc` and `/data/adb/modules_update` were gone,
  the listener was not running, and `xboxbt` was not loaded.
- The controller auto-connected at 02:34:13.7. This time the HID Host local
  cache contained the HID service: `bta_gattc_search: conn_id=4` returned
  `event = 7` and `bta_hh_le_search_hid_chars` found the HID characteristics.
- At 02:34:15.704 `read_hid_report_map_cb` reported `len:283, status:0`.
- At 02:34:15.759 `BTA_HH_GET_DSCP_EVT: len = 283` and
  `bta_hh_co_send_hid_info: ... wrote descriptor to fd = 187 ... result = 0`
  were logged, followed by `UHID_START` / `UHID_OPEN`.
- The kernel created `0005:045E:0B13.0001`, bound it to `hid-generic`, and
  registered `/dev/input/event8` (`XboxTZ86-b9f7`). Stock `getevent -p` showed
  no FF capability, as expected.

Conclusion: the failed handshake is in the Android Bluetooth HID Host / GATT
cache path, before UHID_CREATE and before any kernel HID driver probe. At the
time of the failure `xboxbt` was not loaded and the listener was idle on
netlink, so the `xboxbt` driver is not the cause of this handshake failure.
This single stock boot cannot mathematically rule out a boot-timing
correlation, but the listener has no Bluetooth/GATT interaction and did not
delay HID Host startup relative to the connection. The stock success after
the failed session had populated the GATT cache is consistent with the cache
explanation and with the earlier observation that one Bluetooth off/on
restored HID.

### test10 host-reboot fix and final validation

The user reported a consistent regression after installing any tested module:
when the controller was connected and the HTC host was rebooted, the
controller powered itself off at host shutdown and had to be opened manually.
With stock `hid-generic`, the controller waited for the host and reconnected
automatically. The earlier test9 checks did not cover a host reboot with
`xboxbt` already bound, so they did not catch this.

The only controller-facing difference in the driver remove path was
`xboxbt_send_ff()`: it sent a stop HID report even when both motor strengths
were zero. Test10 changes only that path:

- If `strong` or `weak` is non-zero, `xboxbt_remove()` still cancels pending
  work and sends the normal stop report.
- If both strengths are already zero, it sends no output report.
- The idle `hid_info` line reports `remove: send stop report=0` for
  diagnostics.
- The listener, automatic loading/rebinding, module startup, and all other
  driver behavior are unchanged from test9.

Validation on 2026-12-28:

- Test10 was installed over test9 and the Hub was rebooted. The shutdown
  before that boot still used test9, whose idle remove report caused the
  controller to power off; the user manually opened the controller.
- At 03:00:24 the listener received the HID bind event and loaded/bound
  test10. At this point the actual loaded driver was the test10 build.
- A second host reboot then ran with test10 already bound. The listener
  started at 03:01:27. The controller reconnected automatically at 03:01:34
  without the user touching it, HID Host completed the handshake, and the
  listener loaded/bound test10 at 03:01:36.
- The controller stayed online through 03:02+ with
  `0005:045E:0B13.0001 -> xboxbt` and the input node `/dev/input/event8`
  exposing `FF (0015)` including `FF_RUMBLE` (`0x50`).
- At 03:03 an unaugmented one-second maximum test
  (`ff_rumble_test /dev/input/event8 65535 65535 1000`) returned 0. The user
  confirmed the controller actually vibrated. No `failed to send rumble
  report` or new `xboxbt` error appeared, and the controller stayed connected.

The controlled difference between the two reboots was the driver active at
shutdown: test9 (idle stop report sent) versus test10 (idle stop report
skipped). The stock-equivalent auto-reconnect behavior returned with test10.
The idle HID stop report during driver removal is therefore the trigger for
the controller's self-shutdown at host reboot. The earlier GATT
empty-cache-search issue remains an independent Android Bluetooth stack
limitation; it did not occur in the final validated test10 boots.

## Build result

- Current driver (v1.3-test10): `xboxbt.ko` (AArch64, 351,608 bytes, unstripped)
- Current driver SHA-256: `b676d2a9f78ab347aa4292f157cab959724516afc5a2e7b5303bd1f9501c61d3`
- Previous test9 driver: 351,360 bytes, SHA-256
  `12cde042841f31fe5959f937ee428c9bdc9fa22f2330883ff3eb32b01f099c67`
- `vermagic`: `4.14.83-perf-gd2779062ad3c SMP preempt mod_unload modversions aarch64`
- HID alias: `hid:b0005g*v0000045Ep00000B13`
- License: GPL
- `module_layout` CRC in module: `0x2b0e1c8b` (matches this kernel build)
- Magisk test ZIP (v1.3-test10, current verified fix): `../modules/xbox_bt_ff_htc-v1.3-test10.zip`
- ZIP SHA-256: `6e9abd8bc82e8b5297e49597b5180cb5e9bd99d85045f701ffb1134ef4dcfd8a`
- Package changes in test10: only the driver idle-remove stop-report condition
  changed, plus version/README text. The validated native uevent listener,
  `service.sh`, `customize.sh`, and permissions are identical to test9.
- Superseded v1.3-test9 automatic and manual packages were moved to
  `../backups/xbox-rumble-v1.3-test9-superseded/`; they contain the old
  driver that reproduces the host-reboot controller self-shutdown.
- Direct FF test binary: `tools/ff_rumble_test` (static AArch64)
- Test binary SHA-256: `44bde31b0a0e6c8e9dce6d2fd7bc984ae9984ee8788a12bc6ccec46f4f5c6768`

At the last check (03:03:56 on 2026-12-28), `xbox_bt_ff_htc` v1.3-test10 is
installed and active. The listener is running, `xboxbt` is loaded and bound to
`0005:045E:0B13.0001`, the controller is connected since 03:01:34, and
`/dev/input/event8` exposes FF including `FF_RUMBLE`. The one-second maximum
rumble test was confirmed by the user. The earlier test9 packages are
archived. `/data/local/tmp/xboxbt.ko` is still the older production v1.3
binary (SHA-256
`12cde042841f31fe5959f937ee428c9bdc9fa22f2330883ff3eb32b01f099c67`);
the active module loads its own test10 `xboxbt.ko` from the module directory.
`/data/local/tmp/ff_rumble_test` and `/data/local/tmp/xboxbt-diag.ko` are
present. The emulator game test still lacks legal PS2 BIOS and game files.

Both the diagnostic and production v1.3 binaries passed direct load, bind, FF
visibility, unload-without-vibration, and controller restoration tests. The
production build also passed a user-confirmed one-second vibration and a
3.5-minute stability observation while left loaded. The installed v1.3-test6
module auto-loaded in the first test boot with `insmod attempt=1 rc=0`; the
test8 polling path was never installed; the test9 native event-listener path
started and stayed idle as designed, but its driver-load/rebind branch could
not run during the failed GATT-cache boots. Test10 was subsequently installed,
automatically loaded and bound, survived a host reboot with automatic
reconnection, exposed FF, and passed a user-confirmed one-second vibration
test.
