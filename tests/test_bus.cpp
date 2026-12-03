// funacan bus/cartridge/SRAM tests.  No BIOS or game ROM is required.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "bus/bus.h"
#include "machine.h"

extern "C" {
#include "m68k.h"
}

using namespace funacan;

static int failures = 0;
static int checks = 0;
#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } \
} while (0)

static std::vector<uint8_t> make_image(bool swapped) {
    std::vector<uint8_t> rom(0x80000, 0xFF);
    auto put32 = [&](size_t off, uint32_t v) {
        rom[off + 0] = static_cast<uint8_t>(v >> 24);
        rom[off + 1] = static_cast<uint8_t>(v >> 16);
        rom[off + 2] = static_cast<uint8_t>(v >> 8);
        rom[off + 3] = static_cast<uint8_t>(v);
    };
    put32(0, 0x00FC0000);   // initial SSP in work RAM
    put32(4, 0x00000400);   // initial PC in cartridge
    put32(8, 0x00000410);   // a few plausible exception vectors
    put32(12, 0x00000420);
    if (swapped) {
        for (size_t i = 0; i < rom.size(); i += 2)
            std::swap(rom[i], rom[i + 1]);
    }
    return rom;
}


namespace {

void put16(Bus& b, uint32_t addr, uint16_t value) { b.write16(addr, value); }
void put32(Bus& b, uint32_t addr, uint32_t value) {
    put16(b, addr, static_cast<uint16_t>(value >> 16));
    put16(b, addr + 2, static_cast<uint16_t>(value));
}

// Build a Machine with a boot overlay that starts execution at PC and a
// level-3 autovector handler at vector_pc.  The four BIOS images are not
// needed: only the 4 KiB boot window is used for vectors.
void start_machine(Machine& machine, uint32_t pc, uint32_t vector_pc,
                   uint32_t ssp = 0x00FC1000, uint32_t address_error_pc = 0) {
    machine.init();
    std::vector<uint8_t> boot(0x1000, 0);
    auto vec32 = [&](int v, uint32_t value) {
        for (int i = 0; i < 4; ++i)
            boot[static_cast<size_t>(v) * 4 + i] =
                static_cast<uint8_t>(value >> (24 - 8 * i));
    };
    vec32(0, ssp);
    vec32(1, pc);           // initial PC
    vec32(3, address_error_pc ? address_error_pc : vector_pc);
    vec32(9, vector_pc);    // trace
    vec32(31, vector_pc);   // level 7 autovector
    vec32(27, vector_pc);   // level 3 autovector
    std::vector<uint8_t> s1(0x2000, 0), s2(0x2000, 0), key(16, 0);
    machine.bus().set_bios(boot, s1, s2, key);
    machine.reset();
}

// MOVE.W source,D0 ; MOVE.W $F00004,D1 ; MOVE.W D1,$FC0210 ; STOP
uint16_t read_h_after(uint32_t source) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    w(0x3039); w(static_cast<uint16_t>(source >> 16)); w(static_cast<uint16_t>(source));
    w(0x3239); w(0x00F0); w(0x0004);
    w(0x33C1); w(0x00FC); w(0x0210);
    w(0x4E72); w(0x0000);
    machine.run_frame();
    return b.read16(0xFC0210);
}

void test_free_counter_operand_deadline() {
    auto read_counter = [](int idle_clocks) {
        Machine machine;
        start_machine(machine, 0xFC0100, 0xFC0800);
        Bus& b = machine.bus();
        put16(b, 0xFC0100, 0x3039);   // MOVE.W $E90018,D0
        put32(b, 0xFC0102, 0x00E90018);
        put16(b, 0xFC0106, 0x4E72);
        put16(b, 0xFC0108, 0x2700);
        m68k_set_reg(M68K_REG_D0, 0xFFFF);
        b.advance_cpu_cycles(idle_clocks);
        machine.run_frame();
        return m68k_get_reg(nullptr, M68K_REG_D0) & 0xFFFF;
    };
    // The free-running counter is sampled at the MOVE's operand transfer.
    // Four clocks of extra idle time therefore move the sampled value by
    // four, independent of the FRC timer's down-counter.
    const uint16_t early = read_counter(1010);
    const uint16_t late = read_counter(1014);
    CHECK(static_cast<int>(late - early) == 4);
}

void test_free_counter_readback() {
    Machine machine;
    start_machine(machine, 0xFC0100, 0xFC0800);
    Bus& b = machine.bus();
    b.set_machine_frame(0);
    b.begin_line(0);

    // The free-running counter advances with machine clocks, independently
    // of the FRC timer control/reload registers, and wraps modulo 65536.
    CHECK(b.read16(0xE90018) == 0);
    b.advance_cpu_cycles(5);
    CHECK(b.read16(0xE90018) == 5);
    b.write16(0xE90016, 0);
    b.write16(0xE90014, 0xA201);   // Timer starts, free counter must not reset.
    CHECK(b.read16(0xE90018) == 5);
    b.advance_cpu_cycles(65531);
    CHECK(b.read16(0xE90018) == 0);

    // The timer's level-3 latch is still released by reading the register.
    b.advance_cpu_cycles(1024);    // Reload 0, one 1024-clock timer tick.
    CHECK(b.irq_level() == 3);
    (void)b.read16(0xE90018);
    CHECK(b.irq_level() == 0);
}

void test_beam_clock_phases() {
    // H320 active edge, split blanking, then H/V wrap in both widths.
    const struct { int cycle; int h256; int h320; } probes[] = {
        {511, 255, 319}, {512, 256, 320},
        {623, 311, 389}, {624, 312, 390}, {625, 312, 390},
        {626, 313, 391}, {683, 341, 419}, {684, 0, 0}
    };
    auto b = std::make_unique<Bus>();
    b->reset();
    b->begin_line(0);
    int last = 0;
    for (const auto& p : probes) {
        b->advance_cpu_cycles(p.cycle - last);
        b->write16(0xF00008, 0);
        CHECK(b->read16(0xF00004) == p.h256);
        b->write16(0xF00008, 0x0100);
        CHECK(b->read16(0xF00004) == p.h320);
        CHECK(b->read16(0xF00002) == (p.cycle == 684 ? 1 : 0));
        last = p.cycle;
    }
}

void test_scanline_transactions() {
    const auto start_probe = [](Machine& machine, int phase) {
        start_machine(machine, 0xFC0100, 0xFC0800);
        Bus& b = machine.bus();
        b.begin_line(0);
        // Run through the reset slice and arrange for the probe to start
        // at the requested phase (160 NOPs at four clocks each).
        for (uint32_t addr = 0xFC0100; addr < 0xFC0240; addr += 2)
            put16(b, addr, 0x4E71);
        b.advance_cpu_cycles(phase - 640);
        return 0xFC0240u;
    };
    {
        Machine machine;
        const uint32_t pc = start_probe(machine, 670);
        Bus& b = machine.bus();
        // MOVE.L (xxx).L,D0: two extension reads, V read, H read,
        // final refill (Motorola timing tables 7-1 and 7-5).
        put16(b, pc, 0x2039);
        put32(b, pc + 2, 0x00F00002);
        put16(b, pc + 6, 0x4E72);
        put16(b, pc + 8, 0x2700);
        machine.run_frame();
        // High word at 682: V=0. Low word at 686: H=1 on line 1.
        CHECK(m68k_get_reg(nullptr, M68K_REG_D0) == 1);
    }
    // MOVE.W #imm,(xxx).L writes at clock 16 and takes 20 clocks.
    // Place its write on opposite sides of line 1's start, with both
    // instructions retiring on that line.
    auto line_one = [&](int phase) {
        Machine machine;
        const uint32_t pc = start_probe(machine, phase);
        Bus& b = machine.bus();
        put16(b, pc, 0x33FC);
        put16(b, pc + 2, 0x7FFF);
        put32(b, pc + 4, 0x00F00200);
        put16(b, pc + 8, 0x4E72);
        put16(b, pc + 10, 0x2700);
        machine.run_frame();
        const auto* pixels = b.ppu().framebuffer();
        CHECK(pixels[0] == 0xFF000000);
        CHECK(pixels[2 * PPU::SCREEN_WIDTH] == 0xFFFFFFFF);
        return pixels[PPU::SCREEN_WIDTH];
    };
    CHECK(line_one(666) == 0xFFFFFFFF);
    CHECK(line_one(668) == 0xFF000000); // same clock: crossing first
    CHECK(line_one(670) == 0xFF000000);
}

// MOVE.W #n,D0 (8 clocks), then n taken DBFs (10 each) and one expired
// DBF (14). Choose the starting beam phase so a later bus operation
// lands at the requested clock relative to wrap. Keep the CPU running
// across the wrap rather than simulating an atomic instruction.
uint32_t delay_to_frame_wrap(Bus& b, int access_offset, int clocks_from_wrap) {
    const int wait = PPU::TOTAL_LINES * Bus::CPU_CYCLES_PER_LINE +
                     clocks_from_wrap - access_offset - 8 - 14;
    put16(b, 0xFC0100, 0x303C);
    put16(b, 0xFC0102, wait / 10);
    put16(b, 0xFC0104, 0x51C8);
    put16(b, 0xFC0106, 0xFFFE);
    b.begin_line(0);
    b.advance_cpu_cycles(wait % 10);
    return 0xFC0108;
}

