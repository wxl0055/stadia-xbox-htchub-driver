# Stadia Xbox HtcHub Driver v1.0.0 Testing

**v1.0.0 is offline-verified only. No installation, restart, migration, listener
stop, driver unload, or physical rumble test has been performed on the Hub for
this version.**

## 1. Offline test entry point

Run on the Linux builder:

```sh
cd /srv/build/htc5g-hub-rumble/v1.0.0-dev
sh tests/run_offline_tests.sh
```

This runs:

- **Driver host model** (`tests/host-state-model`): 13 state-machine tests,
  9 probe-ownership tests, ASan+UBSan, and model TSan (when `SANITIZE=1`).
- **Listener tests** (`tests/listener`): parser/event-filter cases; C lock tests
  for acquisition, contention, `open()` failure, `ENOLCK`/`EIO`, FD closure,
  normal exit and SIGKILL release; a link-wrapped and path-overridden host build
  of the actual listener main to test primary/legacy contention, fail-closed
  errors, ordering, and release after post-lock errors.
- **Migration tests** (`tests/migration`): fresh install, legacy backup/disable,
  repeat install, uninstall restore, missing-legacy restore, pre-disabled
  preservation, pending/update/remove preflight aborts, failure before disable
  and safe retry, backup retention, and service guard decisions.

Then validate the built package:

```sh
python3 tests/package/test_zip.py \
  dist/stadia-xbox-htchub-driver-v1.0.0.zip module
```

The tests redirect `/data/adb` and `/proc` dependencies to temporary roots.
They do not mount, load kernel modules, call HID/sysfs, or access a device.

## 2. Build verification

The v1.0.0 driver build is checked for:

- ELF AArch64 relocatable module;
- `vermagic=4.14.83-perf-gd2779062ad3c SMP preempt mod_unload modversions aarch64`;
- module name `stadia_htchub`, empty depends, alias
  `hid:b0005g*v0000045Ep00000B13`;
- the same 36 undefined symbols and the same 37 `__versions` CRC entries as
  rc1 (all checked against HTC `out/Module.symvers`);
- no new unresolved symbol or CRC.

The listener is checked as a static stripped AArch64 ELF, with no dynamic
interpreter. `strings` exposes both the new primary lock and the intentional
legacy compatibility lock, and the new driver sysfs path.

Evidence is stored under `docs/evidence/` and summarized in the engineering
report.

## 3. Offline acceptance currently covered

| Area | Offline coverage | Device status |
|---|---|---|
| Driver protocol | Source diff vs rc1; protocol text unchanged; module compiled with identical symbol set | NOT RE-RUN for v1.0.0 on Hub |
| D1/D2/D3 | 13/13 + 9/9 models; ASan/UBSan/TSan; rc1 real baseline remains the functional reference | New binary not installed |
| Listener lock fail-open | actual compiled listener main + C unit tests | New binary not installed |
| Listener parser/startup/binding logic | parser tests; code only renamed except lock path/error handling | New binary not installed |
| Magisk structure | ZIP item set/modes/integrity/byte equality | Not installed |
| Migration | host simulation of Magisk scripts and backup/restore | Not executed on device |
| Service startup guard | host shell simulation of real service and fake BusyBox | Not executed on Magisk |

## 4. Device acceptance plan (requires separate authorization)

The full step-by-step plan, safety conditions, rollback triggers and evidence
requirements are in
[the device acceptance plan](docs/实机验收方案-v1.0.0-20261228.md).

The plan preserves the fact that **dual-motor independent vibration was
already physically verified on rc1**. For v1.0.0 the physical tests must be
rerun with the new binary, not recorded as "never verified before". ARMSX2
separate dual-channel intensity remains an independent acceptance item.

Do not mark any `NOT RUN` device item as passed. Do not install this package
until the user authorizes a specific deployment and rollback window.
