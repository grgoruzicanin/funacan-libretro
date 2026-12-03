// funacan component tests.  These do not need a BIOS or a cartridge.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "crc32.h"
#include "joypad.h"
#include "libretro/input_map.h"
#include "sound/apu.h"
#include "sound/m6502.h"
#include "video/ppu.h"

using namespace funacan;

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    ++checks; \
    if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } \
} while (0)

static void test_crc() {
    const uint8_t abc[] = {'a', 'b', 'c'};
    CHECK(crc32(abc, sizeof(abc)) == 0x352441C2u);
    CHECK(crc32(nullptr, 0) == 0x00000000u);
}

static void test_joypad_bits() {
    Joypad pad;
    pad.set_button(0, JOY_A, true);
    CHECK(pad.raw_buttons(0) == JOY_A);
    CHECK((pad.parallel_state(0) & (1u << 15)) == 0);       // A is bit 15, active low
    pad.set_button(0, JOY_A, false);
    pad.set_button(0, JOY_START, true);
    CHECK((pad.parallel_state(0) & (1u << 13)) == 0);       // Start is bit 13
    pad.set_button(1, JOY_B, true);
    CHECK((pad.parallel_state(1) & (1u << 14)) == 0);       // B is bit 14
    CHECK((pad.parallel_state(0) & 0x000F) == 0x000F);      // unused bits read high
}

// Runs a tiny program on the sound CPU.  The program latches both pads,
// clocks eight bits from each, and stores the two result bytes at $0200/$0201.
static void test_pad_serial() {
    APU apu;
    apu.reset({});
    const uint8_t prog[] = {
        0xA9, 0x03,             // LDA #$03
        0x8D, 0x07, 0x04,       // STA $0407 (latch)
        0xA9, 0x00,             // LDA #$00
        0x8D, 0x07, 0x04,       // STA $0407
        0xA2, 0x08,             // LDX #8
        0xA9, 0x0C,             // loop: LDA #$0C (clock both pads)
        0x8D, 0x07, 0x04,       // STA $0407
        0xA9, 0x00,             // LDA #$00
        0x8D, 0x07, 0x04,       // STA $0407
        0xCA,                   // DEX
        0xD0, 0xF3,             // BNE loop
        0xAD, 0x02, 0x04,       // LDA $0402
        0x8D, 0x00, 0x02,       // STA $0200
        0xAD, 0x03, 0x04,       // LDA $0403
        0x8D, 0x01, 0x02,       // STA $0201
        0xDB                    // STP
    };
    for (size_t i = 0; i < sizeof(prog); ++i)
        apu.host_write(static_cast<uint16_t>(i), prog[i]);
    apu.host_write(0xFFFC, 0x00);
    apu.host_write(0xFFFD, 0x00);

    Joypad pads;
    pads.set_button(0, JOY_START, true);
    pads.set_button(1, JOY_A, true);
    pads.set_button(1, JOY_B, true);
    apu.set_inputs(pads);
    apu.set_cpu_running(true);
    apu.advance_cpu_clocks(20000);

    // First byte: A B Start Select Up Down Left Right, active low.
    CHECK(apu.host_read(0x0200) == 0xDF);
    // Second byte: A and B pressed -> bits 15 and 14 low, rest high.
    CHECK(apu.host_read(0x0201) == 0x3F);
}

// Exhaustive logical stream coverage. Register-edge/reset/overclock checks
// below pin the retained compatibility model; they are NOT measurements of
// the ASIC pins or of an unplugged controller.
static void test_pad_streams() {
    constexpr JoypadButton order[] = {
        JOY_A, JOY_B, JOY_START, JOY_SELECT, JOY_UP, JOY_DOWN,
        JOY_LEFT, JOY_RIGHT, JOY_X, JOY_Y, JOY_L, JOY_R
    };
    APU apu;
    for (unsigned mask = 0; mask < 4096; ++mask) {
        apu.reset({});
        Joypad pads;
        const unsigned masks[] = {mask, mask ^ 0xFFF};
        for (int p = 0; p < 2; ++p)
            for (unsigned i = 0; i < 12; ++i)
                pads.set_button(p, order[i], (masks[p] & (1u << i)) != 0);
        apu.set_inputs(pads);
        auto write = [&](uint8_t v) { apu.debug_cpu_write(0x0407, v); };
        auto read = [&](int p) { return apu.debug_cpu_read(0x0402 + p); };
        write(3); write(0);
        // Changing frontend input after latch must not change this stream.
        Joypad released;
        apu.set_inputs(released);
        uint8_t expected[2] = {};
        for (unsigned i = 0; i < 24; ++i) {
            const uint8_t before0 = read(0), before1 = read(1);
            write(0);                    // no edge
            write(0x0C); write(0x0C);     // rising/held do not sample
            CHECK(read(0) == before0 && read(1) == before1);
            write(8);                    // only port 0 falls
            for (int p = 0; p < 2; ++p) {
                const unsigned bit = i < 12 ? !(masks[p] & (1u << i)) : i < 16;
                expected[p] = static_cast<uint8_t>((expected[p] << 1) | bit);
            }
            CHECK(read(0) == expected[0] && read(1) == before1);
            write(0);
            CHECK(read(1) == expected[1]);
            CHECK(read(0) == expected[0]); // reads do not clock either port
            if (i == 4) {
                StateIO saved;
                apu.serialize(saved);
                write(0x0C); write(0);
                StateIO load(saved.buf.data(), saved.buf.size());
                apu.serialize(load);
                StateIO again;
                apu.serialize(again);
                CHECK(load.ok && saved.buf == again.buf);
            }
        }
        write(3); write(0);               // relatch released pads
        write(0x0C); write(0);
        CHECK(read(0) == 1 && read(1) == 1);
        write(0x30); write(0);            // retained initialization clear
        CHECK(read(0) == 0 && read(1) == 0);
        write(0xC0); write(0);            // unused control bits
        CHECK(read(0) == 0 && read(1) == 0);
    }
}

// Advancing the APU by one large block must produce exactly the same state
// and audio as advancing the same number of clocks in small steps.  This
// covers both the running sound CPU and the batched stopped-CPU path.
static void test_apu_clock_equivalence() {
    std::vector<uint8_t> prog;
    auto reg = [&](uint8_t r, uint8_t v) {
        const uint8_t bytes[] = {0xA9, r, 0x8D, 0x20, 0x04,
                                 0xA9, v, 0x8D, 0x22, 0x04};
        prog.insert(prog.end(), bytes, bytes + sizeof(bytes));
    };
    reg(0x20, 0x40);      // pitch low, channel 0
    reg(0x30, 0x01);      // pitch high, channel 0
    reg(0x60, 0x01);      // start high, channel 0
    reg(0x70, 0x00);      // start low: $0100 << 6 = $4000
    reg(0x50, 0x00);      // length, looping
    reg(0x90, 0x00);      // no DMA
    reg(0xE0, 0xFF);      // volume, channel 0
    reg(0x17, 0x10);      // key on channel 0
    reg(0x11, 0x00);      // timer low
    reg(0x12, 0xFF);      // timer high
    reg(0x14, 0x40);      // timer on
    // Enable the timer interrupt through $0410.
    const uint8_t irq_enable[] = {0xA9, 0x80, 0x8D, 0x10, 0x04};
    prog.insert(prog.end(), irq_enable, irq_enable + sizeof(irq_enable));
    prog.push_back(0x58); // CLI
    const size_t loop = prog.size();
    const uint8_t body[] = {0xAD, 0x02, 0x04,       // LDA $0402
                            0xEE, 0x00, 0x03,       // INC $0300
                            0x4C, static_cast<uint8_t>(loop),
                            static_cast<uint8_t>(loop >> 8)};
    prog.insert(prog.end(), body, body + sizeof(body));

    // Timer IRQ handler: acknowledge the sampler timer, then return.
    const uint8_t irq_handler[] = {
        0xA9, 0x14, 0x8D, 0x20, 0x04, // LDA #$14; STA $0420
        0xAD, 0x22, 0x04,             // LDA $0422 (ack timer)
        0xEE, 0x02, 0x03,             // INC $0302 (IRQ count)
        0x40                          // RTI
    };

    auto init = [&](APU& apu) {
        apu.reset({});
        for (size_t i = 0; i < prog.size(); ++i)
            apu.host_write(static_cast<uint16_t>(i), prog[i]);
        for (size_t i = 0; i < sizeof(irq_handler); ++i)
            apu.host_write(static_cast<uint16_t>(0x0200 + i), irq_handler[i]);
        for (int i = 0; i < 256; ++i)
            apu.host_write(static_cast<uint16_t>(0x4000 + i),
                           static_cast<uint8_t>(i * 37));
        apu.host_write(0xFFFC, 0x00);
        apu.host_write(0xFFFD, 0x00);
        apu.host_write(0xFFFE, 0x00);
        apu.host_write(0xFFFF, 0x02);
        apu.set_cpu_running(true);
    };

    APU a, b;
    init(a);
    init(b);
    // Let both reach the timer/sampler program loop in the same state.
    a.advance_cpu_clocks(20000);
    b.advance_cpu_clocks(20000);

    // Running sound CPU: one large advance versus one-clock advances.
    for (int i = 0; i < 200000; ++i)
        a.advance_cpu_clocks(1);
    b.advance_cpu_clocks(200000);
    CHECK(a.sound_clock_count() == b.sound_clock_count());
    CHECK(a.host_read(0x0302) > 0);
    CHECK(b.host_read(0x0302) > 0);
    CHECK(!a.audio().empty());
    CHECK(std::any_of(a.audio().begin(), a.audio().end(),
                      [](int16_t sample) { return sample != 0; }));
    CHECK(a.audio() == b.audio());
    {
        StateIO sa, sb;
        a.serialize(sa);
        b.serialize(sb);
        CHECK(sa.buf == sb.buf);
    }

    // Stopped sound CPU: the new batch path must match the per-clock path.
    a.set_cpu_running(false);
    b.set_cpu_running(false);
    a.clear_audio();
    b.clear_audio();
    for (int i = 0; i < 120000; ++i)
        a.advance_cpu_clocks(1);
    b.advance_cpu_clocks(120000);
    CHECK(a.sound_clock_count() == b.sound_clock_count());
    CHECK(!a.audio().empty());
    CHECK(std::any_of(a.audio().begin(), a.audio().end(),
                      [](int16_t sample) { return sample != 0; }));
    CHECK(a.audio() == b.audio());
    {
        StateIO sa, sb;
        a.serialize(sa);
        b.serialize(sb);
        CHECK(sa.buf == sb.buf);
    }
}



