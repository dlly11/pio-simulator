#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Record one reference-firmware boot from a POSIX UART at 115200 8N1."""
import argparse
import os
from pathlib import Path
import select
import subprocess
import sys
import termios
import time
import tty

MAX_CAPTURE = 16384


def record(fd, timeout):
    tty.setraw(fd)
    attr = termios.tcgetattr(fd)
    # Raw mode selects eight data bits and no parity, but preserves stop bits.
    attr[2] &= ~(termios.CSTOPB | getattr(termios, "CRTSCTS", 0))
    attr[2] |= termios.CLOCAL | termios.CREAD
    attr[4] = attr[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSAFLUSH, attr)
    print("Ready. Reset the board or load the reference firmware.", flush=True)
    deadline = time.monotonic() + timeout
    data = bytearray()
    while len(data) < MAX_CAPTURE:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([fd], [], [], remaining)[0]:
            raise TimeoutError("Timed out waiting for a complete UART capture")
        chunk = os.read(fd, min(4096, MAX_CAPTURE - len(data)))
        if not chunk:
            raise OSError("UART disconnected")
        data.extend(chunk)
        start = data.find(b"# board=")
        if start < 0:
            continue
        rows = data[start:].replace(b"\r\n", b"\n")
        if b"Capture failed" in rows:
            raise ValueError("Reference firmware reported a capture failure")
        end = rows.find(b"\n# end\n")
        if end >= 0:
            return rows[:end + len(b"\n# end\n")]
    raise ValueError("Oversized or unrecognised UART capture")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="UART adapter, for example /dev/ttyUSB0")
    parser.add_argument("output", type=Path, help="New CSV file")
    parser.add_argument("--trace", default="build/tests/pio_trace", help="Host comparator")
    parser.add_argument("--timeout", type=int, default=60, help="Seconds to wait")
    args = parser.parse_args()
    if args.output.exists() or args.timeout <= 0:
        parser.error("Choose a new output path and a positive timeout")
    fd = os.open(args.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        saved = termios.tcgetattr(fd)
        try:
            capture = record(fd, args.timeout)
        finally:
            termios.tcsetattr(fd, termios.TCSANOW, saved)
    finally:
        os.close(fd)
    with args.output.open("xb") as output:
        output.write(capture)
    print(f"Saved {args.output}", flush=True)
    return subprocess.run([args.trace, "--board", args.output], check=False).returncode


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, termios.error) as error:
        sys.exit(str(error))
