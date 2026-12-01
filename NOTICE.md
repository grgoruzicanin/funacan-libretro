# funacan notices

funacan is Copyright (C) 2026 Grgo Ružičanin and funacan contributors and is
distributed under the GNU General Public License, version 3 or (at your
option) any later version (SPDX: `GPL-3.0-or-later`).  See `LICENSE`.

The core is an independent C++ implementation of the Funtech Super A'Can.
Hardware behaviour was studied from public research, the MAME Super A'Can
driver, the MiSTer Super A'Can FPGA core, and the existing Super A'Can
Emulator.  No FPGA RTL, BIOS image or game image is included in this
repository.

## Third-party components

| Component | Version / provenance | License | Shipped |
| --- | --- | --- | --- |
| Musashi 68000 core | commit `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd` | MIT upstream; local terms below | yes |
| Berkeley SoftFloat | Release 3e (2018-01-20) | BSD-3-Clause | source and headers only |
| libretro API header | libretro-common commit `d9597c359a5ca8399a4e244f816e7e975a92a2aa` | MIT | yes |
| Libretro Docs RetroPad icons | [libretro/docs commit `f25e7dda983271162e4bbb8ca247129d361f8f77`](https://github.com/libretro/docs/tree/f25e7dda983271162e4bbb8ca247129d361f8f77/docs/image/retropad) | MIT | documentation only |
| Super A'Can Emulator | commit `219b1b86904177c8f25d11c103fd3f090072b11e` | MIT | adapted portions |
| MAME Super A'Can driver and UM6619 devices | reference commit `d66c1c77e0fb60605b88208e65b58178987ab148` | BSD-3-Clause | no |
| MiSTer Super A'Can FPGA core | commit `59ba2750592f825aee73003142209c9f0f4d1cf6` | GPL-2.0-only | no |

The complete texts and provenance for the shipped components follow or are
referenced below.

## Provenance and local modifications

Exact base revisions, local patches and verification commands are recorded in:

- `deps/musashi/PROVENANCE.md`
- `deps/softfloat/PROVENANCE.md`
- `deps/libretro/PROVENANCE.md`
- `docs/image/retropad/PROVENANCE.md` (icons and adjacent MIT `LICENSE`)
- `docs/licensing.md` (audit method and dependency policy)

`deps/softfloat/SHA256SUMS` records the SHA-256 of every vendored upstream
SoftFloat file.  `deps/libretro/libretro.h` matches the upstream blob
`80d31f2e6bc00f590d24c3ccf24c0b0f3a216915`.  Musashi's local changes are
limited to the Super A'Can 68000 bus-timing integration, the 68000-only
configuration, the external SoftFloat header integration and the removal
of the historical FPU and PMMU implementations. The local modifications
are recorded for the **2026-11-30** Funacan snapshot in
[`deps/musashi/MODIFICATIONS.md`](deps/musashi/MODIFICATIONS.md).

`deps/softfloat` is Berkeley SoftFloat Release 3e with the `8086`
specialization. The core uses its headers for Musashi's context layout;
SoftFloat objects are linked only into the standalone test.

## MIT-licensed components

### Musashi

`deps/musashi` contains Musashi, a portable Motorola 680x0 emulator.  The
vendored base is commit `313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd`.
The original Musashi portions retain the MIT terms below. Funacan's
contributions in `m68kmake.c`, `m68kops.c`, `m68kops.h`, `MODIFICATIONS.md`
and `PROVENANCE.md` are also MIT, including timing code and data as
emitted into the generated opcode files. Other Funacan-authored changes
remain GPL-3.0-or-later. See [the Musashi license](deps/musashi/LICENSE)
for the scope of the MIT grant.

Copyright Karl Stenerud. All rights reserved.
Copyright (C) 2026 Funacan contributors (MIT-licensed local contributions).

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

### libretro API header

`deps/libretro/libretro.h` is the canonical libretro API header, vendored
unmodified from libretro-common commit
`d9597c359a5ca8399a4e244f816e7e975a92a2aa`.

Copyright (C) 2010-2024 The RetroArch team

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to
deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
sell copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

### Super A'Can Emulator

Parts of the initial bus and 68000 scaffolding, the 65C02 interpreter and
the BIOS loader were adapted from the Super A'Can Emulator, commit
`219b1b86904177c8f25d11c103fd3f090072b11e`:

<https://github.com/second-save/superacan-emulator>

The Funacan adaptations as of **2026-11-30** are credited in
`src/bus/bus.cpp`, `src/bus/bus.h`, `src/machine.cpp`,
`src/libretro/libretro.cpp` (BIOS directory lookup) and `src/sound/m6502.h`.

Copyright (c) 2026 ACR-GD

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## BSD-3-Clause components

### Berkeley SoftFloat Release 3e

`deps/softfloat` is the upstream Berkeley SoftFloat Release 3e source tree
(2018-01-20), vendored unmodified except for the local `platform.h`,
`softfloat.mk`, `SHA256SUMS` and `PROVENANCE.md` additions.  The official
archive SHA-256 is
`21130ce885d35c1fe73fc1e1bf2244178167e05c6747cad5f450cc991714c746`.

Copyright 2011, 2012, 2013, 2014, 2015, 2016, 2017, 2018 The Regents of the
University of California.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions, and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions, and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the University nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS "AS IS", AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE, ARE
DISCLAIMED.  IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

## MAME behavioural reference and removed CPU implementations

The MAME Super A'Can driver and UM6619 devices at
`d66c1c77e0fb60605b88208e65b58178987ab148` are behavioural references only;
none of their source is shipped. These software comparisons are not
independent hardware evidence; see `docs/accuracy.md#controllers`.

The historical MAME-derived FPU and PMMU implementations are not distributed.
Later MAME notices do not establish redistribution permission for those
historical files. See `deps/musashi/PROVENANCE.md` for the rationale.

## MiSTer Super A'Can FPGA core

The MiSTer UM6618/UM6619 RTL at commit
`59ba2750592f825aee73003142209c9f0f4d1cf6` was used as a hardware-behaviour
reference (timing constants, register semantics, sprite masks and envelope
rates).  It is not included in this repository, no RTL or translation of it
is linked into the core, and it is not a build dependency:

Copyright (c) 2026 Jamie Blanks, GPL-2.0-only.
See <https://github.com/MiSTer-devel/SuperACan_MiSTer>.

GPL-2.0-only is not compatible with GPL-3.0, so the RTL is deliberately kept out
of the source tree.  The audit method and findings are documented in
`docs/licensing.md`.

## Test data (not distributed)

The optional CPU verification uses the SingleStepTests 65x02 corpus
(<https://github.com/SingleStepTests/65x02>), Copyright (c) 2024 Thomas
Harte et al, MIT.  The corpus is external, is never committed, and is not
required to build or run the core.  Hardware recordings, BIOS images and
cartridge images used during development are also kept outside the
repository; only their derived measurements and documentation are committed.

## Trademarks and content

The Super A'Can, its BIOS and its games are the property of their respective
rights holders.  This project is not affiliated with or endorsed by Funtech,
UMC or the original developers.
