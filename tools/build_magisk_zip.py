import hashlib
import os
import sys
import zipfile


def main(src_root: str, out_zip: str) -> None:
    files = [
        ("module.prop", 0o644),
        ("customize.sh", 0o755),
        ("service.sh", 0o755),
        ("xboxbt-uevent", 0o755),
        ("README.md", 0o644),
        ("xboxbt.ko", 0o644),
        ("META-INF/com/google/android/update-binary", 0o755),
        ("META-INF/com/google/android/updater-script", 0o644),
    ]
    text_exts = (".prop", ".sh", ".md", ".txt")
    for rel, _ in files:
        path = os.path.join(src_root, rel)
        data = open(path, "rb").read()
        if rel.endswith(text_exts) and b"\r\n" in data:
            raise SystemExit(f"CRLF found in {rel}")
        if not data:
            raise SystemExit(f"empty file: {rel}")

    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED) as zf:
        for rel, mode in files:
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