void test_frame_boundary_cpu() {
    for (int delta : {-2, 0, 2}) {
        auto owned = std::make_unique<Machine>();
        auto& machine = *owned;
        start_machine(machine, 0xFC0100, 0xFC0800);
        auto& b = machine.bus();
        auto& ppu = b.ppu();
        const auto pc = delay_to_frame_wrap(b, 16, delta);
        put16(b, pc, 0x33FC); // MOVE.W #$7FFF,$F00200
        put16(b, pc + 2, 0x7FFF);
        put32(b, pc + 4, 0x00F00200);
        put32(b, pc + 8, 0x4E722700); // STOP

        machine.run_frame();
        CHECK(b.current_line() == 0 && b.line_cpu_cycles() == delta + 4);
        CHECK(b.read16(0xF00200) == 0x7FFF);
        CHECK(ppu.framebuffer()[0] == 0xFF000000);
        machine.run_frame();
        CHECK(ppu.framebuffer()[0] == (delta < 0 ? 0xFFFFFFFF : 0xFF000000));
        CHECK(ppu.framebuffer()[PPU::SCREEN_WIDTH] == 0xFFFFFFFF);
    }

    for (int delta : {-6, -4, 0}) {
        auto owned = std::make_unique<Machine>();
        auto& machine = *owned;
        start_machine(machine, 0xFC0100, 0xFC0800);
        auto& b = machine.bus();
        auto& ppu = b.ppu();
        const auto pc = delay_to_frame_wrap(b, 20, delta);
        put16(b, pc, 0x23FC); // MOVE.L #$03008000,$F00008
        put32(b, pc + 2, 0x03008000);
        put32(b, pc + 6, 0x00F00008);
        put32(b, pc + 10, 0x4E722700);
        b.write16(0xF00200, 0x7FFF);
        machine.run_frame();
        CHECK(b.current_line() == 0 && b.line_cpu_cycles() == delta + 8);
        CHECK(b.read16(0xF00008) == 0x0300);
        CHECK(b.read16(0xF0000A) == 0x8000);
        CHECK(ppu.active_width() == 256 && ppu.active_height() == 240);
        // Low word strobes four clocks after the high word. A same-clock
        // raster compare sees the prior value, not that low word.
        CHECK(b.irq_level() == (delta + 4 < 0 ? 5u : 0u));
        machine.run_frame();
        CHECK(ppu.active_width() == (delta < 0 ? 320 : 256));
        CHECK(ppu.active_height() == (delta < 0 ? 224 : 240));
        CHECK(ppu.output_offset() == (delta < 0 ? 8 * PPU::SCREEN_WIDTH : 0));
        CHECK(ppu.framebuffer()[319] == (delta < 0 ? 0xFFFFFFFF : 0xFF000000));
        CHECK(ppu.framebuffer()[PPU::SCREEN_WIDTH + 319] == 0xFFFFFFFF);
    }

    for (int delta : {-2, 0, 2}) {
        auto owned = std::make_unique<Machine>();
        auto& machine = *owned;
        start_machine(machine, 0xFC0100, 0xFC0800);
        auto& b = machine.bus();
        const auto pc = delay_to_frame_wrap(b, 12, delta);
        put16(b, pc, 0x2039); // MOVE.L $F00000,D0 (status then V)
        put32(b, pc + 2, 0x00F00000);
        put32(b, pc + 6, 0x4E722700);
        machine.run_frame();
        CHECK(b.current_line() == 0 && b.line_cpu_cycles() == delta + 8);
        // V is 0 for the second word in every case. Parity must turn
        // over with VBlank/beam state, even before this MOVE retires.
        CHECK(m68k_get_reg(nullptr, M68K_REG_D0) ==
              (delta < 0 ? 0x80000000u : 0x00020000u));
    }
}

void test_frame_boundary_dma() {
    for (int delta : {-2, 0, 2}) {
        auto owned = std::make_unique<Machine>();
        auto& machine = *owned;
        start_machine(machine, 0xFC0100, 0xFC0800);
        auto& b = machine.bus();
        auto& ppu = b.ppu();
        // After the 20-clock trigger instruction retires: 4 clocks grant,
        // 4 clocks source read, 4 clocks destination write.
        const auto pc = delay_to_frame_wrap(b, 20 + 12, delta);
        put16(b, pc, 0x33FC); // MOVE.W #$9800,$E9002A
        put16(b, pc + 2, 0x9800);
        put32(b, pc + 4, 0x00E9002A);
        put32(b, pc + 8, 0x4E722700);
        b.write32(0xE90020, 0xFC8000);
        b.write32(0xE90024, 0xF40000);
        b.write16(0xE90028, 1);
        b.write32(0xFC8000, 0x40004000);
        // BG0 2bpp tile 0: its first two rows initially transparent.
        b.write16(0xF00008, 0x0080);
        b.write16(0xF00100, 0x0200);
        b.write16(0xF00108, 0x0100);
        b.write16(0xF00202, 0x7FFF);

        machine.run_frame();
        CHECK(b.current_line() == 0 && b.line_cpu_cycles() == 0);
        CHECK(b.dma_active());
        CHECK(b.read16(0xF40000) == (delta <= 0 ? 0x4000 : 0));
        CHECK(b.read16(0xF40002) == 0);
        CHECK(ppu.framebuffer()[0] == 0xFF000000);
        StateIO saved;
        machine.serialize(saved);

        machine.run_frame();
        CHECK(!b.dma_active() && b.read32(0xF40000) == 0x40004000);
        CHECK(ppu.framebuffer()[0] == (delta < 0 ? 0xFFFFFFFF : 0xFF000000));
        CHECK(ppu.framebuffer()[PPU::SCREEN_WIDTH] == 0xFFFFFFFF);
        const auto* fb = ppu.framebuffer();
        const std::vector<uint32_t> pixels(fb, fb + PPU::SCREEN_HEIGHT * PPU::SCREEN_WIDTH);
        StateIO expected;
        machine.serialize(expected);

        // Clobber staging and caches before restoring a state whose live
        // VRAM may already disagree with the captured frame-start row.
        b.write16(0xF00202, 0x001F);
        machine.run_frame();
        StateIO load(saved.buf.data(), saved.buf.size());
        machine.serialize(load);
        CHECK(load.ok);
        StateIO reserialized;
        machine.serialize(reserialized);
        CHECK(saved.buf == reserialized.buf);
        machine.run_frame();
        CHECK(std::equal(pixels.begin(), pixels.end(), ppu.framebuffer()));
        StateIO replay;
        machine.serialize(replay);
        CHECK(expected.buf == replay.buf);
    }
}

void test_frame_boundary_roz() {
    auto owned = std::make_unique<Machine>();
    auto& machine = *owned;
    start_machine(machine, 0xFC0100, 0xFC0800);
    auto& b = machine.bus();
    const auto pc = delay_to_frame_wrap(b, 16, 2);
    put16(b, pc, 0x33FC); // MOVE.W #$0100,$F00186 (ROZ X = 1)
    put16(b, pc + 2, 0x0100);
    put32(b, pc + 4, 0x00F00186);
    put32(b, pc + 8, 0x4E722700);
    b.write16(0xF00008, 0x0004); // ROZ is the only enabled layer
    b.write16(0xF00180, 0x0203); // 128x128, 8 bpp
    b.write16(0xF00182, 0x4000); // X comes from the frame origin + line table
    b.write16(0xF00192, 0x0100); // advance Y by one bitmap row per line
    b.write16(0xF0019A, 0x1000); // X line table points at zero-filled VRAM
    b.write16(0xF001F0, 0x0008); // linear bitmap
    b.write16(0xF00202, 0x001F); // red
    b.write16(0xF00204, 0x03E0); // green
    b.write16(0xF00206, 0x7C00); // blue
    b.write16(0xF40000, 0x0103); // row 0: red, blue
    b.write16(0xF40080, 0x0203); // row 1: green, blue

    machine.run_frame();
    CHECK(b.read16(0xF00186) == 0x0100);
    machine.run_frame();
    const uint32_t* fb = b.ppu().framebuffer();
    CHECK(fb[0] == 0xFFFF0000);
    CHECK(fb[PPU::SCREEN_WIDTH] == 0xFF00FF00);
    CHECK(fb[2 * PPU::SCREEN_WIDTH] == 0xFF000000);
    machine.run_frame();
    CHECK(fb[0] == 0xFF0000FF && fb[PPU::SCREEN_WIDTH] == 0xFF0000FF);
}

void test_frame_boundary_inactive_columns() {
    auto owned = std::make_unique<Machine>();
    auto& machine = *owned;
    start_machine(machine, 0xFC0100, 0xFC0800);
    auto& b = machine.bus();
    const auto pc = delay_to_frame_wrap(b, 16, 2);
    put16(b, pc, 0x33FC); // MOVE.W #0,$F00008 (H256, no sprites)
    put16(b, pc + 2, 0);
    put32(b, pc + 4, 0x00F00008);
    put32(b, pc + 8, 0x4E722700);
    b.write16(0xF00008, 0x0100); // H320, no sprites
    b.write16(0xF00200, 0x7FFF);

    machine.run_frame();
    const auto* fb = b.ppu().framebuffer();
    CHECK(fb[319] == 0xFFFFFFFF && fb[PPU::SCREEN_WIDTH + 319] == 0xFFFFFFFF);
    machine.run_frame();
    CHECK(b.ppu().active_width() == 320);
    CHECK(fb[319] == 0xFFFFFFFF);
    CHECK(fb[PPU::SCREEN_WIDTH + 255] == 0xFFFFFFFF);
    CHECK(fb[PPU::SCREEN_WIDTH + 256] == 0xFF000000);
    CHECK(fb[PPU::SCREEN_WIDTH + 319] == 0xFF000000);
}

