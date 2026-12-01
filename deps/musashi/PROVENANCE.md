<!--
Copyright (C) 2026 Funacan contributors.
SPDX-License-Identifier: MIT
-->

# Musashi provenance

## Upstream

- Project: Musashi, a portable Motorola M680x0 emulation engine
- Repository: <https://github.com/kstenerud/Musashi>
- Base commit: `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd`
  (2026-03-08, "Merge pull request #117 from eschaton/eschaton/ptrdiff_t")
- Package version: 4.10 (`readme.txt`; `m68kcpu.h` still labels the core 4.5)
- The retained Musashi portions carry Karl Stenerud's MIT notice. See
  `LICENSE`, `readme.txt` and the upstream file headers.

## Licensing of local changes

The [MIT grant](LICENSE) for Funacan contributions covers `m68kmake.c`,
the generated `m68kops.c` and `m68kops.h` (including timing changes carried
over from `m68k_in.c` into the output), and `MODIFICATIONS.md` and
`PROVENANCE.md`. The local edits in `m68k_in.c` itself and all other
Funacan-authored Musashi changes remain GPL-3.0-or-later. The combined
Funacan core is distributed under GPL-3.0-or-later.

## Vendored subset

`m68k.h`, `m68k_in.c`, `m68kconf.h`, `m68kcpu.c`, `m68kcpu.h`,
`m68kmake.c`, `m68kops.c`, `m68kops.h`, `readme.txt`, `history.txt`,
`Makefile` and `.gitignore`.

The original examples, test suite and disassembler are not vendored.
`UPSTREAM.sha256` records the upstream hashes for the retained files;
`SHA256SUMS` records the current files.

## Local modifications

See [MODIFICATIONS.md](MODIFICATIONS.md) for the per-file list of changes
in the Funacan snapshot dated **2026-11-30**. The local
changes add Super A'Can 68000 bus timing, cycle-table corrections, read/write
phase hooks, exception-PC tracking and instruction-hook IRQ polling.
`m68kmake.c` generates the opcode tables from `m68k_in.c` and emits the MIT
SPDX identifier and both upstream and Funacan copyright notices.
`m68kcpu.h` uses the external Berkeley SoftFloat 3e headers for Musashi's
extended-precision register type.

## FPU removal

The historical `m68kfpu.c` implementation was derived in part from older,
non-free MAME versions. Later, non-identical MAME files carry BSD-3-Clause
notices; neither those notices nor Musashi's general MIT notice establish
permission to redistribute the historical derivative under those terms.
The implementation and its FPU-enabled build are excluded from Funacan's
distributed source. Musashi's FPU opcode entry points in `m68kcpu.c` raise
the F-line exception; the 68000 has no FPU.

## MAME PMMU removal

The removed `m68kmmu.h` matches Musashi commit
`91878a8c8f87f656f35c0a9f2e2a1e62db4275c5` (2021-08-15),
which adapts MAME's `src/emu/cpu/m68000/m68kmmu.h` at MAME commit
`fa216ba6f9a5cbd3aa7b6aa9770503a7f7cee048` (2009-11-14) to the global
`m68ki_cpu` context. At that time MAME was distributed under its non-free
license (`docs/license.txt`: "Redistributions may not be sold...").
MAME later marked its then-current PMMU file BSD-3-Clause in
`973608485b4e90555fe2db3dd94721d2afdbc8e1` (2015-05-12), but that header
does not establish GPLv3 compatibility for the historical revision.

The 68000 has no PMMU and `PMMU_ENABLED` can never become set in this
configuration. `m68kcpu.c` provides two local stubs:

- `pmmu_translate_addr()` returns its argument. It is unreachable because
  nothing sets `PMMU_ENABLED`.
- `m68881_mmu_ops()` raises the F-line exception, matching what a 68000 does
  with a PMMU opcode.