static void configure_test_channel(APU& apu, int c, uint16_t start,
                                   uint8_t length_reg, uint8_t dma, uint8_t vol) {
    apu.debug_sampler_write(static_cast<uint8_t>(0x20 + c), 0x00);
    apu.debug_sampler_write(static_cast<uint8_t>(0x30 + c), 0x00);
    apu.debug_sampler_write(static_cast<uint8_t>(0x60 + c),
                            static_cast<uint8_t>(start >> 8));
    apu.debug_sampler_write(static_cast<uint8_t>(0x70 + c),
                            static_cast<uint8_t>(start));
    apu.debug_sampler_write(static_cast<uint8_t>(0x50 + c), length_reg);
    apu.debug_sampler_write(static_cast<uint8_t>(0x90 + c), dma);
    apu.debug_sampler_write(static_cast<uint8_t>(0xE0 + c), vol);
    apu.debug_sampler_write(0x17, static_cast<uint8_t>(0x10 | c));
}

// Compatibility regression, not a specification of the physical decoder.
static void test_apu_logical_sound_views() {
    std::vector<uint8_t> image(0x4001, 0);
    image[0x0400] = 0x90;
    image[0x3FFF] = 0x3F;
    image[0x4000] = 0x40;
    APU apu;
    apu.reset(image);
    CHECK(apu.host_read(0x3FFF) == 0x3F);
    CHECK(apu.host_read(0x4000) == 0);
    CHECK(apu.host_read(0x0400) == 0x90);
    CHECK(apu.debug_cpu_read(0x0400) == 0); // I/O view, not preloaded bytes
    apu.debug_cpu_write(0x0400, 0x12);
    apu.debug_cpu_write(0x8400, 0xA0);     // does not alias I/O or low backing
    CHECK(apu.host_read(0x8400) == 0xA0);
    CHECK(apu.host_read(0x0400) == 0x90);
    CHECK(apu.debug_cpu_read(0x0400) == 0x12);

    configure_test_channel(apu, 0, 0x0400 >> 6, 1, 0, 0xF0);
    configure_test_channel(apu, 5, 0x8400 >> 6, 1, 0, 0x0F);
    apu.debug_begin_sample(0);
    apu.step_sound_cycles(1);
    StateIO saved;
    apu.serialize(saved);
    const auto finish = [](APU& a) {
        a.host_write(0x0400, 0x80); // slot 0 already elapsed; sees $90
        a.host_write(0x8400, 0x92); // slot 5 is still pending; sees $92
        a.step_sound_cycles(79);
        CHECK(a.audio() == std::vector<int16_t>({240, 270}));
        CHECK(a.debug_cpu_read(0x0400) == 0x12);
        CHECK(a.debug_cpu_read(0x8400) == 0x92);
    };
    finish(apu);
    StateIO replay(saved.buf.data(), saved.buf.size());
    apu.serialize(replay);
    CHECK(replay.ok && replay.pos == saved.size());
    finish(apu);
}

// A terminating one-shot stream ends at channel 1's five-clock slot, not at
// the next 80-clock sample boundary.  The eager five-clock reference and the
// lazy scheduled implementation must expose the same channel-active and
// IRQ status at every clock.
static void test_apu_stream_irq_slot() {
    auto init = [](APU& apu) {
        apu.reset({});
        apu.debug_set_ram(0x4000, 0x00);   // start $0100 << 6
        configure_test_channel(apu, 1, 0x0100, 0x01, 1, 0xFF);
        apu.debug_set_irq_enable(0x40);
        apu.debug_begin_sample(0);
    };
    APU lazy, eager;
    init(lazy);
    init(eager);
    eager.set_eager_mixer(true);

    bool early_irq = false;
    for (int clock = 0; clock < 80; ++clock) {
        lazy.step_sound_cycles(1);
        eager.step_sound_cycles(1);
        CHECK(lazy.channel_active(1) == eager.channel_active(1));
        CHECK(lazy.irq_status() == eager.irq_status());
        if (clock < 4 && (lazy.irq_status() & 0x40))
            early_irq = true;
        if (clock == 3) {
            // Four clocks elapsed: channel 1 is not due yet.
            CHECK(lazy.channel_active(1));
            CHECK((lazy.irq_status() & 0x40) == 0);
        }
        if (clock == 4) {
            // Channel 1 is due after five sound clocks.
            CHECK(!lazy.channel_active(1));
            CHECK((lazy.irq_status() & 0x40) != 0);
        }
    }
    CHECK(!early_irq);
    CHECK(lazy.audio() == eager.audio());
    CHECK(lazy.sound_clock_count() == 80);
}

// A deferred voice must fetch the byte that was present at its slot.  The
// 0x80 sample in channel 0 is replaced with 0xFF after slot 0 but before the
// sample boundary; the mixed sample must still be zero, not 1905.
static void test_apu_sample_ram_slot_visibility() {
    APU apu;
    apu.reset({});
    apu.debug_set_ram(0x4000, 0x80);
    configure_test_channel(apu, 0, 0x0100, 0x01, 0, 0xFF);
    apu.debug_begin_sample(0);
    apu.step_sound_cycles(1);              // slot 0 has elapsed; fetch deferred
    CHECK(apu.channel_active(0));
    apu.host_write(0x4000, 0xFF);          // must be too late for this sample
    apu.step_sound_cycles(79);
    CHECK(!apu.audio().empty());
    CHECK(apu.audio()[0] == 0);
    CHECK(apu.audio()[1] == 0);

    // A write before a later voice's slot is visible to that voice.
    APU future;
    future.reset({});
    future.debug_set_ram(0x4200, 0x80);
    configure_test_channel(future, 5, 0x0108, 0x01, 0, 0xFF);
    future.debug_begin_sample(0);
    future.host_write(0x4200, 0x90);       // channel 5 is due at clock 25
    future.step_sound_cycles(80);
    CHECK(!future.audio().empty());
    CHECK(future.audio()[0] == 240);       // (0x90-128) * 240 >> 4
}

