# Testing and verification

This page describes the verification workflow and the scope of the tested
1.0.0 tree. A cross-build is not a device test, and a deterministic run is
not evidence of complete hardware accuracy.

## Toolchain

| Component | Version |
|---|---|
| Host | Linux x86_64 (AMD EPYC, 16 cores) |
| GCC / G++ | 15.2.0 |
| Clang / Clang++ | 21.1.8 |
| MinGW-w64 | 13.0 (cross, x86_64) |
| aarch64-linux-gnu GCC | 15.2.0 (cross) |
| arm-linux-gnueabihf GCC | 15.2.0 (cross) |
| Android NDK | r27c (27.2.12479018) |
| QEMU user | 10.2.1 |
| Wine | 10.0 |
| RetroArch | 1.22.2 |
| MAME (reference only) | 0.289 |

## Builds

CI entries describe the checks configured in
[GitHub Actions](../.github/workflows/build.yml), not additional local
frontend or device tests.

| Target | Build | Runtime | Notes |
|---|---|:---:|---|
| Linux x86_64 GCC | ✅ | ✅ | native tests, benchmark, all games; CI runs `make test` and checks build reproducibility |
| Linux x86_64 Clang | ✅ | ✅ | tests and benchmark |
| Linux i686 | ✅ | ✅ | local `-m32` test frontend and benchmark; CI cross-builds and runs `make test` under QEMU |
| Linux aarch64 | ✅ | ✅ (QEMU) | 600-frame cross-architecture comparison; CI runs `make test` under QEMU |
| Linux ARMv7 | ✅ | ✅ (QEMU) | 600-frame cross-architecture comparison |
| Windows x86_64 | ✅ | ✅ (Wine) | Sango Fighter and malformed-state checks; CI cross-builds with MinGW-w64 |
| Windows i686 | CI | not run | MinGW-w64 cross-build |
| Android arm64-v8a / armeabi-v7a / x86 / x86_64 | ✅ | not run | NDK r27c; CI checks 16 KiB ELF load segment alignment on both 64-bit ABIs |
| macOS x86_64 / arm64 | CI | CI (`make test`) | native component and bus tests; no frontend test |
| iOS / iPadOS arm64 | CI | not run | device library; CI checks architecture and Mach-O platform |
| tvOS arm64 | CI | not run | device library; CI checks architecture and Mach-O platform |
| Web / Emscripten wasm32 | CI | CI (Node smoke tests) | minimal libretro frontend checks the side module and static archive; no browser test |

### Build reproducibility

Published binaries should identify the exact source revision. Local
qualification builds from a modified tree report `-dirty`; rebuilding does
not turn a modified tree into a clean release. Independent builds of the
Linux x86_64 GCC core, the Windows x86_64 DLL and all four Android ABIs were
byte-identical with matched revisions, toolchains, flags and output names.

A clean GCC build takes about 6 seconds on the reference host. Compile and
link settings are tracked separately: `build/<platform>/.build-config` covers
compiler identity, defines, compile flags and git revision, while
`.link-config` covers the target, platform/shared/link flags and extra
LDFLAGS. Changing a compile setting rebuilds objects; changing only a linker
flag relinks without recompiling. Test executables live under
`$(BUILD_DIR)/tests`, so `BUILD_DIR=/tmp/build-x make test` does not collide
with the default tree. `make -n -W src/crc32.h test` lists the CRC test
rebuild; the same header tracking applies to the component, bus and verifier
binaries. `make frontend` is the standalone frontend target; `make clean`
removes only the selected configuration. `make test-tools` also checks
isolated cleanup and parallel regeneration of missing Musashi opcode files.

## Component and bus tests

`make test` builds and runs:

- 6502 decimal-mode `ADC`/`SBC` results, decimal cycle penalty and flags;
- indexed page-cross timing, CMOS RMW/JMP timing, IRQ/NMI/BRK decimal
  clearing, WAI wake/return address and STP stopped state;
- ROZ row stride, clipping and X/Y wrap at 64 pixels for tiled code 0 at
  each of 2/4/8 bpp. Controls keep code 2 at 16×16 tiles and bitmap code 0
  at 256×256 pixels with a 256-byte pitch. These are model tests, not
  ASIC measurements;
- A 64-bit ROZ pixel oracle checks signed endpoints, wrapped table addresses
  and negative fractional coordinates in clipping and wrapping modes, before
  and after a mid-frame save/load that preserves the latched X origin;
- pad parallel/serial mapping (4,096 combinations on each port, independent
  clocks, latch snapshot, unused bits, retained register-edge/clear/overclock
  model and mid-stream save/load; model tests are not hardware measurements);
- shared pad RAM byte/word/long access, both ports, stopped-CPU staleness,
  writes, reset and save/load; ROM-independent 6502 publication and stale
  input between polls; RetroPad mapping;
- PPU 2bpp tile fetch; all 65,536 palette words through rendered output
  against a digital level table; separate cache invalidation and clean/dirty
  save/load round trips; palette-index wrap, zero-pen transparency, and
  blend-sprite pen addition;
