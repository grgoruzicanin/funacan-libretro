<!--
Copyright (C) 2026 Funacan contributors.
SPDX-License-Identifier: MIT
-->

# Musashi local modifications

Base: Musashi commit `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd`
(2026-03-08).  Upstream file hashes are in `UPSTREAM.sha256`; current
vendored hashes are in `SHA256SUMS`.

**Local modification date: 2026-11-30.** This is the date of the
Funacan snapshot containing the edits and removals listed below.

The MIT grant for Funacan contributions is limited to the generator
(`m68kmake.c`), its checked-in outputs (`m68kops.c`, `m68kops.h`), and the
two provenance documents (`MODIFICATIONS.md`, `PROVENANCE.md`). It covers
the timing code and data copied from `m68k_in.c` into the generated files
without changing the license of the local edits in the template itself.
See [LICENSE](LICENSE) for the full terms.

Files with local modifications from the base commit:

- `m68k.h` - `<stdint.h>` include and 68000 bus-timing API.
- `m68kconf.h` - `M68K_68000_BUS_TIMING` switch and PMMU-removal note.
- `m68kcpu.c` - bus-timing hooks, exception-PC tracking, instruction-hook
  IRQ polling and local stubs in place of the FPU and PMMU implementations.
- `m68kcpu.h` - bus-timing integration, `extFloat80_t` FPU registers,
  shared FPSR bit definitions, legacy integer aliases and the local
  SoftFloat 3e include order.
- `m68k_in.c` - timing-table corrections and read/write phase directives.
- `m68kmake.c` - read/write phase generation and generated-file headers.
- `m68kops.c`, `m68kops.h` - regenerated from the edited `m68k_in.c` and
  `m68kmake.c`.
- `Makefile` - upstream developer makefile updated for the external
  SoftFloat tree and FPU source removal.
- `.gitignore` - local developer ignores.
- `LICENSE`, `PROVENANCE.md`, `MODIFICATIONS.md`, `UPSTREAM.sha256`,
  `SHA256SUMS` - local provenance/license files.

Removed from the vendored base:

- `m68kmmu.h` - MAME PMMU implementation; see `PROVENANCE.md`.
- `m68kfpu.c` - historical MAME-derived FPU implementation; see `PROVENANCE.md`.
- `softfloat/` - the previous internal SoftFloat copy; replaced by
  `deps/softfloat`.

`readme.txt` and `history.txt` are unmodified upstream files.