static void test_apu_stream_deadline_writes() {
    for (bool sound_cpu : {false, true}) {
        for (bool before_slot : {false, true}) {
            for (uint8_t initial : {0, 0x80}) {
                APU apu;
                apu.reset({});
                apu.host_write(0x4000, initial);
                configure_test_channel(apu, 5, 0x0100, 1, 1, 0xFF);
                apu.debug_set_irq_enable(0x40);
                apu.step_sound_cycles(before_slot ? 10 : 26);
                const uint8_t value = initial ^ 0x80;
                if (sound_cpu)
                    apu.debug_cpu_write(0x4000, value);
                else
                    apu.host_write(0x4000, value);
                if (before_slot) {
                    apu.step_sound_cycles(14);
                    CHECK((apu.irq_status() & 0x40) == 0);
                    apu.step_sound_cycles(1);
                }
                const bool terminated = (before_slot ? value : initial) == 0;
                CHECK(((apu.irq_status() & 0x40) != 0) == terminated);
                CHECK(apu.channel_active(5) != terminated);
                if (!before_slot && initial != 0) {
                    apu.step_sound_cycles(78);
                    CHECK((apu.irq_status() & 0x40) == 0);
                    apu.step_sound_cycles(1);
                    CHECK((apu.irq_status() & 0x40) != 0);
                }
            }
        }
    }

    // Enable before and after the slot. In the latter case the elapsed
    // event must be latched before the new enable takes effect.
    for (int enable_at : {10, 26}) {
        APU apu;
        apu.reset({});
        configure_test_channel(apu, 5, 0x0100, 1, 1, 0xFF);
        apu.step_sound_cycles(enable_at);
        apu.debug_set_irq_enable(0x40);
        if (enable_at < 25) {
            apu.step_sound_cycles(24 - enable_at);
            CHECK((apu.irq_status() & 0x40) == 0);
            apu.step_sound_cycles(1);
        }
        CHECK((apu.irq_status() & 0x40) != 0);
        CHECK(!apu.channel_active(5));
    }
}

static void test_apu_wai_stream_wake() {
    APU fine, batch;
    for (APU* apu : {&fine, &batch}) {
        apu->reset({});
        apu->host_write(0, 0xCB);                // WAI, with I set
        apu->host_write(1, 0xE6);                // INC $60
        apu->host_write(2, 0x60);
        apu->host_write(3, 0xDB);                // STP
        apu->host_write(0x4000, 0x80);           // no event in period 1
        configure_test_channel(*apu, 5, 0x0100, 1, 1, 0xFF);
        apu->debug_sampler_write(0x35, 4);       // +1 byte per sample
        apu->debug_set_irq_enable(0x40);
        apu->set_cpu_running(true);
        apu->step_sound_cycles(3);
        CHECK(apu->cpu_waiting());
    }
    for (int i = 0; i < 160; ++i)
        fine.step_sound_cycles(1);
    batch.step_sound_cycles(160);
    CHECK(fine.cpu_stopped() && batch.cpu_stopped());
    CHECK(fine.host_read(0x60) == 1 && batch.host_read(0x60) == 1);
    CHECK(fine.audio() == batch.audio());
    StateIO a, b;
    fine.serialize(a);
    batch.serialize(b);
    CHECK(a.buf == b.buf);
}

static void test_apu_timelines() {
    constexpr uint16_t base = 0x4000;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        uint32_t rng = seed;
        const auto rand = [&]() {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            return rng ^= rng << 5;
        };
        APU lazy, fine, eager;
        eager.set_eager_mixer(true);
        for (APU* apu : {&lazy, &fine, &eager}) {
            apu->reset({});
            apu->host_write(0, seed % 3 == 0 ? 0xDB : 0xCB); // STP or WAI
            apu->host_write(1, 0xE6); // INC $60, then loop (IRQ masked)
            apu->host_write(2, 0x60);
            apu->host_write(3, 0x80); // BRA $0000
            apu->host_write(4, 0xFB);
            for (int c : {2, 5, 9, 15})
                configure_test_channel(*apu, c, 0x0100, 1, 1, 0xFF);
            apu->set_cpu_running(seed % 3 != 1);
        }
        for (int step = 0; step < 400; ++step) {
            const uint32_t r = rand();
            const int clocks = static_cast<int>((r >> 20) % 600);
            lazy.advance_cpu_clocks(clocks);
            for (int left = clocks; left > 0;) {
                const int part = std::min(left, 1 + static_cast<int>(rand() % 17));
                fine.advance_cpu_clocks(part);
                left -= part;
            }
            eager.advance_cpu_clocks(clocks);
            uint8_t results[3]{};
            const uint8_t c = (r >> 12) & 15;
            const uint16_t addr = base + ((r >> 6) & 63);
            const uint8_t value = r & 0x10000 ? 0 : static_cast<uint8_t>(r >> 8);
            int i = 0;
            for (APU* apu : {&lazy, &fine, &eager}) {
                switch (r & 15) {
                case 0: case 1: apu->host_write(addr, value); break;
                case 2: apu->debug_cpu_write(addr, value); break;
                case 3: apu->debug_set_irq_enable(value & 0xC0); break;
                case 4: results[i] = apu->debug_cpu_read(0x0411); break;
                case 5: apu->debug_cpu_write(0x0420, 0x16);
                        results[i] = apu->debug_cpu_read(0x0422); break;
                case 6: apu->debug_cpu_write(0x0420, 0x14);
                        results[i] = apu->debug_cpu_read(0x0422); break;
                case 7: apu->debug_sampler_write(0x17, 0x10 | c); break;
                case 8: apu->debug_sampler_write(0x17, c); break;
                case 9: apu->debug_sampler_write(0x30 | c, value); break;
                case 10: apu->debug_sampler_write(0x50 | c, value); break;
                case 11: apu->debug_sampler_write(0x90 | c, value & 1); break;
                case 12: apu->debug_sampler_write(0x12, 0xFF);
                         apu->debug_sampler_write(0x11, 0xF7);
                         apu->debug_sampler_write(0x14, value & 0xC0); break;
                case 13: {
                    auto pcm = apu->audio();
                    StateIO saved;
                    apu->serialize(saved); // before forcing any lazy voices
                    StateIO load(saved.buf.data(), saved.buf.size());
                    apu->serialize(load);
                    CHECK(load.ok && load.pos == saved.buf.size());
                    StateIO check;
                    apu->serialize(check);
                    CHECK(check.buf == saved.buf);
                    apu->replace_audio(std::move(pcm));
                    break;
                }
                case 14: apu->debug_sampler_write(0xE0 | c, value); break;
                case 15: apu->debug_sampler_write(0x20 | c, value); break;
                }
                ++i;
            }
            CHECK(results[0] == results[1] && results[0] == results[2]);
            CHECK(lazy.sound_clock_count() == fine.sound_clock_count());
            CHECK(lazy.sound_clock_count() == eager.sound_clock_count());
            CHECK(lazy.debug_irq_edges() == fine.debug_irq_edges());
            CHECK(lazy.debug_irq_edges() == eager.debug_irq_edges());
            CHECK(lazy.audio() == fine.audio() && lazy.audio() == eager.audio());
            if (step % 13 == 12) {
                StateIO a, b, e;
                for (APU* apu : {&lazy, &fine, &eager})
                    apu->debug_cpu_read(0x0411); // materialize the modeled cursor
                lazy.serialize(a);
                fine.serialize(b);
                eager.serialize(e);
                CHECK(a.buf == b.buf && a.buf == e.buf);
                lazy.clear_audio();
                fine.clear_audio();
                eager.clear_audio();
            }
        }
    }
}

static void test_apu_timer_phase() {
    APU apu;
    apu.reset({});
    // Use the startup driver's $F902 preload: 1790 increments, modeled as
    // 8950 sound clocks or 26850 main clocks per phase edge.
    apu.debug_sampler_write(0x11, 0x02);
    apu.debug_sampler_write(0x12, 0xF9);
    apu.debug_sampler_write(0x14, 0xCF);
    apu.debug_set_irq_enable(0x80);
    for (const uint8_t phase : {0x40, 0x00}) {
        apu.advance_cpu_clocks(26849);
        CHECK((apu.debug_cpu_read(0x0411) & 0x80) == 0);
        apu.advance_cpu_clocks(1);
        CHECK((apu.debug_cpu_read(0x0411) & 0x80) != 0);
        CHECK((apu.debug_cpu_read(0x0422) & 0x40) == phase);
        CHECK((apu.debug_cpu_read(0x0411) & 0x80) == 0);
    }
}