void test_frame_boundary_sprite_mask() {
    auto owned = std::make_unique<Machine>();
    auto& machine = *owned;
    start_machine(machine, 0xFC0100, 0xFC0800);
    auto& b = machine.bus();
    put32(b, 0xFC0100, 0x4E722700); // STOP
    b.write16(0xF00008, 0x0008); // sprites only
    b.write16(0xF00020, 0x0100); // descriptor table at $F40400
    b.write16(0xF00022, 1);      // two descriptors
    b.write32(0xF40400, 0x41F90200); // mask at y=-7, height 8: only line 0
    b.write32(0xF40404, 0x28008001); // x=0, 1x scale, tile 1
    b.write32(0xF40408, 0x40000100); // blend at y=0, height 8
    b.write32(0xF4040C, 0x28088002); // x=8, 1x scale, tile 2
    b.write16(0xF4003C, 0x1000);     // mask tile, last source row
    b.write16(0xF40040, 0x1000);     // blend tile, first source row
    b.write16(0xF00302, 0x7FFF);     // pen $81 is white

    machine.run_frame();
    const auto* fb = b.ppu().framebuffer();
    CHECK(fb[8] == 0xFFFFFFFF); // no mask history yet
    b.write16(0xF40406, 0);    // remove the mask after line zero saw it
    StateIO saved;
    machine.serialize(saved);
    StateIO load(saved.buf.data(), saved.buf.size());
    machine.serialize(load);
    CHECK(load.ok); // a between-frame state can already have a mask hit
    machine.run_frame();
    CHECK(fb[8] == 0xFF000000);
    machine.run_frame();
    CHECK(fb[8] == 0xFF000000); // the staged mask still counted last frame
    machine.run_frame();
    CHECK(fb[8] == 0xFFFFFFFF); // history clears after a frame with no mask
}

void test_irq_double_fault(bool stopped) {
    Machine machine;
    start_machine(machine, 0xFC0100, 0xFC0800, 0xFC1001);
    Bus& b = machine.bus();
    // If not stopped, a level-7 edge must be accepted at execute entry,
    // before the first instruction. Both paths fault on the odd SSP and
    // then fault again while writing the address-error frame.
    b.write16(0xFC0100, stopped ? 0x4E72 : 0x4E71);
    b.write16(0xFC0102, 0x2000);
    b.write16(0xFC0800, 0x4E71);
    b.write16(0xFC0802, 0x4E72);
    b.write16(0xFC0804, 0x2700);
    b.write32(0xFC0FFC, 0xCAFECAFE);
    if (stopped) {
        b.write16(0xE90014, 0xA201);
    } else {
        b.begin_line(239);
        b.write16(0xE90010, 0x0080);
        b.advance_cpu_cycles(684);
    }
    machine.run_frame();
    CHECK(m68k_is_halted());
    CHECK(!m68k_is_stopped_by_stop());
    const uint32_t pc = stopped ? 0xFC0104 : 0xFC0100;
    CHECK(m68k_get_reg(nullptr, M68K_REG_PC) == pc);
    CHECK(b.read32(0xFC0FFC) == 0xCAFECAFE);

    // Assert a fresh NMI while halted; neither execution nor save/load
    // releases HALT. Reset discards that edge and reloads SSP from BIOS.
    b.write16(0xE90010, 0x0080);
    machine.run_frame();
    StateIO saved;
    machine.serialize(saved);
    StateIO load(saved.buf.data(), saved.buf.size());
    machine.serialize(load);
    CHECK(load.ok && m68k_is_halted());
    CHECK(m68k_get_reg(nullptr, M68K_REG_PC) == pc);
    machine.reset();
    CHECK(!m68k_is_stopped());
    CHECK(m68k_get_reg(nullptr, M68K_REG_SP) == 0xFC1001);
    b.write16(0xFC0100, 0x4E72);
    b.write16(0xFC0102, 0x2700);
    machine.run_frame();
    CHECK(m68k_is_stopped_by_stop() && !m68k_is_halted());
    CHECK(m68k_get_reg(nullptr, M68K_REG_PC) == 0xFC0104);
}

void test_odd_address_error_vector() {
    Machine machine;
    start_machine(machine, 0xFC0100, 0xFC0800, 0xFC1000, 0xFC0801);
    Bus& b = machine.bus();
    b.write16(0xFC0100, 0x3039);      // MOVE.W $FC0201,D0
    b.write32(0xFC0102, 0xFC0201);
    machine.run_frame();
    CHECK(m68k_is_halted());
    CHECK(m68k_get_reg(nullptr, M68K_REG_PC) == 0xFC0801);
    // One complete 14-byte frame, not repeated frames for the bad vector.
    CHECK(m68k_get_reg(nullptr, M68K_REG_SP) == 0xFC0FF2);
    CHECK(b.read32(0xFC0FF4) == 0xFC0201);
}

void test_odd_dma() {
    Machine machine;
    start_machine(machine, 0xFC0100, 0xFC0800);
    Bus& b = machine.bus();
    auto cart = make_image(false);
    cart.resize(0x300000);
    for (const uint32_t off : {0x0FFEu, 0x1FFFFEu, 0x2FFFFEu, 0x201FFEu}) {
        cart[off] = 0xAB;
        cart[off + 1] = 0xCD;
    }
    std::string error;
    CHECK(b.set_cartridge(std::move(cart), &error));
    std::vector<uint8_t> boot(0x1000);
    boot[0xFFE] = 0x12;
    boot[0xFFF] = 0x34;
    b.set_bios(boot, {}, {}, {});
    auto host_dma = [&](uint32_t src, uint32_t dst, uint16_t count, uint16_t ctrl) {
        b.write32(0xE90020, src);
        b.write32(0xE90024, dst);
        b.write16(0xE90028, count);
        b.write16(0xE9002A, ctrl);
        CHECK(b.dma_active());
    };
    b.begin_line(0);
    host_dma(0x000FFF, 0xFC0401, 0, 0x8800);
    b.advance_cpu_cycles(11);
    CHECK(b.dma_active() && b.read16(0xFC0400) == 0);
    b.advance_cpu_cycles(1);
    CHECK(!b.dma_active() && b.read16(0xFC0400) == 0x1234);
    CHECK(b.read32(0xE90020) == 0x000FFF && b.read32(0xE90024) == 0xFC0403);

    auto one_word = [&](uint32_t src, uint32_t dst, uint32_t readback, uint16_t expect) {
        host_dma(src, dst, 0, 0x8800);
        b.advance_cpu_cycles(12);
        CHECK(!b.dma_active() && b.read16(readback) == expect);
    };
    one_word(0xF80FFF, 0xFDFFFF, 0xFCFFFE, 0x1234); // high BIOS -> mirrored WRAM
    one_word(0x1FFFFF, 0xECFFFF, 0xECFFFE, 0xFFCD); // U5 -> last SRAM byte lane
    one_word(0xECFFFF, 0xE8FFFF, 0xE8FFFE, 0xFFCD); // last SRAM -> last sound word
    one_word(0xE8FFFF, 0xFC0411, 0xFC0410, 0xFFCD); // no sound address rollover inside word
    one_word(0x3FFFFF, 0xFC0413, 0xFC0412, 0xABCD); // mirrored U6
    one_word(0xF81FFF, 0xFC0415, 0xFC0414, 0xABCD); // high cart outside BIOS
    one_word(0xFDFFFF, 0xFC0417, 0xFC0416, 0x1234);

    b.write16(0xFFFFFE, 0x5678);
    b.write16(0xFCFFFC, 0x1357);
    host_dma(0xFFFFFF, 0xFC0420, 1, 0x9800);
    b.advance_cpu_cycles(20);
    CHECK(b.read32(0xFC0420) == 0x56780000); // second read wraps to the BIOS vectors
    CHECK(b.read32(0xE90020) == 0x01000003);
    host_dma(0xFFFFFF, 0xFC0433, 1, 0x9E00);
    b.advance_cpu_cycles(20);
    CHECK(b.read32(0xFC0430) == 0x13575678);
    CHECK(b.read32(0xE90020) == 0xFFFFFB && b.read32(0xE90024) == 0xFC042F);

    // Wrap tests the full programmed low nibble (MiSTer), not the
    // aligned address. An odd register retains A0 and does not wrap here.
    for (uint32_t odd : {0u, 1u}) {
        const uint32_t base = 0xFC0440 + 0x20 * odd;
        host_dma(0xFFF, base + 0xE + odd, 1, 0x8900);
        b.advance_cpu_cycles(20);
        CHECK(b.read16(base + 0xE) == 0x1234);
        CHECK(b.read16(base + (odd ? 0x10 : 0)) == 0x1234);
        CHECK(b.read32(0xE90024) == base + (odd ? 0x13 : 2));
    }

    // The video engine also issues word cycles; preserve its programmed
    // pointers and independent four-clock unit timing.
    b.write16(0xF00010, 0);
    b.write32(0xF00012, 0xF40001);
    b.write16(0xF00016, 1);
    b.write32(0xF00018, 0xF80FFF);
    b.write16(0xF0001C, 1);
    b.write16(0xF0001E, 0x8000);
    b.advance_cpu_cycles(7);
    CHECK(b.dma_active() && b.read16(0xF40000) == 0);
    b.advance_cpu_cycles(1);
    CHECK(!b.dma_active() && b.read16(0xF40000) == 0x1234);
    CHECK(b.read32(0xF00012) == 0xF40003 && b.read32(0xF00018) == 0xF81001);
}

