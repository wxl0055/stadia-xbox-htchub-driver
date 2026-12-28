import hashlib
import os
import sys
import zipfile


def main(src_root: str, out_zip: str) -> None:
    files = [
        ("module.prop", 0o644),
        ("customize.sh", 0o755),
        ("action.sh", 0o755),
        ("README.md", 0o644),
        ("xboxbt.ko", 0o644),
        ("ff_rumble_test", 0o755),
        ("META-INF/com/google/android/update-binary", 0o755),
        ("META-INF/com/google/android/updater-script", 0o644),
    ]
    if os.path.exists(os.path.join(src_root, "service.sh")):
        raise SystemExit("manual package must not contain service.sh")

    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED) as zf:
        for rel, mode in files:
            path = os.path.join(src_root, rel)
            data = open(path, "rb").read()
            if rel.endswith((".prop", ".sh", ".md", ".txt")) and b"\r\n" in data:
                raise SystemExit(f"CRLF found in {rel}")
            info = zipfile.ZipInfo(rel)
            info.create_system = 3
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, data)

    with zipfile.ZipFile(out_zip) as zf:
        if zf.testzip() is not None:
            raise SystemExit("zip integrity failure")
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