// A 6502 waiting in WAI must wake at the timer event, not after the whole
// batch of 68000 clocks has been handed to the APU.  The handler counts the
// timer interrupts; batching the idle time without stopping at the event
// would lose all but the last one.
static void test_apu_wai_timer_wake() {
    APU apu;
    apu.reset({});
    const uint8_t prog[] = {
        0x78,                   // SEI
        0xA9, 0x00, 0x8D, 0x10, 0x04,  // LDA #0; STA $0410 (IRQ disable)
        0xA9, 0x11, 0x8D, 0x20, 0x04,  // timer low register select
        0xA9, 0x00, 0x8D, 0x22, 0x04,  // value $00
        0xA9, 0x12, 0x8D, 0x20, 0x04,  // timer high register select
        0xA9, 0xFF, 0x8D, 0x22, 0x04,  // value $FF: 1280 sound clocks
        0xA9, 0x14, 0x8D, 0x20, 0x04,  // timer control select
        0xA9, 0x40, 0x8D, 0x22, 0x04,  // timer on
        0xA9, 0x80, 0x8D, 0x10, 0x04,  // enable timer IRQ
        0x58,                   // CLI
        0xCB,                   // loop: WAI
        0x4C, 0x00, 0x00        // JMP loop (patched below)
    };
    for (size_t i = 0; i < sizeof(prog); ++i)
        apu.host_write(static_cast<uint16_t>(i), prog[i]);
    apu.host_write(0x2C, 0x2A);  // JMP target = WAI at $002A
    apu.host_write(0x2D, 0x00);
    const uint8_t irq_handler[] = {
        0xEE, 0x00, 0x03,             // INC $0300
        0xA9, 0x14, 0x8D, 0x20, 0x04, // select timer status
        0xAD, 0x22, 0x04,             // read it (acknowledge)
        0x40                          // RTI
    };
    for (size_t i = 0; i < sizeof(irq_handler); ++i)
        apu.host_write(static_cast<uint16_t>(0x0200 + i), irq_handler[i]);
    apu.host_write(0x0250, 0x40);     // NMI handler: RTI
    apu.host_write(0xFFFA, 0x50);
    apu.host_write(0xFFFB, 0x02);
    apu.host_write(0xFFFE, 0x00);
    apu.host_write(0xFFFF, 0x02);
    apu.host_write(0xFFFC, 0x00);
    apu.host_write(0xFFFD, 0x00);
    apu.set_cpu_running(true);

    apu.advance_cpu_clocks(20000);       // reach WAI and arm the timer
    const uint8_t before = apu.host_read(0x0300);
    apu.advance_cpu_clocks(200000);      // about 52 timer periods
    const uint8_t after = apu.host_read(0x0300);
    CHECK(static_cast<uint8_t>(after - before) >= 40);
}

static void test_6502_decimal() {
    uint8_t mem[0x10000]{};
    M6502 cpu;
    cpu.read_fn = [&](uint16_t a) { return mem[a]; };
    cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
    const uint8_t prog[] = {
        0xF8,                   // SED
        0xA9, 0x19,             // LDA #$19
        0x69, 0x01,             // ADC #$01
        0x8D, 0x00, 0x02,       // STA $0200
        0xDB                    // STP
    };
    std::memcpy(mem, prog, sizeof(prog));
    mem[0xFFFC] = 0x00;
    mem[0xFFFD] = 0x00;
    cpu.reset();
    for (int i = 0; i < 100 && mem[0x0200] == 0; ++i)
        cpu.step();
    CHECK(mem[0x0200] == 0x20);
    CHECK((cpu.p & M6502::FLAG_C) == 0);
}

static uint8_t g_fast_mem[0x10000];
static uint8_t fast_read(void*, uint16_t a) { return g_fast_mem[a]; }
static void fast_write(void*, uint16_t a, uint8_t v) { g_fast_mem[a] = v; }

// The APU binds the sound CPU through a context plus plain function
// pointers.  Exercise that binding with the same decimal-mode program.
static void test_6502_fast_bus() {
    std::memset(g_fast_mem, 0, sizeof(g_fast_mem));
    M6502 cpu;
    cpu.fast_ctx = nullptr;
    cpu.fast_read = fast_read;
    cpu.fast_write = fast_write;
    const uint8_t prog[] = {
        0xF8, 0xA9, 0x19, 0x69, 0x01, 0x8D, 0x00, 0x02, 0xDB
    };
    std::memcpy(g_fast_mem, prog, sizeof(prog));
    cpu.reset();
    for (int i = 0; i < 100 && g_fast_mem[0x0200] == 0; ++i)
        cpu.step();
    CHECK(g_fast_mem[0x0200] == 0x20);
    CHECK((cpu.p & M6502::FLAG_C) == 0);
}


// The W65C02 indexed-read page-crossing penalty must not be overwritten by
// the instruction's base cycle count.  RMW absolute,X and JMP (abs) also
// follow the CMOS timing.
static void test_6502_timing() {
    uint8_t mem[0x10000]{};
    int cycles = 0;
    M6502 cpu;
    cpu.read_fn = [&](uint16_t a) { return mem[a]; };
    cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
    auto run = [&](const uint8_t* p, size_t n, uint8_t x, uint8_t y) {
        std::memset(mem, 0, sizeof(mem));
        std::memcpy(mem, p, n);
        cpu = M6502();
        cpu.read_fn = [&](uint16_t a) { return mem[a]; };
        cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
        cpu.pc = 0;
        cpu.x = x;
        cpu.y = y;
        cpu.p = M6502::FLAG_U | M6502::FLAG_I;
        cycles = cpu.step();
    };
    const uint8_t lda_absx[] = {0xBD, 0xFF, 0x10};   // LDA $10FF,X
    run(lda_absx, sizeof(lda_absx), 1, 0);
    CHECK(cycles == 5);
    run(lda_absx, sizeof(lda_absx), 0, 0);
    CHECK(cycles == 4);

    const uint8_t sta_absx[] = {0x9D, 0xFF, 0x10};   // STA $10FF,X
    run(sta_absx, sizeof(sta_absx), 1, 0);
    CHECK(cycles == 5);

    const uint8_t asl_absx[] = {0x1E, 0xFF, 0x10};   // ASL $10FF,X
    run(asl_absx, sizeof(asl_absx), 1, 0);
    CHECK(cycles == 7);
    run(asl_absx, sizeof(asl_absx), 0, 0);
    CHECK(cycles == 6);

    const uint8_t inc_absx[] = {0xFE, 0xFF, 0x10};   // INC $10FF,X
    run(inc_absx, sizeof(inc_absx), 1, 0);
    CHECK(cycles == 7);

    const uint8_t jmp_ind[] = {0x6C, 0x00, 0x20};    // JMP ($2000)
    run(jmp_ind, sizeof(jmp_ind), 0, 0);
    CHECK(cycles == 6);
}

// The W65C02 does not reproduce the NMOS indirect-JMP page-wrap bug.  This
// test keeps the preserved CMOS behaviour explicit; the NMOS corpus fails it
// by design and the retail trace check found no $xxFF indirect JMP.
static void test_6502_indirect_jmp_wrap() {
    uint8_t mem[0x10000]{};
    M6502 cpu;
    cpu.read_fn = [&](uint16_t a) { return mem[a]; };
    cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
    mem[0x20FF] = 0x34;
    mem[0x2000] = 0x56;   // NMOS would read this as the high byte
    mem[0x2100] = 0x78;   // W65C02 reads this
    const uint8_t prog[] = {0x6C, 0xFF, 0x20};   // JMP ($20FF)
    std::memcpy(mem, prog, sizeof(prog));
    cpu.pc = 0;
    cpu.p = M6502::FLAG_U | M6502::FLAG_I;
    CHECK(cpu.step() == 6);
    CHECK(cpu.pc == 0x7834);
}

