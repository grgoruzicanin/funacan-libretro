#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the release tools in disposable Git repositories."""

import io
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest


ROOT = Path(__file__).resolve().parent.parent
SOURCE = "funacan-libretro-test-src.tar.gz"
BINARY = "funacan-libretro-test-linux-x86_64.tar.gz"
VERSION_FILES = (
    "Makefile.common", "jni/Android.mk", "src/libretro/libretro.cpp", "funacan_libretro.info",
)


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.repo = self.base / "repo"
        self.dist = self.base / "dist"
        self.repo.mkdir()
        self.git("init", "--quiet")
        for name in (
            "LICENSE", "NOTICE.md", "README.md", "docs/licensing.md", "docs/library/funacan.md",
            "Makefile", "Makefile.common", "Makefile.libretro", ".gitlab-ci.yml",
            "jni/Android.mk", "jni/Application.mk", "src/libretro/libretro.cpp",
            "deps/libretro/LICENSE", "deps/libretro/libretro.h", "deps/libretro/PROVENANCE.md",
            "deps/musashi/LICENSE", "deps/musashi/m68kcpu.c", "deps/musashi/PROVENANCE.md",
            "deps/softfloat/COPYING.txt", "deps/softfloat/source/extF80_roundToInt.c",
            "deps/softfloat/softfloat.mk", "deps/softfloat/PROVENANCE.md", "tests/test_softfloat.cpp",
        ):
            path = self.repo / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"committed fixture: {name}\n", encoding="utf-8")
        (self.repo / "tools").mkdir()
        for name in (".gitignore", "funacan_libretro.info", "tools/package_release.py",
                     "tools/check_release.py", "tools/validate_info.py"):
            shutil.copyfile(ROOT / name, self.repo / name)
        for name in VERSION_FILES[:2]:
            (self.repo / name).write_text(r'CFLAGS += -DCORE_VERSION=\"1.0.0\"' + "\n", encoding="utf-8")
        (self.repo / VERSION_FILES[2]).write_text(
            '#ifndef CORE_VERSION\n#define CORE_VERSION "1.0.0"\n#endif\n', encoding="utf-8"
        )
        info = self.repo / VERSION_FILES[3]
        info.write_text(re.sub(r'^display_version\s*=.*$', 'display_version = "1.0.0"',
                               info.read_text(encoding="utf-8"), flags=re.M), encoding="utf-8")
        self.git("add", "--all")
        self.commit()
        (self.repo / "funacan_libretro.so").write_bytes(b"fixture core")

    def command(self, *args, error=None):
        result = subprocess.run(args, cwd=self.repo, capture_output=True, text=True)
        if error is None:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn(error, result.stderr)
        return result.stdout.strip()

    def git(self, *args):
        return self.command("git", *args)

    def commit(self):
        self.git("-c", "user.name=Release Test", "-c", "user.email=release@example.invalid",
                 "-c", "commit.gpgsign=false", "commit", "--quiet", "-m", "test fixture")

    def package(self, *args, error=None):
        self.command(sys.executable, "tools/package_release.py", "--version", "test",
                     "--out", str(self.dist), *args, error=error)

    def binary(self, core="funacan_libretro.so", error=None):
        self.package("--core", core, "--platform", "linux", "--arch", "x86_64", error=error)

    def check(self, directory=None, error=None):
        self.command(sys.executable, "tools/check_release.py", str(directory or self.dist), error=error)

    def validate_info(self, *args, error=None):
        self.command(sys.executable, "tools/validate_info.py", *args, error=error)

    def test_release_tag_matches_core_version(self):
        for tag in ("v1.0.0", "v1.0.0-rc.1", "v1.0.0+build.7", "v1.0.0-rc.1+build.7"):
            with self.subTest(tag=tag):
                self.validate_info("--release-tag", tag)
        for tag in ("v1.1.0", "v1.1.0-rc.1"):
            with self.subTest(tag=tag):
                self.validate_info("--release-tag", tag, error=f"release tag {tag} (base version): 1.1.0")
        for tag in ("v1.0", "1.0.0", "v1.0.0-rc.01"):
            with self.subTest(tag=tag):
                self.validate_info("--release-tag", tag, error="invalid release tag")
        for name in VERSION_FILES:
            path = self.repo / name
            path.write_text(path.read_text(encoding="utf-8").replace("1.0.0", "1.1.0"), encoding="utf-8")
        self.validate_info("--release-tag", "v1.1.0")

    def test_mismatched_version_declarations_fail_without_tag(self):
        for name in VERSION_FILES:
            with self.subTest(name=name):
                path = self.repo / name
                original = path.read_text(encoding="utf-8")
                path.write_text(original.replace("1.0.0", "1.1.0"), encoding="utf-8")
                self.validate_info(error="core version mismatch")
                path.write_text(original, encoding="utf-8")

    def test_missing_duplicate_or_malformed_core_version_fails(self):
        path = self.repo / "Makefile.common"
        original = path.read_text(encoding="utf-8")
        for contents, error in (
            ("# " + original, "expected exactly one CORE_VERSION definition, found 0"),
            (original + original, "expected exactly one CORE_VERSION definition, found 2"),
            (original.replace("1.0.0", "1.0"), "CORE_VERSION must be a quoted X.Y.Z version"),
        ):
            with self.subTest(error=error):
                path.write_text(contents, encoding="utf-8")
                self.validate_info(error=f"Makefile.common: {error}")

    def test_only_committed_source_is_packaged(self):
        local_files = (
            "review-fixture.dat", "local.state.auto", "local.rom", "08007.1",
            "system/funacan/firmware", "bios/firmware.txt", "roms/cartridge",
        )
        for name in local_files:
            path = self.repo / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"untracked local data")
            self.git("check-ignore", name)
        self.command(sys.executable, "tools/validate_info.py")
        self.package("--source-only")
        first = (self.dist / SOURCE).read_bytes()
        self.binary()
        self.assertEqual((self.dist / SOURCE).read_bytes(), first)
        with tarfile.open(self.dist / SOURCE) as tar:
            for name in local_files:
                self.assertNotIn(f"funacan-libretro-test/{name}", tar.getnames())
        self.check()

        # Verify the recorded commit, not whatever happens to be checked out.
        (self.repo / "README.md").write_text("new README\n", encoding="utf-8")
        self.git("add", "README.md")
        self.commit()
        self.check()

    def test_dirty_checkout_is_refused(self):
        untracked = self.repo / "untracked.txt"
        untracked.touch()
        self.package("--source-only", error="requires a clean checkout")
        untracked.unlink()
        (self.repo / "README.md").write_text("local edits\n", encoding="utf-8")
        self.binary(error="requires a clean checkout")
        self.git("add", "README.md")
        self.package("--source-only", error="requires a clean checkout")
        self.assertFalse(self.dist.exists())

    def test_android_package_uses_distribution_filename(self):
        abi = "arm64-v8a"
        core = self.repo / "libs" / abi / "libfunacan_libretro.so"
        core.parent.mkdir(parents=True)
        payload = b"fixture Android core"
        core.write_bytes(payload)
        self.package("--core", str(core), "--platform", "android", "--arch", abi)
        self.check()

        stem = f"funacan-libretro-test-android-{abi}"
        with tarfile.open(self.dist / f"{stem}.tar.gz") as tar:
            self.assertNotIn(f"{stem}/{core.name}", tar.getnames())
            self.assertEqual(tar.extractfile(f"{stem}/funacan_libretro_android.so").read(), payload)
        self.assertEqual(core.read_bytes(), payload)

    def test_web_can_reuse_a_verified_source_archive(self):
        self.package("--source-only")
        source = self.dist / SOURCE
        # A distinct valid gzip header simulates a different runner's archive.
        original = source.read_bytes()
        different = original[:4] + b"\x01" + original[5:]
        source.write_bytes(different)
        core = self.repo / "funacan_libretro.wasm"
        core.write_bytes(b"fixture wasm core")
        self.package("--core", str(core), "--platform", "web", "--arch", "wasm32",
                     "--reuse-source")
        self.assertEqual(source.read_bytes(), different)
        self.check()

        (self.repo / "README.md").write_text("another commit\n", encoding="utf-8")
        self.git("add", "README.md")
        self.commit()
        self.package("--core", str(core), "--platform", "web", "--arch", "wasm32",
                     "--reuse-source", error="existing source archive is for a different revision or commit")

    def test_tracked_data_is_refused(self):
        for name in ("fixture.DAT", "fixture.state1"):
            (self.repo / name).touch()
            self.git("add", "-f", name)
        result = "prohibited release data must not be committed: fixture.DAT, fixture.state1"
        self.command(sys.executable, "tools/validate_info.py", error=result)
        self.commit()
        self.package("--source-only", error="fixture.DAT: prohibited release data")

    def test_tracked_private_directories_are_refused(self):
        for name in ("system/funacan/firmware", "bios/firmware.txt", "roms/cartridge"):
            with self.subTest(name=name):
                path = self.repo / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
                self.git("add", "-f", name)
                self.validate_info(error=f"prohibited release data must not be committed: {name}")
                self.commit()
                self.package("--source-only", error=f"{name}: prohibited release data")
                self.git("rm", "--quiet", name)
                self.commit()

    def test_symbolic_links_are_refused(self):
        core = self.repo / "link.so"
        core.symlink_to("funacan_libretro.so")
        self.binary(str(core), error="core must not be a symbolic link")
        self.dist.mkdir()
        (self.dist / SOURCE).symlink_to(self.repo / "README.md")
        self.package("--source-only", error="release archive must not be a symbolic link")
        self.check(error="release archive must be a regular file")
        (self.repo / "link.md").symlink_to("README.md")
        self.git("add", "link.md")
        self.commit()
        self.package("--source-only", error="link.md: symbolic links")

    def test_checker_rejects_unexpected_or_altered_members(self):
        self.binary()
        tampered = self.base / "tampered"
        tampered.mkdir()
        for filename, suffix in ((SOURCE, "-src.tar.gz"), (BINARY, ".tar.gz")):
            for name, error in (("fixture.DAT", "prohibited data member"),
                                ("system/funacan/firmware", "prohibited data member"),
                                ("extra.c", "unexpected members"),
                                ("link.md", "invalid member"),
                                ("README.md", "does not match")):
                with self.subTest(filename=filename, name=name):
                    member = tarfile.TarInfo(filename.removesuffix(suffix) + "/" + name)
                    if name == "link.md":
                        member.type = tarfile.SYMTYPE
                        member.linkname = "README.md"
                    payload = b"unexpected data"
                    if member.isfile():
                        member.size = len(payload)
                    with tarfile.open(self.dist / filename) as original, \
                            tarfile.open(tampered / filename, "w:gz") as altered:
                        for item in original:
                            if item.name != member.name:
                                altered.addfile(item, original.extractfile(item))
                        altered.addfile(member, io.BytesIO(payload))
                    self.check(tampered, error=error)
                    (tampered / filename).unlink()


if __name__ == "__main__":
    unittest.main()
