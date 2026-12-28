# Stadia Xbox HtcHub Driver

Magisk module display name: **Stadia Xbox HtcHub Driver**

Candidate version: **v1.0.0-rc1** (`versionCode=100`)

Target: HTC 5G Hub, Android 9 (API 28), kernel `4.14.83-perf-gd2779062ad3c`

> **Candidate status: offline verification only.**
> This package has been built and checked on the build host but has **not**
> been installed, loaded, or tested on a Hub. It is not a stable release. Do
> not install it without a separate explicit device-test authorization.

The historical validated baseline remains **v1.3-test10**. Its complete
source, binaries, Magisk ZIP, configuration, and logs were frozen under
`HTC5G-Hub/backups/xbox-rumble-v1.3-test10-frozen-20261228/` and its
`.zip`/`.tar.gz` archives. The original Magisk ZIP SHA-256 is
`6e9abd8bc82e8b5297e49597b5180cb5e9bd99d85045f701ffb1134ef4dcfd8a`.

Internal identifiers intentionally remain unchanged:

- Linux HID driver name: `xboxbt`
- Magisk module ID: `xbox_bt_ff_htc`
- sysfs driver directory: `/sys/bus/hid/drivers/xboxbt`
- HID match: `045e:0b13` only

The display name changed for this candidate; no driver registration name,
sysfs path, or module ID was renamed.

## What is in v1.0.0-rc1

This candidate changes the **kernel driver lifecycle and rumble state
management** only. It does not include the separate listener/supervisor
reliability proposal.

- `xboxbt.ko`: candidate driver, built from `src/xboxbt_hid.c` with the
  unchanged `src/ff-memless.c`.
- `xboxbt-uevent`: the unchanged v1.3-test10 static AArch64 listener binary.
- `service.sh`: unchanged event-driven Magisk late_start launcher.
- `customize.sh`: unchanged installer permission handling.
- `META-INF/...`: Magisk installer metadata.

SHA-256 of this candidate's `xboxbt.ko`:
`ecbcca2f2efe560d83d93d7a8b575ecf6d4044b081b885bc4324271ff4f18264`.

The candidate's verified source and binary are from the independent Git
worktree `stadia-xbox-htchub-driver-rc1` (branch `candidate/v1.0.0-rc1`,
baseline tag `baseline-v1.3-test10`). The legacy `module_manual/` directory
and old `diagnostics/` artifacts are retained for history only; they are not
used to build or package this candidate.

## Driver behavior in this candidate

The driver still binds only Bluetooth HID `045e:0b13`, registers
`EV_FF` / `FF_RUMBLE`, and sends the same nine-byte, report-ID-`0x03`
Bluetooth Xbox rumble report:

`[report_id=3, enable, lt, rt, strong, weak, duration, start_delay, loop]`

Protocol fields, strong/weak offsets, enable bits, 0..100 scaling,
`duration/start_delay/loop_count = 0xff/0/0xff`, input key/joystick behavior,
and the FF helper are unchanged.

State semantics:

- `requested_strong/weak`: latest FF request, not proof of output.
- `host_last_submitted_strong/weak`: last report accepted by the HID core;
  this is **not** a controller acknowledgement or proof that the motor ran.
- `output_may_be_active`: conservative state; a failed nonzero attempt keeps
  it true until a zero report is successfully submitted.
- `dirty`: a newer request is waiting to be coalesced by the worker.
- `stopping`: teardown gate; no new work after it is set.

Changes:

1. **D1**: remove no longer decides whether to send a stop report solely from
   the already-zero request. It waits for the worker to stop and checks the
   conservative output state plus the last host-submitted report. A pending
   zero request canceled by remove therefore still leads to a stop report.
2. **D3**: worker and FF callback use the same spinlock for all shared state;
   the HID output call is outside the spinlock.
3. **D2**: if `hid_hw_start()` fails after `xboxbt_input_configured()` has
   taken its extra input reference and created FF, a probe-only cleanup
   cancels work, destroys FF, and drops that reference. It does not repeat
   the HID core's already-performed unwind.
4. **Idle behavior preserved**: a truly idle driver still sends no extra stop
   report during remove. Active rumble still gets a normal stop report.

The worker is a single work item; consecutive requests may be coalesced to
the latest request without losing the final value.

## Offline verification available for this candidate

The candidate worktree contains `docs/evidence/` with build, syntax, symbol,
CRC, ZIP, and host-model logs. In summary:

- Clang 6.0.2 build with the HTC 4.14.83 kernel configuration succeeded.
- `xboxbt.ko` vermagic: `4.14.83-perf-gd2779062ad3c SMP preempt mod_unload
  modversions aarch64`.
- Undefined symbols and all 37 `__versions` CRCs match the test10 baseline
  and `out/Module.symvers`.
- Host state-model tests: 13/13; probe ownership model tests: 9/9; sanitizer
  runs passed for the host models.
- No production load, Magisk installation, device interaction, or vibration
  was performed in this stage.

See the candidate engineering report in the worktree `docs/` directory for
the complete evidence, limitations, and rollback procedure.

## Installation and validation status

**Do not install this candidate yet.** The current stage explicitly forbids
installing, unloading, loading, rebinding, vibrating, or rebooting the Hub.
After a separate authorization, the candidate should be installed only in a
controlled test with the frozen v1.3-test10 package available as the rollback
target. A successful build is not device acceptance and this candidate must
not be labeled stable (`v1.0.0`) until the authorized device validation is
complete.
