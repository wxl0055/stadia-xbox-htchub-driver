# v1.3 diagnostic build

`xboxbt-v1.3-diag.ko` is the v1.3-test4 driver with four informational log
messages around `hid_register_driver()` and `hid_unregister_driver()`. It is
built with `-DXBOXBT_DIAG`; the normal `module_hid_driver()` path is excluded
in this build. It does not contain a Magisk installer and must not be installed
as an auto-load module.

- Module name: `xboxbt`
- SHA-256: `20247d1624a212d0174c745188796e6ab37bc390ddb5b41c8b69a0dfbca34c4b`
- Size: see `Get-FileHash` or the build host artifact
- Intended use: a single manual `insmod` after user approval, followed by
  `dmesg` inspection. Do not bind the controller, vibrate, or install it as a
  Magisk module during this diagnostic step.

Build host directory: `/srv/build/htc5g-hub-rumble/module-diag/`.

To rebuild, copy `../src/xboxbt_hid.c`, `../src/ff-memless.c`, and this
directory's `Makefile` to the build host directory, then run the normal external
module build with `M=/srv/build/htc5g-hub-rumble/module-diag`. The Makefile adds
`ccflags-y += -DXBOXBT_DIAG`.

The current `../src/xboxbt_hid.c` is the source for this build; the normal
v1.3-test4 packages were built before the diagnostic `#ifdef` was added and
contain the same functional driver code.
