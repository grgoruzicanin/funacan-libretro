#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Convert SingleStepTests/65x02 JSON files into the compact stream read by
# m6502_verify.  Usage: 65x02_to_bin.py JSON_DIR OUT.bin OPCODE...
#
# The binary layout is deliberately simple:
#   '6' '5' 'T' '1'  u32 tests
#   per test: u8 opcode, u16 pc, u8 s, u8 a, u8 x, u8 y, u8 p,
#             u16 n_init, (u16 addr, u8 val)*,
#             u16 pc, u8 s, u8 a, u8 x, u8 y, u8 p,
#             u16 n_final, (u16 addr, u8 val)*,
#             u16 n_cycles, (u16 addr, u8 val, u8 write)*
#
# The output is written to a temporary file and renamed only after the header
# count and every record have been written.  Empty JSON files (WAI/STP are
# empty in the published corpus) are skipped with a message; passing only
# empty files produces a valid header with count zero, which the verifier
# rejects as a zero-test stream.
import hashlib
import json
import os
import struct
import sys
import tempfile


class ConvertError(Exception):
    pass


def check_byte(value, what):
    if not isinstance(value, int) or value < 0 or value > 0xFF:
        raise ConvertError(f"{what} is not an 8-bit value: {value!r}")
    return value


def check_word(value, what):
    if not isinstance(value, int) or value < 0 or value > 0xFFFF:
        raise ConvertError(f"{what} is not a 16-bit value: {value!r}")
    return value


def parse_ram(entries, what):
    if not isinstance(entries, list):
        raise ConvertError(f"{what}: ram list missing")
    if len(entries) > 0xFFFF:
        raise ConvertError(f"{what}: too many RAM entries")
    out = []
    for entry in entries:
        if (not isinstance(entry, (list, tuple)) or len(entry) != 2):
            raise ConvertError(f"{what}: malformed RAM entry {entry!r}")
        addr = check_word(entry[0], f"{what} address")
        value = check_byte(entry[1], f"{what} value")
        out.append((addr, value))
    return out


def parse_cycles(entries, what):
    if not isinstance(entries, list):
        raise ConvertError(f"{what}: cycle list missing")
    if len(entries) > 0xFFFF:
        raise ConvertError(f"{what}: too many cycle entries")
    out = []
    for entry in entries:
        if (not isinstance(entry, (list, tuple)) or len(entry) != 3):
            raise ConvertError(f"{what}: malformed cycle entry {entry!r}")
        addr = check_word(entry[0], f"{what} cycle address")
        value = check_byte(entry[1], f"{what} cycle value")
        kind = entry[2]
        if kind not in ("read", "write"):
            raise ConvertError(f"{what}: unsupported cycle kind {kind!r}")
        out.append((addr, value, 1 if kind == "write" else 0))
    return out


def convert(source, out_path, opcodes):
    if not os.path.isdir(source):
        raise ConvertError(f"source directory not found: {source}")
    out_dir = os.path.dirname(os.path.abspath(out_path)) or "."
    os.makedirs(out_dir, exist_ok=True)
    fd, tmp_path = tempfile.mkstemp(prefix=".65x02-", dir=out_dir)
    total = 0
    try:
        with os.fdopen(fd, "wb") as out:
            out.write(b"65T1")
            out.write(struct.pack("<I", 0))
            for oparg in opcodes:
                try:
                    opcode = int(oparg, 16)
                except ValueError as exc:
                    raise ConvertError(f"invalid opcode {oparg!r}") from exc
                if opcode < 0 or opcode > 0xFF:
                    raise ConvertError(f"opcode out of range: {oparg}")
                path = os.path.join(source, f"{opcode:02x}.json")
                if not os.path.isfile(path):
                    raise ConvertError(f"missing {path}")
                if os.path.getsize(path) == 0:
                    print(f"skipping empty {path}", file=sys.stderr)
                    continue
                try:
                    with open(path, "r", encoding="utf-8") as f:
                        tests = json.load(f)
                except (OSError, json.JSONDecodeError) as exc:
                    raise ConvertError(f"cannot read {path}: {exc}") from exc
                if not isinstance(tests, list):
                    raise ConvertError(f"{path}: top-level JSON is not a list")
                if len(tests) > 0xFFFFFFFF:
                    raise ConvertError(f"{path}: too many tests")
                for index, test in enumerate(tests):
                    what = f"{path} test {index}"
                    if not isinstance(test, dict):
                        raise ConvertError(f"{what}: not an object")
                    initial = test.get("initial")
                    final = test.get("final")
                    cycles = test.get("cycles")
                    if not isinstance(initial, dict) or not isinstance(final, dict):
                        raise ConvertError(f"{what}: missing initial/final state")
                    i_ram = parse_ram(initial.get("ram"), f"{what} initial")
                    f_ram = parse_ram(final.get("ram"), f"{what} final")
                    cycle_list = parse_cycles(cycles, what)
                    if len(i_ram) > 0xFFFF or len(f_ram) > 0xFFFF or len(cycle_list) > 0xFFFF:
                        raise ConvertError(f"{what}: record too large")
                    out.write(struct.pack(
                        "<BHBBBBBH", opcode,
                        check_word(initial.get("pc"), f"{what} pc"),
                        check_byte(initial.get("s"), f"{what} s"),
                        check_byte(initial.get("a"), f"{what} a"),
                        check_byte(initial.get("x"), f"{what} x"),
                        check_byte(initial.get("y"), f"{what} y"),
                        check_byte(initial.get("p"), f"{what} p"),
                        len(i_ram)))
                    for addr, value in i_ram:
                        out.write(struct.pack("<HB", addr, value))
                    out.write(struct.pack(
                        "<HBBBBBH",
                        check_word(final.get("pc"), f"{what} final pc"),
                        check_byte(final.get("s"), f"{what} final s"),
                        check_byte(final.get("a"), f"{what} final a"),
                        check_byte(final.get("x"), f"{what} final x"),
                        check_byte(final.get("y"), f"{what} final y"),
                        check_byte(final.get("p"), f"{what} final p"),
                        len(f_ram)))
                    for addr, value in f_ram:
                        out.write(struct.pack("<HB", addr, value))
                    out.write(struct.pack("<H", len(cycle_list)))
                    for addr, value, write in cycle_list:
                        out.write(struct.pack("<HBB", addr, value, write))
                    total += 1
            out.flush()
            os.fsync(out.fileno())
            out.seek(4)
            out.write(struct.pack("<I", total))
        os.replace(tmp_path, out_path)
        os.chmod(out_path, 0o644)
    except BaseException:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
        raise
    with open(out_path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    print(f"wrote {total} tests to {out_path} sha256={digest}")
    return 0


def main():
    if len(sys.argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        return convert(sys.argv[1], sys.argv[2], sys.argv[3:])
    except ConvertError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
