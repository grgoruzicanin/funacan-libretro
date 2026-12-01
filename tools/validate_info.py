#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the core metadata, version declarations, and repository hygiene.

This needs only Python's standard library and Git.
"""
import argparse
import ctypes
import re
import subprocess
import sys
from pathlib import Path

from package_release import prohibited_data

ROOT = Path(__file__).resolve().parent.parent
INFO = ROOT / "funacan_libretro.info"
VERSION_NUMBER = r"(?:0|[1-9][0-9]*)"
BASE_VERSION = rf"{VERSION_NUMBER}\.{VERSION_NUMBER}\.{VERSION_NUMBER}"
PRERELEASE_ID = rf"(?:{VERSION_NUMBER}|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
BUILD_ID = r"[0-9A-Za-z-]+"
RELEASE_TAG = re.compile(
    rf"v({BASE_VERSION})(?:-{PRERELEASE_ID}(?:\.{PRERELEASE_ID})*)?"
    rf"(?:\+{BUILD_ID}(?:\.{BUILD_ID})*)?"
)


def fail(msg):
    print(f"error: {msg}", file=sys.stderr)
    sys.exit(1)


def parse_info(path):
    out = {}
    for lineno, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        m = re.fullmatch(r'([a-zA-Z0-9_]+)\s*=\s*(?:"([^"]*)"|([0-9]+))', line)
        if not m:
            fail(f"{path}:{lineno}: malformed metadata entry")
        key, quoted, number = m.groups()
        if key in out:
            fail(f"{path}:{lineno}: duplicate key {key}")
        out[key] = quoted if quoted is not None else number
    return out


def declared_version(path, declaration, literal, comment):
    try:
        lines = (ROOT / path).read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeError) as exc:
        fail(f"{path}: cannot read CORE_VERSION: {exc}")
    text = "\n".join(line.partition(comment)[0] for line in lines)
    definitions = re.findall(declaration, text, re.M)
    if len(definitions) != 1:
        fail(f"{path}: expected exactly one CORE_VERSION definition, found {len(definitions)}")
    match = re.fullmatch(literal, definitions[0].strip())
    if not match:
        fail(f"{path}: CORE_VERSION must be a quoted X.Y.Z version")
    return match[1]


def check_versions(info_path, display_version, release_tag):
    make_define = r"(?<!\S)-DCORE_VERSION(?:=([^\s]*))?(?=\s|$)"
    make_literal = rf'\\"({BASE_VERSION})\\"'
    cpp_define = r"^[ \t]*#[ \t]*define[ \t]+CORE_VERSION\b([^\n]*)"
    versions = {
        "Makefile.common": declared_version("Makefile.common", make_define, make_literal, "#"),
        "jni/Android.mk": declared_version("jni/Android.mk", make_define, make_literal, "#"),
        "src/libretro/libretro.cpp": declared_version(
            "src/libretro/libretro.cpp", cpp_define, rf'"({BASE_VERSION})"', "//"
        ),
        f"{info_path.name} display_version": display_version,
    }
    if not re.fullmatch(BASE_VERSION, display_version):
        fail(f"{info_path}: display_version must be an X.Y.Z version")
    if release_tag is not None:
        match = RELEASE_TAG.fullmatch(release_tag)
        if not match:
            fail(f"invalid release tag {release_tag!r}: expected vX.Y.Z with optional prerelease/build suffixes")
        # Only the package label includes a prerelease or build suffix.
        versions[f"release tag {release_tag} (base version)"] = match[1]
    if len(set(versions.values())) != 1:
        fail("core version mismatch:\n  " + "\n  ".join(f"{path}: {v}" for path, v in versions.items()))
    print(f"core version declarations agree: {display_version}")


def check_runtime(core_path, info, revision):
    class SystemInfo(ctypes.Structure):
        _fields_ = [
            ("library_name", ctypes.c_char_p),
            ("library_version", ctypes.c_char_p),
            ("valid_extensions", ctypes.c_char_p),
            ("need_fullpath", ctypes.c_bool),
            ("block_extract", ctypes.c_bool),
        ]

    class ControllerDescription(ctypes.Structure):
        _fields_ = [("desc", ctypes.c_char_p), ("id", ctypes.c_uint)]

    class ControllerInfo(ctypes.Structure):
        _fields_ = [
            ("types", ctypes.POINTER(ControllerDescription)),
            ("num_types", ctypes.c_uint),
        ]

    try:
        core = ctypes.CDLL(str(core_path.resolve()))
        get_info = core.retro_get_system_info
    except (OSError, AttributeError) as exc:
        fail(str(exc))
    get_info.argtypes = [ctypes.POINTER(SystemInfo)]
    get_info.restype = None
    system = SystemInfo()
    get_info(ctypes.byref(system))
    if system.library_name != info["corename"].encode():
        fail("core name does not match retro_get_system_info")
    if system.valid_extensions != info["supported_extensions"].encode():
        fail("extensions do not match retro_get_system_info")
    if not system.need_fullpath or system.block_extract:
        fail("expected a full content path, with frontend extraction allowed")
    version = system.library_version.decode() if system.library_version else ""
    if not re.fullmatch(re.escape(info["display_version"]) + r" \([^)]+\)", version):
        fail(f"runtime version {version!r} does not match display_version")
    if revision and version != f'{info["display_version"]} ({revision})':
        fail(f"runtime version {version!r} does not match expected revision {revision}")

    # Inspect the relevant environment calls in libretro.h without a BIOS.
    environment_cb = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_uint, ctypes.c_void_p)
    observed = {}

    @environment_cb
    def environment(cmd, data):
        if cmd == 18:  # SET_SUPPORT_NO_GAME
            observed["no_game"] = ctypes.c_bool.from_address(data).value
        elif cmd == 35:  # SET_CONTROLLER_INFO
            ports = ctypes.cast(data, ctypes.POINTER(ControllerInfo))
            observed["pads"] = (
                all(ports[i].num_types == 1 and ports[i].types[0].id == 1 for i in range(2))
                and ports[2].num_types == 0
            )
        elif cmd == 44:  # SET_SERIALIZATION_QUIRKS
            observed["quirks"] = ctypes.c_uint64.from_address(data).value
        else:
            return False
        return True

    core.retro_set_environment.argtypes = [environment_cb]
    core.retro_set_environment.restype = None
    core.retro_init.restype = core.retro_deinit.restype = None
    core.retro_set_environment(environment)
    core.retro_init()
    core.retro_deinit()
    if observed != {"no_game": False, "pads": True, "quirks": 1 << 5}:
        fail(f"unexpected runtime controller, content or state capabilities: {observed}")
    print(f"runtime metadata passed: {version}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--info", type=Path, default=INFO)
    parser.add_argument("--core", type=Path, help="also check a loadable native libretro build")
    parser.add_argument("--revision", help="require this runtime revision (including -dirty if applicable)")
    parser.add_argument("--release-tag", help="require the core version to match this tag's vX.Y.Z base")
    args = parser.parse_args()
    if args.revision and not args.core:
        parser.error("--revision requires --core")
    if not args.info.is_file():
        fail(f"{args.info} is missing")
    info = parse_info(args.info)

    required = [
        "display_name", "authors", "supported_extensions", "corename",
        "license", "categories", "display_version", "manufacturer",
        "systemname", "systemid", "firmware_count", "notes",
        "savestate", "savestate_features", "supports_no_game", "database",
    ]
    for key in required:
        if not info.get(key):
            fail(f"missing info field: {key}")

    check_versions(args.info, info["display_version"], args.release_tag)

    if info["license"] != "GPLv3":
        fail("license must be GPLv3")
    if info["corename"] != "Funacan":
        fail("corename must be Funacan")
    if info["savestate"] != "true" or info["savestate_features"] != "deterministic":
        fail("save states must be declared deterministic")
    if info["supports_no_game"] != "false":
        fail("supports_no_game must be false")
    if info["supported_extensions"] != "bin|rom":
        fail("only cartridge ROM extensions should be advertised")
    for key, value in {
        "needs_fullpath": "true", "libretro_saves": "true", "hw_render": "false",
        "input_descriptors": "true", "memory_descriptors": "false",
        "core_options": "true", "load_subsystem": "false",
        "disk_control": "false", "cheats": "false",
    }.items():
        if info.get(key) != value:
            fail(f"{key} must be {value}")
    if "core_options_version" in info:
        fail("the core uses legacy SET_VARIABLES, not the versioned core options API")
    if not all(s in info["notes"] for s in ("format version 7", "Versions 4 through 6", "(.srm)")):
        fail("notes must describe version-7 compatibility and unchanged SRAM")

    if info["firmware_count"] != "4":
        fail("firmware_count must be 4")
    expected = {
        "funacan/internal_68k.bin",
        "funacan/internal_6502_1.bin",
        "funacan/internal_6502_2.bin",
        "funacan/umc6650.bin",
    }
    paths = set()
    for i in range(4):
        desc = info.get(f"firmware{i}_desc")
        path = info.get(f"firmware{i}_path")
        opt = info.get(f"firmware{i}_opt")
        if not desc or not path or opt not in ("true", "false"):
            fail(f"incomplete firmware{i} entry")
        if path not in expected:
            fail(f"unexpected firmware path: {path}")
        if opt != "false":
            fail(f"firmware {path} must be required")
        paths.add(path)
    if paths != expected:
        fail("firmware list does not match the four required BIOS files")

    for rel in [
        "LICENSE", "README.md", "docs/library/funacan.md",
        "jni/Android.mk", "jni/Application.mk", ".gitlab-ci.yml",
        "Makefile", "Makefile.common", "Makefile.libretro",
    ]:
        if not (ROOT / rel).exists():
            fail(f"missing {rel}")

    # Never ship private user-supplied resources.
    try:
        tracked = subprocess.check_output(["git", "ls-files", "-z", "--cached"], cwd=ROOT)
    except (OSError, subprocess.CalledProcessError) as exc:
        fail(f"cannot inspect tracked files: {exc}")
    bad = sorted({p for p in tracked.decode("utf-8", errors="surrogateescape").split("\0")
                  if prohibited_data(p)})
    if bad:
        fail("prohibited release data must not be committed: " + ", ".join(bad))

    if args.core:
        check_runtime(args.core, info, args.revision)
    print("metadata and repository hygiene checks passed")


if __name__ == "__main__":
    main()
