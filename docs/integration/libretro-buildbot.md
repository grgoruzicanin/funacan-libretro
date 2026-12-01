# Libretro buildbot checklist

Funacan is designed to build on the Libretro buildbot with no external
dependencies.

## Onboarding

Libretro's buildbot builds from GitLab CI mirrors on `git.libretro.com`, not
from `libretro-super` recipes. The repository contains `.gitlab-ci.yml`, but
only Libretro maintainers can create the mirror and schedule its jobs. This
repository has not been onboarded to that mirror, so it has no buildbot
artifacts yet.

## Required repository files

- `Makefile` (default target builds the host core)
- `Makefile.common` (Musashi and core sources, plus dependency header paths)
- `Makefile.libretro` (compatibility wrapper)
- `jni/Android.mk`, `jni/Application.mk`
- `.gitlab-ci.yml` using `libretro-infrastructure/ci-templates`
- `funacan_libretro.info`
- `LICENSE`, `README.md`, `docs/library/funacan.md`

## Platform builds

The Makefile uses the platform names expected by the Libretro templates:

| Template family | `platform=` | Target |
|---|---|---|
| linux-x64 / linux-i686 / linux-aarch64 | `unix` | `funacan_libretro.so` |
| windows-x64-mingw / windows-i686-mingw | `win64` / `win32` | `funacan_libretro.dll` |
| osx-x64 / osx-arm64 | `osx` | `funacan_libretro.dylib` |
| ios-arm64 | `ios-arm64` | `funacan_libretro_ios.dylib` |
| tvos-arm64 | `tvos-arm64` | `funacan_libretro_tvos.dylib` |
| android-jni-* | n/a (`ndk-build`) | `funacan_libretro_android.so`, one artifact per ABI |
| emscripten-static | `emscripten` | `funacan_libretro.wasm` and `funacan_libretro.js` after linking RetroArch |

The mobile Apple targets use the device SDK selected by `xcrun`. The Android
template runs from the project root (`JNI_PATH=.`), builds into
`libs/<abi>/libretro.so` using `FUNACAN_ANDROID_MODULE=retro`, and renames the
result for publication. The Web template links the core archive
`funacan_libretro_emscripten.bc` into RetroArch; it does not use the GitHub
Release side module.

Cross compilers are selected with the usual `CC`, `CXX`, `AR` variables.
`-ffile-prefix-map` and `--no-insert-timestamp` make Linux and Windows builds
reproducible.

## Dependency policy

Musashi, Berkeley SoftFloat 3e and the canonical `libretro.h` are vendored.
Their exact upstream revisions, licenses and local modifications are recorded
in `docs/licensing.md` and the `PROVENANCE.md` files. The generated Musashi
opcode tables (`m68kops.c/h`) are checked in, so a normal build uses the
tracked files. The Makefile still carries regeneration rules: `m68kops.c`
depends on `deps/musashi/m68k_in.c` and `deps/musashi/m68kmake.c`, and
`m68kops.h` is regenerated when missing. When one of those rules fires, `make`
compiles `m68kmake.c` with `HOSTCC` (default `cc`) and regenerates the tables.
A host compiler may therefore be needed, but the generator is local: no
download and no network access are required. There are no submodules.

## Before requesting onboarding

```bash
make clean
make -j"$(nproc)"
make test -j"$(nproc)"
python3 tools/validate_info.py
```

The validation script checks metadata, required documentation, firmware paths
and that no BIOS/ROM/save files are tracked.

## After the first successful build

- Confirm the buildbot uploads the expected artifact names and the info file
  is in `dist/info`.
- Confirm that public downloads include the license notices and corresponding
  source from the buildbot's actual build checkout. See
  [release packaging](../licensing.md#release-archives-and-source-access).
- Test the downloaded artifact in RetroArch with the four BIOS files in
  `<system>/funacan/`.
- Confirm the Core Downloader entry, core name and version.
- Open the Libretro Docs PR described in `libretro-docs.md`.

The buildbot is subject to Libretro approval; this checklist does not itself
guarantee inclusion.
