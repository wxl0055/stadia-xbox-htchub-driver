#!/usr/bin/env python3
"""Try a non-blocking exclusive flock; exit 0 if free, 1 if busy."""

import fcntl
import os
import sys


def main() -> int:
    if len(sys.argv) != 2:
        return 2
    fd = os.open(sys.argv[1], os.O_RDWR | os.O_CREAT, 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return 1
    finally:
        os.close(fd)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
