#!/usr/bin/env python3
"""Host-only structural verification of the v1.0.0 Magisk ZIP."""

import hashlib
import os
import sys
import tempfile
import zipfile
from pathlib import Path


EXPECTED = {
    "module.prop": 0o644,
    "customize.sh": 0o755,
    "service.sh": 0o755,
    "uninstall.sh": 0o755,
    "migration_lib.sh": 0o644,
    "stadia-htchub-uevent": 0o755,
    "README.md": 0o644,
    "stadia_htchub.ko": 0o644,
    "META-INF/com/google/android/update-binary": 0o755,
    "META-INF/com/google/android/updater-script": 0o644,
}

LEGACY_NAMES = {"xboxbt.ko", "xboxbt-uevent", "xboxbt_hid.c", "xboxbt_uevent.c"}


def fail(message: str) -> None:
    raise SystemExit(f"FAIL: {message}")


def parse_prop(data: bytes) -> dict[str, str]:
    values: dict[str, str] = {}
    for raw in data.decode("utf-8").splitlines():
        if not raw:
            continue
        if "=" not in raw:
            fail(f"invalid module.prop line: {raw!r}")
        key, value = raw.split("=", 1)
        values[key] = value
    return values


def main() -> int:
    if len(sys.argv) != 3:
        fail("usage: test_zip.py <zip> <module-source-dir>")
    zip_path = Path(sys.argv[1])
    module_src = Path(sys.argv[2])
    if not zip_path.is_file():
        fail(f"missing ZIP: {zip_path}")

    with zipfile.ZipFile(zip_path) as zf:
        bad = zf.testzip()
        if bad is not None:
            fail(f"ZIP CRC failure: {bad}")
        names = zf.namelist()
        if set(names) != set(EXPECTED):
            fail(f"unexpected entry set: {names!r}")
        if len(names) != len(set(names)):
            fail("duplicate ZIP entries")

        for info in zf.infolist():
            mode = (info.external_attr >> 16) & 0o777
            if mode != EXPECTED[info.filename]:
                fail(
                    f"{info.filename}: mode {oct(mode)} != {oct(EXPECTED[info.filename])}"
                )
            if os.path.basename(info.filename) in LEGACY_NAMES:
                fail(f"legacy artifact in ZIP: {info.filename}")
            data = zf.read(info.filename)
            if not data:
                fail(f"empty ZIP entry: {info.filename}")
            source = (module_src / info.filename).read_bytes()
            if data != source:
                fail(f"ZIP entry differs from worktree: {info.filename}")
            if info.filename.endswith((".sh", ".prop", ".md", ".txt")):
                if b"\r\n" in data:
                    fail(f"CRLF in text entry: {info.filename}")
            if info.filename in {"stadia_htchub.ko", "stadia-htchub-uevent"}:
                if not data.startswith(b"\x7fELF"):
                    fail(f"not an ELF file: {info.filename}")

        prop = parse_prop(zf.read("module.prop"))
        expected_prop = {
            "id": "stadia_xbox_htchub",
            "name": "Stadia Xbox HtcHub Driver",
            "version": "v1.0.0",
            "versionCode": "1000",
        }
        for key, value in expected_prop.items():
            if prop.get(key) != value:
                fail(f"module.prop {key}: {prop.get(key)!r} != {value!r}")
        for required in ("customize.sh", "service.sh", "uninstall.sh", "migration_lib.sh"):
            if required not in names:
                fail(f"missing migration hook: {required}")

        with tempfile.TemporaryDirectory(prefix="stadia-zip-test-") as temp:
            zf.extractall(temp)
            if Path(temp, "stadia_htchub.ko").read_bytes()[:4] != b"\x7fELF":
                fail("extracted driver is not ELF")

    digest = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    print(f"ZIP structure/integrity PASS: {zip_path}")
    print(f"size: {zip_path.stat().st_size}")
    print(f"sha256: {digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