- Both window spans in opaque and additive modes, including the exclusive
  right edge and sprite composition at equal and unequal priorities;
- Sprite X wrap at 512 and clipping to both display widths, with a pixel
  oracle checking source scaling, flip and mosaic phase across the wrap;
- CPU palette aperture endpoints, modeled byte lanes and raw bit-15 readback;
- cartridge byte-order auto-detection, mirrored short-ROM readback, UM6650
  key readback, battery SRAM lane mapping and persistence;
- 68000 bus accounting: a work-RAM read followed by `$F00004` returns H=8;
  an equivalent sound-RAM word read returns H=11 (six extra clocks elapsed
  before the H read);
- 68000 interrupt boundary: an FRC expiry during a NOP stacks the next NOP
  address, not the one after it;
- FRC preloaded to expire after the first four-clock NOP stacks `$FC0102`;
  a STOP woken by an FRC 500 clocks into line 0 leaves the handler with V=0
  (not the next scanline) and stacked PC `$FC0104`;
- continuous line crossing: at line 10 phase 680, eight more clocks advance
  to line 11 phase 4 and `$F00004` reports H=2; the level-4 latch is raised at
  that same boundary;
- H256/H320 beam reads before and after the active edge, the H320 dot-rate
  switch and the line wrap;
- 68000 trace exception vector and stacked return PC;
- 68000 address errors: 14-byte seven-word bus/address-error frame, next PC, odd access
  address, instruction register, read/write status; odd writes do not reach
  the bus; aligned word and WRAM-mirror boundary reads do not fault;
- host DMA: 8 clocks per word after a 4-clock grant, progressive data,
  destination values and pointer writeback;
- video DMA: 4 clocks per unit after the grant, data and pointer writeback;
- nested sprite DMA programmed by a host transfer, including the data copy and
  host register programming;
- nested sprite DMA suspends the host under the same grant and the host
  resumes with a source read (no second four-clock request); a video trigger
  during an active video command is queued and runs afterwards;
- a 512-word host burst spans six scanlines, the CPU resumes only after the
  last write, and the destination contains the full source pattern;
- a save state taken while a long transfer is in flight resumes identically;
- APU WAI wake-up: a timer interrupt at 1,280 sound-clock intervals wakes the
  6502 and its handler runs repeatedly during a 200,000-clock advance;
- startup `$F902` sound-timer preload: status changes at 8,950 sound
  clocks, not one main clock earlier; read acknowledges the IRQ and the
  next expiry toggles the phase back;
- APU stream timelines: an eager slot reference and the lazy scheduler agree
  across 40 seeded timelines of 400 operations each, including register and
  RAM activity, IRQ edges, WAI/STP, sample output and save/load;
- channel 5's deadline moves with zero/nonzero RAM writes and IRQ enable
  changes; host, sound CPU and host DMA writes exercise this path. A bulk
  advance can wake WAI at a terminating slot in a later sample period;
- APU sample-RAM visibility: a write after slot 0 but before the boundary
  still mixes the slot-time `0x80` byte (0 output, not 1905), while a write
  before a later voice's slot is visible to that voice;
- CMOS indirect JMP reads the high byte at `ptr+1` (no NMOS page wrap);
- CPU verifier negative tests: zero-test, short header, bad magic, huge
  declared count, count/actual mismatch, trailing bytes, truncated RAM and
  cycle lists, and a deliberate state mismatch.

Result:

```
component tests passed
bus tests passed
crc32 tests passed
m6502 verifier selftest passed
```

## Independent CPU verification

`tools/cpu/m6502_verify` ran all 2,540,000 vectors in SingleStepTests' WDC
65C02 `65x02` corpus (commit `2f6980a`, 254 opcode files; `CB`/`DB` are empty
upstream). Final registers, RAM and cycle counts match every vector. The
runner validates the header, declared count, every length field and every
read; it rejects truncated, malformed, zero-test and count-mismatched streams
with exit status 2 and has a `--selftest` covering those cases. The compact
interpreter does not reproduce the dummy read/write cycles of indexed and RMW
instructions, so `--trace` comparisons are reported separately and are not
used as a pass criterion (1,534,277 WDC vectors had differing bus traces).

Command (runnable; the corpus is external and not committed):

```sh
python3 tools/cpu/65x02_to_bin.py \
  /path/to/65x02/wdc65c02/v1 /tmp/65c02.bin \
  $(python3 -c "print(' '.join(f'{i:02x}' for i in range(256) if i not in (0xcb, 0xdb)))")
g++ -O2 -std=c++17 -Isrc/sound -o /tmp/m6502_verify tools/cpu/m6502_verify.cpp
/tmp/m6502_verify /tmp/65c02.bin
```

