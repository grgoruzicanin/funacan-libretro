# Compatibility report

This report covers every cartridge image supplied with the development
workspace. The images are **not** distributed with the core.

## Test environment

| Item | Value |
|---|---|
| Host | Linux x86_64, GCC 15.2.0 / Clang 21.1.8 |
| Frontend | RetroArch 1.22.2 (GL/Xvfb) and the standalone libretro test frontend |
| BIOS | all four files with the SHA-1/MD5 values in the README |
| Emulation | 3,000 frames per title (~50 emulated seconds) with the harness input script and all-buttons-held runs; 1,200-frame audio captures |
| Screenshots | frames 900, 1500, 2400 (current runs) plus the earlier capture set |
| State test | save at mid-run, reload in-process and in a fresh process, compare video/audio/state; mid-DMA states included |
| Audio test | 1,200-frame WAV per title, exact-rate metadata, per-channel RMS/peak/silence analysis |

All files boot through the BIOS. The “scenes” column lists what was actually
observed in the captures, not what the game might support later.

| Title | Size | SHA-1 | Scenes observed | Result |
|---|---:|---|---|---|
| Boom Zoo (Taiwan) | 512 KiB | `0b5fbe2117bb77a827453c5489b3af691e5c7ade` | BIOS logo, title, character select, puzzle gameplay HUD | Boots/plays |
| Formosa Duel (Taiwan) | 1 MiB | `8d0680e1322af21b20d5cee2c100b05cf4217815` | title, mode select, character select, iris transitions | Boots/plays |
| Gambling Lord (Taiwan) | 2 MiB | `0fda223817f0b50f0ce9687076d29df3d1b86960` | title, character select, selection animations | Boots/plays |
| Journey to the Laugh (Taiwan) | 2 MiB | `fc82fc3a7d55571494cd62d8807160e22cf437bc` | title, intro, stage gameplay with HUD | Boots/plays |
| Magical Pool (Taiwan) | 2 MiB | `6be79db9006c46ea21f5dbe1add755ce2e413796` | title, globe/character select, pool gameplay | Boots/plays |
| Monopoly: Adventure in Africa (Taiwan) | 1 MiB | `6dcbd7923203da7892915595d65ee668afbf0339` | title, board, player select, calendar scene | Boots/plays |
| Rebel Star (Taiwan) (English patch) | 2 MiB | `fce6fe629e74c6547901fd208a65ee2eff5e2fbb` | title, NEW GAME/LOAD GAME, in-game dialogue | Boots/plays |
| Sango Fighter (Taiwan) | 3 MiB | `f4bed63775130a75eb9c50b32e0cf50d1a7b8f50` | intro, character select, arena gameplay HUD | Boots/plays |
| Speedy Dragon (Taiwan) | 2 MiB | `fbd62b5d287aa82ef27f400ab2a6b3da0308192a` | intro, title, stage gameplay with HUD | Boots/plays |
| Super Dragon Force / Super Light Saga (Taiwan) | 3 MiB | `bfa3d5e86dd26b71646414f205521c6fdd7e9d97` | BIOS logo, title, animated intro | Boots/plays |
| Super Taiwanese Baseball League (Taiwan) | 2 MiB | `17a413803d8749fbe9643ca56d703afd64569b9f` | title logo/menu, stadium, baseball gameplay and scoreboard | Boots/plays |
| The Son of Evil (Taiwan) | 2 MiB | `67ae9e7f99e1c3054ea54d53dbbba7792ef45134` | title, night scene, in-game dialogue | Boots/plays |

The twelve images represent the twelve known retail titles and include an
English-patched version of Rebel Star.

`Super Dragon Force` is the concatenation of MAME's `16007.0` (2 MiB) and
`08007.1` (1 MiB) dumps; the split form was also tested and produces
byte-identical output and interchangeable save states.

### Retail cartridge storage

Sizes are the normalized program and data lengths, not a complete inventory
of mask-ROM packages or PCB revisions. The save column describes the core's
policy for the listed dumps and the evidence behind it.