void test_logical_sound_window() {
    // Keep the current model explicit. This does not assert that U11
    // has a 16th address pin or that logical address pairs never alias on hardware.
    Bus b;
    b.reset();
    b.begin_line(0);
    b.write16(0xE80000, 0x1234);
    b.write16(0xE8FFFE, 0x5678);
    b.write32(0xFC0300, 0x89ABCDEF);
    auto dma = [&](uint32_t src, uint32_t dst) {
        b.write32(0xE90020, src);
        b.write32(0xE90024, dst);
        b.write16(0xE90028, 1);
        b.write16(0xE9002A, 0x9800);
        CHECK(b.dma_active());
        b.advance_cpu_cycles(20);
        CHECK(!b.dma_active());
    };
    dma(0xFC0300, 0xE87FFE); // second word at $E88000
    CHECK(b.read16(0xE80000) == 0x1234);
    CHECK(b.read16(0xE8FFFE) == 0x5678);
    CHECK(b.read8(0xE88000) == 0xCD);
    CHECK(b.read8(0xE88001) == 0xEF);
    b.write8(0xE88001, 0xAB);
    dma(0xE87FFE, 0xFC0400);
    CHECK(b.read32(0xFC0400) == 0x89ABCDAB);
}

void test_palette_window() {
    Bus bus;
    constexpr uint32_t first = 0xF00200, last = 0xF003FE;
    bus.write16(first, 0x835A);
    bus.write16(last, 0x7C1F);
    CHECK(bus.read8(first) == 0x83);
    CHECK(bus.read8(first + 1) == 0x5A);
    bus.write8(first, 0xFC);
    CHECK(bus.read16(first) == 0xFC5A);
    bus.write8(first + 1, 0xA5);
    CHECK(bus.read16(first) == 0xFCA5);
    bus.write8(last + 1, 0xE2);
    CHECK(bus.read16(last) == 0x7CE2);

    // CPU decode is separate from index arithmetic inside the renderer.
    bus.write16(first - 2, 0x1234);
    bus.write16(last + 2, 0x5678);
    CHECK(bus.read16(first - 2) == 0x1234); // last video register
    CHECK(bus.read16(last + 2) == 0xFFFF);  // unmapped in this model
    CHECK(bus.read16(first) == 0xFCA5);
    CHECK(bus.read16(last) == 0x7CE2);
}

void test_bus_state_invariants() {
    Machine machine;
    start_machine(machine, 0xFC0100, 0xFC0800);
    Bus& b = machine.bus();
    auto snapshot = [&] {
        StateIO io;
        b.serialize(io);
        return io.buf;
    };
    auto load = [&](const std::vector<uint8_t>& state) {
        StateIO io(state.data(), state.size());
        b.serialize(io);
        return io.ok && io.pos == state.size();
    };

    CHECK(load(snapshot())); // reset sentinel, before the first line
    for (uint16_t flags : {0x0000, 0x0300}) {
        b.write16(0xF00008, flags); // H256/V240 or H320/V224
        b.ppu().start_frame();
        b.write16(0xE90010, 0x0080);
        b.begin_line(239);
        CHECK(!b.ppu().in_vblank() && load(snapshot()));
        b.advance_cpu_cycles(684);
        CHECK(b.ppu().in_vblank() && b.irq_level() == 7 && load(snapshot()));
        b.advance_cpu_cycles(22 * 684);
        // IRQ7 remains latched across the wrap until acknowledged.
        CHECK(!b.ppu().in_vblank() && b.irq_level() == 7 && load(snapshot()));
        b.ack_irq(7);
    }

    const size_t xfer = 0x18000 + 82 + 9; // Bus prefix in v6
    const size_t pending = xfer + 44 + 24;
    b.write32(0xE90020, 0);
    b.write32(0xE90024, 0xFC0400);
    b.write16(0xE90028, 0);
    b.write16(0xE9002A, 0x8800);
    b.write16(0xF00010, 0);
    b.write32(0xF00012, 0xF40000);
    b.write16(0xF0001E, 0x8100); // queued video fill
    const auto queued = snapshot();
    CHECK(load(queued));
    auto bad = queued;
    bad[xfer + 24] = 1; // host transfer cannot have the video fill flag
    CHECK(!load(bad));
    bad = queued;
    uint16_t ctrl = 0x0100; // queued snapshot without a video trigger
    std::memcpy(bad.data() + pending + 1 + 7 * sizeof(ctrl), &ctrl, sizeof(ctrl));
    CHECK(!load(bad));
    CHECK(load(queued));
    b.advance_cpu_cycles(8);
    CHECK(b.dma_active() && load(snapshot())); // video active, host suspended
    b.advance_cpu_cycles(16);
    CHECK(!b.dma_active() && b.read16(0xFC0400) == 0x00FC);
}

} // namespace


namespace {

// Install a level-3-free address-error handler at $FC0800 that records the
// original 68000 seven-word (14-byte) bus/address-error frame, then stops.  Returns nothing; the caller reads the
// fields from work RAM.
void install_address_error_frame(Bus& b) {
    uint32_t a = 0xFC0800;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x23CF); wl(0x00FC0910);              // MOVE.L A7,$FC0910
    w(0x302F); w(0x0000); w(0x33C0); wl(0x00FC090C); // special status
    w(0x202F); w(0x0002); w(0x23C0); wl(0x00FC0906); // access address
    w(0x302F); w(0x0006); w(0x33C0); wl(0x00FC090A); // instruction register
    w(0x302F); w(0x0008); w(0x33C0); wl(0x00FC0900); // SR
    w(0x202F); w(0x000A); w(0x23C0); wl(0x00FC0902); // PC
    w(0x4E72); w(0x2700);                   // STOP
}

struct AddressErrorFrame {
    uint32_t sp = 0;
    uint16_t sr = 0;
    uint32_t pc = 0;
    uint32_t access = 0;
    uint16_t ir = 0;
    uint16_t status = 0;
};

AddressErrorFrame run_address_error_probe(bool write, uint32_t addr,
                                          uint32_t *memory_after) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    install_address_error_frame(b);
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x46FC); w(0x2000);                   // unmask interrupts
    if (write) {
        w(0x33FC); w(0x1234); wl(addr);     // MOVE.W #$1234,(addr).L
    } else {
        w(0x3039); wl(addr);                // MOVE.W (addr).L,D0
    }
    w(0x4E72); w(0x2700);
    machine.run_frame();
    AddressErrorFrame f;
    f.sp = (static_cast<uint32_t>(b.read16(0xFC0910)) << 16) |
           b.read16(0xFC0912);
    f.sr = b.read16(0xFC0900);
    f.pc = (static_cast<uint32_t>(b.read16(0xFC0902)) << 16) |
           b.read16(0xFC0904);
    f.access = (static_cast<uint32_t>(b.read16(0xFC0906)) << 16) |
               b.read16(0xFC0908);
    f.ir = b.read16(0xFC090A);
    f.status = b.read16(0xFC090C);
    if (memory_after)
        *memory_after = (static_cast<uint32_t>(b.read16(addr & ~1u)) << 16) |
                        b.read16((addr & ~1u) + 2);
    return f;
}

// Run a program that must complete without an exception and store the word
// read from addr at $FC0900.
uint16_t run_aligned_read(uint32_t addr, uint16_t value, uint32_t store_at) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    install_address_error_frame(b);
    b.write16(addr, value);
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x46FC); w(0x2000);
    w(0x3039); wl(addr);
    w(0x33C0); wl(store_at);
    w(0x4E72); w(0x2700);
    machine.run_frame();
    return b.read16(store_at);
}

} // namespace


namespace {

uint16_t run_host_dma(uint16_t count, uint32_t* first_out = nullptr) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    for (uint32_t i = 0; i < 64; ++i)
        put16(b, 0xFC0300 + i * 2, static_cast<uint16_t>(0x1000 + i));
    for (uint32_t i = 0; i < 64; ++i)
        put16(b, 0xFC0400 + i * 2, 0xDEAD);
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x33FC); w(count); wl(0x00E90028);
    w(0x23FC); wl(0x00FC0300); wl(0x00E90020);
    w(0x23FC); wl(0x00FC0400); wl(0x00E90024);
    w(0x33FC); w(0x9800); wl(0x00E9002A);
    w(0x3039); wl(0x00F00004);
    w(0x33C0); wl(0x00FC0210);
    w(0x4E72); w(0x0000);
    machine.run_frame();
    if (first_out)
        *first_out = (static_cast<uint32_t>(b.read16(0xFC0400)) << 16) |
                     b.read16(0xFC0402);
    return b.read16(0xFC0210);
}

