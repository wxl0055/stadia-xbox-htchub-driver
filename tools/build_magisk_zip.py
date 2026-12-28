import hashlib
import os
import re
import sys
import zipfile


MODULE_ID = "stadia_xbox_htchub"
MODULE_VERSION = "v1.0.0"
VERSION_CODE = 1000

FILES = [
    ("module.prop", 0o644),
    ("customize.sh", 0o755),
    ("service.sh", 0o755),
    ("uninstall.sh", 0o755),
    ("migration_lib.sh", 0o644),
    ("stadia-htchub-uevent", 0o755),
    ("README.md", 0o644),
    ("stadia_htchub.ko", 0o644),
    ("META-INF/com/google/android/update-binary", 0o755),
    ("META-INF/com/google/android/updater-script", 0o644),
]

LEGACY_ARTIFACTS = {
    "xboxbt.ko",
    "xboxbt-uevent",
    "xboxbt_hid.c",
    "xboxbt_uevent.c",
}


def read_module_prop(src_root: str) -> None:
    path = os.path.join(src_root, "module.prop")
    values = {}
    with open(path, "r", encoding="utf-8", newline="") as handle:
        for line in handle:
            if "\r" in line:
                raise SystemExit("CRLF found in module.prop")
            line = line.rstrip("\n")
            if not line:
                continue
            if "=" not in line:
                raise SystemExit(f"invalid module.prop line: {line!r}")
            key, value = line.split("=", 1)
            values[key] = value
    expected = {
        "id": MODULE_ID,
        "version": MODULE_VERSION,
        "versionCode": str(VERSION_CODE),
    }
    for key, value in expected.items():
        if values.get(key) != value:
            raise SystemExit(
                f"module.prop {key}: expected {value!r}, got {values.get(key)!r}"
            )
    if not re.fullmatch(r"[a-zA-Z][a-zA-Z0-9._-]+", values["id"]):
        raise SystemExit("module.prop id is not a valid Magisk module id")


def main(src_root: str, out_zip: str) -> None:
    read_module_prop(src_root)

    for legacy in LEGACY_ARTIFACTS:
        path = os.path.join(src_root, legacy)
        if os.path.exists(path):
            raise SystemExit(f"legacy artifact must not be packaged: {path}")

    text_exts = (".prop", ".sh", ".md", ".txt")
    for rel, _ in FILES:
        path = os.path.join(src_root, rel)
        data = open(path, "rb").read()
        if rel.endswith(text_exts) and b"\r\n" in data:
            raise SystemExit(f"CRLF found in {rel}")
        if not data:
            raise SystemExit(f"empty file: {rel}")

    os.makedirs(os.path.dirname(os.path.abspath(out_zip)), exist_ok=True)
    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED) as zf:
        for rel, mode in FILES:
            path = os.path.join(src_root, rel)
            data = open(path, "rb").read()
            info = zipfile.ZipInfo(rel)
            info.create_system = 3
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, data)

    with zipfile.ZipFile(out_zip) as zf:
        bad = zf.testzip()
        if bad is not None:
            raise SystemExit(f"zip integrity failure: {bad}")
        names = zf.namelist()
        expected_names = [rel for rel, _ in FILES]
        if names != expected_names:
            raise SystemExit(f"unexpected zip entries: {names!r}")
        for info in zf.infolist():
            mode = (info.external_attr >> 16) & 0o777
            expected_mode = dict(FILES)[info.filename]
            if mode != expected_mode:
                raise SystemExit(
                    f"{info.filename}: expected mode {oct(expected_mode)}, got {oct(mode)}"
                )
        print(f"zip written: {out_zip}")
        print(f"size: {os.path.getsize(out_zip)}")
        print(f"sha256: {hashlib.sha256(open(out_zip, 'rb').read()).hexdigest()}")
        for info in zf.infolist():
            mode = (info.external_attr >> 16) & 0o777
            print(f"{info.filename}  size={info.file_size}  mode={oct(mode)}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(f"usage: {sys.argv[0]} <module-source-dir> <out.zip>")
    main(sys.argv[1], sys.argv[2])
