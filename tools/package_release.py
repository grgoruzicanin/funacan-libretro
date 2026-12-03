#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create clean funacan source and binary release archives."""

import argparse
import gzip
import hashlib
import io
import pathlib
import re
import subprocess
import tarfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
EXCLUDED_DIRS = {".git", "build", "obj", "libs", "dist", "__pycache__"}
EXCLUDED_FILES = {"deps/musashi/m68kmake"}
# Do not repackage the excluded historical Musashi implementation or its notice.
EXCLUDED_MUSASHI_FILES = {"m68kfpu.c", "LICENSE-FPU"}
EXCLUDED_SUFFIXES = {
    ".a", ".o", ".so", ".dll", ".dylib", ".exe", ".bc", ".wasm", ".pyc", ".pyo",
    ".tar", ".gz",
    ".ppm", ".wav", ".avi", ".mkv", ".log", ".bit", ".rbf",
}
DATA_DIRS = {"system", "bios", "roms"}
DATA_SUFFIXES = {".bin", ".rom", ".dat", ".zip", ".7z", ".srm"}
NOTICE_FILES = (
    "LICENSE",
    "NOTICE.md",
    "README.md",
    "docs/licensing.md",
    "deps/softfloat/COPYING.txt",
    "deps/musashi/LICENSE",
    "deps/libretro/LICENSE",
    "funacan_libretro.info",
)
CORE_NAMES = {
    "linux": "funacan_libretro.so",
    "windows": "funacan_libretro.dll",
    "macos": "funacan_libretro.dylib",
    "android": "funacan_libretro_android.so",
    "ios": "funacan_libretro_ios.dylib",
    "tvos": "funacan_libretro_tvos.dylib",
    "web": "funacan_libretro.wasm",
}


