# Licensing and dependency provenance

Funacan is distributed under `GPL-3.0-or-later`.  This document records the
audit behind `NOTICE.md` and the exact provenance of every third-party
component shipped in the source tree.

## Inventory

| Component | Version / revision | License | Distribution |
| --- | --- | --- | --- |
| Musashi | `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd` | MIT upstream; local terms below | vendored, locally patched |
| Berkeley SoftFloat | Release 3e, 2018-01-20 | BSD-3-Clause | vendored unmodified |
| libretro API header | libretro-common `d9597c359a5ca8399a4e244f816e7e975a92a2aa` | MIT | vendored unmodified |
| Libretro Docs RetroPad icons | `f25e7dda983271162e4bbb8ca247129d361f8f77` | MIT | documentation only; [provenance](image/retropad/PROVENANCE.md) |
| Super A'Can Emulator | `219b1b86904177c8f25d11c103fd3f090072b11e` | MIT | adapted portions |
| MAME Super A'Can driver and UM6619 devices | `d66c1c77e0fb60605b88208e65b58178987ab148` | BSD-3-Clause | reference only |
| MiSTer Super A'Can | `59ba2750592f825aee73003142209c9f0f4d1cf6` | GPL-2.0-only | reference only |
| SingleStepTests 65x02 | external corpus | MIT | not distributed |

The project's license is in `LICENSE`; `NOTICE.md` has the third-party
terms and credits for the components shipped in the current source tree.
Per-directory provenance is in the dependency directories.

## Musashi

The vendored base is Musashi commit
`313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd` (2026-03-08).  The local changes
are the Super A'Can 68000 bus-timing integration, the 68000-only
configuration, the external SoftFloat header integration and the removal
of the historical FPU and PMMU implementations. The upstream Musashi MIT
notice is retained in `deps/musashi/LICENSE`, `readme.txt` and the upstream
headers that carry it. Funacan's contributions to the opcode generator and
its generated files, including the timing changes in the generated output,
and to `MODIFICATIONS.md` and `PROVENANCE.md` are MIT. Other local changes
remain GPL-3.0-or-later. See [the Musashi license](../deps/musashi/LICENSE)
for the exact scope.

The retained Musashi files were audited. `m68k.h`, `m68k_in.c`,
`m68kconf.h`, `m68kcpu.c`, `m68kcpu.h` and `m68kmake.c` carry the upstream
MIT header; `readme.txt` contains the Musashi MIT text; `history.txt` is
upstream documentation; generated `m68kops.c`/`m68kops.h` now carry a
MIT SPDX header with upstream and Funacan copyright notices, emitted by
`m68kmake.c`. See
[`PROVENANCE.md`](../deps/musashi/PROVENANCE.md) and
[`MODIFICATIONS.md`](../deps/musashi/MODIFICATIONS.md).

### FPU removal

