# libretro-super and buildbot integration

The integration files are prepared, but the core still requires platform and
pipeline qualification. Adding files to `libretro-super` does not register a
buildbot build by itself.

Libretro's [core development documentation](https://docs.libretro.com/development/cores/developing-cores/#add-your-core-to-libretro-infrastructure)
keeps the core info file in `libretro-super`, but official builds are produced
from GitLab CI mirrors of the core repository. The old `libretro-super` build
recipes are legacy: they are not the registration path for official builds.
The info file and `.gitlab-ci.yml` are therefore the required integration; the
recipe is an optional local-build path.

## 1. Core info file (required)

Copy `funacan_libretro.info` from this repository to:

```
libretro-super/dist/info/funacan_libretro.info
```

The file declares four **required** firmware entries under `funacan/`, the
`Funtech - Super Acan` database, deterministic save states, 32 KiB save RAM,
input descriptors and `core_options = "true"`. The core itself exposes
`funacan_overscan` and `funacan_allow_unverified_data`.

This is the only `libretro-super` change needed for distribution metadata. The
info file is still submitted through a `libretro-super` pull request; the
recipe is not part of that change.

## 2. GitLab CI pipeline (official buildbot path)

Libretro builds official cores from GitLab CI mirrors on `git.libretro.com`,
not from `libretro-super` recipes. This repository contains the required
`.gitlab-ci.yml`, which includes the
[`libretro-infrastructure/ci-templates`](https://git.libretro.com/libretro-infrastructure/ci-templates)
jobs for Linux, Windows, macOS, iOS, tvOS, Android and WebAssembly. The
Android template invokes `ndk-build` on the supplied `jni/Android.mk` once
per ABI and collects `libs/<abi>/libretro.so`. The Web template links the
wasm32 core archive into RetroArch. See the [buildbot checklist](libretro-buildbot.md#platform-builds)
for the expected build and artifact names.

The repository has no git submodules. `deps/musashi`, `deps/softfloat` and
`deps/libretro` are vendored so the pipeline can build offline from a single
clone.

Preparing the file is not qualification. A Libretro maintainer must create the
CI mirror and add the repository to the build pipeline; the platform jobs then
run on Libretro's runners. Until those jobs pass and their artifacts load in
RetroArch with the installed info file and BIOS layout, the core has no
qualified buildbot build.

## 3. Build recipe (legacy, optional)

A `libretro-super` recipe can still be useful for a local or downstream build,
but it no longer registers the core with Libretro's buildbot. If one is
needed, add this line to the relevant recipe:

```
funacan libretro-funacan https://github.com/grgoruzicanin/funacan-libretro.git main YES GENERIC Makefile .
```

Field order (eight required fields, plus optional trailing build arguments):

| # | Field | Value |
|---|---|---|
| 1 | Core identifier (`CORENAME`) | `funacan` |
| 2 | Checkout directory (`COREDIR`) | `libretro-funacan` |
| 3 | Repository URL (`URL`) | the public Git URL |
| 4 | Branch (`BRANCH`) | `main` |
| 5 | Enabled (`ENABLED`) | `YES` |
| 6 | Build type (`COMMAND`) | `GENERIC` |
| 7 | Makefile (`MAKEFILE`) | `Makefile` |
| 8 | Core subdirectory (`SUBDIR`) | `.` |

`COREDIR` is the clone directory and must be unique within a recipe when the
same repository is listed more than once. Field 5 only enables or disables the
entry (`YES`/`NO`); the build script recurses into submodules unconditionally
when `.gitmodules` exists, so there is no separate recursion flag.

Typical recipe paths are `recipes/linux/cores-linux-x64-generic`,
`recipes/windows/cores-windows-x64_seh-generic` and
`recipes/apple/cores-osx-x64-generic`. Recipe files are renamed from time to
time, so recheck the path against upstream before use. There is no separate
macOS arm64 recipe: macOS arm64, iOS, tvOS and Android builds come from this
repository's `.gitlab-ci.yml` templates.

## 4. Local build validation

```bash
make -j"$(nproc)"
make test -j"$(nproc)"
file funacan_libretro.so
```

For an optional local recipe build, with a `libretro-super` checkout:

```bash
LIBRETRO_SUPER=/path/to/libretro-super
cp funacan_libretro.info "$LIBRETRO_SUPER/dist/info/"
cd "$LIBRETRO_SUPER"
./libretro-buildbot-recipe.sh recipes/linux/cores-linux-x64-generic
```

The script must run from the root of the `libretro-super` checkout, because it
resolves the recipe and the core clone directories relative to the current
directory.

The resulting core must appear as `funacan_libretro.so` in the recipe's output
directory and load in RetroArch with the info file installed in `info/`. This
validates the host build and the optional recipe only; it does not qualify the
cross-platform CI jobs.

## 5. Licensing and data

- The repository is GPL-3.0-or-later. `LICENSE`, `NOTICE.md`, `README.md` and
  `funacan_libretro.info` are included.
- No BIOS or game data is present. BIOS files are user-supplied and listed in
  the info file's firmware section.
- BIOS, cartridge and reference-video resources are kept outside the source
  repository.
- The core has no external runtime dependencies beyond the C++17 runtime;
  Musashi, Berkeley SoftFloat 3e and the libretro API header are vendored.

## 6. Core Downloader and database

Merging the info file does not by itself enable any hosted build or download.
Libretro's CI mirrors, buildbot queue, artifact publishing and Core Downloader
metadata are operated by Libretro maintainers, so the core also needs explicit
coordination with them. Until a maintainer mirrors the repository, schedules
the pipeline and publishes artifacts, expect no binaries even after the info
file is merged.

Once maintainers have done that:

- Libretro's buildbot publishes the core for the platforms in
  `.gitlab-ci.yml`.
- The Core Downloader shows it according to `dist/info/funacan_libretro.info`.
- The content database entry is
  `Funtech - Super Acan` (already present in `libretro-database`).
- Playlist icons (the menu icon sets) belong in `retroarch-assets`, under the
  `xmb/`, `ozone/`, `glui/` and `rgui/` icon sets.
- Thumbnails do not: they live in per-playlist repositories under the
  `libretro-thumbnails` organisation. A populated
  `libretro-thumbnails/Funtech_-_Super_Acan` repository already exists (with
  `Named_Boxarts`, `Named_Logos`, `Named_Snaps` and `Named_Titles`), so any
  additional artwork is contributed there, not to `retroarch-assets`.
- Neither icons nor thumbnails are required for the core download itself.

The name of the core must remain `funacan`: the shared library is
`funacan_libretro.<ext>`, the info file is `funacan_libretro.info`, and the
buildbot identifier is `funacan`.