static void test_6502_interrupts() {
    uint8_t mem[0x10000]{};
    M6502 cpu;
    cpu.read_fn = [&](uint16_t a) { return mem[a]; };
    cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
    auto prepare = [&](uint8_t p) {
        std::memset(mem, 0, sizeof(mem));
        mem[0x2000] = 0xEA; // NOP at the IRQ vector
        mem[0x3000] = 0xEA; // NOP at the NMI vector
        mem[0xFFFE] = 0x00;
        mem[0xFFFF] = 0x20;
        mem[0xFFFA] = 0x00;
        mem[0xFFFB] = 0x30;
        cpu.pc = 0x1000;
        cpu.sp = 0xFD;
        cpu.p = p;
        cpu.irq_line = false;
        cpu.nmi_pending = false;
        cpu.waiting = false;
        cpu.stopped = false;
    };

    prepare(M6502::FLAG_U | M6502::FLAG_D);
    cpu.irq_line = true;
    CHECK(cpu.step() == 7);
    CHECK(cpu.pc == 0x2000);
    CHECK((cpu.p & M6502::FLAG_D) == 0);       // D cleared after stacking
    CHECK((cpu.p & M6502::FLAG_I) != 0);
    CHECK((mem[0x01FB] & M6502::FLAG_D) != 0); // original D was stacked
    CHECK((mem[0x01FB] & M6502::FLAG_B) == 0);

    prepare(M6502::FLAG_U | M6502::FLAG_D);
    cpu.nmi_pending = true;
    CHECK(cpu.step() == 7);
    CHECK(cpu.pc == 0x3000);
    CHECK((cpu.p & M6502::FLAG_D) == 0);
    CHECK((mem[0x01FB] & M6502::FLAG_D) != 0);

    prepare(M6502::FLAG_U | M6502::FLAG_D);
    mem[0x1000] = 0x00; // BRK
    mem[0x1001] = 0x00;
    CHECK(cpu.step() == 7);
    CHECK(cpu.pc == 0x2000);
    CHECK((cpu.p & M6502::FLAG_D) == 0);
    CHECK((mem[0x01FB] & M6502::FLAG_B) != 0);

    // WAI with I set wakes on IRQ and falls through to the next opcode.
    prepare(M6502::FLAG_U | M6502::FLAG_I);
    mem[0x1000] = 0xCB; // WAI
    mem[0x1001] = 0xA9; // LDA #$42
    mem[0x1002] = 0x42;
    CHECK(cpu.step() == 3);
    CHECK(cpu.waiting);
    CHECK(cpu.pc == 0x1001);
    cpu.irq_line = true;
    CHECK(cpu.step() == 1);
    CHECK(!cpu.waiting);
    CHECK(cpu.step() == 2);
    CHECK(cpu.a == 0x42);

    // WAI with I clear vectors and returns to the instruction after WAI.
    prepare(M6502::FLAG_U);
    mem[0x1000] = 0xCB;
    mem[0x1001] = 0xEA;
    cpu.step();
    CHECK(cpu.waiting);
    cpu.irq_line = true;
    CHECK(cpu.step() == 7);
    CHECK(cpu.pc == 0x2000);
    CHECK(mem[0x01FC] == 0x01); // stacked PC low
    CHECK(mem[0x01FD] == 0x10); // stacked PC high

    // STP stays stopped until reset.
    prepare(M6502::FLAG_U | M6502::FLAG_I);
    mem[0x1000] = 0xDB;
    CHECK(cpu.step() == 3);
    CHECK(cpu.stopped);
    CHECK(cpu.step() == 0);
    cpu.reset();
    CHECK(!cpu.stopped);
}

static void test_6502_decimal_flags() {
    uint8_t mem[0x10000]{};
    M6502 cpu;
    cpu.read_fn = [&](uint16_t a) { return mem[a]; };
    cpu.write_fn = [&](uint16_t a, uint8_t v) { mem[a] = v; };
    const uint8_t prog[] = {
        0xF8,                   // SED
        0xA9, 0x99,             // LDA #$99
        0x69, 0x01,             // ADC #$01
        0xDB                    // STP
    };
    std::memcpy(mem, prog, sizeof(prog));
    cpu.pc = 0;
    cpu.p = M6502::FLAG_U | M6502::FLAG_I;
    cpu.step(); // SED
    cpu.step(); // LDA
    CHECK(cpu.step() == 3); // decimal ADC takes the extra cycle
    CHECK(cpu.a == 0x00);
    CHECK((cpu.p & M6502::FLAG_C) != 0);
    CHECK((cpu.p & M6502::FLAG_Z) != 0);
    CHECK((cpu.p & M6502::FLAG_N) == 0);
}


static void test_ppu_roz_sizes() {
    constexpr uint32_t black = 0xFF000000u, red = 0xFFFF0000u;
    constexpr uint32_t green = 0xFF00FF00u, blue = 0xFF0000FFu;
    struct Case { uint16_t mode; int bpp, pixels; bool bitmap; };
    const Case cases[] = {
        {0x0001, 2, 64, false},
        {0x0002, 4, 64, false},
        {0x0003, 8, 64, false},
        {0x0203, 8, 128, false}, // code 2: 16x16 tiles
        {0x0003, 8, 256, true},  // code 0 bitmap: 256-byte pitch
    };
    for (const auto& test : cases) {
        PPU ppu;
        ppu.write_reg(0x04, 0x0104); // H320, ROZ only
        ppu.write_reg(0xC6, 0x0100); // A = 1; Y origin selects the row
        ppu.write_palette(1, 0x001F);
        ppu.write_palette(2, 0x03E0);
        ppu.write_palette(3, 0x7C00);
        if (test.bitmap) {
            ppu.write_reg(0xF8, 0x0008);
            ppu.write_reg(0xCB, 0x4000); // bitmap at byte $10000
            ppu.write_vram_byte(0x10000, 1);
            ppu.write_vram_byte(0x10040, 2); // wrong pitch, or premature X wrap
            ppu.write_vram_byte(0x100FF, 2);
            ppu.write_vram_byte(0x10100, 3); // start of row 1
            ppu.write_vram_byte(0x1FF00, 2); // start of row 255
        } else {
            ppu.write_reg(0xCA, 0x0100); // map at byte $400
            const int columns = test.pixels / 8;
            const auto put_entry = [&](int index, int tile) {
                ppu.write_vram(0x400 + 2 * index, tile);
            };
            put_entry(0, 1);
            put_entry(columns - 1, 2);
            put_entry(columns * (columns - 1), 2);
            put_entry(columns, 3); // start of tile row 1
            put_entry(32, 2);      // wrong 32-tile stride gives green, not blue
            put_entry(columns * columns, 2); // wrong height with correct stride
            put_entry(columns * 32, 2);      // wrong height with 32-tile stride
            for (int tile = 1; tile <= 3; ++tile) {
                const int bytes = test.bpp * 8;
                const int packed = tile * (test.bpp == 2 ? 0x55 : test.bpp == 4 ? 0x11 : 1);
                for (int i = 0; i < bytes; ++i)
                    ppu.write_vram_byte(tile * bytes + i, packed);
            }
        }

        const auto* fb = ppu.framebuffer();
        const auto draw_row = [&](int y) {
            ppu.write_reg(0xC5, static_cast<uint16_t>(y << 8));
            ppu.write_reg(0xC4, y >> 8);
            ppu.start_frame();
            ppu.render_line(0);
        };
        for (bool wrap : {false, true}) {
            ppu.write_reg(0xC0, test.mode | (wrap ? 0x20 : 0));
            const int edge = test.pixels;
            draw_row(0);
            CHECK(fb[0] == red);
            CHECK(fb[edge - 1] == green);
            CHECK(fb[edge] == (wrap ? red : black));
            draw_row(test.bitmap ? 1 : 8);
            CHECK(fb[0] == blue);
            draw_row(edge - 1);
            CHECK(fb[0] == green);
            draw_row(edge);
            CHECK(fb[0] == (wrap ? red : black));
        }
    }
}

