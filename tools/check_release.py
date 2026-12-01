#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check release archives against their recorded commit in the local Git repository."""

import argparse
import hashlib
import io
import pathlib
import re
import subprocess
import sys
import tarfile

from package_release import (
    CORE_NAMES, NOTICE_FILES, excluded_source, prohibited_data, run,
    sha256_file, source_blobs, source_entries,
)


def fail(message):
    print(f"error: {message}", file=sys.stderr)
    sys.exit(1)


def members(tar, prefix, archive):
    files = set()
    for member in tar.getmembers():
        name = member.name
        if (member.type not in {tarfile.REGTYPE, tarfile.AREGTYPE} or member.sparse is not None
                or not name.startswith(prefix) or "\\" in name
                or member.mode not in {0o644, 0o755}
                or any(part in {"", ".", ".."} for part in name.split("/"))):
            fail(f"{archive}: invalid member {name!r}")
        relative = name[len(prefix):]
        if relative in files:
            fail(f"{archive}: duplicate member {name!r}")
        if prohibited_data(relative):
            fail(f"{archive}: prohibited data member: {name}")
        files.add(relative)
    return files


def require_files(archive, files, required):
    missing = set(required) - files
    if missing:
        fail(f"{archive}: missing {', '.join(sorted(missing))}")


def require_exact_files(archive, files, expected):
    require_files(archive, files, expected)
    unexpected = files - set(expected)
    if unexpected:
        fail(f"{archive}: unexpected members: {', '.join(sorted(unexpected))}")


def release_identity(tar, prefix, archive):
    release = tar.extractfile(prefix + "RELEASE.txt").read().decode("utf-8")
    revisions = re.findall(r"^Revision: ([^\r\n]+)$", release, re.M)
    commits = re.findall(r"^Commit: (.+)$", release, re.M)
    if (len(revisions) != 1 or len(commits) != 1
            or not re.fullmatch(r"[0-9a-f]{40}(?:[0-9a-f]{24})?", commits[0])):
        fail(f"{archive}: expected one release revision and full Git commit ID")
    return revisions[0], commits[0]


def check_source(tar, archive, filename):
    if not re.fullmatch(r"funacan-libretro-[a-zA-Z0-9][a-zA-Z0-9_.+-]*-src\.tar\.gz", filename):
        fail(f"{archive}: invalid source archive name")
    prefix = filename.removesuffix("-src.tar.gz") + "/"
    files = members(tar, prefix, archive)
    for name in files:
        if excluded_source(name):
            fail(f"{archive}: forbidden source member: {name}")
    require_files(archive, files, NOTICE_FILES + (
        "RELEASE.txt", "Makefile", "Makefile.common", "Makefile.libretro",
        "jni/Android.mk", "jni/Application.mk", "src/libretro/libretro.cpp",
        "deps/libretro/libretro.h", "deps/musashi/m68kcpu.c",
        "deps/softfloat/source/extF80_roundToInt.c", "deps/softfloat/softfloat.mk",
        "deps/softfloat/PROVENANCE.md", "deps/musashi/PROVENANCE.md",
        "deps/libretro/PROVENANCE.md", "tests/test_softfloat.cpp",
    ))
    revision, commit = release_identity(tar, prefix, archive)
    if run("git", "rev-parse", "--verify", f"{commit}^{{commit}}") != commit:
        fail(f"{archive}: {commit} is not a commit ID")
    entries = source_entries(commit)
    require_exact_files(archive, files, entries.keys() | {"RELEASE.txt"})
    for name, data, mode in source_blobs(entries):
        member = tar.getmember(prefix + name)
        if member.mode != mode or member.size != len(data) or tar.extractfile(member).read() != data:
            fail(f"{archive}: {name} does not match commit {commit}")
    return revision, commit


def check_binary(tar, archive):
    stem = archive.name.removesuffix(".tar.gz")
    prefix = stem + "/"
    files = members(tar, prefix, archive)
    require_files(archive, files, NOTICE_FILES + ("SOURCE.txt", "RELEASE.txt"))
    text = tar.extractfile(prefix + "SOURCE.txt").read().decode("utf-8")
    match = re.search(
        r"^  (funacan-libretro-[a-zA-Z0-9][a-zA-Z0-9_.+-]*-src\.tar\.gz)\n"
        r"  SHA-256: ([0-9a-f]{64})$", text, re.M,
    )
    if not match:
        fail(f"{archive}: SOURCE.txt is missing the source filename or SHA-256")
    source_name, source_sha = match.groups()
    source_stem = source_name.removesuffix("-src.tar.gz")
    if not stem.startswith(source_stem + "-"):
        fail(f"{archive}: source and binary archive versions differ")
    target = stem.removeprefix(source_stem + "-")
    platform, _, arch = target.partition("-")
    if platform not in CORE_NAMES or not re.fullmatch(r"[a-z0-9][a-z0-9_-]*", arch):
        fail(f"{archive}: expected a platform/architecture name for {source_stem}")
    require_exact_files(archive, files, NOTICE_FILES + (
        "SOURCE.txt", "RELEASE.txt", CORE_NAMES[platform], source_name,
    ))

    data = tar.extractfile(prefix + source_name).read()
    if hashlib.sha256(data).hexdigest() != source_sha:
        fail(f"{archive}: embedded source archive hash does not match SOURCE.txt")
    source_path = archive.with_name(source_name)
    if source_path.is_symlink():
        fail(f"{source_path}: release archive must not be a symbolic link")
    if source_path.is_file() and sha256_file(source_path) != source_sha:
        fail(f"{archive}: standalone source archive does not match embedded copy")
    revision, commit = release_identity(tar, prefix, archive)
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as source:
        source_identity = check_source(source, f"{archive}:{source_name}", source_name)
        for notice in NOTICE_FILES:
            if tar.extractfile(prefix + notice).read() != source.extractfile(f"{source_stem}/{notice}").read():
                fail(f"{archive}: {notice} does not match the source copy")
    if source_identity != (revision, commit) or f"Revision: {revision}\n" not in text:
        fail(f"{archive}: binary and source revisions or commits differ")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path)
    args = parser.parse_args()
    directory = args.directory.resolve()
    archives = sorted(directory.glob("*.tar.gz"))
    if not archives:
        fail(f"no release archives in {directory}")
    for archive in archives:
        if archive.is_symlink() or not archive.is_file():
            fail(f"{archive}: release archive must be a regular file")
        try:
            with tarfile.open(archive, "r:gz") as tar:
                if archive.name.endswith("-src.tar.gz"):
                    check_source(tar, archive, archive.name)
                else:
                    check_binary(tar, archive)
        except (OSError, EOFError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as exc:
            fail(f"{archive}: {exc}")
        print(f"archive ok: {archive.name}")


if __name__ == "__main__":
    main()
