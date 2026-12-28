#!/usr/bin/env python3
"""Verify the built v1.0.0 module against the HTC kernel and rc1 baseline."""

import re
import subprocess
import sys
from pathlib import Path


def fail(message: str) -> None:
    raise SystemExit(f"FAIL: {message}")


def modinfo(ko: Path) -> dict[str, str]:
    text = subprocess.check_output(["readelf", "-p", ".modinfo", str(ko)], text=True)
    result: dict[str, str] = {}
    for line in text.splitlines():
        value = re.sub(r"^\s*\[\s*[0-9a-f]+\]\s*", "", line).strip()
        if "=" in value and " " not in value.split("=", 1)[0]:
            key, data = value.split("=", 1)
            result[key] = data
    return result


def undefined_symbols(ko: Path) -> set[str]:
    text = subprocess.check_output(["nm", "-u", str(ko)], text=True)
    return {
        match.group(1)
        for line in text.splitlines()
        if (match := re.match(r"^\s*U\s+(\S+)\s*$", line))
    }


def crc_table(mod_c: Path) -> dict[str, int]:
    text = mod_c.read_text(encoding="utf-8")
    return {
        match.group(2): int(match.group(1), 16)
        for match in re.finditer(
            r"\{\s*(0x[0-9a-fA-F]+),\s*__VMLINUX_SYMBOL_STR\((\w+)\)\s*\}",
            text,
        )
    }


def kernel_symvers(path: Path) -> dict[str, int]:
    result: dict[str, int] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[0].startswith("0x"):
            result[fields[1]] = int(fields[0], 16)
    return result


def main() -> int:
    if len(sys.argv) != 6:
        fail(
            "usage: verify_kernel_module.py <new.ko> <rc1.ko> "
            "<new.mod.c> <rc1.mod.c> <Module.symvers>"
        )
    new_ko, rc1_ko, new_mod_c, rc1_mod_c, symvers_path = map(Path, sys.argv[1:])
    info = modinfo(new_ko)
    expected_info = {
        "name": "stadia_htchub",
        "depends": "",
        "alias": "hid:b0005g*v0000045Ep00000B13",
        "vermagic": "4.14.83-perf-gd2779062ad3c SMP preempt mod_unload modversions aarch64",
        "license": "GPL",
    }
    for key, value in expected_info.items():
        if info.get(key) != value:
            fail(f"modinfo {key}: {info.get(key)!r} != {value!r}")

    new_undef = undefined_symbols(new_ko)
    rc1_undef = undefined_symbols(rc1_ko)
    if new_undef != rc1_undef:
        fail(
            f"undefined symbols changed: added={sorted(new_undef - rc1_undef)}, "
            f"removed={sorted(rc1_undef - new_undef)}"
        )

    new_crc = crc_table(new_mod_c)
    rc1_crc = crc_table(rc1_mod_c)
    if new_crc != rc1_crc:
        fail(
            f"CRC table changed: added={sorted(set(new_crc) - set(rc1_crc))}, "
            f"removed={sorted(set(rc1_crc) - set(new_crc))}, "
            f"changed={sorted(k for k in new_crc.keys() & rc1_crc.keys() if new_crc[k] != rc1_crc[k])}"
        )
    symvers = kernel_symvers(symvers_path)
    mismatches = sorted(
        (symbol, hex(crc), hex(symvers[symbol]))
        for symbol, crc in new_crc.items()
        if symbol in symvers and symvers[symbol] != crc
    )
    missing = sorted(symbol for symbol in new_crc if symbol not in symvers)
    if mismatches or missing:
        fail(f"Module.symvers mismatch: missing={missing}, mismatches={mismatches}")

    print(f"new module: {new_ko}")
    print(f"name={info['name']} depends={info['depends']!r} alias={info['alias']}")
    print(f"vermagic={info['vermagic']}")
    print(
        f"undefined_symbols={len(new_undef)} rc1={len(rc1_undef)} "
        f"diff=0; versions={len(new_crc)} rc1={len(rc1_crc)} diff=0; "
        "all_crcs_match_Module.symvers=True"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