uint16_t run_video_dma(uint16_t count, uint32_t* first_out, uint32_t* dst_out,
                       uint32_t* src_out) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    for (uint32_t i = 0; i < 64; ++i)
        put16(b, 0xFC0300 + i * 2, static_cast<uint16_t>(0x2000 + i));
    put16(b, 0xF00010, count);
    put16(b, 0xF00012, 0x00FC);
    put16(b, 0xF00014, 0x0400);
    put16(b, 0xF00016, 1);
    put16(b, 0xF00018, 0x00FC);
    put16(b, 0xF0001A, 0x0300);
    put16(b, 0xF0001C, 1);
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x33FC); w(0x8000); wl(0x00F0001E);   // trigger sprite DMA
    w(0x3039); wl(0x00F00004);
    w(0x33C0); wl(0x00FC0210);
    w(0x4E72); w(0x0000);
    machine.run_frame();
    if (first_out)
        *first_out = (static_cast<uint32_t>(b.read16(0xFC0400)) << 16) |
                     b.read16(0xFC0402);
    if (dst_out)
        *dst_out = (static_cast<uint32_t>(b.read16(0xF00012)) << 16) |
                   b.read16(0xF00014);
    if (src_out)
        *src_out = (static_cast<uint32_t>(b.read16(0xF00018)) << 16) |
                   b.read16(0xF0001A);
    return b.read16(0xFC0210);
}

uint16_t run_nested_dma(uint32_t* video_word) {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    const uint16_t prog[8] = {3, 0x00FC, 0x0400, 1, 0x00FC, 0x0500, 1, 0x8000};
    for (int i = 0; i < 8; ++i)
        put16(b, 0xFC0300 + i * 2, prog[i]);
    for (int i = 0; i < 8; ++i)
        put16(b, 0xFC0500 + i * 2, static_cast<uint16_t>(0x3000 + i));
    uint32_t a = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x33FC); w(7); wl(0x00E90028);
    w(0x23FC); wl(0x00FC0300); wl(0x00E90020);
    w(0x23FC); wl(0x00F00010); wl(0x00E90024);
    w(0x33FC); w(0x9800); wl(0x00E9002A);
    w(0x3039); wl(0x00F00004);
    w(0x33C0); wl(0x00FC0210);
    w(0x4E72); w(0x0000);
    machine.run_frame();
    if (video_word)
        *video_word = (static_cast<uint32_t>(b.read16(0xFC0400)) << 16) |
                      b.read16(0xFC0402);
    // The host must have programmed the sprite registers, and the nested
    // video command must have advanced its own pointers.
    if (b.read16(0xF00010) != 3 || b.read16(0xF0001E) != 0x8000)
        return 0xFFFF;
    return b.read16(0xFC0210);
}

uint64_t hash_vram(Bus& b) {
    uint64_t h = 1469598103934665603ULL;
    for (uint32_t i = 0; i < 0x10000; ++i) {
        h ^= b.ppu().read_vram(i * 2);
        h *= 1099511628211ULL;
    }
    return h;
}

void run_mid_dma_serialization() {
    Machine a;
    start_machine(a, 0x00FC0100, 0x00FC0800);
    Bus& b = a.bus();
    for (uint32_t i = 0; i < 0x10000; i += 2)
        put16(b, 0xFC0000 + i, static_cast<uint16_t>(0x4000 + (i >> 1)));
    uint32_t p = 0xFC0100;
    auto w = [&](uint16_t v) { put16(b, p, v); p += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x33FC); w(23999); wl(0x00E90028);
    w(0x23FC); wl(0x00FC8000); wl(0x00E90020);
    w(0x23FC); wl(0x00F40000); wl(0x00E90024);
    w(0x33FC); w(0x9800); wl(0x00E9002A);
    w(0x4E72); w(0x0000);
    a.run_frame();
    const bool active = a.bus().dma_active();
    StateIO saved;
    a.serialize(saved);

    Machine c;
    start_machine(c, 0x00FC0100, 0x00FC0800);
    StateIO load;
    load.loading = true;
    load.buf = saved.buf;
    load.pos = 0;
    c.serialize(load);

    a.run_frame();
    c.run_frame();
    CHECK(active);
    CHECK(load.ok);
    CHECK(hash_vram(a.bus()) == hash_vram(c.bus()));
}

void test_dma_sampler_deadline() {
    for (bool before_slot : {true, false}) {
        for (bool terminate : {true, false}) {
            Machine m;
            start_machine(m, 0x00FC0100, 0x00FC0800);
            Bus& b = m.bus();
            auto& apu = b.apu();
            // A sound program enables a one-shot stream on channel 5, then
            // executes STP. The host RAM write and bus-master write exercise
            // both zero-marker transitions on either side of the slot.
            uint16_t pc = 0x5000;
            auto emit = [&](uint8_t v) { apu.host_write(pc++, v); };
            auto sta = [&](uint16_t addr, uint8_t v) {
                emit(0xA9); emit(v); emit(0x8D); emit(addr & 0xFF); emit(addr >> 8);
            };
            for (const auto& pair : {std::pair{0x65, 1}, {0x55, 1}, {0x95, 1},
                                     {0xE5, 0xFF}, {0x17, 0x15}}) {
                sta(0x0420, pair.first);
                sta(0x0422, pair.second);
            }
            sta(0x0410, 0x40);
            emit(0xDB);
            apu.host_write(0x4000, 0x80);
            apu.host_write(0xFFFC, 0);
            apu.host_write(0xFFFD, 0x50);
            b.write16(0xE9001C, 1);
            b.begin_line(0);
            b.advance_cpu_cycles(80 * 3);
            if (!terminate)
                b.write16(0xE84000, 0);
            b.advance_cpu_cycles((before_slot ? 10 : 26) * 3);
            CHECK(apu.cpu_stopped());
            const bool already_terminated = !before_slot && !terminate;
            CHECK(apu.channel_active(5) != already_terminated);
            b.write16(0xFC8000, terminate ? 0 : 0x8000);
            put32(b, 0xE90020, 0xFC8000);
            put32(b, 0xE90024, 0xE84000);
            b.write16(0xE90028, 0);
            b.write16(0xE9002A, 0x9800);
            b.advance_cpu_cycles(12);
            CHECK(!b.dma_active() && apu.host_read(0x4000) == (terminate ? 0 : 0x80));
            b.advance_cpu_cycles((before_slot ? 10 : 74) * 3);
            CHECK(((apu.irq_status() & 0x40) != 0) == already_terminated);
            b.advance_cpu_cycles(3);
            const bool expected = terminate || already_terminated;
            CHECK(((apu.irq_status() & 0x40) != 0) == expected);
            CHECK(apu.channel_active(5) != expected);
        }
    }
}

} // namespace


namespace {

void run_trace_exception() {
    Machine machine;
    start_machine(machine, 0x00FC0100, 0x00FC0800);
    Bus& b = machine.bus();
    uint32_t a = 0xFC0800;
    auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
    auto wl = [&](uint32_t v) {
        w(static_cast<uint16_t>(v >> 16));
        w(static_cast<uint16_t>(v));
    };
    w(0x202F); w(0x0002);            // MOVE.L 2(A7),D0
    w(0x23C0); wl(0x00FC0902);       // MOVE.L D0,$FC0902
    w(0x4E72); w(0x2700);            // STOP

    a = 0xFC0100;
    w(0x46FC); w(0xA000);            // MOVE.W #$A000,SR (T1 + supervisor)
    w(0x4E71);                       // NOP at $FC0104
    w(0x4E71);                       // NOP at $FC0106
    w(0x4E72); w(0x2700);            // STOP
    machine.run_frame();
    const uint32_t stacked = (static_cast<uint32_t>(b.read16(0xFC0902)) << 16) |
                             b.read16(0xFC0904);
    CHECK(stacked == 0x00FC0106);    // trace after the first NOP
}

} // namespace

