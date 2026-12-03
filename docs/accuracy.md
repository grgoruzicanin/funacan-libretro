# Accuracy model and known approximations

Funacan models the PCGAM 16000-2A mainboard and its UM6618/UM6619 ASICs.
This document records what is modeled, what is approximated, and how the
implementation was checked.

## Clocks and frame timing

| Clock | Nominal model | Use |
|---|---:|---|
| MCLK (U13) | 53,693,175 Hz | master oscillator |
| CPU_CLK (`MCLK / 5`) | 10,738,635 Hz | 68000, UM6619 counter |
| 6502 sound CPU (`CPU_CLK / 3`) | 3,579,545 Hz | UM6619 sound CPU |
| scanline | 15,699.7588 Hz | 3,420 master clocks per line |
| frame | 59.9227434 Hz | 262 lines |
| sampler | 44,744.3125 Hz | one sample per 80 sound-CPU clocks |

The [motherboard photo](https://commons.wikimedia.org/wiki/File:Super-ACan-motherboard-flat.jpg)
confirms the `53.693175MHz` marking at U13, and the
[continuity notes](https://gist.github.com/evadot/66cfdb8891544b41b4c9)
identify separate MCLK and CCLK nets, not their ratio. The pictured
`MC68000P10` is a 10 MHz speed grade, not a clock measurement. The
[Motorola manual](https://bitsavers.trailing-edge.com/components/motorola/68000/68000/MC68000_16-Bit_Microprocessor_Apr83.pdf)
distinguishes CPU cycles from DTACK waits, so ROM loop counts are not
clock measurements either. Neither CPU divider is independently verified.

MCLK/15 is close to the NTSC color frequency used by the
[KA2195D](https://www.alldatasheet.com/datasheet-pdf/pdf/37138/SAMSUNG/KA2195D.html);
that neither establishes a shared sound clock nor fixes line timing.
Recorded H320 animation supports roughly 60 updates/s, not an exact
refresh rate, line total or dot/blanking split. The [startup audio checks](testing.md#startup-pcm)
support the total PCM divider and timer cadence, not their internal dividers
or five-clock voice slots.

The core advances **684 machine clocks per scanline** (3,420 / 5) and
**262 scanlines per frame**. Those are elapsed main-CPU clocks, not a promise
that exactly 684 clocks of instructions retire: an instruction can overrun
the boundary, and its excess is carried as the next line's initial phase.
Scanline entry is a machine event, not an outer-loop boundary: the beam
position, visible-line/vblank/raster latches and the frame-counter tick are
applied at the exact clock the phase crosses 684. H and V reads therefore
wrap continuously, and an FRC or raster interrupt raised just after a
boundary is recognised at the next instruction boundary rather than one
scanline later. Bus waits are elapsed machine time too; the free-running
counter and sound CPU share the same base.

The 6502 shares this time base: 59,736 sound clocks per nominal frame,
usually producing 746 or 747 stereo samples. Instruction overrun and
partial sample phase carry forward between frames. The core does not
resample; Libretro rates derive from the same master-clock periods.

The 68000 runs in Musashi's 68000 mode. Selected data transfers carry
generated offsets in CPU clocks from the instruction start. The scheduler
uses them for peripheral and video memory, but ordinary ROM and work RAM
don't require a mid-instruction synchronization. The CPU still charges the
full instruction cost once; each synchronization advances only the portion
not already elapsed. The bus charges sound waits separately.
Musashi checks pending interrupts after advancing to the instruction boundary.
Exception processing consumes clocks before the first handler instruction.

STOP is handled separately from HALT. Musashi's stopped path is not allowed
to consume the remaining scanline budget: machine time advances only to the
next potentially waking FRC, line/vblank/raster or mailbox event, the pending
IPL is checked at that clock, and exception-entry cycles are elapsed before
the first handler instruction. The resulting wake-up is no longer delayed to
the next scanline. HALT/double-bus-fault is treated as reset-only and does not
pretend an interrupt can wake it. While the 6502 is running, the stopped
68000 path is bounded to 16 CPU clocks because a mailbox write is data-
dependent and cannot be predicted; the FRC and line events themselves remain
exact.

## Bus and system integration

| Area | Implementation |
|---|---|
| Cartridge | [Program, data and high ROM windows](#cartridge-boards), short-ROM mirrors, normalized combined/split images |
| Work RAM | 64 KiB at `$FC0000`, mirrored every 64 KiB to `$FFFFFF` |
| BIOS overlay | 4 KiB IPL at `$000000` and `$F80000`, one-way lockout bits in `$E9001C` |
| Sound window | 64 KiB logical aperture at `$E80000`, two byte cycles per 68000 word, 6502 priority modelled with a six-clock word wait that is elapsed immediately; see [sound memory](#sound-memory) |
| Pad shared RAM | `$E80200`–`$E80203` read sound RAM; the cartridge's 6502 driver publishes active-high button bytes there |
| UM6650 | Cartridge-local 16-byte key, 32-byte RAM, 7-bit address latch at `$EB0D02` and data at `$EB0D00`, both on D7–D0 |
| Battery SRAM | Where fitted: 32 KiB at `$EC0000`, low byte lane, preserved across reset |
| Host DMA | Both channels, fixed source, ascending/descending source and destination, 16-byte destination wrap, nested sprite DMA; one word per four-clock read plus four-clock write phase. Programmed pointers are retained for stepping, wrap tests and writeback, while each bus cycle drives the 68000 word address (A[23:1], both byte lanes), as in the MiSTer RTL |
| Video DMA | Count+1 words, source/destination increments, fill mode, pointer writeback, VRAM or bus destinations; one four-clock unit per word |
| Interrupts | level-held sources 3–7, IRQ mask bits 4/7, vblank NMI to the 6502, mailbox IRQ |
| FRC | modes 0, 1, F and `$A300`, reload semantics, IRQ acknowledge by reading `$E90018` or IACK; `$E90018` readback is a free-running CPU-clock counter |

### Cartridge boards

The [`PCCAR_16003-1B` board photographs and trace](https://github.com/splash5/superacan-notes)
show separate x16 mask-ROM sockets with common `/CE`. A21 drives U5
`/OE` directly and U6 `/OE` through a 74LS05 inverter. The
[connector trace](https://gist.github.com/evadot/66cfdb8891544b41b4c9)
shows CPU address lines at the edge; the
[motherboard photograph](https://commons.wikimedia.org/wiki/File:Super-ACan-motherboard-flat.jpg)
is a component/connector reference, not a measurement of UM6619 selects.
The [ToToTEK cartridge trace](https://tototek.com/phpBB2/viewtopic.php?t=1075)
specifically records The Son of Evil's unpopulated second socket. Its jumper
notes also make clear why a single board model should not be applied to every
cartridge: pin 32 is `BYTE/VPP` on the M27C160 but A20 on the word-only M27C322.
Those datasheets explain the possible wiring, not which jumpers were fitted
on every retail PCB.

- `$000000–$1FFFFF` selects the program socket; `$200000–$3FFFFF` selects the
  data socket. Short chip data mirrors within its window; the unfitted low
  data window reads `$FF`. For the two recognized dual-ROM titles,
  `$F80000–$FBFFFF` uses the board model with A21 high and the lower address
  bits retained, not a window rebased to the start of the data chip. On the
  traced Son of Evil board this selects the empty socket. The IPL overlay
  still wins for the first 4 KiB at either boot address. Other single-chip
  titles retain the legacy high alias; the board evidence doesn't justify
  replacing all of them with the PCCAR mapping.
- When no profile matches, no board-specific U6 select is claimed. This
  covers unrecognized programs and combined images loaded through the
  **Allow Unverified Combined ROM Data** override. If a data ROM is present,
  the high window maps it from offset zero and the high socket is treated as
  fitted; otherwise the window keeps the legacy program alias. The legacy
  32 KiB SAVE_RAM aperture is exposed to the frontend either way. The
  override emits a warning; split data ROMs remain subject to verification.
- Sango Fighter's distributed data region consists of two identical 512 KiB
  halves. This proves equivalence of the two dump lengths here, not a physical
  mask capacity or jumper setting. Super Dragon Force's data halves differ.
  The trace's unusual U6 A16/A17 marks were not generalized to other
  boards. Normalized size and CRC identify the supported revisions at load
  time; CPU and DMA share the same mapped bytes.
- On `PCCAR_16003-1B` a 74F521 compares A23–A16 to `$EC` under `/AS`.
  U2 is a 62256 (32K × 8 bits): A15–A1 reach its fifteen address inputs,
  and D7–D0 are the only data pins connected. There is no smaller alias
  inside the aperture. The schematic puts U2 pin 27 (`/WE`), UM6650 pin 3
  and cartridge B24 (CPU R/W) on the same net. The [UM6650 pinout notes](https://gist.github.com/evadot/66cfdb8891544b41b4c9)
  label pin 3 “/WR of Save RAM (if present)” without showing the R/W tie.
  They agree on the connection to SRAM `/WE` but do not establish pin 3's
  direction, active behavior, or whether other board revisions route it
  differently. The battery feed and chip-select pull-up keep
  it deselected without console power. The emulator returns `$FF` on the
  unused lane, accepts odd byte and low-byte word writes, and does not
  model bus charge retention, upper-byte write electrical effects or battery
  failure. Capacity and decode are directly supported on this board, not
  independently measured for every cartridge. Until more boards are traced,
  all loaded cartridges keep the legacy SRAM aperture regardless of whether
  Libretro exposes a save file.
- The IPL backs up, tests and restores UM6650 indices `$40–$5F` and checks
  the read-only key at `$20–$2F`. The cartridge trace shows A1, R/W and D7–D0 at
  the chip, but no connection to the console's reset pin. The scratch RAM
  and index therefore survive console reset and are initialized on insertion;
  they are not part of the battery save. The IPL also writes indices `$09`
  and `$0C`, but their effects, index readback and the values outside the
  key/RAM ranges are not established by the IPL test. No new lockout gating
  or SRAM write-protection protocol is inferred from them.

The [retail compatibility list](compatibility.md#retail-cartridge-storage)
separates observed program use from claims about physical board population.

### Deliberate approximations

- **68000 exception entry.** Interrupt stacking and vector acquisition
  follow Motorola's documented order: PC low, IACK, SR, PC high, vector
  high and vector low (April 1983 manual, Figure 5-7). These callbacks are
  ordered but not individually timestamped. The other exception entry
  paths and ordinary stack operations retain Musashi's sequencing. An
  odd SSP faults within the address-error recovery context; a second fault
  before the handler's first instruction halts the CPU until reset. The
  machine has no bus-error source, so no synthetic bus error is issued.
- **DMA word cycles.** The programmed channel and sprite pointers are kept
  exactly as written. A bus word cycle uses the corresponding word address, so
  a one-word copy from BIOS `$000FFF` reads the last BIOS word, and the 16-byte
  wrap test uses the DMA register value rather than the aligned bus address,
  matching `um6619_dma.sv`. The wrap compares the full low nibble, so an odd
  programmed address does not wrap early.

- **68000 bus timing.** Nominal data-cycle offsets cover memory forms of
  MOVE/MOVEA, CMP/CMPA/CMPI, TST, BTST, CLR, MOVE from SR and TAS. They
  use the effective-address and instruction timings in the April 1983
  Motorola manual and account for the placement of intervening prefetch
  cycles. The offsets represent the end of a nominal transfer, not a
  measured ASIC strobe edge. A timed longword uses two consecutive word
  phases in hardware order. Musashi's logical opcode/extension prefetch
  mechanism is unchanged; prefetch itself and other instructions' data
  cycles are not timestamped. Memory TAS accounts for the ten-clock
  indivisible byte read/modify/write from Figure 4-10 plus the refill and
  any effective-address clocks. Sound-RAM accesses retain their modeled
  three extra clocks per byte; the actual arbitration and DTACK timing
  have not been measured.
- **DMA occupancy and visibility.** A transfer is a scheduled bus-master
  burst, not an atomic block copy. The grant costs four clocks; a host word
  then spends four clocks on the source read and four on the destination
  write, while a sprite/video word occupies one four-clock unit. Each
  destination write becomes visible when its bus cycle completes, and the
  68000 is suspended for the whole burst, not put in the CPU's HALT state.
  The model defers the grant until instruction completion; neither the
  four-clock grant nor A'Can BR/BG/BGACK and IACK latency are established
  by the Motorola timing diagrams. A transfer that spans scanlines
  or frames continues across the line/frame loop, and an in-flight transfer is
  saved and resumed. A sprite command programmed through the video registers
  during a host transfer is queued and runs under the same grant before the
  host stream resumes.
- **Horizontal position.** `$F00004` is converted from the 68000 clock through
  master clocks to the UM6618 dot counter. H256 uses 342 dots of MCLK/10; H320
  uses 320 active dots at MCLK/8 and the documented split blanking. The value
  is materialized when software reads `$F00004`; it reflects the elapsed
  machine phase at a supported operand transfer (including elapsed wait
  clocks), otherwise at the last synchronization point.
- **Line-boundary register writes.** The modeled line-entry event
  evaluates the beam/IRQ latches and renders the new line before a
  synchronized CPU or DMA transfer completing at the same clock. On
  261→0 it also turns over parity and sprite-mask history, initializes
  the frame's ROZ origin/accumulators, and stages line zero and output
  geometry. An instruction may finish in the next frame without its
  late writes changing that row. `retro_run()` only publishes the staged
  row and geometry; it cannot resample them from the live registers.
  Reset uses an initial line-zero capture because there is no prior wrap.
  This is a consistency correction to the model, not a measurement of the
  physical ASIC's same-clock ordering.
- **6502 bus cycles and variant.** The interpreter matches W65C02
  instruction timing and final state, not every ordered bus transaction.
  It omits indexed dummy accesses and the old-value write or extra read of
  memory RMW instructions. The [retail traces](testing.md#independent-cpu-verification)
  do not establish whether those accesses can affect sound I/O on the ASIC.
- **Sampler sequencing.** The sixteen PCM channels use the reconstructed
  RTL's order but a fixed five-clock slot is an approximation, not a measured
  ASIC fetch cadence. Inactive channels take one clock and active channels
  perform a memory handshake in the RTL; the actual ASIC schedule under
  contention is unknown. Voices are still mixed lazily, but a voice that can
  assert the stream interrupt is processed at its slot; status reads and
  register writes flush elapsed voices. Prediction is derived from the sample
  cursor, timer, IRQ mask, pending streams and their fetch addresses and
  zero markers. RAM writes flush affected elapsed slots with the old byte,
  then recalculate if the new byte changes an upcoming eligible deadline.
  IRQ enable and sampler writes publish a new prediction after mutation.
  WAI wakes at the modeled interrupt slot; an active enabled stream without
  a predicted IRQ still causes a recheck at the next sample boundary, when
  a fetch address can advance. Exact per-clock ASIC scheduling remains
  unresolved.

## Video implementation

The PPU is a scanline renderer with the UM6618 register map:

- four 256-word register groups at `$F00100`, `$F00120`, `$F00140`, `$F00160`;
- 16×16 to 128×64 tilemaps, 2/4/8 bpp, tile banks, flips, line select, line
  scroll, wrap, mosaic, per-tile palette and tie bit;
- ROZ at `$F00180`: 1 bpp boot layout, 2/4/8 bpp map mode, linear 8-bit bitmap
  mode, 24-bit scroll origins, 8.8 affine coefficients, per-line A/X/Y tables,
  mosaic. Size code 0 selects 8×8 tiles (64×64 pixels) in 2/4/8 bpp tiled
  mode. Rebel Star's ending supplies the 8 bpp ROM and rendering evidence;
  applying the same size field at 2/4 bpp is an inference. The size-zero
  bitmap pitch and 1 bpp boot arrangement stay 256 pixels wide, and other
  undocumented sizes keep the 32×32 fallback. `$F00182` bit 15 enables
  the Y-table contribution in place of accumulated D, independently of
  bit 14's A/X table path. This is inferred from the Super Dragon Force
  menu, not a physical register measurement. Affine line-table arithmetic
  wraps modulo 2³² in the model;
  the ASIC's width is unconfirmed;
- up to 128 sprite descriptors in the current model: horizontal pixel
  positions wrap at 512 before aperture clipping; signed vertical origin,
  1–26 tile heights, 1–128 tile widths, 4/8 bpp, direct mode, H/V flip,
  1× to 6× zoom and shrink (the hardware scale codes), Bresenham source
  stepping, mosaic, priorities, mask and blend modes;
- two window clippers with per-frame/per-line VRAM edge tables, inversion,
  priority and additive palette-index mixing;
- priority/additive composition and blend-sprite pen addition in palette-index
  space.

The 256-pixel mode (H256) is rendered into the same 320-pixel row buffer and
reported as a 256-pixel-wide active area. The 320-pixel mode reports 320.
Overscan bit 9 selects the 224-line aperture; the core reports 224 or 240 to
the frontend accordingly (or the user can override this with the core option).

The Magical Pool shot-power screen exposes horizontal sprite wrapping. When
the cue moves left, its 256-pixel shaft sprite can start at X=`$141`, beyond
the right edge of the 320-pixel aperture. The hardware still shows the part
that crosses X=`$200` and re-enters at the left edge. The old renderer did
not wrap from that origin, so the shaft disappeared while the separate tip
remained.

The same shot-power screen sets window control `$F001D0` to `$4591`: pen
`$91`, priority 2 and mix bit 10. When the menu opens on hardware, the felt
darkens and the priority-2 ball sprites remain visible underneath. The game
palette supports 8-bit index addition: `$91 + $B2` selects the dark felt at
`$43`, and ball pens select their shaded counterparts the same way. An
ordinary window instead replaces the underlying pen. The effect is a
palette lookup, not RGB alpha blending.

In per-line mode, Window 1 adds `$F001D6` to the scanline **for the span
table lookup only**. Rebel Star event `$0F` writes a camera-minus-target
Y offset, the opposite sign convention to its horizontal edge offset.
The model uses signed 10-bit Y and wraps the resulting address at the VRAM
boundary, not at 256 table rows. The event establishes the direction;
the signed width and boundary behavior are not confirmed on hardware.
Fixed spans and Window 2's `$F001DE` are unaffected.

### Palette words and digital output

- **Word accesses.** Retail software uses 256 consecutive words at
  `$F00200–$F003FE` (byte aperture `$F00200–$F003FF`). The cartridge-supplied
  startup logo copies 128 longwords there after the internal 68000 boot ROM
  performs protection checks and hands off. Sango Fighter reads and rewrites
  palette words during fades (e.g. `$005000`); The Son of Evil copies the whole
  aperture back to RAM (`$1B68EC`). These are evidence for meaningful word
  readback, not a readback-mask or mirror test. `CLR` memory operands alone
  are not evidence of software using the value read.
- **Colour fields.** Gambling Lord's fade at `$001B0C` treats the word as three
  5-bit fields at bits 0–4, 5–9 and 10–14. The startup logo's red lettering,
  green orb and blue/violet field in [original recordings](https://youtu.be/GkZqHckYGxE?t=2)
  support the respective R, G and B order. They do not measure digital levels.
  Gambling Lord also fills the palette with `$FFFF` via DMA, but this does not
  isolate bit 15 from the colour bits. Bit 15's effect on hardware colour and
  CPU readback is not independently established.
- **Board and mixer.** The [traced video schematic](https://github.com/splash5/superacan-notes)
  shows UM6618 driving U3 (UM70C188) with an 8-bit pixel index and a separate
  host data/control interface. U3 sends RGB to the KA2195D encoder. This
  supports composition before the colour lookup, not conventional RGB
  blending. The exact modulo-256 layer sum, transparent pens and modulo-16
  blend-sprite pen sum are retained model behavior, not a measured ASIC truth
  table. The schematic does not show `/UDS` or `/LDS` at U12; it cannot tell
  us what an isolated CPU byte access actually does. Retail word accesses
  also do not rule out aliases outside the used aperture.
- **Retained model.** Full 16-bit reads and writes, independent even/high and
  odd/low byte accesses, and no palette aliases outside the aperture in the
  24-bit CPU address space. Bit 15 is stored and serialized but does not
  affect colour; transparency is determined by the source pen, not by palette
  word bits. The core expands each 5-bit value with `(v << 3) | (v >> 2)` for
  native-resolution, 4:3 XRGB8888 output. This is a digital convention. There
  is no DAC curve, analogue encoding, gamma adjustment or video filter in
  that conversion.

### Register visibility and evidence

The [motherboard photograph](https://commons.wikimedia.org/wiki/File:Super-ACan-motherboard-flat.jpg)
shows two UM61512AK-15 SRAMs at U5 and U6. The [datasheet](https://www.silicon-ark.co.uk/datasheets/um61512ak%20datasheet%20umc.pdf)
specifies 64K×8 per chip and a 15 ns minimum read cycle for that grade. The
[board continuity notes](https://gist.github.com/evadot/66cfdb8891544b41b4c9)
identify the low and high byte lanes on a shared UM6618 address bus
(128 KiB total), `/OE` and `/WE`, and a separate UM70C188 palette DAC
path. They do not establish the SRAM lane-enable wiring. The SRAM rating
does not determine ASIC fetch slots, priorities, blanking use or buffering. The
[Son of Evil manual](https://www.gamingalexandria.com/wp/2023/12/son-of-evil/)
describes multi-layer scrolling, blending, horizontal distortion and vertical
mapping, not the register latch points. The
[UM6618F archive](https://siliconpr0n.org/archive/doku.php?id=furrtek:umc:um6618f)
catalogue lists a metal overview. The available catalogue copy and board
reverse-engineering drawings did not provide a usable internal netlist for
fetching or latching. The Motorola manual constrains CPU bus cycles, not the
phase of the video ASIC's fetches.

| State | Retained model | What is unresolved on hardware |
|---|---|---|
| Palette | CPU writes update the register store; the next rendered row uses the new colors | Whether the external palette takes effect by pixel, delayed by a pipeline, or at a row boundary |
| BG scroll, window edges/tables | Registers and VRAM are read by the whole-line renderer | Which values are latched per line or fetched per tile, and whether writes can affect the rest of a line |
| ROZ | Frame X origin where used by the line-table path; other inputs read per line, with one Y-accumulator step per line | Separate coefficient, origin and table-fetch epochs |
| Display modes | Frame output aperture sampled at wrap; per-line width and the modeled H counter still use live mode bits | Physical width/height latch points and the beam-counter effect of a mid-line mode change |
| Sprites and VRAM | Descriptor cache invalidated on relevant writes; subsequent lines see committed CPU/DMA bytes | Descriptor evaluation window, map and tile fetch phases, and arbitration under contention |
| Raster IRQ | Compare the live on/off values at modeled line entry (off wins if both match) | Compare and acknowledge edges, including exact ties with a write |

[Retail access traces and aligned recordings](testing.md#video-boundary-regression)
identify candidate scenes and polling/IRQ behavior but cannot distinguish
these sub-line or prefetch hypotheses. No segmented rendering or speculative
contention was added.

## Sound implementation

The sampler uses conventions from the reconstructed RTL, not a hardware
specification:

- 16 channels, 8-bit unsigned PCM from shared RAM, 16.16 phase accumulator,
  pitch increment `pitch << 6`;
- key-on initialises `current = start << 6`, `end = current + length`, phase
  zero, and the attack/decay state;
- volume registers hold nibbles in the top four bits of each byte;
- modeled attack/decay/sustain rates, `857 << rate` release/sustain steps
  and 24/20-bit shifts;
- release level is applied as `(volume × level + volume) >> 8` before mixing;
- loop, one-shot and DMA streams, zero-byte stream termination and the sample
  interrupt;
- timer period `5 × (0x10000 − n)` sound clocks, phase bit in `$14`,
  DMA-busy bit in `$16` (the MiSTer model; startup audio constrains the
  aggregate period, not the CPU divider or timer phase);
- six interrupt sources, level-held until the matching `$04xx` read;
- 44,744.3125 Hz output, modeled 24-bit accumulator wrap, then `>> 4` and
  saturation to signed 16-bit.

[Startup recordings](testing.md#startup-pcm) support offset-binary PCM and a
byte-hold-like reconstruction for the tested loop. They do not resolve phase
precision, exact loop or one-shot behavior, envelope and stereo mix
arithmetic, or key-on, refill IRQ and SRAM arbitration timing. The lazy
mixer remains unchanged.

### Sound memory

The [board pinout](https://gist.github.com/evadot/66cfdb8891544b41b4c9)
lists a 32 KiB Winbond W24257S at U11; the
[Evan Amos board photo](https://commons.wikimedia.org/wiki/File:Super-ACan-motherboard-flat.jpg)
shows a 32 KiB UMC UM62256DM. That capacity alone does not establish
mirroring, ROM overlays, banking, or how the host, 6502 and sampler select
external SRAM versus internal storage.

For compatibility, FunACan keeps 64 KiB of logical backing and seeds
`$0000-$3FFF` with the two startup sound dumps. Adjacent bytes in the PCM
region (`$1000-$3FFF`) are swapped once after validating the dumps, restoring
sample-address order. The sparse first 4 KiB is left as dumped. Both
PCM regions show the same alternating-byte artifact; the startup note played
from logical `$2E00` provides a [hardware cross-check](testing.md#startup-pcm)
of the second dump. This is not a modeled hardware ROM-to-SRAM transfer.
Cartridges upload the 6502 driver and vectors through the host window; those
uploads and other sound-memory accesses are unchanged. CPU I/O at `$04xx`
is distinct from PCM backing reads; mailbox writes have separate handling.

The [Silicon Prawn UM6619F overview](https://siliconpr0n.org/archive/doku.php?id=furrtek:umc:um6619f)
does not resolve gates or crossings in the SRAM select, clock divider,
timer/IRQ, sampler, CPU or bus-arbitration paths. The available cell crops
and unfinished trace artwork do not give a complete, independently
checkable netlist. Boot-note pitch and
[folded harmonics](testing.md#startup-pcm) agree with the current pitch
step and effective output rate, but do not measure the individual clock
dividers or the per-voice fetch cadence.

### Controllers

The [original-controller pinout and oscilloscope photographs](https://retrogame.cyberphreak.com/acan/)
show five used wires: DE-9 pins 1 latch, 7 clock, 3 data, 5 +5 V and
8 ground. The twelve labeled captures support active-low serial order
**A, B, Start, Select, Up, Down, Left, Right, X, Y, L, R**, then four
high unused bits, with data falling after bit 16 in the displayed captures.
The screenshots do not establish minimum pulse widths or a polling period.

The [board photograph](https://commons.wikimedia.org/wiki/File:Super-ACan-motherboard-flat.jpg)
independently shows two motherboard 74LS164s at U18/U19, agreeing with
the board notes. These are serial-in/parallel-out receivers, not the pad's
parallel-to-serial register.
[TI's SDLS061 datasheet](https://www.ti.com/lit/ds/symlink/sn74ls164.pdf)
specifies rising-edge CLK, AND-gated A/B serial inputs and asynchronous,
**level-sensitive active-low** `/CLR`; it has no parallel-load latch.
Those chip-pin facts alone do not establish the polarity of ASIC register
bits through the board's gates/inverters.

Cartridges upload their 6502 polling drivers: firmware controls `$0407`,
reads `$0402/$0403`, inverts the bytes and publishes them to shared RAM
`$0200-$0203`. The 68000 reads those bytes at `$E80200-$E80203`, with no
direct-input override. Firmware determines publication and staleness;
sound-window waits and scheduling are unchanged.

The retained `$0407` falling-edge latch/clock/clear compatibility model is
not proof of connector pin polarity or level-sensitive clear behavior.
ASIC-to-pin inversion, continuous clear, overlapping edges, sub-cycle delays,
arbitrary overclocking, electrical reset state, disconnected-pad pull levels
and multitap behavior remain unresolved. No speculative electrical behavior
or fixed input delay is synthesized.

## Save states

A state contains:

- fixed-width 68000 execution state (registers, SR, prefetch, STOP/HALT,
  pending interrupts and exception/reset state). Callbacks and timing tables
  are initialized by the running core and never read from a file;
- 64 KiB work RAM, 32 KiB battery SRAM, overlay latch, IRQ mask and source
  latches, FRC counters, UM6650 address/RAM, DMA registers and pointers;
- all PPU registers, palette, 128 KiB VRAM, beam position, vblank/frame
  parity, ROZ accumulators, mask-sprite history and the next frame's staged
  line zero and mode. The completed framebuffer is not stored;
- all APU sound RAM, I/O page, 6502 registers, pad shift registers, mailbox
  latches, IRQ state, sampler registers, all 16 channel states, timer state,
  sample phase and fractional CPU credit;
- the current scanline phase, the full scheduled-DMA state (including a
  suspended host stream and a queued sprite command), the lazy-mixer slot and
  accumulator, frame count and audio/video bookkeeping. The version-7
  payload is 298,593 bytes (298,617 with the header) on tested builds.

Version 7 is host-endian (`RETRO_SERIALIZATION_QUIRK_ENDIAN_DEPENDENT`);
the layout does not depend on compiler padding or CPU pointer size. A state
is protected by CRC32 and tied to a 64-bit cartridge fingerprint. These are
integrity and compatibility checks, not semantic validation. The loader
also checks booleans, beam phase, sampler cursor and timer, DMA bounds, CPU
execution flags and cross-component IRQ consistency. The beam check includes
VBlank against the scanline (line 0 after a completed frame cannot have VBlank
asserted, line 240 and later must have it), the completed-frame parity and
mask history, and the DMA phases must agree with their trigger, fill and
stepping flags. Because VBlank status and the level-7 latch are independent,
a post-frame state legitimately retains the latch until the handler
acknowledges it; that is accepted. Malformed loads roll
back to the pre-load snapshot. Versions 4–6 are rejected. Version 6 does not
contain line zero or mode at the wrap, which cannot be reconstructed after
an instruction or DMA transfer writes new values. Battery SRAM is unaffected.

## Verification performed

The items below include historical checks; see
[`testing.md`](testing.md#video-boundary-regression) for verification of the
frame-wrap change.

- Separate manual testing confirmed all twelve retail ROMs are playable.
  See the [compatibility report](compatibility.md) for per-title results.
- All twelve retail ROMs were run for 3,000 frames with scripted input. They
  reached attract/title/menu/gameplay scenes and produced identical video,
  audio and state when repeated. Mid-run save states replayed identically in
  the same process and in a fresh process; every state includes the DMA and
  timing state.
- The release candidate and its baseline build produced
  byte-identical 1,200-frame video, audio, geometry and per-frame state
  records for all twelve titles, and 7,200 serialize/load/reserialize round
  trips were byte-identical. States saved by every title were identical
  across GCC/Clang x86-64, i686, AArch64, ARMv7 and Windows/Wine builds and
  loaded in both directions.
- The 6502 interpreter passes all 2,540,000 WDC 65C02 vectors in
  SingleStepTests' `65x02` suite for final registers, RAM and cycle counts.
  The verifier now rejects zero-test, truncated, malformed and count-mismatched
  streams; `--selftest` exercises those negative cases.
- The bus/component tests cover the 684-clock line accounting and continuous
  H/V crossing, a work-RAM vs sound-RAM wait difference (`$F00004` = 8 vs 11
  dots), FRC expiry after the first NOP stacking `$FC0102`, a STOP woken by
  an FRC 500 clocks into line 0 (V=0, not V=1), trace exceptions, the original
  seven-word bus/address-error frame, host/video/nested DMA timing and data,
  queued video triggers, host resumption without a second grant,
  line-spanning DMA, in-flight DMA state restore, and APU timer/stream WAI
  wake-up.
- The APU timeline test compares the lazy sampler with an eager slot
  reference at every clock: a terminating one-shot stream on channel 1 ends
  and asserts the stream IRQ at its slot (by five clocks), not at 80 clocks.
  A sample-RAM replacement after slot 0 but before the sample boundary still
  yields the slot-time `0x80` sample (mixed output 0, not 1905); a write
  before a later voice's slot is visible to that voice.
- The PPU differential fuzzer compares actual framebuffer pixels, geometry
  and non-derived serialized state on every line. Builds before and after
  the renderer optimization matched in 400 random scenarios, including
  byte/word VRAM writes and wrapped descriptor tables. A deliberately
  corrupted pixel and a removed sprite-cache invalidation both make the
  selftest fail. Matching two of our own revisions is a regression check,
  not independent hardware evidence.
- Hardware video: the Moon Lake scene of *The Son of Evil* was aligned to the
  original-hardware recording `RWUgKnMy7Qs` with a scripted Start press. At
  hardware 80–100 s (emulator ≈37–57 s, offset ≈−42.75 s) composition,
  mountain/reflection geometry, moon position, stars and the firefly line
  match. Mean luma MAE over those five frames is
  16.81 and mean PSNR 22.51 dB at 256×224, limited by S-Video decoding, lossy capture
  and analogue level. The scene's ROZ registers use size code 2/4, not 0, so
  it does not settle the size-zero question.
- Hardware audio: on hardware 80 s + 20 s against emulator 37 s + 22 s, the
  corrected alignment reports a common lag of +0.080 s, 20.0 s overlap,
  envelope correlation 0.847 (5 s windows 0.75/0.83/0.91/0.91), 99 matched
  onsets with mean |Δ| 24.7 ms. L/R channels are effectively mono in the
  recording and identical in the core. Dominant
  peaks around 1045.5/1054.5 Hz match. The recording has a stronger 1317.9 Hz
  component, not among the core's five strongest peaks. Tempo is
  half/double ambiguous (120 vs 240 BPM) because the autocorrelation peaks
  are nearly equal. The analogue capture is level-shifted (RMS 0.062 vs
  0.012), so absolute level is not a calibration reference. These are
  qualitative hardware checks after the timestamp and overlap fixes, not
  sample-exact comparisons.
- AddressSanitizer + UndefinedBehaviorSanitizer builds of the complete core
  ran all twelve titles with save/load and leak detection, and the
  unit/bus/verifier tests ran under ASan+UBSan without diagnostics. The full
  shared-library link needs the Clang dynamic ASan runtime and `LD_PRELOAD`;
  the exact verified command is in [`testing.md`](testing.md).
- GCC, Clang, 32-bit x86, AArch64 and ARMv7 builds agree on cross-architecture
  retail frame records, including full state hashes. ARM runtime testing used
  QEMU. The Windows x86-64 DLL runs under Wine. NDK r27c builds all four Android
  ABIs; Android device runtime is not verified.
- The core was loaded by RetroArch 1.22.2 with the null and GL video drivers;
  the GL run recorded 320×240 H.264 plus 48 kHz stereo AAC, wrote a 32 KiB
  `.srm`, and reported the geometry changes as the BIOS switched modes.
- Native and word-swapped copies of the same ROM produce identical output and
  fingerprints; split and combined Super Dragon Force images produce
  identical output and accept each other's states.
- The BIOS missing/truncated/bad-CRC cases, corrupted/truncated states, a
  wrong-ROM state, and a version-4 state are rejected with explicit messages.

## Remaining known inaccuracies

- 68000 and DMA timing are instruction/transaction-level. The bus grant and
  word phases are modelled, but asynchronous prefetch, every DTACK wait and
  every arbitration edge are not. The CPU resumes only after a burst
  completes.
- The interpreter is a compact 6502-family core, not a transistor-level
  UM6619 CPU model. Funacan retains W65C02 decimal and interrupt semantics,
  linear indirect JMP and WAI/STP; the physical CPU variant is unconfirmed.
- Beam events and visible lines 0–239 are applied at their modeled
  boundaries. Current-line palette/scroll effects are not rendered as
  timed spans. Hardware fetch and latch points are not established. The
  stopped-68000 mailbox bound is 16 CPU clocks; FRC and line wake-ups use
  modeled deadlines.
- The sprite descriptor table is cached and invalidated when its VRAM or
  base/count/depth registers change. The physical descriptor evaluation
  window and effect of a mid-frame rewrite are not established. VRAM contention
  between the CPU, DMA, tilemaps, ROZ and sprites is not modelled as a
  bandwidth limit.
- Rare sprite mask/blend/priority combinations may not match every frame.
  The descriptor walk stops at 128 entries (the FPGA model's table size).
  [Claims of 32 per line and 320 per frame](https://github.com/angelosa/hw_docs/blob/dd5b731/funtech_superacan/pergame.md)
  and [40 per line](https://en.wikipedia.org/wiki/Super_A%27Can) are unverified;
  emulator surveys distinguish overlap from drawing, not hardware overflow.
  No additional sprite, pixel, or fetch-budget limit is imposed.
- Interlace is not rendered as two fields; the 240-line raster is output
  progressively. *Boom Zoo* sets the putative interlace bit (bit 11 of
  `$F00008`), but its [processed recording](https://youtu.be/RIHqCJkgukc)
  cannot resolve field order or timing. No PAL, multitap, light gun or
  expansion-port devices.
- No analogue video/composite artefacts.
- ROZ tiled size code 0 has not been measured on the UM6618. Rebel Star
  programs `$F00180=$4003`, `$F001F0=$0002` and loads a 64-entry portrait
  map from ROM `$171AA2` into VRAM at `$F52000`. It assembles correctly
  with an eight-tile row stride. The 2/4 bpp decode has no confirmed retail
  witness; [`roz_size0.s`](../tools/diagnostics/roz_size0.s) can distinguish
  the decodes on an original console. The captured Moon Lake route uses
  sizes 2 and 4 and cannot distinguish them.
- The FRC mode-F period follows the MiSTer model of 9,040 CPU clocks per
  unit; MAME uses 8,192. *Gambling Lord* uses mode F, but its
  [recorded intro](https://youtu.be/60zePVd6mRU) does not isolate the divider,
  reload, or IRQ/acknowledge edges. The mode-F and UM6619 CPU probes in
  `tools/diagnostics/` are tested in Funacan and await original hardware.
- `$E90018` is modeled as an independent 16-bit free-running counter that
  advances with the CPU clock and wraps modulo 65,536; it is derived from the
  serialized frame and scanline phase. The FRC timer's down-counter remains
  internal and still supplies the level-3 interrupt. The MiSTer RTL instead
  exposes the timer's current down-counter, but that value is zero before the
  timer is programmed and then repeats only over `0..reload`. *Magical Pool*
  reads `$E90018` in its RNG seed and per-call mixer before and during timer
  setup, and MAME substitutes the sound CPU's free-running cycle count for the
  same register. The free-running readback gives software the entropy it
  expects and makes the attract-mode CPU shots coherent; the exact hardware
  register behavior has not been measured. Reading still releases the timer
  latch, and the counter is deterministic across runs and save/load because it
  is reconstructed from existing machine state.
- The five-clock sampler slots are an approximation of the FPGA's sequential
  PICK/FETCH/ENV/MIX/STEP handshake. Stream IRQ and status visibility are now
  slot-timed and sample-RAM writes flush the affected elapsed voices, but
  inactive-channel skipping, RAM arbitration and envelope/mix phase are not
  claimed to match the ASIC cycle for cycle.

These are limitations of this implementation, not claims of hardware-perfect
cycle accuracy.
