# Performance and differential harness

These tools are test-only. They are not part of the libretro core and add no
runtime code to it.

## Build

```
g++ -O2 -std=c++17 -o diff diff.cpp -I../../deps/libretro -ldl
g++ -O2 -std=c++17 -o bench bench.cpp -I../../deps/libretro -ldl
# Windows cross build (bench uses LoadLibrary on _WIN32)
x86_64-w64-mingw32-g++ -O2 -std=c++17 -o bench.exe bench.cpp \
    -I../../deps/libretro -static -static-libgcc -static-libstdc++
g++ -O2 -std=c++17 -o ctx_offsets ctx_offsets.cpp \
    -I../../deps/musashi -I../../deps/softfloat \
    -I../../deps/softfloat/source/include -I../../deps/softfloat/source/8086 \
    -DM68K_EMULATE_010=M68K_OPT_OFF -DM68K_EMULATE_EC020=M68K_OPT_OFF \
    -DM68K_EMULATE_020=M68K_OPT_OFF -DM68K_EMULATE_030=M68K_OPT_OFF \
    -DM68K_EMULATE_040=M68K_OPT_OFF \
    -DM68K_EMULATE_ADDRESS_ERROR=M68K_OPT_ON
```

`diff` loads one core through the public libretro API and writes a fixed-size
record per frame: width/height/pitch, a row-wise hash of the complete callback
image, the ordered stereo sample count/hash, the geometry-callback hash and a
hash of the complete serialized state. Records use fixed-width little-endian
fields. Versions 6 and later have no saved host pointers and are hashed in full.
For historical x86-64 version-5 states, `diff` masks Musashi's pointer
fields and the CRC that covers them. `ctx_offsets` is a historical layout
inspection tool, not part of current loading or hashing:

```
./ctx_offsets
```

`roundtrip=1` additionally loads every hashed state and reserializes it,
failing on any byte difference; it requires a nonzero `state=` interval.

Compare two runs with `cmp`. A mismatch is the first differing record; rerun
the failing side with `dump=FRAME:PREFIX` to preserve the raw framebuffer,
audio and state from that frame. `loadstate=FILE` loads a state before frame 0.
`state=N` hashes state every N frames (`state=0` disables state hashing).
`input=none` leaves both controllers idle; `input=script` (the default) holds
player 1 Start on frames 500–619 and 1500–1619, and B on 700–819 and
1700–1819 (zero-based, matching `capture`). `input=all` (also `all=1`) holds
all player 1 buttons.
`diff` rejects invalid frame counts and dump frames, and exits nonzero if any
record or diagnostic output cannot be written.

`bench` reports wall/mean/median/p95/p99 frame times and optional warm state
operation timings. It exits nonzero if a state operation fails or the
serialized-state size changes. Run both cores with the same affinity,
toolchain and options; the scripts used here pin to one CPU with `taskset`
and interleave A/B/BA trials. The Windows build can load the DLL under Wine.

The standalone frontend (`make frontend`, under `$(BUILD_DIR)/tests`) has
a `statecheck=1` mode. It checks version and CRC rejection and checksummed
early and late semantic mutations, verifying byte-identical rollback and
subsequent replay. It can also attempt a genuine historical `loadstate=FILE`
using the matching ROM; current builds reject v5.

## Full matrix

`run_all.sh` runs every `*.bin` under `FUNACAN_ROMS` with `FUNACAN_SYSTEM`
and writes one record stream per title. Both variables are required. It exits nonzero if any individual run fails.
Only legally obtained ROMs/BIOS images may be used; they are never committed.

```sh
FUNACAN_SYSTEM=/path/to/bios FUNACAN_ROMS=/path/to/roms \
  ./run_all.sh /absolute/path/to/funacan_libretro.so out 3000 state=1 all=1
```

`run_all.sh` changes into this directory, so the core path must be absolute
(or relative to `tools/perf/`).

## Focused fuzzers

The PPU/APU/6502 fuzzers compile the same headers twice: once against an
untouched reference src tree and once against the candidate, then compare
complete state after every line or advance. The PPU fuzzer compares actual
framebuffer pixels (the full 320-pixel rendered line and the complete frame at
`end_frame`), active geometry and the non-derived serialized state. When the
reference revision still serializes the framebuffer, that region is stripped
before the state comparison so layouts can differ. The version-7 staging row
is also skipped here; `test_bus frame-boundary` checks its complete machine
save/load path. Example PPU build (from this directory):

```sh
g++ -O2 -fPIC -shared -std=c++17 \
  -I$REF/src/video -I$REF/src -o libppu_ref.so ppu_shim.cpp $REF/src/video/ppu.cpp
g++ -O2 -fPIC -shared -std=c++17 \
  -I$CAND/src/video -I$CAND/src -o libppu_cand.so ppu_shim.cpp $CAND/src/video/ppu.cpp
g++ -O2 -std=c++17 -o ppu_fuzz ppu_fuzz.cpp -ldl
./ppu_fuzz ./libppu_ref.so ./libppu_cand.so 400
```

The PPU selftest runs against the candidate before the random scenarios. It
checks descriptor-cache invalidation after byte and word VRAM writes (including
a table wrapping past `$FFFF`), invalidation after register changes, rendering
after save-state restoration, and a deliberately corrupted pixel. A candidate
with `invalidate_sprite_cache_word()` stubbed out must fail the selftest; that
negative check distinguishes a live pixel oracle from a state-only compare.
The [renderer regression check](../../docs/testing.md#ppu-differential-fuzzer)
used 400 scenarios to compare builds before and after the optimization.

The APU fuzzer links each APU source (including `apu_mixer.cpp`) and compares
serialized state and exact audio after each random clock advance. Use it on
revisions with compatible layouts and no intended timing changes. `make test`
also checks the lazy scheduler against an eager clock-by-clock reference
across 40 × 400 mixed timeline operations, with IRQ edge and PCM comparison.
The 6502
fuzzer compares registers, cycle counts and ordered read/write traces;
compile the candidate shim with `-DCAND_FAST` to exercise the bound-context
bus path. Fuzzing our own revisions is a regression check, not independent
hardware proof. `make test-tools` runs the independent timestamp/alignment
regression tests for `tools/video`.

## Profiling

`symbolize.py CORE SAMPLES` maps 1 kHz `SIGPROF` RIP samples written by a
small sampler to `nm` symbols. The sampler itself is deliberately not part of
the core. Percentages are approximate self time, not inclusive costs.
