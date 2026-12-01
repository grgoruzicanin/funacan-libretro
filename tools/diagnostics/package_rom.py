#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package an assembled Super A'Can diagnostic using a local retail dump."""
import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("program", type=Path, help="68000 binary assembled at address zero")
    parser.add_argument("donor", type=Path, help="legally obtained retail ROM")
    parser.add_argument("output", type=Path, help="new local-only diagnostic ROM")
    parser.add_argument("--word-swapped", action="store_true",
                        help="the donor dump has bytes reversed within each word")
    a = parser.parse_args()
    code = a.program.read_bytes()
    start, end = 0x2000, 0x4600
    if not 0x400 < len(code) <= start or len(code) % 2:
        parser.error("program must include vectors and fit below $2000")
    with a.donor.open("rb") as f:
        f.seek(start)
        boot = bytearray(f.read(end - start))
    if len(boot) != end - start:
        parser.error("donor is too short")
    if a.word_swapped:
        boot[::2], boot[1::2] = boot[1::2], boot[::2]
    # The retail IPL compares the first 128 bytes, then checks 20 blocks
    # of 15 groups of 16 words. Nothing from the donor enters the source tree.
    with a.output.open("xb") as f:
        f.write(code)
        f.write(b"\xff" * (start - len(code)))
        f.write(boot)
        f.write(b"\xff" * (0x80000 - end))


if __name__ == "__main__":
    main()
