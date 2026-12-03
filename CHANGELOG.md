# Changelog

All notable changes to Funacan are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.0.3] - 2026-12-03

### Fixed

- **Independent ROZ Y table:** the per-line Y table now works without
  enabling the A/X table, as used in the Super Dragon Force menu.
- **ROZ tiled size zero:** size code zero now selects an 8×8 tile map
  (64×64 pixels) in 2, 4, and 8 bpp tiled modes. This corrects the
  8 bpp scene in Rebel Star's ending without changing bitmap or BIOS
  1 bpp rendering.
- **Window 1 vertical offset:** per-line span lookup now adds `$F001D6`
  to the scanline, correcting the placement of Rebel Star's circular
  window effect. Fixed spans, horizontal clipping, and Window 2 are
  unchanged.

### Added

- Regression tests for independent ROZ Y lookup, tiled size-zero
  addressing, and Window 1 offsets and row boundaries.
- A diagnostic cartridge probe for ROZ tiled size zero and an idle-input
  mode for the frame-digest tool.

### Notes

- No save-state format change; the state payload remains version 7.

## [1.0.2] - 2026-12-03

### Fixed

- **Free-running counter:** `$E90018` is now read as an independent 16-bit
  CPU-clock free-running counter. Previously it returned the FRC timer
  down-counter, which was zero before timer setup and then repeated over
  `0..reload`. Software that uses the register as entropy, notably Magical
  Pool's attract-mode CPU RNG, now receives the varied sequence it expects.
  The FRC timer IRQ and its latch behavior are unchanged.
- **Sprite horizontal wrapping:** sprite X coordinates wrap at 512 before
  aperture clipping. This restores the Magical Pool shot-power cue shaft when
  its 256-pixel sprite starts to the right of the visible area and re-enters
  at the left edge.
- **Additive window mixing:** window control bit 10 now adds the window pen in
  palette-index space instead of replacing the underlying pen. This matches
  the Magical Pool shot-power menu's darkened felt while preserving
  priority-2 ball sprites.

### Changed

- Compatibility documentation confirms all twelve retail ROMs boot and play
  through the checked scenes.
- Rewind and netplay support documentation clarified.

### Added

- Regression tests for horizontal sprite wrapping, additive window mixing,
  and free-running counter readback, wrap, and latch release.

### Notes

- No save-state format change; the state payload remains version 7.

## [1.0.1] - 2026-12-02

### Fixed

- Corrected the Rebel Star cartridge and save description: the supported 2 MiB
  image is the retail ROM, not an English-patched build, and the save record
  behavior is described without relying on the patch.
- Fixed Android and Windows CI toolchain setup.

## [1.0.0] - 2026-12-01

### Added

- Initial release of the Funacan Libretro core for the Funtech Super A'Can.
- Original four-file BIOS boot, Musashi 68000 main CPU, 6502-family sound CPU,
  UM6618 video and UM6619 audio emulation.
- Four background layers, ROZ, up to 128 sprite descriptors, windows,
  palette-index blending, priorities, mosaic, and masks.
- 16-channel 8-bit PCM sampler, envelopes, loop/one-shot/DMA streams, sample
  interrupts, programmable timer, and 44,744.3125 Hz output.
- Both DMA engines, free-running counter, raster/line/vblank/mailbox
  interrupts, two controllers, and battery SRAM.
- Deterministic, versioned save states with ROM fingerprint and CRC32.
- Libretro builds and release packaging for Windows, macOS, Linux, Android,
  iOS, tvOS, and WebAssembly.