The [historical FPU implementation](../deps/musashi/PROVENANCE.md#fpu-removal)
and the build that exercised it are not distributed. The general Musashi
MIT notice and the BSD-3-Clause notices on later, non-identical MAME
files do not establish a grant for the historical derivative. The 68000
core retains only F-line exception stubs.

## Berkeley SoftFloat 3e

`deps/softfloat` is the complete upstream `source/` tree from the official
Release 3e archive, plus the upstream `COPYING.txt`, `README.txt` and
`README.html`.  The archive SHA-256 is:

```
21130ce885d35c1fe73fc1e1bf2244178167e05c6747cad5f450cc991714c746
```

`deps/softfloat/SHA256SUMS` records every vendored upstream file. No
upstream source file is modified.

Local additions:

- `platform.h`: endianness, inline semantics and compiler intrinsics for the
  build.  All funacan targets are little-endian; the big-endian branch is
  retained for portability.
- `softfloat.mk`: source list and flags derived from the upstream
  `build/template-FAST_INT64/Makefile`.
- `SHA256SUMS`, `PROVENANCE.md`.

The standalone test build uses the `8086` specialization with `SOFTFLOAT_FAST_INT64`,
`SOFTFLOAT_ROUND_ODD`, `INLINE_LEVEL=5`, `SOFTFLOAT_FAST_DIV32TO16` and
`SOFTFLOAT_FAST_DIV64TO32`.  The 8086 specialization supplies the explicit
integer-bit 80-bit extended format and `extF80_roundingPrecision`.

## MAME PMMU removal

The old `deps/musashi/m68kmmu.h` adapted a MAME revision published under
its then non-free license. Later MAME PMMU headers do not establish GPLv3
compatibility for that exact older revision. See the [PMMU audit and
revisions](../deps/musashi/PROVENANCE.md#mame-pmmu-removal).

The file was therefore removed.  `deps/musashi/m68kcpu.c` now provides:

- `pmmu_translate_addr()` returning its input; it is unreachable because
  nothing sets `PMMU_ENABLED` in the 68000 configuration.
- `m68881_mmu_ops()` raising the F-line exception, as a 68000 does for a
  PMMU opcode.

## MiSTer audit

The MiSTer core is GPL-2.0-only, which is incompatible with GPL-3.0.  The
audit therefore checked that no MiSTer implementation was incorporated:

- The source tree contains no `.sv`, `.v`, `.vhd`, `.qsf`, `.qpf`, `.bit` or
  `.rbf` files and no `deps/mister` directory.
- No retained source uses Verilog structure or naming: no `um6618_*` or
  `um6619_*` module/port names, `always @`, `posedge`, `endmodule`,
  `input wire`, `output reg`, `wire [` or `reg [` idioms.
- The UM6618 renderer in `src/video/ppu.cpp` is an immediate-mode decoder
  with software tile-row caches, not a translation of the RTL's line-buffer
  pipeline.  The UM6619 sampler in `src/sound/apu*.cpp` is a C++ event
  model with per-channel state arrays, not the RTL's `mstate` sequencer.
- The bus/CPU scaffolding and 65C02 interpreter are adapted from the
  MIT-licensed Super A'Can Emulator, not from the RTL.
- The RTL was consulted only for observable behaviour: timing constants,
  register semantics, sprite masks and envelope rates.  Facts and register
  layouts are not copyrightable expression, and the attribution is retained
  in `NOTICE.md`.

## MAME behavioural reference

The MAME Super A'Can driver and UM6619 devices were read at commit
`d66c1c77e0fb60605b88208e65b58178987ab148` for register layouts and
implementation behaviour.  They are not copied and are not a build
dependency.  These software comparisons are not independent hardware
evidence; controller evidence and its limits are documented in
`docs/accuracy.md#controllers`.

## Super A'Can Emulator

The initial bus and 68000 scaffolding, the 65C02 interpreter and the BIOS
loader were adapted from commit `219b1b86904177c8f25d11c103fd3f090072b11e` of
<https://github.com/second-save/superacan-emulator> (MIT, Copyright (c)
2026 ACR-GD). The Funacan snapshot dated **2026-11-30** carries per-file
attribution in `src/bus/bus.cpp`, `src/bus/bus.h`, `src/machine.cpp`,
`src/libretro/libretro.cpp` (BIOS directory lookup) and `src/sound/m6502.h`.
See [`NOTICE.md`](../NOTICE.md#super-acan-emulator) for the full MIT notice.

## Prohibited dependencies

The following are not permitted in the tree:

- GPL-2.0-only or other GPL-3.0-incompatible code (including MiSTer RTL).
- Non-free or non-commercial licenses (including the pre-2015 MAME license).
- Historical derivatives with unresolved redistribution terms, including
  the removed Musashi FPU implementation.
- The previous internal SoftFloat copy, whose custom indemnification clause
  raised GPL compatibility concerns.
- FPGA RTL, bitstreams, BIOS images, cartridge images or save files.

## Dependency manifests

Each vendored directory has a current-file inventory and, where
applicable, a separate record of upstream file hashes:

- `deps/softfloat/SHA256SUMS`: every file in `deps/softfloat` except the
  manifest itself; `PROVENANCE.md` pins the official Release 3e archive
  SHA-256 (`21130ce8...714c746`).
- `deps/musashi/SHA256SUMS`: the current vendored Musashi files;
  `UPSTREAM.sha256` holds the file hashes from the pinned upstream commit
  `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd`, and `MODIFICATIONS.md` lists
  every intentionally modified or added file.
- `deps/libretro/SHA256SUMS`: `libretro.h`, `LICENSE` and `PROVENANCE.md`;
  `PROVENANCE.md` pins the upstream commit, blob and `libretro.h` SHA-256.

To verify a local inventory manually, run `sha256sum -c SHA256SUMS` from
the corresponding dependency directory.

## Test-only external tools

SingleStepTests `65x02` (MIT) and Berkeley TestFloat 3e (BSD-3-Clause) are
used for verification but are not vendored or required to build the core.
The TestFloat archive used for the recorded run is:

- URL: <https://www.jhauser.us/arithmetic/TestFloat-3e.zip>
- SHA-256: `6d4bdf0096b48a653aa59fc203a9e5fe18b5a58d7a1b715107c7146776a0aad6`

The exact build/run commands and counts are in
[`testing.md`](testing.md#testfloat-3e).

## Release archives and source access

`make dist VERSION=<version> DIST_PLATFORM=<platform> DIST_ARCH=<arch>`
builds the core and creates the following in `dist/` (or `DIST_DIR`):

- `funacan-libretro-<version>-src.tar.gz`: clean source archive, including
  the vendored dependency trees, tests, tools, license notices and
  provenance manifests; it excludes `.git`, build trees, objects, prebuilt
  libraries and ROM/BIOS/save files.
- `funacan-libretro-<version>-<platform>-<arch>.tar.gz`: the core binary,
  project and dependency license notices, `funacan_libretro.info`, the
  complete source tarball embedded as-is, and `SOURCE.txt` naming that
  tarball and its SHA-256. A recipient needs only this binary archive.

Release packaging requires a clean Git checkout: no staged or unstaged
changes and no non-ignored untracked files. Ignored build outputs and local
ROMs can be present but are not included. Source files and notices are read
from the `HEAD` commit, not the working tree. Packaging rejects symbolic
links, tracked ROM/BIOS/save data, and any tracked file under the top-level
`system/`, `bios/` and `roms/` directories, regardless of filename. Put custom
output directories outside the checkout or ignore them in Git.

Use the target platform and architecture, including for cross-builds
(e.g. `windows/i686` or `linux/aarch64`). For an NDK build, package each
ABI from the checkout used to build it:

```sh
python3 tools/package_release.py --version 1.0.2 --platform android \
  --arch arm64-v8a --core libs/arm64-v8a/libfunacan_libretro.so
python3 tools/check_release.py dist
```

The Android archive contains `funacan_libretro_android.so`, matching the
intended Libretro distribution name. Packaging does not rename the local
NDK output in `libs/<abi>/`.

Run the checker from a checkout containing the commit recorded in
`RELEASE.txt` (fetch that commit if needed). It checks the source inventory
and contents against that commit, verifies the embedded digest and matching
release metadata, and rejects extra members, links, prohibited data, build
artifacts and the historical Musashi FPU files.
When rebuilding from an extracted source archive with the top-level Makefile,
pass `GIT_REV` from its `RELEASE.txt` to retain the original runtime revision.
GitHub CI uploads checked packages, not bare cores. All targets embed the
same checked source archive (`--reuse-source`), including when built on
different runners. A version-tag push publishes the checked packages and
standalone source together. When publishing elsewhere (including a third-party
build service), distribute the matching source and notices for that service's
build; don't pair it with source from another build.

## CI architecture matrix

The GitHub workflow runs `make test` on Linux x86-64, Linux i686 and AArch64
(QEMU user), and on both macOS architectures. It cross-builds
Windows i686/x86-64, four Android ABIs and ARM64 iOS/iPadOS and tvOS device
libraries. The Emscripten job links and runs a minimal libretro frontend
under Node for both the wasm32 side module and the static Web archive.
See the [full matrix](../README.md#ci-and-github-releases).


## SPDX identifiers

- Project source: `GPL-3.0-or-later`, except where stated otherwise.
- Musashi opcode generator, generated opcode files and provenance documents:
  `MIT` (see [the Musashi license](../deps/musashi/LICENSE)).
- Vendored SoftFloat additions: `BSD-3-Clause`.
- Vendored upstream files retain their original license headers.
- `funacan_libretro.info` advertises `license = "GPLv3"` for the combined
  core; the "or later" grant is stated in `NOTICE.md`, `README.md` and this
  document.

## Verification

```sh
python3 tools/validate_info.py
make test
make test-tools
```

The metadata validator checks the `.info` file, repository hygiene, and,
when given `--core`, the corresponding native core's advertised metadata.
Dependency notices and provenance are maintained separately.