// Exercise the retained affine model, not an assertion about UM6618
// accumulator width. A wide mathematical oracle can cross both signed
// endpoints before reduction, including negative fractional pixels.
static void test_ppu_roz_line_table_arithmetic() {
    struct Case { uint32_t x, y; int a, c; bool per_line_x; };
    const Case cases[] = {
        {0x7FFFFF00, 0x80000080, -256, 256, true},
        {0xFFFFFE80, 0x00000180, 256, 0, true},
        {0xFFFF0000, 0x00000100, 256, 0, false},
    };
    for (const auto& test : cases) {
        for (bool wrap : {false, true}) {
            PPU ppu;
            ppu.write_reg(0x04, 0x0004);
            ppu.write_reg(0xC0, wrap ? 0x0223 : 0x0203); // 128x128, tiled 8bpp
            ppu.write_reg(0xC1, test.per_line_x ? 0xC100 : 0xC000);
            ppu.write_reg(0xC3, 0x0100); // X = +1
            ppu.write_reg(0xC4, 0x00FF);
            ppu.write_reg(0xC5, 0xFF00); // Y = -1
            ppu.write_reg(0xC6, static_cast<uint16_t>(test.a));
            ppu.write_reg(0xC8, static_cast<uint16_t>(test.c));
            ppu.write_reg(0xCA, 0x0100); // map at byte $400
            // Per-line X entries are four bytes. Line 1 wraps from
            // $1FFFC (line 0) to $00000 in the 128 KiB VRAM aperture.
            ppu.write_reg(0xCD, test.per_line_x ? 0xFFFF : 0x0200);
            ppu.write_reg(0xCF, 0x0300); // Y table at byte $C00
            const auto put32 = [&](uint32_t addr, uint32_t value) {
                ppu.write_vram(addr, value >> 16);
                ppu.write_vram(addr + 2, value & 0xFFFF);
            };
            if (test.per_line_x)
                put32(0, test.x);
            else
                ppu.write_vram(0x800, 0xFF00); // -256 in the signed single-word path
            put32(0xC04, test.y);
            for (int i = 0; i < 256; ++i)
                ppu.write_vram(0x400 + 2 * i, 1);
            for (int i = 0; i < 64; ++i) {
                ppu.write_vram_byte(64 + i, ((i ^ (i >> 3)) & 1) ? 2 : 1);
            }
            ppu.write_palette(1, 0x001F);
            ppu.write_palette(2, 0x03E0);
            ppu.start_frame();
            ppu.render_line(0);
            ppu.write_reg(0xC3, 0x3000); // subsequent line uses the latched X

            StateIO save;
            ppu.serialize(save);
            PPU restored;
            StateIO load(save.buf.data(), save.buf.size());
            restored.serialize(load);
            CHECK(load.ok && load.pos == save.buf.size());

            ppu.render_line(1);
            restored.render_line(1);
            const auto coord = [](int64_t fixed) {
                constexpr int64_t period = int64_t{1} << 32;
                const int64_t u = ((fixed % period) + period) % period;
                return static_cast<int>(u / 256 - (u >= period / 2 ? period / 256 : 0));
            };
            for (int i = 0; i < 256; ++i) {
                const int x = coord(int64_t{test.x} + 256 + i * test.a);
                const int y = coord(int64_t{test.y} - 256 + i * test.c);
                const bool clipped = !wrap && (x < 0 || x >= 128 || y < 0 || y >= 128);
                const uint32_t expected = clipped ? 0xFF000000u :
                                          ((x ^ y) & 1) ? 0xFF00FF00u : 0xFFFF0000u;
                const int offset = PPU::SCREEN_WIDTH + i;
                CHECK(ppu.framebuffer()[offset] == expected);
                CHECK(restored.framebuffer()[offset] == expected);
            }
        }
    }
}

static void test_ppu_roz_independent_y_table() {
    for (bool ax_table : {false, true}) {
        for (bool y_table : {false, true}) {
            PPU ppu;
            ppu.write_reg(0x04, 0x0004); // ROZ only
            ppu.write_reg(0xC0, 0x0203); // 128x128, 8bpp, no wrap/mosaic
            ppu.write_reg(0xF8, 0x0008); // ROZ bitmap
            ppu.write_reg(0xCB, 0x4000); // bitmap at VRAM byte $10000
            ppu.write_reg(0xC3, 0x0100); // X = 1 (latched at frame start)
            ppu.write_reg(0xC5, 0x0100); // Y = 1
            ppu.write_reg(0xC6, 0x0100); // A = 1
            ppu.write_reg(0xC7, 0x0100); // B = 1
            ppu.write_reg(0xC8, 0x0100); // C = 1
            ppu.write_reg(0xC9, 0x0200); // D = 2 for lines 1 and 2
            ppu.write_reg(0xCC, 0x0100); // A table at byte $400
            ppu.write_reg(0xCD, 0x0200); // X table at byte $800
            ppu.write_reg(0xCF, 0x0300); // Y table at byte $C00

            const int a[] = {2, 3, 4, 2};
            const int dx[] = {3, 5, 1, 4};
            const int dy[] = {8, 3, 6, 9};
            for (int line = 0; line < 4; ++line) {
                ppu.write_vram(0x400 + 2 * line, a[line] << 8);
                ppu.write_vram(0x802 + 4 * line, dx[line] << 8);
                ppu.write_vram(0xC02 + 4 * line, dy[line] << 8);
            }
            // Encode the source column and row as red and green respectively.
            for (int y = 0; y < 15; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const int pen = 1 + x + 16 * y;
                    ppu.write_vram_byte(0x10000 + 128 * y + x, pen);
                    ppu.write_palette(pen, x | (y << 5));
                }
            }

            const uint16_t control = 0x0500 | (ax_table ? 0x4000 : 0) |
                                     (y_table ? 0x8000 : 0);
            const int d_sum[] = {0, 2, 4, 7};
            const auto expand = [](uint32_t c) { return (c << 3) | (c >> 2); };
            ppu.start_frame();
            for (int line = 0; line < 4; ++line) {
                // Also exercise the optional A fetch, then disable the Y
                // table mid-frame: accumulated D must already be in phase.
                const bool a_select = (line & 1) != 0;
                const bool y_select = y_table && line < 3;
                ppu.write_reg(0xC1, (line == 3 ? control & 0x7FFF : control) |
                                    (a_select ? 0x0040 : 0));
                if (line == 1)
                    ppu.write_reg(0xC3, 0x0200); // live X differs from latched X
                if (line == 3)
                    ppu.write_reg(0xC9, 0x0300);
                ppu.render_line(line);
                for (int dot = 0; dot < 3; ++dot) {
                    const int x = (ax_table ? 1 + dx[line] : (line == 0 ? 1 : 2)) +
                                  line + dot * (ax_table && a_select ? a[line] : 1);
                    const int y = 1 + (y_select ? dy[line] : d_sum[line]) + dot;
                    const uint32_t expected = 0xFF000000u | (expand(x) << 16) |
                                              (expand(y) << 8);
                    CHECK(ppu.framebuffer()[line * PPU::SCREEN_WIDTH + dot] == expected);
                }
            }
        }
    }
}

static void test_ppu_tilemap() {
    PPU ppu;
    ppu.reset();
    ppu.write_palette(0, 0x0000);
    ppu.write_palette(1, 0x7FFF);
    // BG0: 16x16 map, map base word $0100, 2bpp tile 0 at VRAM 0.
    ppu.write_reg(0x04, 0x0180);          // 320 px, BG0 enabled
    ppu.write_reg(0x80, 0x0200);          // size 16x16
    ppu.write_reg(0x81, 0x0000);          // tile mode
    ppu.write_reg(0x82, 0x0000);          // scroll x
    ppu.write_reg(0x83, 0x0000);          // scroll y
    ppu.write_reg(0x84, 0x0100);          // map base
    ppu.write_reg(0x85, 0x0000);          // mode
    ppu.write_reg(0xF8, 0x0000);          // gfx mode 0 -> layer 0 is 2bpp
    ppu.write_vram(0x0000, 0x4000);       // row 0: leftmost 2bpp pixel = 1
    ppu.write_vram(0x0200, 0x0000);       // map entry (tile 0, palette 0)
    ppu.start_frame();
    ppu.render_line(0);
    const uint32_t* fb = ppu.framebuffer();
    CHECK(fb[0] == 0xFFFFFFFFu);          // palette 1
    CHECK(fb[1] == 0xFF000000u);          // palette 0
    CHECK(ppu.active_width() == 320);
}

