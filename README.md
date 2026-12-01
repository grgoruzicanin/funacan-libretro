# Funacan

**Funacan** is a Libretro core for the **Funtech Super A'Can** (Chinese:
超級金剛 / 敦煌 Super A'Can), the 16-bit Taiwanese console released in 1995.
It is written in portable C++17, runs inside RetroArch and other libretro
frontends, and is licensed under the **GNU GPL version 3 or later**
(SPDX: `GPL-3.0-or-later`).

**[Downloads on GitHub Releases](https://github.com/grgoruzicanin/funacan-libretro/releases)** · [Installation](#installation)

The core boots through the console's own BIOS, emulates the UM6618 video ASIC
and UM6619 sound ASIC, and exposes the original two-controller layout through
the RetroPad. See [the accuracy model](docs/accuracy.md#clocks-and-frame-timing)
for the clock evidence and remaining assumptions.


## Features

- Original four-file BIOS boot; missing, truncated or mismatched BIOS files
  are rejected with a clear error.
- 68000 main CPU (Musashi, 68000 mode) with 684 modeled machine clocks per
  scanline, 262 lines per frame and a modeled 59.9227434 Hz frame rate.
  Executed instruction clocks, bus waits and carried instruction overshoot are
  tracked separately so timers and the beam advance in the right order.
- 6502-family sound CPU modeled at 3,579,545 Hz, interleaved with the 68000 at
  instruction granularity. The interpreter implements W65C02 timing and
  opcodes and passes every populated file in the W65C02 corpus (254 opcode
  files, 2,540,000 vectors); the WAI and STP files are empty in the published
  corpus and are tested separately. The UM6619 RTL models an NMOS 6502 with
  BCD enabled, and the retail code exercised in the test set uses only
  NMOS-compatible opcodes and no decimal mode. See
  [independent CPU verification](docs/testing.md#independent-cpu-verification).
- UM6618 video: four tilemap layers, rotate/zoom layer (including 1bpp boot
  layout and linear bitmap mode), up to 128 sprite descriptors with direct
  mode, scaling, mosaic, masks and blending, two window clippers, priorities
  and additive composition. The FPGA model has a 128-entry descriptor table;
  the available recordings show at most 45 valid descriptors and 34
  overlapping on one line, so no separate 32-per-line/320-per-frame limit is
  imposed.
- UM6619 audio: 16 PCM channels, 8-bit unsigned samples, 16.16 phase
  accumulators, attack/decay/sustain/release envelopes, loop/one-shot/DMA
  streams, sample interrupt, programmable timer, and the 44,744.3125 Hz native
  output rate.
- Both DMA engines: two host channels (including 16-byte wrapping, fixed
  source and descending modes) and the sprite/video DMA, including a sprite
  command triggered by a host DMA writing the video registers. Transfers are
  scheduled as four-clock read/write phases, so destination data becomes
  visible as each bus cycle completes while the CPU remains halted. DMA
  addresses are programmed values; each bus cycle drives the 68000's word
  address and byte lanes, so an odd programmed pointer still steps and wraps
  as written while the access itself stays inside the target region.
- Free-running counter modes, raster line comparator, vblank/line IRQs, sound
  mailbox IRQs and 6502 NMI.
- 68000 exception handling always runs inside a live address-error recovery
  context, including STOP wake-up and schedule-event interrupt polling; a
  second fault before a handler instruction begins halts the CPU until reset.
- Battery-backed cartridge SRAM, exposed as RetroArch's save RAM for
  cartridges that use it.
- Deterministic, versioned save states with ROM fingerprint and CRC32.
- Two serial controller ports, with firmware-populated shared-RAM polling.
- NTSC timing; 256- and 320-pixel modes; hardware overscan crop.

## BIOS files (required)

Funacan does **not** include or download BIOS files. Obtain them legally and
place all four files in RetroArch's system directory under `funacan/`
(`<system>/funacan/`), the recommended layout and the one declared by
`funacan_libretro.info`. A flat layout in `<system>/` is accepted as a
fallback.

| File | Size | SHA-1 | MD5 | Required |
|---|---:|---|---|---|
| `internal_68k.bin` | 4096 | `a8e75633662978d0a885f16a4ed0f898f278a10a` | `53c4343e062bb3b337370bbb58e64d16` | yes |
| `internal_6502_1.bin` | 8192 | `8bf17bf311afeb9974bee058ba63eef5e8b6f5c1` | `c5bab9c8148578cda8a7bc6098e7fb52` | yes |
| `internal_6502_2.bin` | 8192 | `ab8f15506308b89d2f8ef01b88aa2595d4e1e779` | `3938e12dae1845046b3f2fa023a6a56a` | yes |
| `umc6650.bin` | 16 | `f94805457976d60b91e8df18f9f49cccec77be78` | `9172d579799db373cab42638e9bc01d3` | yes |

CRC32 is also checked by the core. A file with the right size but wrong
checksum is rejected rather than silently used. The expected CRCs are:

```
internal_68k.bin      8d575662
internal_6502_1.bin   fc9fb05f
internal_6502_2.bin   bf950ab7
umc6650.bin           0ba78597
```

## Cartridges

Supported extensions: `.bin`, `.rom`. RetroArch can load them from `.zip`
archives; the frontend extracts the archive because the core needs a real file
path. Use a combined image when loading from an archive.

- **Byte order:** native 68000 big-endian dumps and the usual word-swapped
  dumps are both detected automatically. The detection scores the first 64
  exception vectors and the initial stack pointer.
- **Organization:** short program ROMs mirror within the 2 MiB program
  window. Exact mirrored overdumps of recognized short ROMs are equivalent
  to the shorter files. Odd lengths and files larger than 4 MiB are rejected.
- **Sango Fighter and Super Light Saga / Super Dragon Force:** use a
  combined image (program ROM first), or load the 2 MiB program ROM with a
  separate data ROM next to it. Use `<program-stem>.dat`, or a known chip dump
  name such as `08002.bin` for Sango Fighter or `08007.1.bin` for Super Dragon
  Force. The program and data must match the expected contents, regardless
  of filename and byte order. A recognized program ROM requires matching data
  whether combined or split; a missing or unrelated companion is never attached.
- **Custom and patched images:** use a combined file with both chips in the
  same byte order. If the program is recognized but the data is intentionally
  different, enable **Allow Unverified Combined ROM Data** and reload. The
  core warns and uses [generic mapping](#core-options) rather than the retail
  profile. If content fails before the option is accessible, set
  `funacan_allow_unverified_data = "Enabled"` in the frontend's core options
  file before loading. This option never enables unverified split files.
  Homebrew and combined images with an unrecognized program already use
  generic mapping and do not need the override.
  A matching filename beside an unrecognized program can trigger a warning,
  but the core does not attach it.

The twelve tested game images represent the twelve known retail titles and
include an English-patched version of Rebel Star; they are listed in
[`docs/compatibility.md`](docs/compatibility.md). The files are not included.

## Installation

### RetroArch Core Downloader

The core is intended for the Libretro buildbot and Core Downloader, but it has
not yet been qualified for either. Until it appears there, install it
manually.

### Manual installation on desktop

1. Build the core or extract the release archive for your platform and
   architecture: `funacan_libretro.so` (Linux), `funacan_libretro.dll`
   (Windows), or `funacan_libretro.dylib` (macOS).
2. Copy it into RetroArch's `cores/` directory.
3. Copy `funacan_libretro.info` into RetroArch's `info/` directory.
4. Copy the four BIOS files to `<system>/funacan/`.
5. Load a cartridge: **Load Content** → select the `.bin`/`.rom`/`.zip` →
   choose **Funtech - Super A'Can (Funacan)**.

### Android

Choose the release archive for your device's ABI and extract
`funacan_libretro_android.so`. For a local NDK build, use a copy of
`libs/<abi>/libfunacan_libretro.so` named `funacan_libretro_android.so`.
The library is not an APK: you need a frontend build that permits installing
external cores. Use its core installer if available rather than assuming
the app's `cores/` directory is writable. Set up the four BIOS files in the
frontend's system directory as described above.

### iOS / iPadOS and tvOS

The releases contain ARM64 device libraries, not installable apps or
simulator builds. They require a compatible frontend that can bundle or load
the core under the platform's code-signing rules. The desktop copy-to-`cores/`
steps do not apply to a stock app.

### Web / Emscripten

`funacan_libretro.wasm` is a side module, not a standalone web app. Use a
compatible Emscripten libretro frontend built as a `MAIN_MODULE` that can load
it. Frontends that link their cores statically need the archive described
in [Building](#building) instead.

### Other libretro frontends

Funacan does not require RetroArch-specific extensions. In addition to the
standard callbacks, the frontend must provide a system directory for the BIOS,
pass a real filesystem path to the cartridge (`need_fullpath = true`), and
accept the `XRGB8888` pixel format.

## Building

Requirements: a C99 compiler, a C++17 compiler, GNU make and a POSIX shell.
There are no external library dependencies. Musashi is vendored; the core
uses SoftFloat headers for Musashi's context layout, but only the standalone
SoftFloat test builds and links the library.

```bash
make                           # host Linux/BSD: funacan_libretro.so
make platform=osx              # macOS: funacan_libretro.dylib
make platform=win              # MinGW-w64: funacan_libretro.dll
make platform=ios-arm64        # iOS / iPadOS device
make platform=tvos-arm64       # tvOS
make platform=emscripten-wasm  # Emscripten: funacan_libretro.wasm
```

Cross-compiling:

```bash
make platform=win CC=x86_64-w64-mingw32-gcc CXX=x86_64-w64-mingw32-g++
make CC=aarch64-linux-gnu-gcc CXX=aarch64-linux-gnu-g++
```

Android uses the NDK's `ndk-build` with the supplied JNI files:

```bash
ndk-build -C jni APP_ABI="arm64-v8a armeabi-v7a x86_64 x86"
# → libs/<abi>/libfunacan_libretro.so
```

For Android distribution, use NDK r27 or newer. `jni/Application.mk`
enables flexible page sizes for r27; both CI pipelines check that the
`arm64-v8a` and `x86_64` cores have 16 KiB-compatible ELF load segments
before publishing. The 32-bit ABIs retain their normal 4 KiB alignment.
To check a local build:

```bash
python3 tools/check_android_alignment.py \
  libs/arm64-v8a/libfunacan_libretro.so libs/x86_64/libfunacan_libretro.so
```

The Apple device builds require Xcode with the `iphoneos` or `appletvos` SDK.
They produce ARM64 libretro libraries, not signed apps or simulator builds.
On macOS, use `APPLE_ARCH=x86_64` or `APPLE_ARCH=arm64` to select an architecture
explicitly. `win32` and `win64` are aliases for `win`; select the matching
MinGW-w64 compiler for a cross-build.

The GitHub Web build is a wasm32 side module for a compatible Emscripten
libretro frontend (`MAIN_MODULE`, Emscripten 3.1.69 in CI), not a standalone
web page. For static linking, `emmake make platform=emscripten` produces the
`funacan_libretro_emscripten.bc` archive used by Libretro's RetroArch Web build.

The `Makefile` honours `CC`, `CXX`, `AR`, `CFLAGS`, `CXXFLAGS`, `LDFLAGS`, `EXTRA_CFLAGS`,
`EXTRA_CXXFLAGS`, `EXTRA_LDFLAGS`, `BUILD_DIR` and `TARGET`. The libretro version
string includes a revision from `git describe --always --dirty` in a Git
checkout, with `-dirty` for modified tracked files. Ordinary source exports
without Git metadata report `unknown`. When rebuilding from a Funacan release
source archive with `make`, pass `GIT_REV` set to the `Revision:` value in
`RELEASE.txt` to reproduce that revision string. The compiler command line is
part of the build identity, so a changed flag or revision rebuilds every
object. Byte-identical outputs have been verified for the configurations
listed under [Build reproducibility](docs/testing.md#build-reproducibility),
using matching source revisions, toolchains, flags and output names.

### Tests

```bash
make test
```

runs component and bus tests for the 6502 interpreter, pad serial protocol,
PPU tile path and ROZ map sizing, cartridge byte-order detection, UM6650 key
and battery SRAM. It also runs the 68000 bus-wait/interrupt/DMA timing,
address-error, trace, APU wake-up, mid-DMA state restore and CPU-verifier
negative tests, plus `test_softfloat` (38 checks, including a C/C++ ABI probe).
Funacan emulates a 68000 without an FPU. For a cross build, pass
`TEST_RUNNER='qemu-aarch64 -L /usr/aarch64-linux-gnu'` (or the matching
`qemu-arm` invocation) to `make test`.

An optional libretro frontend is built with `make frontend`; it can
run compatibility and state tests against user-supplied BIOS/ROM files:

```bash
make frontend
./build/unix/tests/funacan_frontend ./funacan_libretro.so game.bin 1200 \
  system=/path/to/system ppm=out.ppm wav=out.wav \
  press=START:1000:10
```

The example uses Linux; the frontend is under `$(BUILD_DIR)/tests`, with an
`.exe` suffix on Windows. `make clean` affects only the selected build tree
and core output. A custom `BUILD_DIR` also gets its own core output unless
`TARGET` is set explicitly.

`press=` takes RetroPad button names, not console labels: the A'Can A button
(bottom face) is RetroPad `B`, X (left) is `Y`, B (right) is `A` and Y (top)
is `X`.

To package a release, build from a clean Git checkout of the commit you
intend to distribute, then specify the target (not the host) platform and
architecture. The source archive includes committed files only. For example:

```sh
make dist VERSION=1.0.0 DIST_PLATFORM=linux DIST_ARCH=x86_64
python3 tools/check_release.py dist
```

Each `funacan-libretro-<version>-<platform>-<arch>.tar.gz` contains the core,
license notices, the complete corresponding source tarball, and a
`SOURCE.txt` with that tarball's name and SHA-256. Distribute the whole
archive, not the bare library. For NDK builds and other targets, see
[release packaging](docs/licensing.md#release-archives-and-source-access).

### CI and GitHub Releases

| Platform | Architectures |
|---|---|
| Windows | x86_64, i686 |
| macOS | x86_64, arm64 |
| Linux | x86_64, i686, aarch64 |
| Android | arm64-v8a, armeabi-v7a, x86_64, x86 |
| iOS / iPadOS | arm64 |
| tvOS | arm64 |
| Web / Emscripten | wasm32 |

Before tagging a new version, update `CORE_VERSION` in `Makefile.common`,
`jni/Android.mk`, and the fallback in `src/libretro/libretro.cpp`, plus
`display_version` in `funacan_libretro.info`. Run
`python3 tools/validate_info.py --release-tag v1.0.0` with the intended tag.
CI rejects a mismatch before packaging. Prerelease and build suffixes stay
in the package version; the core reports the tag's base version.

GitHub Actions uploads checked packages for all 14 targets. To publish a
GitHub Release, push a version tag such as `v1.0.0` on the intended commit.
The workflow waits for every build, then publishes all 14 packages plus the
standalone source archive and a `SHA256SUMS` file covering all 15 archives.
Download `SHA256SUMS` alongside the archives and run
`sha256sum --check SHA256SUMS` in their directory. If you downloaded only
some of the archives, use `sha256sum --check --ignore-missing SHA256SUMS`.
A tag such as `v1.1.0-rc.1` publishes a prerelease.
Branch pushes and pull requests build artifacts without publishing a release.
The matching [Libretro buildbot configuration](docs/integration/libretro-buildbot.md)
requires approval and onboarding by Libretro maintainers.

See [`docs/testing.md`](docs/testing.md) for the full test procedure and the
results obtained on the reference machine. The Libretro documentation page
source is [`docs/library/funacan.md`](docs/library/funacan.md).

## Controls

The Super A'Can pad has four face buttons in a diamond, two shoulders,
Select, Start and a D-pad. The A'Can labels are not in the RetroPad order
(RetroPad is B bottom, Y left, A right, X top), so the face buttons are
mapped by physical position, as Libretro expects:

| Super A'Can | RetroPad | Physical position |
|---|---|---|
| A | B | bottom (blue) |
| X | Y | left (green) |
| B | A | right (yellow) |
| Y | X | top (red) |
| L | L | left shoulder |
| R | R | right shoulder |
| Select | Select | left of Start |
| Start | Start | right of Select |
| D-pad | D-pad | left side |

Both controller ports are supported: RetroPad port 1 is the first A'Can
connector, port 2 is the second. No multitap is provided; the retail multitap
was never released.

## Core options

| Option | Values | Default | Notes |
|---|---|---|---|
| `funacan_overscan` | `Hardware`, `Full 240`, `Cropped 224` | `Hardware` | `Hardware` follows the game's `$F00008` bit 9 crop. `Full 240` always exposes all 240 lines; `Cropped 224` always hides the top and bottom eight lines, like a CRT. |
| `funacan_allow_unverified_data` | `Disabled`, `Enabled` | `Disabled` | Allows intentionally patched combined images whose recognized program has a trailing data ROM that does not match the expected retail data (size or CRC). The core warns and uses generic mapping; split data ROMs stay verified. Homebrew and unrecognized programs do not need it. Reload content to apply. |

The override applies only to combined images whose program ROM is recognized
and whose trailing data ROM does not match the expected retail data. Verified
combined images always keep their retail profile. The fallback uses the
legacy high-window mapping: the high ROM window addresses the data ROM from
offset zero, and the 32 KiB SAVE_RAM aperture is exposed to the frontend even
for titles that do not save. The core reports a warning, and the image has
its own fingerprint, so save states from the verified retail image will not
load with the patched image. See
[retail cartridge storage](docs/compatibility.md#retail-cartridge-storage).

There are no overclocking, sprite-limit, sound-style or accuracy-shortcut
options. The accurate hardware envelope path is always used.

## Save data

- **Battery SRAM:** loaded cartridges retain the low-byte SRAM window.
  The frontend saves those 32 KiB as a normal `.srm` only when the core
  [exposes SAVE_RAM](docs/compatibility.md#retail-cartridge-storage).
  SRAM survives reset and is included in save states either way.
- **Save states:** version 7 uses fixed-width fields and no host pointers.
  States are host-endian, tied to the cartridge by a 64-bit fingerprint,
  protected by CRC32 and validated before execution resumes. Versions 4–6
  cannot be loaded; retain the older core to use its states. This
  does not invalidate ordinary `.srm` battery saves. Loading is
  transactional: rejected states leave the current machine intact. See
  [`docs/accuracy.md`](docs/accuracy.md).

## Compatibility and accuracy

All twelve game images in the test set, one for each known retail title and
including an English-patched Rebel Star, boot through the BIOS, render their
attract/title sequences and accept controller input. Tested titles are listed
in [`docs/compatibility.md`](docs/compatibility.md); the accuracy model,
known approximations and measured timing are in
[`docs/accuracy.md`](docs/accuracy.md).

Highlights:

- 684 nominal machine clocks per line with continuous line events, 262 lines,
  59.9227434 Hz;
- STOP wakes at the FRC/line/mailbox event clock instead of at the next
  scanline; HALT/double-fault remains reset-only;
- exact 44,744.3125 Hz audio rate, 746–747 samples per frame with an exact
  aggregate, no resampling in the core;
- deterministic save-state round trips on every tested title;
- 68000/6502, video, audio, DMA and SRAM state included in the state;
  in-flight DMA transfers are serialized and resume after loading.

Known limitations are documented rather than hidden: the 68000 is
instruction-level rather than bus-cycle-level, DMA arbitration overhead is
modelled as a four-clock grant plus four-clock bus phases rather than every
async timing edge, the horizontal-position register is materialized when read
(so it reflects the last completed instruction or bus wait), and rare
sprite-mask/blend priority combinations may still differ from hardware.

## Troubleshooting

**“missing required BIOS file …”** — the core could not find
`internal_68k.bin` in `<system>/funacan/` (or the flat `<system>/` fallback).
Check the system directory in RetroArch's settings and the filenames.

**“unrecognised BIOS file …”** — the file exists but its size/CRC does not
match the known dump. Replace it with a known-good copy.

**“save state belongs to a different cartridge”** — save states are tied to
the normalized cartridge fingerprint. Equivalent supported dump layouts may
share save states, but unrelated or modified cartridge images may not.

**Black screen after loading** — check RetroArch's log for a BIOS/ROM error.
The core does not use an internal fallback ROM.

**No controller input** — the game may still be in its boot/attract sequence.
The A'Can BIOS takes several seconds; press Start only after the title screen
appears. Both game-specific direct polling and the serial sound-CPU protocol
are implemented.

**Crackling or pitch drift** — ensure the frontend is not forcing an
incompatible sample rate. Funacan reports 44,744.3125 Hz and lets RetroArch's
audio driver resample.

## Project layout

```
src/              core implementation
  bus/            68000 bus, host registers, DMA, FRC, SRAM, cartridge
  video/          UM6618 PPU and mixer
  sound/          UM6619 APU and 6502-family CPU
  libretro/       libretro API
deps/musashi/     vendored 68000 core (MIT, locally patched)
deps/softfloat/   Berkeley SoftFloat 3e (BSD-3-Clause)
deps/libretro/    canonical libretro.h (MIT)
tests/            component tests and optional libretro frontend
docs/             user, accuracy, compatibility and integration documents
jni/              Android NDK build
```

## Author and contact

Funacan is authored and maintained by Grgo Ružičanin. Report bugs and feature
requests through [GitHub Issues](https://github.com/grgoruzicanin/funacan-libretro/issues).

## License and credits

Funacan is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version. The combined core is `GPL-3.0-or-later`; see [`LICENSE`](LICENSE).
The [Musashi license notice](deps/musashi/LICENSE) identifies the specific
Funacan contributions that are available under MIT.

Third-party notices are in [`NOTICE.md`](NOTICE.md); the dependency audit and
exact provenance are in [`docs/licensing.md`](docs/licensing.md). In
particular:

- Musashi 68000 core, Copyright Karl Stenerud, MIT upstream;
- Berkeley SoftFloat Release 3e, Copyright the Regents of the University of
  California, BSD-3-Clause;
- libretro API header, Copyright the RetroArch team, MIT;
- Super A'Can Emulator, Copyright ACR-GD, MIT (portions adapted);
- MAME Super A'Can driver, BSD-3-Clause (behavioural reference only; the
  driver is not shipped);
- MiSTer Super A'Can FPGA core, GPL-2.0-only (hardware behaviour reference only;
  no RTL or translated code is included).

The Super A'Can, its BIOS and its games are the property of their respective
rights holders. This project is not affiliated with or endorsed by Funtech,
UMC or the original developers.
