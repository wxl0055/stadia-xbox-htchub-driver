# Host-only state machine and ownership models

These files are sandboxed verification models, not kernel code. They do not
compile or execute `src/stadia_htchub_hid.c`, and they do not test real workqueues,
HID transport, input teardown, or Bluetooth.

- `model/xb_model.c` models requested / host-submitted / output-may-be-active /
  dirty / stopping state with a pthread worker and a fake fail-able transport.
  Its `host_last_*` fields correspond to the candidate driver's
  `host_last_submitted_*` fields.
- `tests/test_xb_model.c`: 13 state/race/coalescing tests.
- `tests/test_probe_cleanup.c`: 9 resource-ownership model tests, including a
  deliberately leak-asserting model of the old probe path.
- `tests/run_host_tests.sh`: compile and run entry point. Set `SANITIZE=1` for
  ASan+UBSan and ThreadSanitizer model runs.

The complete candidate results and limitations are in `docs/evidence/` and the
candidate engineering report. Model success is not device acceptance.