static void test_ppu_palette_expansion() {
    PPU ppu;
    // One 8bpp scanline presents every index in order; pen zero selects
    // the backdrop (also slot zero). Exercise conversion through rendering.
    ppu.write_reg(0x04, 0x0080); // H256, BG0
    ppu.write_reg(0x84, 0x0400); // map at VRAM byte $1000
    ppu.write_reg(0xF8, 0x0002); // BG0 8bpp
    for (unsigned x = 0; x < 256; ++x) {
        if (x % 8 == 0)
            ppu.write_vram(0x1000 + 2 * (x / 8), x / 8);
        ppu.write_vram_byte(64 * (x / 8) + x % 8, x);
    }

    // The chosen digital levels, not a measured DAC curve. Use a table
    // and radix-32 digits rather than duplicating the converter's shifts.
    constexpr uint32_t level[32] = {
          0,   8,  16,  24,  33,  41,  49,  57,
         66,  74,  82,  90,  99, 107, 115, 123,
        132, 140, 148, 156, 165, 173, 181, 189,
        198, 206, 214, 222, 231, 239, 247, 255,
    };
    for (unsigned base = 0; base < 65536; base += 256) {
        for (unsigned x = 0; x < 256; ++x)
            ppu.write_palette(x, base + x);
        ppu.render_line(0);
        for (unsigned x = 0; x < 256; ++x) {
            const unsigned word = base + x;
            const uint32_t expected = 0xFF000000u + 65536 * level[word % 32] +
                                      256 * level[word / 32 % 32] +
                                      level[word / 1024 % 32];
            const uint32_t actual = ppu.framebuffer()[x];
            if (actual != expected) {
                std::fprintf(stderr, "palette $%04X: got %08X, expected %08X\n",
                             word, actual, expected);
                ++failures;
                return;
            }
        }
    }
}

static void test_ppu_palette_invalidation() {
    PPU ppu;
    ppu.write_palette(0, 0x801F); // red backdrop
    ppu.render_line(0);
    ppu.write_palette(0, 0x03E0); // green, without starting a new frame
    ppu.render_line(1);
    CHECK(ppu.framebuffer()[0] == 0xFFFF0000u);
    CHECK(ppu.framebuffer()[PPU::SCREEN_WIDTH] == 0xFF00FF00u);
    ppu.reset();
    ppu.render_line(0);
    CHECK(ppu.framebuffer()[0] == 0xFF000000u);
}

static void test_ppu_palette_state() {
    for (bool dirty : {false, true}) {
        PPU ppu;
        ppu.write_palette(0, 0xFC00); // blue, with bit 15 set
        if (!dirty)
            ppu.render_line(0);
        StateIO saved;
        ppu.serialize(saved);

        PPU restored;
        restored.write_palette(0, 0x001F);
        restored.render_line(0); // leave a different, clean cache
        StateIO load(saved.buf.data(), saved.buf.size());
        restored.serialize(load);
        CHECK(load.ok && load.pos == saved.buf.size());
        CHECK(restored.read_palette(0) == 0xFC00);
        StateIO resaved;
        restored.serialize(resaved);
        CHECK(resaved.buf == saved.buf);
        restored.render_line(0);
        CHECK(restored.framebuffer()[0] == 0xFF0000FFu);
    }
}

static void test_ppu_palette_mixing() {
    PPU ppu;
    ppu.write_reg(0x04, 0x00C0); // BG0 and BG1
    ppu.write_reg(0xF8, 0x0001); // both 4bpp
    ppu.write_reg(0x80, 0x2040); // BG0 priority 1, additive
    ppu.write_reg(0x90, 0x4000); // BG1 priority 2, non-additive
    ppu.write_reg(0x84, 0x0100);
    ppu.write_reg(0x94, 0x0200);
    ppu.write_vram(0x0400, 0xF001); // BG0: bank F, tile 1
    ppu.write_vram(0x0800, 0x0002); // BG1: bank 0, tile 2
    ppu.write_vram(32, 0xEE00);
    ppu.write_vram(64, 0x3277);
    ppu.write_vram(66, 0x0500);
    ppu.write_palette(0x00, 0x03FF); // yellow backdrop
    ppu.write_palette(0x01, 0x03E0); // green sum
    ppu.write_palette(0xFE, 0x001F);
    ppu.write_palette(0xFF, 0x7FFF); // distinguish saturation from wrap
    ppu.write_palette(0xF0, 0x7FFF); // zero pen must not select bank F
    ppu.write_palette(0xF7, 0x7FFF); // nor contribute F0 to the underlying 7
    ppu.write_palette(0x07, 0x8000); // black is opaque even with bit 15 set
    ppu.render_line(0);
    const uint32_t* row = ppu.framebuffer();
    CHECK(row[0] == 0xFF00FF00u); // FE + 03 -> 01
    CHECK(row[1] == 0xFFFFFF00u); // FE + 02 -> 00
    CHECK(row[2] == 0xFF000000u); // transparent BG0 exposes black pen 7
    CHECK(row[4] == 0xFFFFFF00u); // both zero pens expose the backdrop

    ppu.write_reg(0x04, 0x00C8); // enable sprite pass
    ppu.write_reg(0x10, 0x0300); // sprite table at VRAM byte $C00
    ppu.write_vram(0x0C00, 0x4000); // y = 0, height 8
    ppu.write_vram(0x0C02, 0x0100); // blend sprite
    ppu.write_vram(0x0C04, 0x2802); // x = 2, width 8, priority 0
    ppu.write_vram(0x0C06, 0x9003); // direct, bank 9, tile 3
    ppu.write_vram(96, 0xB00B);
    ppu.write_palette(0x92, 0x7C00);
    ppu.write_palette(0x9B, 0x001F);
    ppu.write_palette(0x90, 0x7FFF);
    ppu.write_palette(0x97, 0x7FFF); // transparent sprite pen must not add 90 + 07
    ppu.render_line(0);
    CHECK(row[2] == 0xFF0000FFu); // 9B + 07 -> 92, retain sprite bank
    CHECK(row[3] == 0xFF000000u); // sprite pen zero leaves BG1
    CHECK(row[5] == 0xFFFFFFFFu); // 9B + 05 -> 90, result pen zero is displayed
}

static void test_ppu_window_mixing() {
    PPU ppu;
    ppu.write_reg(0xF8, 0x0001); // BG0 is 4bpp
    ppu.write_reg(0x80, 0x4000); // BG0 priority 2
    ppu.write_reg(0x84, 0x0100); // BG0 map at VRAM byte $400
    ppu.write_vram(0x0400, 0xB001); // BG0: bank B, tile 1
    ppu.write_vram(32, 0x2222);
    ppu.write_vram(34, 0x2222);

    ppu.write_reg(0x10, 0x0300); // sprite table at VRAM byte $C00
    ppu.write_vram(0x0C00, 0x4000); // y = 0, height 8
    ppu.write_vram(0x0C06, 0xD002); // direct, palette D, tile 2
    ppu.write_vram(64, 0x0800); // sprite at x=1 only (pen D8)

    ppu.write_palette(0x91, 0x7FFF); // plain window: white
    ppu.write_palette(0xB2, 0x001F); // plain BG0: red
    ppu.write_palette(0xD8, 0x7C00); // plain sprite: blue
    ppu.write_palette(0x43, 0x03E0); // window + BG0: green
    ppu.write_palette(0x69, 0x03FF); // window + sprite: yellow
    constexpr uint32_t white = 0xFFFFFFFFu, red = 0xFFFF0000u, blue = 0xFF0000FFu;
    constexpr uint32_t green = 0xFF00FF00u, yellow = 0xFFFFFF00u;

    ppu.write_vram(0x0800, 0); // window edges [0, 4)
    ppu.write_vram(0x0802, 4);
    for (int w : {0, 1}) {
        const uint32_t ctrl = w == 0 ? 0xE8 : 0xEC;
        ppu.write_reg(0x04, w == 0 ? 0x108A : 0x1089);
        ppu.write_reg(ctrl + 1, 0x0200); // edge table at VRAM byte $800
        const uint32_t* row = ppu.framebuffer();

        ppu.write_vram(0x0C04, 0x2C00); // x = 0, width 8, priority 2
        ppu.write_reg(ctrl, 0x4091); // ordinary window, priority 2
        ppu.render_line(0);
        CHECK(row[1] == white); // an ordinary window still covers equal-priority sprites
        CHECK(row[4] == red);   // right edge is exclusive

        ppu.write_reg(ctrl, 0x4491); // now add the window pen
        for (int pri : {1, 2, 3}) {
            ppu.write_vram(0x0C04, 0x2800 | (pri << 9));
            ppu.render_line(0);
            CHECK(row[0] == green); // 91 + B2 -> 43; the transparent sprite pixel is ignored
            CHECK(row[1] == (pri == 1 ? blue : pri == 2 ? yellow : green));
            CHECK(row[4] == red);
        }

        ppu.write_reg(0x80, 0x8000); // put BG0 behind the priority-3 sprite
        ppu.render_line(0);
        CHECK(row[0] == green);
        CHECK(row[1] == yellow);
        ppu.write_reg(0x80, 0x4000);
        ppu.write_reg(ctrl, 0); // don't leave the other window configured
    }
}

