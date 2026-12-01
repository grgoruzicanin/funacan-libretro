# Berkeley SoftFloat provenance

## Upstream

- Package: Berkeley SoftFloat
- Release: Berkeley SoftFloat Release 3e
- Release date: 2018-01-20
- Author: John R. Hauser
- Project page: <https://www.jhauser.us/arithmetic/SoftFloat.html>
- Official archive: <https://www.jhauser.us/arithmetic/SoftFloat-3e.zip>
- Archive SHA-256:
  `21130ce885d35c1fe73fc1e1bf2244178167e05c6747cad5f450cc991714c746`
- License: BSD-3-Clause, see `COPYING.txt`
- Copyright: 2011-2018 The Regents of the University of California

## Vendored contents

The complete upstream `source/` directory is vendored byte-for-byte.  The
upstream `COPYING.txt`, `README.txt` and `README.html` are included at the
top level of this directory.  No upstream source file has been modified.

Local additions (not part of the upstream distribution):

- `platform.h` - byte-order, inline and compiler-intrinsic configuration
  for funacan's build targets.
- `softfloat.mk` - generated source list and compile flags for the build,
  derived from the upstream `build/template-FAST_INT64/Makefile`.
- `PROVENANCE.md` and `SHA256SUMS` - provenance documentation and inventory.

## Build configuration

- Specialization: `8086` (explicit-integer-bit 80-bit extended precision,
  matching the Motorola 68881/68040 extended format).
- `SOFTFLOAT_FAST_INT64` on every target (all supported compilers provide a
  64-bit integer type, including 32-bit targets).
- Upstream optional flags: `SOFTFLOAT_ROUND_ODD`, `INLINE_LEVEL=5`,
  `SOFTFLOAT_FAST_DIV32TO16`, `SOFTFLOAT_FAST_DIV64TO32`.
- The 8086 specialization provides `extF80_roundingPrecision`,
  `softfloat_roundingMode`, `softfloat_detectTininess` and
  `softfloat_exceptionFlags`. The public test suite checks the library
  directly; Funacan's 68000 core does not emulate an FPU.

## Verification

`SHA256SUMS` records the SHA-256 of the current vendored tree, including
the upstream notices and the local additions, but not the manifest itself.
Run `(cd deps/softfloat && sha256sum -c SHA256SUMS)` to check it. To compare
the source against a fresh official archive, first verify its SHA-256 above:

```sh
unzip SoftFloat-3e.zip
diff -ru SoftFloat-3e/source deps/softfloat/source
```

The diff must be empty.  The generated `softfloat.mk` can be regenerated
from the upstream `build/template-FAST_INT64/Makefile`; see the comment at
the top of that file.

## SPDX

Upstream files retain their BSD-3-Clause headers.  The local additions
(`platform.h`, `softfloat.mk`, `SHA256SUMS`, this file) are identified as
`BSD-3-Clause` where an SPDX header applies; they contain no upstream code
changes.