def run(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def prohibited_data(name):
    path = pathlib.PurePosixPath(name)
    basename = path.name.lower()
    return ((len(path.parts) > 1 and path.parts[0].lower() in DATA_DIRS)
            or any(basename.endswith(ext) for ext in DATA_SUFFIXES)
            or ".state" in basename or ".7z." in basename or basename == "08007.1")


def excluded_source(name):
    path = pathlib.PurePosixPath(name)
    return (name in EXCLUDED_FILES or EXCLUDED_DIRS.intersection(path.parts[:-1])
            or path.name in EXCLUDED_MUSASHI_FILES or path.suffix.lower() in EXCLUDED_SUFFIXES)


def source_entries(commit):
    """Return {path: (Git blob ID, archive mode)} for the release snapshot."""
    output = subprocess.check_output(
        ["git", "ls-tree", "-r", "-z", "--full-tree", commit],
        cwd=ROOT,
    )
    entries = {}
    for item in output.decode("utf-8").split("\0")[:-1]:
        metadata, name = item.split("\t", 1)
        mode, kind, oid = metadata.split()
        if kind != "blob" or mode not in {"100644", "100755"}:
            raise ValueError(f"{name}: symbolic links and other nonregular entries are not allowed")
        if prohibited_data(name):
            raise ValueError(f"{name}: prohibited release data")
        if name == "RELEASE.txt":
            raise ValueError(f"{name}: reserved release metadata path")
        if not excluded_source(name):
            entries[name] = (oid, int(mode[-3:], 8))
    return entries


def source_blobs(entries):
    request = "".join(f"{oid}\n" for oid, _ in entries.values()).encode("ascii")
    output = subprocess.check_output(["git", "cat-file", "--batch"], cwd=ROOT, input=request)
    stream = io.BytesIO(output)
    for name, (oid, mode) in entries.items():
        header = stream.readline().split()
        if len(header) != 3 or header[:2] != [oid.encode("ascii"), b"blob"]:
            raise ValueError(f"{name}: cannot read Git blob {oid}")
        data = stream.read(int(header[2]))
        if stream.read(1) != b"\n":
            raise ValueError(f"{name}: incomplete Git blob {oid}")
        yield name, data, mode


def archive_info(name, data, mode=0o644):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mtime = 0
    info.uid = 0
    info.gid = 0
    info.uname = ""
    info.gname = ""
    info.mode = mode
    return info


def add_bytes(tar, name, data, mode=0o644):
    tar.addfile(archive_info(name, data, mode), io.BytesIO(data))


def add_file(tar, archive_name, path):
    data = path.read_bytes()
    mode = 0o755 if path.stat().st_mode & 0o111 else 0o644
    tar.addfile(archive_info(archive_name, data, mode), io.BytesIO(data))


def release_text(version, revision, commit, kind):
    return f"""funacan {version}
Archive type: {kind}
Revision: {revision}
Commit: {commit}

License: GPL-3.0-or-later. See LICENSE and NOTICE.md for the terms and
third-party notices, and docs/licensing.md for the exact upstream revisions.
"""


def make_source(version, revision, commit, path, entries):
    prefix = f"funacan-libretro-{version}/"
    # A stable gzip header keeps the same snapshot identical when packaging
    # multiple target ABIs into one output directory.
    notices = {}
    with path.open("wb") as stream, gzip.GzipFile(
        filename="", mode="wb", fileobj=stream, mtime=0
    ) as compressed, tarfile.open(fileobj=compressed, mode="w") as tar:
        add_bytes(tar, prefix + "RELEASE.txt",
                  release_text(version, revision, commit, "source").encode("utf-8"))
        for name, data, mode in source_blobs(entries):
            add_bytes(tar, prefix + name, data, mode)
            if name in NOTICE_FILES:
                notices[name] = (data, mode)
    return notices


def make_binary(version, revision, commit, platform, arch, core, path, source_path, notices):
    prefix = path.name.removesuffix(".tar.gz") + "/"
    source_sha = sha256_file(source_path)
    source_text = f"""funacan {version} binary distribution
Revision: {revision}
Platform archive: {path.name}

This binary is distributed under GPL-3.0-or-later.  The complete license
texts and third-party notices are in LICENSE and NOTICE.md.

Corresponding source
--------------------
The complete corresponding source is included in this binary archive:

  {source_path.name}
  SHA-256: {source_sha}

Extract that tarball for the vendored sources, build scripts, tests and tools.
See its README.md and build workflow for the platform/architecture build.
"""
    with tarfile.open(path, "w:gz") as tar:
        add_bytes(tar, prefix + "SOURCE.txt", source_text.encode("utf-8"))
        add_bytes(tar, prefix + "RELEASE.txt",
                  release_text(version, revision, commit, f"binary ({platform}-{arch})").encode("utf-8"))
        add_file(tar, prefix + CORE_NAMES[platform], core)
        add_file(tar, prefix + source_path.name, source_path)
        for name, (data, mode) in notices.items():
            add_bytes(tar, prefix + name, data, mode)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default="1.0.3")
    parser.add_argument("--core", type=pathlib.Path,
                        help="core built from this checkout (creates a binary archive)")
    parser.add_argument("--platform", choices=CORE_NAMES)
    parser.add_argument("--arch", help="target architecture or Android ABI")
    parser.add_argument("--revision", help="runtime revision label (default: git describe of HEAD)")
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("dist"))
    parser.add_argument("--source-only", action="store_true")
    parser.add_argument("--reuse-source", action="store_true",
                        help="embed a verified source archive already present in --out")
    args = parser.parse_args()

    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.+-]*", args.version):
        parser.error("invalid archive version")
    core = None
    if args.core:
        if args.source_only or not args.platform or not args.arch:
            parser.error("--core requires --platform and --arch, and not --source-only")
        if not re.fullmatch(r"[a-z0-9][a-z0-9_-]*", args.arch):
            parser.error("invalid target architecture")
        if args.core.is_symlink():
            parser.error(f"core must not be a symbolic link: {args.core}")
        core = args.core.resolve()
        if not core.is_file() or not core.stat().st_size:
            parser.error(f"missing or empty core: {core}")
        if core.suffix.lower() != pathlib.Path(CORE_NAMES[args.platform]).suffix:
            parser.error(f"{core} has the wrong extension for {args.platform}")
    elif args.platform or args.arch:
        parser.error("--platform and --arch require --core")
    if args.reuse_source and not core:
        parser.error("--reuse-source requires --core")

    try:
        if run("git", "status", "--porcelain=v1", "--untracked-files=all", "--ignore-submodules=none"):
            parser.error("release requires a clean checkout (including no non-ignored untracked files)")
        commit = run("git", "rev-parse", "--verify", "HEAD^{commit}")
        revision = args.revision or run("git", "describe", "--always", commit)
        if not revision or any(ch in revision for ch in "\r\n"):
            parser.error("invalid runtime revision label")
        entries = source_entries(commit)
        missing_notices = set(NOTICE_FILES) - entries.keys()
        if missing_notices:
            parser.error(f"missing committed release files: {', '.join(sorted(missing_notices))}")

        out = (ROOT / args.out).resolve()
        source = out / f"funacan-libretro-{args.version}-src.tar.gz"
        binary = out / f"funacan-libretro-{args.version}-{args.platform}-{args.arch}.tar.gz"
        for path in (source, binary) if core else (source,):
            if path.is_symlink():
                parser.error(f"release archive must not be a symbolic link: {path}")
        out.mkdir(parents=True, exist_ok=True)
        if args.reuse_source:
            # Use the same compressed bytes across CI runners, independent of zlib.
            from check_release import check_source

            if not source.is_file():
                parser.error(f"missing or nonregular source archive: {source}")
            with tarfile.open(source, "r:gz") as tar:
                if check_source(tar, source, source.name) != (revision, commit):
                    parser.error("existing source archive is for a different revision or commit")
            notices = {name: (data, mode) for name, data, mode in
                       source_blobs({name: entries[name] for name in NOTICE_FILES})}
        else:
            notices = make_source(args.version, revision, commit, source, entries)
        print(f"source: {source}  sha256={sha256_file(source)}")
        if core:
            make_binary(args.version, revision, commit, args.platform, args.arch,
                        core, binary, source, notices)
            print(f"binary: {binary}  sha256={sha256_file(binary)}")
    except (OSError, EOFError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
