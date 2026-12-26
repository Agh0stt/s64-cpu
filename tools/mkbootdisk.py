#!/usr/bin/env python3
"""Create a raw S64 boot disk with a flat first-stage bootloader at LBA 0.

The firmware reads all 56 sectors covering RAM 0x1000-0x7FFF, so the
payload is padded to that reserved bootloader region before writing.
"""
import argparse
from pathlib import Path

BOOT_BASE = 0x1000
BOOT_LIMIT = 0x8000
SECTOR_SIZE = 512
BOOT_REGION_SIZE = BOOT_LIMIT - BOOT_BASE


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bootloader", type=Path, help="flat S64 bootloader binary")
    parser.add_argument("image", type=Path, help="raw disk image to create")
    args = parser.parse_args()

    payload = args.bootloader.read_bytes()
    if not payload:
        parser.error("bootloader binary is empty")
    if len(payload) > BOOT_REGION_SIZE:
        parser.error(f"bootloader is {len(payload)} bytes; maximum is {BOOT_REGION_SIZE}")

    padded_size = ((len(payload) + SECTOR_SIZE - 1) // SECTOR_SIZE) * SECTOR_SIZE
    image = bytearray(max(BOOT_REGION_SIZE, padded_size))
    image[:len(payload)] = payload
    args.image.write_bytes(image)
    print(f"wrote {args.image}: {len(payload)} bootloader bytes, {len(image)} disk bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