| ID | Title | Program + data | Libretro SAVE_RAM and evidence |
|---|---|---|---|
| F001 | Formosa Duel | 1 MiB | None; no save routine found |
| F002 | Sango Fighter | 2 MiB + 512 KiB effective | None; no save routine found; 1 MiB data dump has identical halves |
| F003 | The Son of Evil | 2 MiB | 32 KiB; traced 62256 with battery, [manual](https://www.gamingalexandria.com/wp/2023/12/son-of-evil/) describes four records, program scans four independent `$700`-byte records |
| F004 | Speedy Dragon | 2 MiB | None; no save routine found |
| F005 | Super Taiwanese Baseball League | 2 MiB | 32 KiB; program copies odd bytes and validates a stored checksum |
| F006 | Journey to the Laugh | 2 MiB | None; no save routine found |
| F007 | Super Dragon Force | 2 MiB + 1 MiB | 32 KiB; game script VM reads and writes SRAM words |
| F008 | Monopoly: Adventure in Africa | 1 MiB | 32 KiB; program stores slot data and a checksum |
| F009 | Gambling Lord | 2 MiB | None; no save routine found |
| F010 | Magical Pool | 1 MiB (also doubled) | None; no save routine found |
| F011 | Boom Zoo | 512 KiB | None; no save routine found |
| F012 | Rebel Star | 2 MiB | 32 KiB; tested English patch writes and restores a record with an identifying header |

Negative findings come from code inspection and boot/game traces, not a
physical absence test for every PCB. The bus still maps the 32 KiB aperture
for all loaded cartridges; the column only describes frontend persistence.
Unrecognized revisions and homebrew retain the
[legacy mapping](accuracy.md#cartridge-boards) and 32 KiB SAVE_RAM exposure.
The same applies to a recognized program whose data ROM is accepted through
the Allow Unverified Combined ROM Data override. Existing 32 KiB save files
for known save titles require no conversion. Version 7 states from the
supported variants retain their layout and normal fingerprints; the older
short Sango combined image's fingerprint is also accepted.

## Audio

Every title produced non-silent stereo audio. The current 1,200-frame (~20 s)
captures all contain exactly 896,040 stereo sample frames (1,200 × 59,736 /
80) and preserve the native 44,744.3125 Hz rate in WAV metadata. Left-channel
measurements:

| Title | RMS | Peak | Silence (< -80 dBFS) |
|---|---:|---:|---:|
| Boom Zoo | 513.5 | 4,147 | 27.5% |
| Formosa Duel | 506.9 | 5,715 | 39.2% |
| Gambling Lord | 465.2 | 4,104 | 9.1% |
| Journey to the Laugh | 454.4 | 4,226 | 27.6% |
| Magical Pool | 614.6 | 3,777 | 10.6% |
| Monopoly | 1,053.2 | 10,926 | 12.1% |
| Rebel Star | 270.0 | 2,214 | 70.1% |
| Sango Fighter | 760.7 | 4,481 | 14.3% |
| Speedy Dragon | 966.0 | 6,685 | 32.5% |
| Super Dragon Force | 471.9 | 3,252 | 11.8% |
| Super Taiwanese Baseball League | 452.4 | 3,134 | 25.8% |
| The Son of Evil | 286.6 | 2,365 | 39.3% |

No capture reached the 16-bit clipping limit. Silence percentages include
quiet intros and gaps; they are not evidence of a non-working channel. The
Moon Lake music was additionally compared with an original-hardware
recording (see [`testing.md`](testing.md)): the corrected alignment gives a
0.847 envelope correlation over 20 s, matching peaks around 1045–1055 Hz,
99 matched onsets with 24.7 ms mean difference, and effectively mono
audio. The tempo estimate is half/double ambiguous. The recording is
analogue and level-shifted, so absolute RMS is not a calibration reference.

## Input

- The logical serial stream was tested at the 6502 level: a Start press
  produces the first pad byte `0xDF`, and A+B on port 2 produces `0x3F`.
- `$E80200`/`$E80202` are shared-RAM words, not live pad registers. The
  cartridge's 6502 firmware polls and publishes the active-high result.
  See [controller evidence and remaining uncertainties](accuracy.md#controllers).
- In-game tests: Formosa Duel moves from title → mode select with Start, then
  from character select to the next screen with Down + A (the A'Can A button,
  RetroPad B). Magical Pool responds to Start/Down/A from its title. All
  twelve titles respond to the scripted Start/A sequence.
- The physical mapping was checked against the controller photographs:
  bottom A, right B, left X, top Y, Select left of Start, L/R shoulders. The
  core matches the face buttons by physical position, so A'Can A (bottom) is
  RetroPad B, A'Can X (left) is RetroPad Y, A'Can B (right) is RetroPad A and
  A'Can Y (top) is RetroPad X; Select, Start, L, R and the D-pad map directly.

## Save states and SRAM

- Every title completed a deterministic save/load/replay check: after loading
  the state, video, audio and the final serialized state were byte-identical.
- Version 7 keeps the fixed-width CPU state introduced in version 6
  and adds the already-rendered line zero and output mode for the next
  frame. Versions 4–6 are rejected with a format diagnostic, not migrated.
  Failed loads roll back to the pre-load state.
- The loader rejects states whose VBlank status, frame parity, DMA phase,
  queued command or APU sample accumulator contradict the raster and
  transfer model, including a VBlank flag on line 0 after a completed frame.
- Cross-process loading was verified with a fresh frontend process.
- Combined and split Super Dragon Force images accept each other's states.
- Battery SRAM is 32 KiB and survives `retro_reset`. All loaded cartridges
  have the modeled SRAM aperture, but only recognized saving cartridges and
  unrecognized/homebrew cartridges expose the 32 KiB SRAM through Libretro's
  SAVE_RAM interface, which the frontend persists as a `.srm`. SRAM is
  included in save states regardless of frontend exposure. A synthetic SRAM
  read/write/reset test is part of `make test`.

## Known issues / untested areas

- Full story-mode playthroughs were not performed for every title. The
  compatibility table records the scenes that were actually captured.
- Formosa Duel and Gambling Lord were taken to character select; gameplay
  beyond that was not exhaustively exercised.
- Super Dragon Force was observed through its animated intro; deeper gameplay
  was not reached during the scripted run.
- Rare sprite-mask/blending/priority combinations may differ from hardware.
- PAL, interlace, multitap, light guns and expansion devices are not
  implemented.
- MAME and Funacan can differ in horizontal aperture: MAME sometimes presents a
  256-pixel crop of a title that the hardware register selects as 320 pixels.
  Funacan follows the UM6618 register and reports the full active width.
- MAME's Sound is deliberately not used as a level reference: its UM6619
  envelopes are incomplete. Funacan implements the documented hardware
  envelope path.
