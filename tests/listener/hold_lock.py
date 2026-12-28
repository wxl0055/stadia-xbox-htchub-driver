#!/usr/bin/env python3
"""Hold an exclusive flock and signal readiness; used only by host tests."""

import fcntl
import os
import signal
import sys
import time


def main() -> int:
    if len(sys.argv) != 3:
        return 2
    path, ready = sys.argv[1], sys.argv[2]
    fd = os.open(path, os.O_RDWR | os.O_CREAT, 0o600)
    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    try:
        with open(ready, "w", encoding="ascii") as handle:
            handle.write("ready\n")
    except OSError:
        return 3
    while True:
        time.sleep(60)


if __name__ == "__main__":
    raise SystemExit(main())
