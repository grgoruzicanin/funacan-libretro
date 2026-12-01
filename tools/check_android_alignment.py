#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify that every ELF LOAD segment supports 16 KiB Android pages."""

import argparse
import os
import subprocess

PAGE_SIZE = 16384


def check(readelf, library):
    headers = subprocess.check_output(
        [readelf, "-lW", library], text=True, env={**os.environ, "LC_ALL": "C"}
    )
    count = 0
    for line in headers.splitlines():
        fields = line.split()
        if not fields or fields[0] != "LOAD":
            continue
        count += 1
        offset, address = (int(field, 16) for field in fields[1:3])
        alignment = int(fields[-1], 16)
        if alignment < PAGE_SIZE or alignment & (alignment - 1):
            raise ValueError(
                f"{library}: LOAD #{count} alignment is {alignment:#x}; "
                "expected a power of two of at least 0x4000"
            )
        if (address - offset) % PAGE_SIZE:
            raise ValueError(f"{library}: LOAD #{count} virtual address and offset differ modulo 16 KiB")
    if not count:
        raise ValueError(f"{library}: no ELF LOAD segments found")
    print(f"{library}: all {count} ELF LOAD segments support 16 KiB pages")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--readelf", default="readelf", help="GNU readelf or NDK llvm-readelf")
    parser.add_argument("libraries", nargs="+", help="64-bit Android shared libraries to check")
    args = parser.parse_args()
    try:
        for library in args.libraries:
            check(args.readelf, library)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"error: {exc}\n")


if __name__ == "__main__":
    main()
