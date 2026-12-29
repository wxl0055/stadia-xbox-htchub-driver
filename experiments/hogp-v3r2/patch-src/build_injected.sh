#!/usr/bin/env bash
# Offline builder for the injected HTC recovery layer and patched library copy.
# All paths below are on the builder host used for this investigation.
set -euo pipefail

W="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$W/patch-src"
LOG="$W/logs"
TOOL="${HOGP_TOOLCHAIN:?Set HOGP_TOOLCHAIN to the NDK bin directory}"

mkdir -p "$LOG" "$W/work"

"$TOOL/clang" --target=aarch64-linux-android28 -O2 -ffreestanding \
  -fno-builtin -fno-stack-protector -fno-pic -fno-pie \
  -fno-asynchronous-unwind-tables -fno-unwind-tables \
  -DHOGP_TARGET_BYTES="${HOGP_TARGET_BYTES:-0x02,0x00,0x00,0x00,0x00,0x01}" \
  -c "$SRC/recovery.c" -o "$SRC/recovery.o" >"$LOG/recovery-c.log" 2>&1

"$TOOL/clang" --target=aarch64-linux-android28 \
  -c "$SRC/hooks.S" -o "$SRC/hooks.o" >"$LOG/hooks-s.log" 2>&1

"$TOOL/ld.lld" -T "$SRC/link.ld" --no-undefined -z noexecstack \
  -o "$SRC/recovery.elf" "$SRC/recovery.o" "$SRC/hooks.o" >"$LOG/recovery-ld.log" 2>&1

"$TOOL/llvm-objcopy" -O binary "$SRC/recovery.elf" "$SRC/recovery.bin"
python3 "$SRC/apply_patch.py" >"$LOG/apply-patch.log" 2>&1

echo "BUILD_APPLY_OK"
cat "$LOG/apply-patch.log"