static void test_pad_shared_ram() {
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    Bus b;
    b.reset();
    // Distinguish both ports, both lanes and adjacent RAM. The sound CPU is
    // stopped, so changing live input cannot publish a firmware result.
    b.write16(0xE801FE, 0xA55A);
    b.write32(0xE80200, 0x12345678);
    b.write16(0xE80204, 0x9ABC);
    b.joypad().set_button(0, JOY_START, true);
    b.joypad().set_button(1, JOY_A, true);
    b.apu().set_inputs(b.joypad());
    CHECK(b.read32(0xE80200) == 0x12345678);
    for (unsigned i = 0; i < 4; ++i) {
        CHECK(b.read8(0xE80200 + i) == 0x12 + i * 0x22);
        CHECK(b.apu().host_read(0x0200 + i) == b.read8(0xE80200 + i));
    }
    b.advance_cpu_cycles(10000);
    CHECK(b.read16(0xE80200) == 0x1234);
    CHECK(b.read16(0xE80202) == 0x5678);
    CHECK(b.read16(0xE801FE) == 0xA55A);
    CHECK(b.read16(0xE80204) == 0x9ABC);
    // Host and 6502 share the backing, not the I/O reads at $0402/$0403.
    b.apu().host_write(0x0200, 0xDE);
    b.apu().host_write(0x0203, 0xEF);
    CHECK(b.read32(0xE80200) == 0xDE3456EF);
    b.write8(0xE80201, 0xCD);
    b.write8(0xE80202, 0xAB);
    CHECK(b.apu().host_read(0x0201) == 0xCD);
    CHECK(b.apu().host_read(0x0202) == 0xAB);
    CHECK(b.read32(0xE80200) == 0xDECDABEF);
    StateIO saved;
    b.serialize(saved);
    b.write32(0xE80200, 0);
    StateIO load(saved.buf.data(), saved.buf.size());
    b.serialize(load);
    CHECK(load.ok);
    CHECK(b.read32(0xE80200) == 0xDECDABEF);
    b.reset();
    CHECK(b.read32(0xE80200) == 0);

    // ROM-independent sound firmware: wait for a host request at $0300,
    // latch both pads, clock two bytes, invert, and publish to $0200-$0203.
    // Run the real 6502 through the bus scheduler, not direct pad I/O calls.
    const uint8_t poll[] = {
        0xAD,0x00,0x03, 0xF0,0xFB,           // $1000: LDA $0300; BEQ $1000
        0xA9,0x00, 0x8D,0x00,0x03,           // clear request
        0xA9,0x03, 0x8D,0x07,0x04,           // latch high
        0xA9,0x00, 0x8D,0x07,0x04,           // latch low
        0xA0,0x00,                           // LDY #0 (publication byte)
        0xA2,0x08,                           // $1016: LDX #8
        0xA9,0x0C, 0x8D,0x07,0x04,           // $1018: clock both ports high
        0xA9,0x00, 0x8D,0x07,0x04,           // clock low
        0xCA, 0xD0,0xF3,                     // DEX; BNE $1018
        0xAD,0x02,0x04, 0x49,0xFF, 0x99,0x00,0x02, // port 1 -> $0200,Y
        0xAD,0x03,0x04, 0x49,0xFF, 0x99,0x02,0x02, // port 2 -> $0202,Y
        0xC8, 0xC0,0x02, 0xD0,0xDC,         // INY; CPY #2; BNE $1016
        0x4C,0x00,0x10,                      // JMP $1000 (wait for next poll)
    };
    for (unsigned i = 0; i < sizeof(poll); ++i)
        b.write8(0xE81000 + i, poll[i]);
    b.write8(0xE8FFFC, 0x00);
    b.write8(0xE8FFFD, 0x10);
    b.write16(0xE9001C, 0x0001);  // start the sound CPU
    b.joypad().set_button(0, JOY_A, true);
    b.joypad().set_button(0, JOY_START, true);
    b.joypad().set_button(0, JOY_R, true);
    b.joypad().set_button(1, JOY_B, true);
    b.joypad().set_button(1, JOY_UP, true);
    b.joypad().set_button(1, JOY_Y, true);
    b.apu().set_inputs(b.joypad());
    b.advance_cpu_cycles(10000);
    CHECK(b.read32(0xE80200) == 0);  // running CPU, but no poll requested
    b.write8(0xE80300, 1);
    b.advance_cpu_cycles(10000);
    CHECK(b.read32(0xE80200) == 0xA0104840);
    b.joypad().reset();
    b.joypad().set_button(0, JOY_DOWN, true);
    b.joypad().set_button(1, JOY_SELECT, true);
    b.joypad().set_button(1, JOY_X, true);
    b.joypad().set_button(1, JOY_L, true);
    b.apu().set_inputs(b.joypad());
    b.advance_cpu_cycles(10000);
    CHECK(b.read32(0xE80200) == 0xA0104840);  // stale until firmware polls again
    b.write8(0xE80300, 1);
    b.advance_cpu_cycles(10000);
    CHECK(b.read32(0xE80200) == 0x040010A0);
}

static void test_retail_cart_validation() {
    using funacan::CartDataPolicy;
    constexpr size_t main_size = 0x200000;
    constexpr size_t data_size = 0x080000;
    // Synthetic zero-filled chips with CRC fixups to exercise the Sango
    // descriptor, not retail ROM bytes. The stack vector selects native order.
    std::vector<uint8_t> image(main_size + data_size);
    image[1] = 0xFC;
    image[2] = 0x10;
    const uint8_t main_fixup[] = {0x37, 0x30, 0xDE, 0xF7};
    const uint8_t data_fixup[] = {0xF0, 0xCA, 0xE9, 0x61};
    std::memcpy(image.data() + main_size - sizeof(main_fixup), main_fixup, sizeof(main_fixup));
    image[main_size] = 0x12;
    image[main_size + 1] = 0x34;
    image[main_size + 2] = 0xAB;
    image[main_size + 3] = 0xCD;
    std::memcpy(image.data() + image.size() - sizeof(data_fixup), data_fixup, sizeof(data_fixup));

    static Bus bus;
    std::string error, warning;
    CHECK(bus.set_cartridge(image, &error, {}, CartDataPolicy::Verify, &warning));
    CHECK(warning.empty());
    CHECK(bus.save_ram_size() == 0);
    CHECK(bus.read16(0x200000) == 0x1234);
    CHECK(bus.read16(0x280000) == 0x1234);
    bus.write16(0xEC0000, 0x1234);
    bus.write8(0xEC0000, 0x99);
    bus.write8(0xECFFFF, 0x56);
    bus.reset();
    CHECK(bus.read8(0xEC0001) == 0x34);
    CHECK(bus.read16(0xEC0000) == 0xFF34);
    CHECK(bus.read16(0xECFFFE) == 0xFF56);

    const auto retail = bus.cart_fingerprint();
    auto split = image;
    split.resize(main_size);
    CHECK(!bus.set_cartridge(std::move(split), &error, {}, CartDataPolicy::AllowUnverifiedCombined));
    CHECK(error.find("matching data ROM") != std::string::npos);

    image[main_size] = 0x42;
    CHECK(!bus.set_cartridge(image, &error, {}, CartDataPolicy::Verify, &warning));
    CHECK(error.find("combined cartridge data ROM does not match") != std::string::npos);
    CHECK(warning.empty());
    CHECK(bus.cart_fingerprint() == retail);
    CHECK(bus.read16(0xEC0000) == 0xFF34);
    CHECK(bus.read16(0x200000) == 0x1234);

    CHECK(bus.set_cartridge(std::move(image), &error, {}, CartDataPolicy::AllowUnverifiedCombined, &warning));
    CHECK(warning.find("unverified combined") != std::string::npos);
    CHECK(!bus.matches_cart_fingerprint(retail));
    CHECK(bus.save_ram_size() == 0x8000);
    CHECK(bus.read16(0x200000) == 0x4234);
    CHECK(bus.read16(0xEC0000) == 0xFFFF);
}