static void test_ppu_window1_y() {
    PPU ppu;
    constexpr uint32_t black = 0xFF000000u, white = 0xFFFFFFFFu;
    constexpr int width = PPU::SCREEN_WIDTH;
    ppu.write_palette(1, 0x7FFF);
    ppu.write_reg(0x04, 0x0102); // 320 dots, Window 1 only
    ppu.write_reg(0xE8, 0x4101); // per-line, pen 1
    ppu.write_reg(0xE9, 0x0200); // table at byte $0800
    ppu.write_reg(0xEA, 0xFFFD); // X = -3; still applied to both signed edges
    auto span = [&](uint32_t addr, int left, int right) {
        ppu.write_vram(addr, static_cast<uint16_t>(left));
        ppu.write_vram(addr + 2, static_cast<uint16_t>(right));
    };
    auto expect = [&](int line, int left, int right, bool invert = false) {
        ppu.start_frame();
        ppu.render_line(line);
        const uint32_t* frame = ppu.framebuffer();
        const uint32_t* row = frame + line * width;
        CHECK(std::all_of(frame, row, [=](uint32_t p) { return p == black; }));
        CHECK(std::all_of(row + width, frame + PPU::SCREEN_HEIGHT * width,
                          [=](uint32_t p) { return p == black; }));
        for (int x = 0; x < width; ++x) {
            const bool inside = x >= left && x < right;
            CHECK(row[x] == ((inside != invert) ? white : black));
        }
    };

    span(0x0850, 7, 11);    // row 20
    span(0x0860, 19, 25);   // row 24
    span(0x0844, -2, 5);    // row 17
    ppu.write_reg(0xEB, 0);
    expect(20, 4, 8);
    ppu.write_reg(0xEB, 4);
    expect(20, 16, 22);
    ppu.write_reg(0xEB, 0xFFFD);
    expect(20, 0, 2);
    ppu.write_reg(0xE8, 0x4901); // inversion applies after the same clipping
    expect(20, 0, 2, true);

    span(0x0800, 31, 36);   // fixed pair
    ppu.write_reg(0xE8, 0x4001); // fixed span, X still -3, Y still -3
    expect(20, 28, 33);
    ppu.write_reg(0x04, 0x0101); // Window 2 only
    ppu.write_reg(0xEC, 0x4101);
    ppu.write_reg(0xED, 0x0200);
    ppu.write_reg(0xEE, 5);
    ppu.write_reg(0xEF, 4);     // Window 2 must keep using row 20
    expect(20, 12, 16);

    ppu.write_reg(0x04, 0x0102);
    ppu.write_reg(0xE8, 0x4101);
    ppu.write_reg(0xE9, 0);
    ppu.write_reg(0xEA, 0);
    span(0x0000, 1, 4);     // row 0
    span(0x03FC, 40, 43);   // row 255
    span(0x0400, 50, 54);   // row 256, not row 0
    span(0x1FFFC, 60, 65);  // row -1, not row 255
    span(0x1F800, 70, 76);  // row -512
    ppu.write_reg(0xEB, 0xFFFF);
    expect(0, 60, 65);
    ppu.write_reg(0xEB, 255);
    expect(0, 40, 43);
    expect(1, 50, 54);
    ppu.write_reg(0xEB, 0x0600); // low ten bits are $200 (-512)
    expect(0, 70, 76);

    ppu.write_reg(0xE9, 0x7FFF); // base at the last pair in VRAM
    ppu.write_reg(0xEB, 1);
    expect(0, 1, 4);        // overflow wraps at the VRAM address
}

static void test_ppu_sprite_x_wrap() {
    PPU ppu;
    ppu.write_reg(0x10, 0x0300); // descriptor at VRAM byte $C00
    ppu.write_reg(0x13, 1);      // 8bpp sprites
    ppu.write_vram(0x0C00, 0x4000); // y = 0, one tile high at 1x
    ppu.write_vram(0x0C06, 0x0400); // tile map at VRAM byte $1000

    constexpr int source_width = 256;
    // Scale code 6 gives ceil(6 * 256 / 7) = 220 output pixels.
    constexpr int dest_width = 220;
    for (int tile = 0; tile < source_width / 8; ++tile) {
        ppu.write_vram(0x1000 + tile * 2, tile + 1);
        for (int x = 0; x < 8; ++x)
            ppu.write_vram_byte((tile + 1) * 64 + x, 1 + (tile * 8 + x) % 3);
    }
    ppu.write_palette(1, 0x001F);
    ppu.write_palette(2, 0x03E0);
    ppu.write_palette(3, 0x7C00);
    constexpr uint32_t colors[] = {0xFF000000u, 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu};

    for (int aperture : {256, 320}) {
        ppu.write_reg(0x04, aperture == 320 ? 0x0108 : 0x0008);
        for (bool flip : {false, true}) {
            // 32 tiles wide, grouped into four-pixel mosaic blocks when flipped.
            ppu.write_vram(0x0C02, flip ? 0x0815 : 0x0005);
            // Cover right-edge clipping, sprites that reach the aperture
            // from the gap, and a wrap midway through a mosaic block.
            for (int origin : {280, 300, 0x141, 0x17F, 0x180, 0x1FD}) {
                ppu.write_vram(0x0C04, (6 << 11) | origin);
                ppu.render_line(0);
                const uint32_t* row = ppu.framebuffer();
                for (int x = 0; x < aperture; ++x) {
                    int dx = (x + 512 - origin) % 512;
                    int pen = 0;
                    if (dx < dest_width) {
                        if (flip)
                            dx -= dx % 4;
                        const int sx = dx * source_width / dest_width;
                        pen = 1 + (flip ? source_width - 1 - sx : sx) % 3;
                    }
                    CHECK(row[x] == colors[pen]);
                }
            }
        }
    }
}

static void test_retropad_mapping() {
    // The face buttons keep their physical position: RetroPad B/Y/A/X are
    // south/west/east/north, and the A'Can buttons are A/X/B/Y.
    auto button = [](unsigned id) -> JoypadButton {
        for (const auto& b : kRetropadBindings)
            if (b.id == id)
                return b.button;
        return static_cast<JoypadButton>(0);
    };
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_B) == JOY_A);      // bottom
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_Y) == JOY_X);      // left
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_A) == JOY_B);      // right
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_X) == JOY_Y);      // top
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_L) == JOY_L);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_R) == JOY_R);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_SELECT) == JOY_SELECT);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_START) == JOY_START);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_UP) == JOY_UP);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_DOWN) == JOY_DOWN);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_LEFT) == JOY_LEFT);
    CHECK(button(RETRO_DEVICE_ID_JOYPAD_RIGHT) == JOY_RIGHT);
}

int main() {
    test_crc();
    test_joypad_bits();
    test_pad_serial();
    test_pad_streams();
    test_apu_clock_equivalence();
    test_apu_logical_sound_views();
    test_apu_stream_irq_slot();
    test_apu_sample_ram_slot_visibility();
    test_apu_stream_deadline_writes();
    test_apu_wai_stream_wake();
    test_apu_timelines();
    test_apu_timer_phase();
    test_apu_wai_timer_wake();
    test_retropad_mapping();
    test_6502_decimal();
    test_6502_decimal_flags();
    test_6502_timing();
    test_6502_interrupts();
    test_6502_indirect_jmp_wrap();
    test_6502_fast_bus();
    test_ppu_tilemap();
    test_ppu_palette_expansion();
    test_ppu_palette_invalidation();
    test_ppu_palette_state();
    test_ppu_palette_mixing();
    test_ppu_window_mixing();
    test_ppu_window1_y();
    test_ppu_sprite_x_wrap();
    test_ppu_roz_sizes();
    test_ppu_roz_line_table_arithmetic();
    test_ppu_roz_independent_y_table();
    if (failures) {
        std::fprintf(stderr, "%d component test(s) failed\n", failures);
        return 1;
    }
    std::printf("component tests passed (%d checks)\n", checks);
    return 0;
}
