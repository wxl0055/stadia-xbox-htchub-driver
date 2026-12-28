# Stadia Xbox HtcHub Driver

Version: **v1.0.0** (built and offline-verified; not yet installed on the Hub)

Bluetooth Xbox rumble support for the HTC 5G Hub:

- Device: HTC 5G Hub, Sprint hardware / Telstra ROM, Android 9 (API 28)
- Kernel: Linux `4.14.83-perf-gd2779062ad3c`
- Magisk: 31.1 (minimum 20400)
- Controller: Stadia Xbox v2.3 firmware, HID `0005:045E:0B13`
- Module: `stadia_xbox_htchub`
- Kernel module: `stadia_htchub.ko`
- HID driver: `stadia_htchub`
- Listener: `stadia-htchub-uevent`

## Status and scope

This worktree is the independent v1.0.0 development baseline derived from rc1
commit `b353e3338972097ea1a3c33af2fcccf8b5b5cc14`. It preserves:

- Report ID 3 and the verified 9-byte, always-enabled strong/weak motor report;
- Linux 4.14 `ff-memless`;
- D1/D2/D3 lifecycle and state-management fixes;
- the original test10 event-driven binding architecture;
- the raw netlink listener, startup scan, automatic rebind and original-driver
  restoration;
- a narrow match of Bluetooth `045e:0b13` only.

It does **not** add xpadneo native FF/shadow deduplication, trigger rumble,
new VID/PID values, another daemon/Supervisor, or firmware changes.

v1.0.0 adds two scoped changes:

1. Complete internal renaming to `stadia_htchub` / `stadia-htchub-uevent` and
   Magisk ID `stadia_xbox_htchub`.
2. Fail-closed listener lock handling plus a cross-version legacy lock.

The driver core (protocol, FF scheduling, D1/D2/D3 state machine, probe/remove
behavior and Bluetooth reconnect semantics) is intentionally frozen from rc1.

## Formal source layout

```text
src/
  stadia_htchub_hid.c       HID driver, Report ID 3 rumble and lifecycle fixes
  stadia_htchub_uevent.c    netlink listener with fail-closed single-instance locks
  ff-memless.c              Linux 4.14 FF helper carried inside the module
  Makefile                  obj-m := stadia_htchub.o
module/
  module.prop               Magisk identity: stadia_xbox_htchub, v1.0.0, versionCode 1000
  customize.sh              permissions + transactional migration
  service.sh                late_start migration guard + listener launch
  migration_lib.sh          shared backup/restore/guard helpers
  uninstall.sh              rollback hook; preserves backups
  stadia_htchub.ko          built driver
  stadia-htchub-uevent      built static AArch64 listener
tests/
  host-state-model/         D1/D2/D3 and probe ownership models
  listener/                 parser, lock-helper and compiled-listener-main tests
  migration/                Magisk install/uninstall and service-guard tests
  package/                  final ZIP structural/integrity tests
docs/                       v1.0.0 reports, plans and build/test evidence
```

## Listener locking and migration

The new listener acquires locks in this fixed order:

1. `/dev/xboxbt-uevent.lock` — compatibility lock for the frozen test10 listener.
2. `/dev/stadia-htchub-uevent.lock` — v1.0.0 primary single-instance lock.

Any `open()` failure or non-`EWOULDBLOCK` `flock()` failure logs the path/errno,
releases already-opened descriptors and exits 1 without any HID, sysfs or
netlink action. A held lock is an ordinary conflict: it logs
`another listener is already running; exiting` and exits 0.

Holding the compatibility lock means a legacy test10 listener and a v1.0.0
listener cannot both run, even if one is started manually. The old lock is
intentionally retained for this migration guarantee.

After both locks are held, the listener also refuses to start if the legacy
`/sys/bus/hid/drivers/xboxbt` registration is still present; it releases both
locks and exits 1 before any HID operation.

The Magisk installer backs up `xbox_bt_ff_htc`, records its original enable
state, verifies the backup by SHA-256, and only then disables the old module
for the next boot. `service.sh` also refuses to start if the old module is
still enabled, pending, or a legacy listener/driver is active. See
[the migration and rollback plan](docs/新旧版本迁移与回滚方案-v1.0.0-20261228.md)
and the package README in `module/`.

**No Hub installation, restart, listener stop, driver unload, or migration has
been executed for v1.0.0. Device deployment requires separate user
authorization.**

## Reproducible builds (Linux builder)

The verified v1.0.0 artifacts were built on
`builder@192.168.100.250` in `/srv/build/htc5g-hub-rumble`.

Driver:

```sh
cd /srv/build/htc5g-hub-rumble
. ./env.sh
make -C kernel O=/srv/build/htc5g-hub-rumble/out \
     M=/srv/build/htc5g-hub-rumble/module-v1.0.0 \
     ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" CC="$CC" modules
```

Listener:

```sh
aarch64-linux-gnu-gcc -O2 -static -s -Wall -Wextra -Werror \
  -o module/stadia-htchub-uevent src/stadia_htchub_uevent.c
```

Magisk ZIP:

```sh
python3 tools/build_magisk_zip.py module \
  dist/stadia-xbox-htchub-driver-v1.0.0.zip
```

## Offline verification

All host-side tests can be run from a Linux host with GCC, Python 3 and the
standard shell utilities:

```sh
sh tests/run_offline_tests.sh
python3 tests/package/test_zip.py \
  dist/stadia-xbox-htchub-driver-v1.0.0.zip module
```

See [TESTING.md](TESTING.md), the engineering report and evidence under
`docs/`. Host-model and host-run tests are not HTC kernel or Magisk on-device
acceptance.

## v1.0.0 documents

- [Formal engineering report](docs/正式版工程报告-v1.0.0-20261228.md)
- [Source difference report](docs/源码差异报告-v1.0.0-20261228.md)
- [Migration and rollback plan](docs/新旧版本迁移与回滚方案-v1.0.0-20261228.md)
- [Hub acceptance plan](docs/实机验收方案-v1.0.0-20261228.md)
- [v1.0.0 release notes](docs/正式版更新说明-v1.0.0-20261228.md)
- [Build and test evidence](docs/evidence/v1.0.0/offline-tests.log)

## Historical baselines

The original test10 baseline and rc1 candidate remain intact in their own
directories outside this worktree. Their Git history is preserved in this
worktree's ancestry:

- `aeb2b0e` / `baseline-v1.3-test10`
- `b353e33` / `v1.0.0-rc1`

Historical rc1 reports are retained under `docs/`; the previous broad
`Xbox蓝牙震动补丁-工程报告-20261228.md` is retained as historical evidence and
does not describe the v1.0.0 names.
