#!/usr/bin/env python3
"""Find the ESP-NOW network key in a flash dump read from one of your devices.

Last-resort recovery for a lost key (docs/FLASHING.md -> Back up your secrets).
The key is compiled into every radio device's firmware as 64 hex characters,
and the boards do not encrypt their flash, so it can be read back over USB:

    python -m esptool --chip esp32s3 --port COM4 read_flash 0x0 0x820000 dump.bin
    python tools/find_key.py dump.bin

It prints every run of exactly 64 hex characters in the dump; on these
devices that is the key. Copy it into your password manager and the local
sdkconfigs, then DELETE dump.bin: it holds every secret the device knows.
Standard library only.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    data = Path(sys.argv[1]).read_bytes()
    found = []
    for m in re.finditer(rb"(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])", data):
        value = m.group(0).decode()
        if value not in found:
            found.append(value)
    if not found:
        sys.exit("No 64-hex key in this dump. Was it read from a radio device (gateway, hub, "
                 "valve node, bedroom_remote), and does the dump cover its app partition?")
    for value in found:
        print(value)
    if len(found) > 1:
        print(f"({len(found)} candidates: the network key is the one that is the same in "
              "dumps from two different devices)", file=sys.stderr)
    print("Delete the dump file now: it contains every secret on that device.", file=sys.stderr)


if __name__ == "__main__":
    main()