int main(int argc, char** argv) {
    if (argc == 2) {
        if (std::strcmp(argv[1], "odd-dma") == 0)
            test_odd_dma();
        else if (std::strcmp(argv[1], "stop-fault") == 0)
            test_irq_double_fault(true);
        else if (std::strcmp(argv[1], "entry-fault") == 0)
            test_irq_double_fault(false);
        else if (std::strcmp(argv[1], "odd-error-vector") == 0)
            test_odd_address_error_vector();
        else if (std::strcmp(argv[1], "state-invariants") == 0)
            test_bus_state_invariants();
        else if (std::strcmp(argv[1], "pad-ram") == 0)
            test_pad_shared_ram();
        else if (std::strcmp(argv[1], "frame-boundary") == 0) {
            test_frame_boundary_cpu();
            test_frame_boundary_dma();
            test_frame_boundary_roz();
            test_frame_boundary_inactive_columns();
            test_frame_boundary_sprite_mask();
        } else
            return 2;
        return failures ? 1 : 0;
    }
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    test_pad_shared_ram();
    test_retail_cart_validation();
    test_palette_window();

    static Bus bus;
    std::string error;
    CHECK(bus.set_cartridge(make_image(false), &error));
    bus.write16(0xE9001C, 0x0002);   // low overlay off: $000000 becomes cartridge
    CHECK(bus.read16(0) == 0x00FC);
    CHECK(bus.read32(4) == 0x00000400);
    CHECK(!bus.cart_word_swapped());

    std::vector<uint8_t> sw = make_image(true);
    static Bus bus2;
    CHECK(bus2.set_cartridge(sw, &error));
    bus2.write16(0xE9001C, 0x0002);
    CHECK(bus2.cart_word_swapped());
    CHECK(bus2.read16(0) == 0x00FC);
    CHECK(bus2.read32(4) == 0x00000400);

    // Battery SRAM is wired to the low byte lane of $EC0000-$ECFFFF.
    static Bus bus3;
    CHECK(bus3.save_ram_size() == 0);
    CHECK(bus3.read16(0xEC0000) == 0xFFFF);
    CHECK(bus3.read16(0xEB0D00) == 0xFFFF);
    CHECK(bus3.set_cartridge(make_image(false), &error));
    CHECK(bus3.save_ram_size() == 0x8000);
    bus3.write16(0xEC0000, 0x1234);
    CHECK(bus3.sram()[0] == 0x34);
    CHECK(bus3.read16(0xEC0000) == 0xFF34);
    CHECK(bus3.read8(0xEC0001) == 0x34);
    CHECK(bus3.read8(0xEC0000) == 0xFF);
    bus3.write8(0xEC0000, 0x56);
    bus3.write8(0xECFFFF, 0x78);
    bus3.write8(0xED0001, 0x9A);
    CHECK(bus3.read16(0xEC0000) == 0xFF34);
    CHECK(bus3.read16(0xECFFFE) == 0xFF78);
    CHECK(bus3.read16(0xEBFFFE) == 0xFFFF);
    CHECK(bus3.read16(0xED0000) == 0xFFFF);
    bus3.reset();
    CHECK(bus3.sram()[0] == 0x34);

    // UM6650 key readback.
    std::vector<uint8_t> boot(0x1000, 0xFF);
    std::vector<uint8_t> s1(0x2000, 0), s2(0x2000, 0);
    std::vector<uint8_t> key = {0x55, 0x4D, 0x43, 0x20, 0x31, 0x39, 0x39, 0x34,
                                0x20, 0x28, 0x43, 0x29, 0x90, 0x70, 0x65, 0x9B};
    bus3.set_bios(boot, s1, s2, key);
    bus3.write8(0xEB0D03, 0x20);
    CHECK(bus3.read8(0xEB0D01) == 0x55);
    CHECK(bus3.read16(0xEB0D00) == 0xFF55);
    bus3.write16(0xEB0D00, 0x1234);   // key is read-only
    bus3.write8(0xEB0D02, 0x40);      // wrong byte lane
    CHECK(bus3.read16(0xEB0D00) == 0xFF55);
    bus3.write16(0xEB0D02, 0xFFC0);   // lower seven index bits
    bus3.write16(0xEB0D00, 0x125A);
    bus3.write8(0xEB0D00, 0xFF);
    bus3.reset();
    CHECK(bus3.read16(0xEB0D02) == 0xFF40);
    CHECK(bus3.read16(0xEB0D00) == 0xFF5A);
    StateIO saved_cart;
    bus3.serialize(saved_cart);
    bus3.write16(0xEB0D00, 0x0000);
    bus3.write16(0xEB0D02, 0x0041);
    bus3.write16(0xEC0000, 0xFFFF);
    StateIO restore_cart(saved_cart.buf.data(), saved_cart.buf.size());
    bus3.serialize(restore_cart);
    CHECK(restore_cart.ok);
    CHECK(bus3.read16(0xEB0D02) == 0xFF40);
    CHECK(bus3.read16(0xEB0D00) == 0xFF5A);
    StateIO resaved_cart;
    bus3.serialize(resaved_cart);
    CHECK(resaved_cart.buf == saved_cart.buf);

    const auto old_cart = bus3.cart_fingerprint();
    CHECK(!bus3.set_cartridge(std::vector<uint8_t>(0x101), &error));
    CHECK(!bus3.set_cartridge(std::vector<uint8_t>(0x400002), &error));
    CHECK(bus3.cart_fingerprint() == old_cart);
    CHECK(bus3.read16(0xEC0000) == 0xFF34);
    auto other = make_image(false);
    other[0x400] = 0x34;
    other.back() = 0x12;
    CHECK(bus3.set_cartridge(std::move(other), &error));
    CHECK(bus3.cart_fingerprint() != old_cart);
    CHECK(bus3.read16(0xEC0000) == 0xFFFF);
    CHECK(bus3.read16(0xEB0D02) == 0xFF7F);
    bus3.write8(0xEB0D03, 0x40);
    CHECK(bus3.read16(0xEB0D00) == 0xFF00);
    bus3.write16(0xE9001C, 0x0003);
    CHECK(bus3.read8(0x0400) == 0x34);
    CHECK(bus3.read8(0x80400) == 0x34);
    CHECK(bus3.read8(0x1FFFFF) == 0x12);
    CHECK(bus3.read32(0x1FFFFE) == 0xFF12FFFF);
    CHECK(bus3.read16(0x3FFFFE) == 0xFFFF);

    // The first MOVE.W takes 16 clocks; the next samples H 12 clocks
    // into its own 16-clock execution. A sound word adds six elapsed
    // clocks (three dots) to that result, not to both the bus and CPU.
    CHECK(read_h_after(0x00FC0200) == 14);
    CHECK(read_h_after(0x00E80300) == 17);
    CHECK(read_h_after(0x00E80200) == 17);
    test_free_counter_operand_deadline();
    test_free_counter_readback();
    test_beam_clock_phases();
    test_scanline_transactions();
    test_frame_boundary_cpu();
    test_frame_boundary_dma();
    test_frame_boundary_roz();
    test_frame_boundary_inactive_columns();
    test_frame_boundary_sprite_mask();

    // A stop wake-up test needs a pending source that fires while the CPU is
    // stopped.  Preload the FRC so it expires four clocks into the first NOP
    // at $FC0100: the interrupt is recognised at that instruction boundary,
    // so the stacked return PC is the second NOP ($FC0102), not $FC0104.
    {
        static Machine machine;
        start_machine(machine, 0x00FC0100, 0x00FC0800);
        Bus& b = machine.bus();
        m68k_set_reg(M68K_REG_SR, 0x2000);      // unmask level 3
        uint32_t a = 0xFC0100;
        auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
        auto wl = [&](uint32_t v) {
            w(static_cast<uint16_t>(v >> 16));
            w(static_cast<uint16_t>(v));
        };
        for (int i = 0; i < 300; ++i)
            w(0x4E71);
        w(0x4E72); w(0x2700);
        a = 0xFC0800;
        w(0x202F); w(0x0002);                   // MOVE.L 2(A7),D0
        w(0x23C0); wl(0x00FC0900);              // stacked return PC
        w(0x4E72); w(0x2700);

        b.write16(0x00E90016, 0x0000);          // FRC reload = 0
        b.write16(0x00E90014, 0xA201);          // mode 1, 1024-clock units
        b.advance_cpu_cycles(1020);             // expiry after the first NOP
        machine.run_frame();
        const uint32_t stacked = (static_cast<uint32_t>(b.read16(0xFC0900)) << 16) |
                                 b.read16(0xFC0902);
        CHECK(stacked == 0x00FC0102);
    }
    // A STOP must end at the FRC event, not at the following scanline.  The
    // timer is preloaded to expire 500 clocks into line 0, well before the
    // boundary; the handler must therefore observe V=0, not V=1.
    {
        static Machine machine;
        start_machine(machine, 0x00FC0100, 0x00FC0800);
        Bus& b = machine.bus();
        m68k_set_reg(M68K_REG_SR, 0x2000);
        uint32_t a = 0xFC0100;
        auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
        auto wl = [&](uint32_t v) {
            w(static_cast<uint16_t>(v >> 16));
            w(static_cast<uint16_t>(v));
        };
        w(0x4E72); w(0x2000);                   // STOP, interrupts enabled
        a = 0xFC0800;
        w(0x3039); wl(0x00F00002);              // V when the handler starts
        w(0x33C0); wl(0x00FC0900);
        w(0x3039); wl(0x00F00004);              // H
        w(0x33C0); wl(0x00FC0902);
        w(0x202F); w(0x0002);                   // stacked PC
        w(0x23C0); wl(0x00FC0904);
        w(0x4E72); w(0x2700);

        b.write16(0x00E90016, 0x0000);
        b.write16(0x00E90014, 0xA201);
        b.advance_cpu_cycles(500);
        machine.run_frame();
        const uint16_t v = b.read16(0xFC0900);
        const uint16_t h = b.read16(0xFC0902);
        const uint32_t stacked = (static_cast<uint32_t>(b.read16(0xFC0904)) << 16) |
                                 b.read16(0xFC0906);
        CHECK(v == 0);
        CHECK(h >= 250 && h < 342);
        CHECK(stacked == 0x00FC0104);
    }

    // HALT/double-fault is reset-only; an interrupt must not fake a wake.
    {
        Machine machine;
        start_machine(machine, 0x00FC0100, 0x00FC0800);
        Bus& b = machine.bus();
        m68k_set_reg(M68K_REG_SR, 0x2000);
        uint32_t a = 0xFC0100;
        auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
        for (int i = 0; i < 32; ++i)
            w(0x4E71);
        w(0x4E72); w(0x2700);
        b.write16(0x00E90016, 0x0000);
        b.write16(0x00E90014, 0xA201);
        const unsigned before = m68k_get_reg(nullptr, M68K_REG_PC);
        m68k_pulse_halt();
        machine.run_frame();
        CHECK(m68k_get_reg(nullptr, M68K_REG_PC) == before);
        CHECK(m68k_is_halted());
        m68k_pulse_reset();
        CHECK(!m68k_is_halted());
    }

    // An FRC started at reset expires exactly 256 NOPs later, at the
    // instruction boundary before NOP 256.
    {
        static Machine machine;
        start_machine(machine, 0x00FC0100, 0x00FC0800);
        Bus& b = machine.bus();
        m68k_set_reg(M68K_REG_SR, 0x2000);
        uint32_t a = 0xFC0100;
        auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
        auto wl = [&](uint32_t v) {
            w(static_cast<uint16_t>(v >> 16));
            w(static_cast<uint16_t>(v));
        };
        for (int i = 0; i < 300; ++i)
            w(0x4E71);
        w(0x4E72); w(0x2700);
        a = 0xFC0800;
        w(0x202F); w(0x0002);
        w(0x23C0); wl(0x00FC0900);
        w(0x4E72); w(0x2700);

        b.write16(0x00E90016, 0x0000);
        b.write16(0x00E90014, 0xA201);
        machine.run_frame();
        const uint32_t stacked = (static_cast<uint32_t>(b.read16(0xFC0900)) << 16) |
                                 b.read16(0xFC0902);
        CHECK(stacked == 0x00FC0300);
    }

    // H/V and line events cross the 684-clock boundary as continuous
    // machine time rather than appearing only at the next begin_line().
    {
        Bus b;
        b.reset();
        b.begin_line(10);
        b.advance_cpu_cycles(680);
        CHECK(b.current_line() == 10);
        CHECK(b.ppu().vpos() == 10);
        CHECK(b.read16(0x00F00004) == 340);
        b.advance_cpu_cycles(8);
        CHECK(b.current_line() == 11);
        CHECK(b.ppu().vpos() == 11);
        CHECK(b.line_cpu_cycles() == 4);
        CHECK(b.read16(0x00F00004) == 2);
    }
    {
        // A multi-line advance must use a full 684-clock line after the
        // first crossing, not repeat the initial partial phase.
        Bus b;
        b.reset();
        b.begin_line(260);
        b.advance_cpu_cycles(600);
        b.advance_cpu_cycles(1500);
        CHECK(b.current_line() == 1);
        CHECK(b.line_cpu_cycles() == 48);
        CHECK(b.ppu().vpos() == 1);
    }
    {
        // Line 11's level-4 latch is raised at the boundary itself.
        Bus b;
        b.reset();
        b.write16(0x00E90010, 0x0010);
        b.begin_line(10);
        b.take_irq_change();
        b.ack_irq(4);
        b.take_irq_change();
        b.advance_cpu_cycles(680);
        CHECK(!b.take_irq_change());
        b.advance_cpu_cycles(8);
        CHECK(b.current_line() == 11);
        CHECK(b.take_irq_change());
    }

    // DMA occupancy: a host word costs one four-clock read and one
    // four-clock write after the four-clock grant; a sprite unit costs one
    // four-clock slot.  The CPU is halted for the whole burst.
    {
        uint32_t first = 0;
        const uint16_t h1 = run_host_dma(0, &first);
        const uint16_t h4 = run_host_dma(3, &first);
        const uint16_t h16 = run_host_dma(15, &first);
        CHECK(first == 0x10001001u);
        CHECK(h4 - h1 == 12);       // 3 extra words * 8 clocks / 2 dots
        CHECK(h16 - h4 == 48);      // 12 extra words * 8 clocks / 2 dots
    }
    {
        uint32_t first = 0, dst = 0, src = 0;
        const uint16_t h1 = run_video_dma(0, nullptr, nullptr, nullptr);
        const uint16_t h4 = run_video_dma(3, &first, &dst, &src);
        const uint16_t h16 = run_video_dma(15, nullptr, nullptr, nullptr);
        CHECK(first == 0x20002001u);
        CHECK(dst == 0x00FC0408u);
        CHECK(src == 0x00FC0308u);
        CHECK(h4 - h1 == 6);        // 3 extra units * 4 clocks / 2 dots
        CHECK(h16 - h4 == 24);      // 12 extra units * 4 clocks / 2 dots
    }
    {
        uint32_t video = 0;
        const uint16_t h = run_nested_dma(&video);
        CHECK(video == 0x30003001u); // the nested command copied the stream
        CHECK(h != 0xFFFF);         // host register programming succeeded
    }
    {
        // A sprite command queued during a host burst suspends the host, runs
    // under the same grant, and resumes the host with a source read rather
    // than charging a second four-clock bus request.  One host unit costs
    // 4 (grant) + 4 (read) + 4 (write); the nested sprite unit costs 4
    // (re-request) + 4 (unit), then the host resumes in 4 + 4.
    {
        Bus b;
        b.reset();
        for (uint32_t i = 0; i < 8; ++i)
            put16(b, 0xFC0300 + i * 2, static_cast<uint16_t>(0x1000 + i));
        put16(b, 0xFC0600, 0x7777);
        put16(b, 0xE90028, 3);                // count + 1 = 4 host words
        put32(b, 0xE90020, 0x00FC0300);
        put32(b, 0xE90024, 0x00FC0400);
        put16(b, 0xE9002A, 0x9800);           // start host transfer
        b.advance_cpu_cycles(12);             // grant + first read + write
        CHECK(b.read16(0xFC0400) == 0x1000);
        CHECK(b.dma_active());

        put16(b, 0xF00010, 0);                // one sprite unit
        put16(b, 0xF00012, 0x00FC);
        put16(b, 0xF00014, 0x0500);
        put16(b, 0xF00016, 1);
        put16(b, 0xF00018, 0x00FC);
        put16(b, 0xF0001A, 0x0600);
        put16(b, 0xF0001C, 1);
        put16(b, 0xF0001E, 0x8000);           // queue during host burst
        b.advance_cpu_cycles(20);             // nested grant+unit, host read+write
        CHECK(b.read16(0xFC0500) == 0x7777);
        CHECK(b.read16(0xFC0402) == 0x1001);
    }
    // A trigger while a sprite command is already running is queued and
    // takes the latest register image after the first command closes.
    {
        Bus b;
        b.reset();
        put16(b, 0xFC0600, 0x1111);
        put16(b, 0xFC0602, 0x2222);
        put16(b, 0xFC0700, 0x3333);
        put16(b, 0xFC0702, 0x4444);
        auto video = [&](uint16_t count, uint32_t dst, uint32_t src) {
            put16(b, 0xF00010, count);
            put16(b, 0xF00012, static_cast<uint16_t>(dst >> 16));
            put16(b, 0xF00014, static_cast<uint16_t>(dst));
            put16(b, 0xF00016, 1);
            put16(b, 0xF00018, static_cast<uint16_t>(src >> 16));
            put16(b, 0xF0001A, static_cast<uint16_t>(src));
            put16(b, 0xF0001C, 1);
            put16(b, 0xF0001E, 0x8000);
        };
        video(1, 0x00FC0600, 0x00FC0600);     // identity copy, two units
        b.advance_cpu_cycles(4);              // grant elapsed, video active
        video(1, 0x00FC0700, 0x00FC0700);     // queued while first runs
        b.advance_cpu_cycles(40);
        CHECK(b.read16(0xFC0600) == 0x1111);
        CHECK(b.read16(0xFC0602) == 0x2222);
        CHECK(b.read16(0xFC0700) == 0x3333);
        CHECK(b.read16(0xFC0702) == 0x4444);
    }

    // A 512-word host burst spans six scanlines; the CPU must resume only
        // after the last destination write.
        static Machine machine;
        start_machine(machine, 0x00FC0100, 0x00FC0800);
        Bus& b = machine.bus();
        for (int i = 0; i < 512; ++i)
            put16(b, 0xFC0300 + i * 2, static_cast<uint16_t>(0x4000 + i));
        uint32_t a = 0xFC0100;
        auto w = [&](uint16_t v) { put16(b, a, v); a += 2; };
        auto wl = [&](uint32_t v) {
            w(static_cast<uint16_t>(v >> 16));
            w(static_cast<uint16_t>(v));
        };
        w(0x33FC); w(511); wl(0x00E90028);
        w(0x23FC); wl(0x00FC0300); wl(0x00E90020);
        w(0x23FC); wl(0x00FC4000); wl(0x00E90024);
        w(0x33FC); w(0x9800); wl(0x00E9002A);
        w(0x3039); wl(0x00F00002); w(0x33C0); wl(0x00FC0210);
        w(0x3039); wl(0x00F00004); w(0x33C0); wl(0x00FC0212);
        w(0x4E72); w(0x0000);
        machine.run_frame();
        CHECK(b.read16(0xFC0210) == 6);       // vpos after the burst
        // 96 clocks of setup + 4100 DMA + 32 (read/store V) + 12
        // (operand transfer for H). H256 divides line clocks by two.
        CHECK(b.read16(0xFC0212) == (96 + 4100 + 32 + 12 - 6 * 684) / 2);
        CHECK(b.read16(0xFC4000) == 0x4000);
        CHECK(b.read16(0xFC4000 + 511 * 2) == 0x41FF);
    }
    run_mid_dma_serialization();
    test_dma_sampler_deadline();
    test_odd_dma();
    test_logical_sound_window();
    test_irq_double_fault(true);
    test_irq_double_fault(false);
    test_odd_address_error_vector();
    test_bus_state_invariants();
    run_trace_exception();

    // 68000 address errors: the original seven-word bus/address-error frame must contain the next PC,
    // the odd access address, the instruction register and the read/write
    // status, and an odd write must not reach the bus.
    {
        uint32_t memory_after = 0;
        const AddressErrorFrame f =
            run_address_error_probe(false, 0x00FC0201, &memory_after);
        CHECK(f.sp == 0x00FC0FF2);          // 14-byte frame from $FC1000
        CHECK(f.sr == 0x2000);
        CHECK(f.pc == 0x00FC010A);          // next instruction
        CHECK(f.access == 0x00FC0201);
        CHECK(f.ir == 0x3039);
        CHECK((f.status & 0x0010) != 0);    // read
        CHECK((f.status & 0x0007) == 5);    // supervisor data space
    }
    {
        uint32_t memory_after = 0xDEAD;
        const AddressErrorFrame f =
            run_address_error_probe(true, 0x00FC0203, &memory_after);
        CHECK(f.pc == 0x00FC010C);          // MOVE.W #imm,(abs).L is longer
        CHECK(f.access == 0x00FC0203);
        CHECK(f.ir == 0x33FC);
        CHECK((f.status & 0x0010) == 0);    // write
        CHECK(memory_after == 0u); // odd access did not reach the bus
    }
    // Aligned and mirrored-boundary words are not address errors.
    CHECK(run_aligned_read(0x00FC0200, 0x1234, 0x00FC0900) == 0x1234);
    CHECK(run_aligned_read(0x00FCFFFE, 0xABCD, 0x00FC0900) == 0xABCD);
    CHECK(run_aligned_read(0x001FFFFE, 0x55AA, 0x00FC0900) == 0xFFFF);

    if (failures) {
        std::fprintf(stderr, "%d bus test(s) failed\n", failures);
        return 1;
    }
    std::printf("bus tests passed (%d checks)\n", checks);
    return 0;
}