MiSTer's reconstructed UM6619 RTL instantiates an NMOS 6502 with BCD enabled
(`mos6502 #(.BCD_EN(1'b1))`), while the interpreter is a W65C02 superset.
The [W65C02S](https://www.westerndesigncenter.com/wdc/documentation/w65c02s.pdf)
and [UM6502](https://www.emuverse.ru/downloads/datasheets/processors/6502/UM6502.pdf)
data sheets describe reference parts, not the ASIC. The WDC vectors verify
interpreter behavior, not the physical UM6619 variant. Emulated traces across
all twelve cartridges found no CMOS-only instructions, decimal `ADC`/`SBC`,
or page-wrap `JMP` candidates, and no RMW or candidate NMOS indexed dummy
access to sound I/O. Neither sound BIOS dump establishes a CPU entry point.

The independent `6502` (NMOS) corpus from the same repository was also
converted and run. It fails broadly by design because it includes
undocumented NMOS opcodes, decimal flag semantics, interrupt D handling and
the indirect-JMP page-wrap bug, none of which the W65C02 implementation
matches. This is recorded as a variant limitation, not a regression; the
component suite keeps the chosen CMOS semantics explicit (`test_6502_*`).
The converted NMOS stream is external and must not be committed.

## PPU differential fuzzer

`tools/perf/ppu_fuzz.cpp` now compares the rendered framebuffer line by line,
the active geometry, and the non-derived serialized state (the framebuffer
region is stripped when a reference revision still stores it). It also has a
candidate-only selftest for:

- descriptor cache invalidation after byte and word VRAM writes;
- a descriptor table that wraps past `$FFFF`;
- invalidation after the sprite count/base registers change;
- rendering after save-state restoration;
- a deliberately corrupted pixel (the same comparison must fail).

The renderer optimization was tested in isolation. Builds before and after
the change matched pixel for pixel in 400 random scenarios.
To compare two source trees, set `REF` and `CAND` to their paths and run
from the repository root:

```
g++ -O2 -fPIC -shared -std=c++17 -I$REF/src/video -I$REF/src \
  -o libppu_ref.so tools/perf/ppu_shim.cpp $REF/src/video/ppu.cpp
g++ -O2 -fPIC -shared -std=c++17 -I$CAND/src/video -I$CAND/src \
  -o libppu_cand.so tools/perf/ppu_shim.cpp $CAND/src/video/ppu.cpp
g++ -O2 -std=c++17 -o ppu_fuzz tools/perf/ppu_fuzz.cpp -ldl
./ppu_fuzz ./libppu_ref.so ./libppu_cand.so 400
```

A variant with `invalidate_sprite_cache_word()` stubbed out makes the selftest
fail, and the corrupted-pixel selftest also fails as intended. Matching two
of our own revisions is a regression check, not independent hardware evidence.

## Sanitizers

The full shared-library ASan link needs the Clang dynamic runtime: the plain
`-fsanitize` link leaves `__asan_*` undefined under `-Wl,--no-undefined`.
This command is verified on the reference host:

```sh
ASAN=$(clang -print-file-name=libclang_rt.asan-x86_64.so)
make -j16 CC=clang CXX=clang++ BUILD_DIR=/tmp/build-asan \
  TARGET=/tmp/funacan_asan.so \
  EXTRA_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g' \
  EXTRA_CXXFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g' \
  EXTRA_LDFLAGS='-fsanitize=address,undefined -shared-libasan'
LD_PRELOAD=$ASAN ASAN_OPTIONS=detect_leaks=1 \
  /tmp/bench_linux /tmp/funacan_asan.so game.bin 300 \
  system=/path/to/bios warmup=30
```

The Clang ASan+UBSan build passed the component/bus/verifier suite. The
instrumented shared core ran all twelve titles for 220 frames with
malformed-state rejection, replay and leak detection without diagnostics.
GCC and Clang release builds both pass the test suite. A GCC `-m32` build
and test run also passes.

## 68000 bus and exception tests

`make test` runs a synthetic 68000 callback trace and machine-level probes
without BIOS or game images. The callback trace uses the April 1983 Motorola
manual's bus cycles (Figures 4-3, 4-4 and 4-10), instruction tables in
Section 7, and interrupt sequence in Figure 5-7. The two-word CLR write
order and MOVE prefetch placement were cross-checked against the
*68000 Yacht* bus tables and Jorge Cwik's *Instruction Prefetch on the
Motorola 68000*. Microcoded-emulator SingleStepTests traces are supplementary,
not hardware measurements.

The machine tests split a V/H longword read across a scanline, compare
palette writes that retire on the same scanline but reach the bus on
opposite sides of its start, offset a read of the free-running `$E90018`
counter before or after an operand transfer, and check the modeled sound
wait and DMA duration through the beam counter. The BIOS contains byte reads and writes
to the lockout device and word transfers to `$E90B3C`; retail examples
include Formosa Duel's immediate compare against `$F00002`, Boom Zoo's
byte bit-test at `$F00005`, and word reads of the sound RAM pad mailbox.
These show which instruction forms matter to software, not their
physical timing. Recording comparisons likewise check scene and audio
behavior without resolving individual bus strobes.

The address-error tests check the original 68000 seven-word (14-byte)
bus/address-error frame at `$FC0FF2` (14 bytes below the initial SSP), the
next instruction PC, the odd access address, the instruction register and the
read/write status bits. The odd write does not reach work RAM. The original
68000 stacks this frame without a format word; "format $A" belongs to later
CPUs and is not used here.

Trace emulation is enabled (`M68K_EMULATE_TRACE`) and a test sets T1 in SR,
executes a NOP and verifies that the trace handler stacks the following NOP
address. STOP is tested explicitly: an FRC event during STOP wakes the CPU at
the event clock and the handler observes the same scanline; the same test
also checks that HALT/double-fault is not released by an interrupt. WAI
wake-up is covered by the APU timer and stream tests.

The 68000 RESET instruction's external effect is not modelled. A temporary
execution probe over 1,200 frames of all twelve titles observed no executed
RESET instruction, so no retail software in the test set exercises it; the
core still treats the opcode as supervisor-only and charges its Musashi cycle
cost.

## Video boundary regression

`build/unix/tests/test_bus frame-boundary` runs synthetic 68000 programs
with explicitly counted DBF delays. The tests place palette writes, a two-word
display/raster register write and a two-word beam/status read on both sides of
the 261→0 wrap. The expected tie rule is the existing line-entry-before-transfer
rule, not an assertion about a physical ASIC strobe. Other tests land host DMA
VRAM writes before, at and after the same edge, save while DMA is still
in flight, and compare all pixels and state bytes on replay. A ROZ test steps
through a known bitmap with a frame-origin change after wrap. The H320→H256
case with sprites disabled ensures the compositor overwrites the inactive
columns even when the presentation aperture is still 320 pixels wide.
The sprite test removes a descriptor after wrap and checks that the
line-zero mask hit survives save/load and contributes to the following
frame's mask history.
The existing line-0→1 transaction tests still pass. On a build without the
frame-wrap fix, the new tests detected late palette and DMA visibility,
incorrect output geometry, stale CPU-readable parity and incorrect ROZ and
sprite-mask state.

### ROM access survey

The original IPL and all twelve cartridges were surveyed by disassembly
and/or boot and video-access traces. The 4 KiB IPL handles lockout and
transfers control; early initialization and polling also include cartridge
code. `$F00000` status polling is common to all twelve. CPU and DMA
palette/VRAM writes occur at modeled visible beam coordinates, but that
does not identify when hardware fetches the data. The logger is no longer
in the core.

Formosa Duel's handler at `$000F78` reads V, changes ROZ priority bits and
reprograms raster-on for line 0 or 31. Speedy Dragon programs the raster
pair `$8080/$8000` and also reads V; Sango Fighter programs `$80AF/$80D8`
while the modeled beam is on line 124 in the captured run. These are useful
raster-effect leads, not measurements of the IRQ or ROZ latch edge. Window
and display-mode writes also occur, but the available recordings do not
resolve immediate versus pipeline, tile-fetch, scanline or frame timing.
These traces do not cover every gameplay path.

### Frame-wrap revalidation

The frame-wrap fix was checked against a build without the fix:

- 3,600 full-aperture frames per title (43,200 total): video, geometry, audio
  and sample counts matched frame for frame. Measuring the full 240 lines
  includes rows the default 224-line aperture can hide.
- `make test`, `make test-tools` and differential fuzzing passed (400 PPU
  scenarios, 60 APU × 400 rounds, 300 6502 × 500 steps). Full-core
  ASan/UBSan with leak detection
  passed the unit and twelve-title replay checks; the instrumented unit
  tests ran with a 32 MiB stack to accommodate large test fixtures.
- All twelve titles passed reset-state and invalid-state rollback/replay
  checks, and 7,200 per-frame save/load/resave round trips were byte-identical.
  The native x86-64 and QEMU AArch64/ARMv7 first 180 frame records, including
  state hashes, matched for all twelve. The candidate rejects a real v6
  Formosa Duel state with the missing-frame-start-video diagnostic.
- Re-ran the eight existing Discman scene comparisons with their
  mode-aware crops and input/alignment settings. The compared reports and
  PNGs, all 3,284 captured emulator PPMs and the emulator WAVs were identical
  to the baseline. Moon Lake's five 256×224 samples aligned at an offset of
  −42.883 s (mean luma MAE 16.632); dominant tones and envelope timing were
  unchanged. The startup-note spectral bounds still passed. Weak existing
  audio alignments remain inconclusive. These lossy analogue recordings
  check composition, geometry and scene timing; they cannot verify dot
  boundaries, IRQ strobes or palette/VRAM visibility at a single fetch.

### Frame-wrap performance

Pinned, alternating A/B and B/A runs of Gambling Lord, Sango Fighter,
Speedy Dragon and The Son of Evil compared builds with and without the
frame-wrap fix, using the same GCC toolchain and `state=1`. Native trials
measured 1,800 frames after 300 warmup frames (four pairs per title); QEMU
trials measured 360 after 60 (two pairs).
Values are means of trial statistics, not pooled percentiles.

| Host/build | Mean ms/frame, before → after | P95 ms, before → after |
|---|---:|---:|
| x86-64 native | 1.592 → 1.552 (−2.5%) | 1.910 → 1.871 |
| AArch64 under QEMU | 14.712 → 13.836 (−6.0%) | 16.771 → 15.758 |
| ARMv7 under QEMU | 14.514 → 14.335 (−1.2%) | 16.481 → 16.536 |

Native median save/load changed from 606/607 µs to 608/609 µs (mean of
trial medians), with a 1,282-byte larger state. The per-title native means
were all lower; the ARMv7 Gambling Lord mean was 2.1% higher. QEMU times
are not measurements of throughput or thermals on low-end ARM devices.

## Cartridge mapping and persistence

Unit tests cover the empty slot, ROM window boundaries and short mirrors,
DMA source and destination mapping, the first and last SRAM locations, the
unconnected data lane, cartridge replacement, and UM6650 key, scratch RAM,
warm reset and state round trips. A synthetic pair with retail CRCs checks
that absent split data and mismatched combined data fail, that only the
`funacan_allow_unverified_data` override permits the mismatch with a
generic-mapping warning, and that hiding Libretro SAVE_RAM does not disable
SRAM reads and writes.

With local retail dumps, use the standalone frontend's `sramtest=1|absent`
to check save-file exposure and `loadstate=FILE` to check old v7 states,
including Sango Fighter's shorter combined form. Use `tools/perf/diff` to
compare native and swapped, split and combined, and short and exactly
mirrored images. Discman video/audio comparisons check visible behavior,
not cartridge electrical behavior or battery retention.

## Hardware video and audio comparisons

The reusable tools are `tools/video/capture.cpp`, `hw_compare.py`,
`audio_compare.py` and `tone_probe.py`. The comparison tools cache extractions
by source identity, crop, scale and timestamp; reject out-of-range timestamps
and frames outside `--max-frame-delta`; keep stereo channels separate; use
FFT overlap correlation instead of circular shifts; and detect silence.
The capture tool preserves the exact 44,744.3125 Hz rate in an iXML chunk
of the WAV.

For deterministic input, pass `input=file:PATH` to `capture`. The file must
contain exactly one little-endian 16-bit RetroPad button mask per emulated
frame, starting at frame zero on port 1 (bit N is joypad ID N). For example,
`input=file:run.pad` with a frame count of 1,200 requires 2,400 bytes. `start=` and
`every=` select output frames, not input frames.

Video frame selection compares the tolerance with `idx / fps`, not with a
rounded target index. Audio alignment enforces both overlap floors (default
0.75 s and 10% of the shorter envelope), rejects constant windows and uses
one common lag for stereo balance/phase. It discounts correlated envelope
windows and multiple tested lags; the resulting score is a heuristic, not
a p-value or a substitute for aligning the actual scene.

For large exact ratios or runs without SciPy, rate conversion uses a
windowed-sinc filter with a lower cutoff for downsampling. In a synthetic
48 → 16 kHz check, the old cubic fallback aliased a unit 11 kHz tone at full
amplitude; the new fallback reduced the interior RMS to about `2.2e-6`.
The suite also checks known lags, independent random walks, silent stereo
channels, malformed WAV/iXML and exact-rate tone fidelity.

Moon Lake, *The Son of Evil* (`RWUgKnMy7Qs`) with a scripted Start press:

| Check | Result |
|---|---|
| Composition/geometry | matches the recording |
| Alignment | hardware 80–100 s ↔ emulator ≈37–57 s, offset ≈−42.75 s |
| Mean luma MAE / PSNR (256×224) | 16.81 / 22.51 dB (five frames) |
| Dominant spectral peaks | 1045.5/1054.5 Hz match; the 1317.9 Hz single-peak difference is sensitive to the window |
| Tempo | half/double ambiguous (120 vs 240 BPM) |
| Envelope correlation | 0.847 overall; 0.75/0.83/0.91/0.91 in 5 s windows |
| Onset timing | 99 matched, mean |Δ| 24.7 ms, overlap 20.0 s |
| Stereo | recording L/R correlation >0.99999; core L/R samples identical |

The recording is S-Video, lossy and level-shifted; the level difference
(RMS 0.062 vs 0.012) is not treated as a core volume error. The scene's ROZ
size field is 2/4, not zero, so it does not resolve the size-zero question.
No hardware recording was available that exercises a tiled size-code-zero ROZ
scene. These measurements are qualitative and were taken after the alignment
fix; they are not sample-exact hardware equality.

The 1317.9 Hz line is present: its band power relative to the nearby
spectrum agrees within 0.4 dB in aligned 8 s and 20 s windows. Overlapping
notes and capture filtering limit the comparison; it does not justify a
tuning or gain change.

Additional intro/attract comparisons use the same capture collection and
mode-aware crop, but gameplay input and capture offsets are not locked.
BIOS harp recordings show shared pitch peaks near 523 and 784 Hz, with
different envelope strength; gain is uncalibrated. The Speedy Dragon,
Journey to the Laugh, Formosa Duel and Taiwanese Baseball clips support
scene-level audio comparisons. The Sango Fighter intro alignment was
borderline, and Gambling Lord and Magical Pool audio windows failed the
alignment heuristic. None of these comparisons resolves refill IRQ,
FRC, raster latch, mask or sprite bandwidth timing.

Matched H320 scenes in Sango Fighter and Speedy Dragon give about 60
animation updates/s, not an electrical sync measurement. Capture retiming,
frame duplication and dropped frames prevent using video FPS as console FPS.

### Startup PCM

The original Speedy Dragon sound driver plays a 256-byte loop at logical
`$2E00` with pitch `$08F8` for the second startup note. At the modeled
44,744.3125 Hz output rate, the loop advances `0x08F8 / 1024` bytes per tick,
giving a 391.895 Hz fundamental. An adjacent-byte reversal introduces an
alternating error: the loop's bins 127 and 129 fold to 5,026.36 and
5,810.15 Hz at the output rate. Those two spurs were about −36 dBc with
the raw dump, below −73 dBc after correction, and below −67 dBc across
seven hardware clips. The 10,444.62 Hz image of bin 255 survives on
hardware (about −53 dBc in the Speedy Dragon clip), as it should after the
correction. Checking for that image guards against passing merely by
low-pass filtering.

The surviving bin 255 also cross-checks the output rate separately from
pitch. In the second, third and seventh notes it folds around 2, 3 and 7
times the output rate, giving peaks near 10,445, 873 and 13,759 Hz. Using
the measured fundamental `f0` and image `f_img` in
`f_out = (255 * f0 ± f_img) / n` gives 44.734–44.754 kHz in eleven hardware
clips. This supports the modeled MCLK/1200 without assuming pitch arithmetic.
The observed spread does not include systematic capture-clock error.

For the driver's `$F902` timer preload, score data and the IRQ handler
account for 70 timer edges between startup notes two and four. Recorded
onsets give 173.2–176.6 ms versus 175.0 ms from the model. This supports
the aggregate period at that preload, not the internal divider or phase.

The folded image is consistent with byte hold; full linear interpolation
predicts it about 48 dB weaker. The fifth harmonic also favors offset-binary
over two’s-complement PCM. The spectra do not distinguish hold from nearest
for this loop, and harp envelope fits do not identify the envelope
arithmetic. These are hardware-model validation results, not new accuracy
corrections.

To reproduce the PCM spur check, capture an uninterrupted boot with a
legally obtained cartridge and BIOS using `tools/video/capture.cpp`. Decode the
Diskman Presents Speedy Dragon clip (`GkZqHckYGxE`) to stereo PCM with `ffmpeg`.
Use the steady part of the second note; the video omits some startup time.

```sh
mkdir -p "$OUT"
/tmp/capture ./funacan_libretro.so "$ROM" "$OUT" 205 \
    system="$SYSTEM" ppm=0 wav="$OUT/startup.wav"
ffmpeg -i "$RECORDING" -map 0:a:0 -t 1 -ac 2 -ar 48000 "$OUT/hardware.wav"

probe_boot_note() {
    python3 tools/video/tone_probe.py "$1" --start "$2" --duration .055 \
        --reference 391.895 --tone 5026.36:-inf:-58 --tone 5810.15:-inf:-58 \
        --tone 10444.62:-62:-42
}
probe_boot_note "$OUT/hardware.wav" .098
probe_boot_note "$OUT/startup.wav" .432
```

Both checks pass with the corrected core. The uncorrected core fails
both sideband bounds while retaining the reference and the image.

The PCM correction left video, geometry and audio sample counts unchanged
in 3,600-frame runs of all twelve cartridges. Titles that use the built-in
waveforms again after startup can also sound different later. The eight
recorded scene comparisons retained their video results and scene-level
audio metrics. Save-state layout is unchanged: loading a state restores its
sound RAM as saved, while a fresh reset uses the corrected preload.

## Runtime and state tests

- All twelve game images boot through the BIOS, render title/attract scenes
  and produce non-silent audio. The current 1,200-frame captures produce
  exactly 896,040 stereo sample frames each, matching 1,200 × 59,736 / 80.
- Two independent 3,000-frame runs per title with scripted input and state
  hashing produced byte-identical records and exactly 2,240,100 stereo
  sample frames per run. The same scenarios matched video, audio and
  geometry frame for frame against the baseline after the machine/DMA timing
  and sampler-slot changes. State hashes differ because the layout changed.
- Comparing intermediate revisions locates the first historical audio
  differences and the first differing lines in Gambling Lord and The Son
  of Evil in the machine/DMA timing change, before the sampler-slot change.
  This attributes the change in output, not its accuracy against hardware.
- Mid-run save states reload in-process and in a fresh process with identical
  video/audio/state. The state contains in-flight DMA and the lazy mixer's
  slot/accumulator.
- A fresh 1,200-frame run of every title after the release-candidate fixes
  produced byte-identical frame records to the retired baseline
  (14,400 compared frames across twelve titles, state hashed every frame).
- Version 6 states contain fixed-width execution fields, not host pointers.
  Three retail scenes produced identical frame records with full state
  hashes across Linux GCC/Clang x86-64, i686, AArch64 and ARMv7. A 150-frame
  state from every retail title was byte-identical across GCC and Clang
  x86-64, i686, AArch64, ARMv7 and Windows/Wine and loaded in both directions.
  Host byte order remains a constraint. The core rejected genuine v5 states
  from all twelve games (with old line phases of 685–699). It also rejects
  v4 states, wrong-ROM states, corrupt CRCs and truncated payloads. An x86-64
  state loaded under AArch64 and ARMv7 QEMU gave the same subsequent Sango
  Fighter frame records as the native load.
- `statecheck=1` tests checksummed invalid APU/raster phases, DMA and CPU
  state, a VBlank flag that contradicts the scanline, frame parity that does
  not match the completed-frame count, an unmixed sample-period accumulator,
  noncanonical booleans and seeded late failures. It compares immediate
  reserialization and post-failure execution with a control run.
- `resettest=1` in the standalone frontend saves immediately after reset,
  reloads, and requires byte-identical reserialization and identical replay;
  all twelve titles pass.
- `diff roundtrip=1` serializes, loads and reserializes at every state frame
  and requires byte-identical output; 7,200 round trips across the twelve
  titles at 600 frames each produced no byte change.
- The retired baseline and the candidate produced byte-identical 1,200-frame
  video/audio/geometry/state records for all twelve titles (14,400 frames).
- Full-core ASan/UBSan builds with leak detection ran the twelve-title state
  matrix and the new boundary tests without a finding; the retired baseline
  reproduces the BIOS over-read and both exception aborts when the same tests
  are applied to it.
- The PPU, APU and 6502 differential fuzzers still report no difference
  between the retired baseline and the candidate (400 PPU scenarios, 60 APU
  timelines of 400 rounds, 300 6502 scenarios of 500 steps), matching the
  unchanged instruction and audio traces.
- `tools/validate_info.py --core --revision` loads the built core, compares
  name, extensions, full-path mode and version with the `.info` file and
  inspects the controller, no-content and serialization-quirk environment
  calls; the retired baseline metadata fails it.
- BIOS missing/truncated/bad-CRC cases are rejected with explicit messages.
- Battery SRAM survives reset, is restored by states and is exposed as 32 KiB.
  RetroArch 1.22.2 read the `.info` through `libretro_info_path`, wrote a
  32 KiB `.srm` and a 297,360-byte auto-state with two-frame runahead, and
  initialized a 20 MB rewind buffer and completed a rewind-enabled run
  without state errors. Follow-up testing confirmed that rewind works
  end-to-end in RetroArch. The deterministic save-state round trips above
  also exercise the serialization that rollback netplay relies on, so
  netplay is expected to work, but no multiplayer session has been tested.
- Native and word-swapped dumps produce identical video/audio and
  fingerprints; split/combined Super Dragon Force images interoperate.

## Benchmark

Run `tools/perf/bench` with a warmup, `state=1`, fixed CPU affinity, matched
toolchains/input and interleaved A/B order. Report means of trial statistics
as such, not pooled percentiles. Inspect noisy pairs and repeat affected
scenes before attributing costs to a subsystem. On the reference host,
the twelve-game 3 × 3,000-frame comparison used the same baseline as the
runtime checks above. It was noisy (including one 30% faster pair); a less
noisy 4 × 4,000-frame follow-up in five titles averaged 1.676 → 1.698 ms/frame.
Average peak RSS was about 10.5 MiB in that follow-up; save/load timings
improved slightly. These measurements do not establish mobile performance
or thermal behaviour.

The comparison before and after the release-candidate fixes interleaved
six A/B and B/A repetitions across four titles, pinned to one CPU. Each
trial measured 1,500 frames after 250 warmup frames. Mean frame time was
1.5326 → 1.5398 ms (+0.47%), median 1.6243 → 1.6304 (+0.37%), P95
1.8471 → 1.8896 (+2.30%), P99 1.9817 → 1.9725
(−0.46%). Per-title means were −0.74%, −0.28% and −0.72% for Boom Zoo,
Gambling Lord and Speedy Dragon, and +1.21% for Sango Fighter, with 13 of 24
paired runs faster. The same host produced a 1.0% difference between two
identical baseline binaries in the control run, so the wall-clock changes are
within the noise floor. `perf stat` on Sango Fighter measured 26,427M →
26,400M retired instructions (−0.10%) and 7,986M → 7,985M cycles (−0.02%).
State size is unchanged at 297,335 bytes; median save/load stayed at
605.2/606.5 µs, and peak RSS moved from 10,584 to 10,634 KiB (within noise).
An earlier candidate revision that wrote the exception-status word on every
instruction measured about 1% slower in cycles; that per-instruction write
was removed in favour of the vector-entry test described in
[`accuracy.md`](accuracy.md).

## SoftFloat library checks

The core emulates a 68000 without an FPU. The public source contains only
F-line exception stubs, and `test_m68k_bus` checks that the 68000 takes the
F-line vector for FPU opcodes. Production builds use SoftFloat headers for
Musashi's context layout but do not compile or link SoftFloat objects.
`make test` exercises SoftFloat separately:

- `test_softfloat` verifies the vendored Berkeley SoftFloat 3e configuration
  (8086 specialization, `SOFTFLOAT_FAST_INT64`), arithmetic, 64-bit
  significand precision, the four 680x0 rounding modes, conversions,
  equality predicates and exception flags.  It also compiles a C and a C++
  translation unit against the same header and compares their `sizeof`,
  `alignof` and `offsetof` views at run time.  This is architecture-independent:
  `extFloat80_t` is 16 bytes on x86-64/AArch64/ARMv7 and 12 bytes on i386.
  Current result: 38 checks passed on x86-64, i686, AArch64 and ARMv7.

The SoftFloat vendor update was compared with a fresh build of the pre-update
code for 3,000 frames on each of the twelve retail ROMs. Video, audio, geometry
and serialized-state records were byte-identical; every hashed state
round-tripped on both builds.

The C/C++ ABI probe is `tests/softfloat_abi.c`, `tests/softfloat_abi.cpp` and
`tests/softfloat_abi.h`; it must not assume a fixed `extFloat80_t` size.

### TestFloat 3e

The official Berkeley TestFloat Release 3e suite was run against the same
SoftFloat configuration now used by `test_softfloat`. TestFloat is not
vendored or required to build the core.

```sh
make -j16 test   # produces the SoftFloat objects under build/unix
curl -fsSL -o TestFloat-3e.zip https://www.jhauser.us/arithmetic/TestFloat-3e.zip
sha256sum TestFloat-3e.zip   # 6d4bdf0096b48a653aa59fc203a9e5fe18b5a58d7a1b715107c7146776a0aad6
unzip TestFloat-3e.zip
mkdir -p /tmp/sf-tf/source /tmp/sf-tf/build/Linux-x86_64-GCC
ln -s "$PWD/deps/softfloat/source/include" /tmp/sf-tf/source/include
ar crs /tmp/sf-tf/build/Linux-x86_64-GCC/softfloat.a \
  $(find build/unix/deps/softfloat -name '*.o' | sort)
cd TestFloat-3e/build/Linux-x86_64-GCC
make -j16 SOFTFLOAT_DIR=/tmp/sf-tf testsoftfloat
./testsoftfloat -level 1 -seed 1 -all1
./testsoftfloat -level 1 -seed 1 -all2
./testsoftfloat -level 2 -seed 1 extF80_add
# ... sub, mul, div, rem, sqrt, comparisons, conversions and roundToInt
```

Results with seed 1 and the default 20-error limit:

| Run | Function/mode runs | Tests | Errors |
|---|---:|---:|---:|
| `-level 1 -all1` | 582 | 429,792 | 0 |
| `-level 1 -all2` | 281 | 13,056,384 | 0 |
| `-level 2` targeted extF80/unary operations | 204 | 7,920,884,716 | 0 |

The level-2 total covers `extF80_add`/`sub`/`mul`/`div`/`rem`/`sqrt`, the
six comparison predicates, `extF80_to_f32`/`f64`/`i32`/`i32_r_minMag`,
`extF80_roundToInt`, `f32_to_extF80`, `f64_to_extF80` and `i32_to_extF80`.
Every run printed `no errors found`; the exit status was 0.
The final cleanup reran both level-1 suites and level-2 `extF80_roundToInt`
against freshly built objects, with no errors.

## Compatibility and scene checks

Manual testing confirmed all twelve retail ROMs are playable. The
[compatibility report](compatibility.md) lists the manual results separately
from the scripted captures. Automated runs cover BIOS boot, attract/title
sequences, menus, representative gameplay, audio, save/load and determinism.
The Moon Lake comparison is a real hardware recording; the MAME/FPGA sources
are behavioral references, not hardware specifications. See below for
remaining coverage gaps.

## Comparison-tool tests

`make test-tools` runs `tests/test_video_tools.py`. It covers fractional
timestamps near the 1 ms tolerance, exact boundaries, sparse captures and
out-of-range requests; unrelated random envelopes, tiny overlaps and constant
windows; known lags, overlap reporting, bounded exact-rate conversion, and
spectral band power. The tool tests require NumPy and Pillow for the video
module; SciPy is optional. They are independent of the core build and do not
need a ROM.

## Not tested

- Full playthroughs and endings of every title.
- Android, iOS/iPadOS and tvOS device runtime; macOS frontend runtime.
- Web runtime in a browser; CI smoke tests run under Node.
- Low-end phone/handheld performance and thermal behaviour.
- End-to-end netplay sessions.
- Frontend rewind and runahead across the whole retail library.
- PAL, interlace, light gun, multitap or expansion-port devices.
- Analogue composite/S-Video encoder behaviour.

These are explicitly unverified rather than assumed working.
