// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// UM6619 sound side: W65C02, the I/O page, both pad shift registers,
// the two mailboxes, and the sampler/envelope engine.
//
// The behaviour follows the public hardware research summarised in the
// MiSTer Super A'Can core and MAME's umc6619 device.  Every output sample is
// produced from the same sixteen-channel state the console's sampler uses.
#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <utility>

#include "joypad.h"
#include "m6502.h"
#include "state_io.h"
#include "timing.h"

namespace funacan {

class APU {
public:
    APU();

    void reset(const std::vector<uint8_t>& sound_image);
    void set_inputs(const Joypad& pads);

    // Advance by a number of 68000 clocks (the 65C02 runs at CPU_CLK / 3).
    void advance_cpu_clocks(int cpu_clocks);
    // Advance by a number of 65C02 cycles (already divided by three).
    void step_sound_cycles(int cycles);

    void set_cpu_running(bool running);
    bool cpu_running() const { return cpu_running_; }
    // STP halts the 6502 until reset; WAI still wakes on an interrupt.
    bool cpu_stopped() const { return cpu_.stopped; }
    bool cpu_waiting() const { return cpu_.waiting; }

    void host_write(uint16_t addr, uint8_t value);
    uint8_t host_read(uint16_t addr) const { return sound_ram_[addr]; }

    // Observable sampler state for diagnostics and regression tests.
    uint8_t irq_status() const {
        return static_cast<uint8_t>((irq_timer_ ? 0x80 : 0) |
                                    (irq_dma_ ? 0x40 : 0) |
                                    (irq_status_ & 0x3F));
    }
    bool channel_active(int c) const {
        return c >= 0 && c < 16 && ch_[c].active;
    }
    uint16_t channel_current(int c) const {
        return (c >= 0 && c < 16) ? ch_[c].current : 0;
    }
#ifdef FUNACAN_TEST
    // Eager five-clock reference used by the component timeline tests.  It
    // is compiled only into the test target and never linked into the core.
    void set_eager_mixer(bool eager) { eager_mixer_ = eager; }
    void debug_sampler_write(uint8_t reg, uint8_t value) {
        reg_addr_ = reg;
        sampler_write(reg, value);
    }
    void debug_set_irq_enable(uint8_t value) {
        cpu_write(0x0410, value);
    }
    uint8_t debug_cpu_read(uint16_t addr) { return cpu_read(addr); }
    void debug_cpu_write(uint16_t addr, uint8_t value) { cpu_write(addr, value); }
    void debug_set_ram(uint16_t addr, uint8_t value) { sound_ram_[addr] = value; }
    void debug_begin_sample(uint8_t count) {
        sample_count_ = count;
        next_channel_ = 0;
        mix_acc_l_ = mix_acc_r_ = 0;
        pending_bloom_dirty_ = true;
        next_event_ = compute_next_event();
    }
    uint8_t debug_sample_phase() const { return sample_count_; }
    const std::vector<uint32_t>& debug_irq_edges() const { return irq_edges_; }
#endif

    void command_from_68k();             // write to $E9000A
    uint8_t mailbox_a() const { return shadow_040a_; }
    uint8_t mailbox_c() const { return shadow_040c_; }
    uint8_t mailbox_d() const { return shadow_040d_; }

    bool take_mailbox_irq() {
        const bool v = mailbox_irq_;
        mailbox_irq_ = false;
        return v;
    }

    void vblank_nmi(bool enabled);

    // Interleaved signed 16-bit stereo at 3,579,545 / 80 Hz.
    const std::vector<int16_t>& audio() const { return audio_; }
    void clear_audio() { audio_.clear(); }
    // Used only when a failed save-state load is rolled back.
    void replace_audio(std::vector<int16_t> samples) { audio_ = std::move(samples); }

    uint32_t sound_clock_count() const { return sound_clock_count_; }

    template <class IO>
    void serialize(IO& io) {
        io.array(sound_ram_);
        io.array(io_mem_);
        io.pod(cpu_.a); io.pod(cpu_.x); io.pod(cpu_.y); io.pod(cpu_.sp);
        io.pod(cpu_.p); io.pod(cpu_.pc); io.pod(cpu_.irq_line);
        io.pod(cpu_.nmi_line); io.pod(cpu_.nmi_pending);
        io.pod(cpu_.waiting); io.pod(cpu_.stopped);
        io.pod(cpu_running_); io.pod(credit_);
        io.pod(pad_serial_[0]); io.pod(pad_serial_[1]);
        io.pod(pad_result_[0]); io.pod(pad_result_[1]);
        io.pod(pad_ctrl_);
        io.pod(raw_buttons_[0]); io.pod(raw_buttons_[1]);
        io.pod(latch0_); io.pod(latch1_);
        io.pod(latch0_full_); io.pod(latch1_full_);
        io.pod(shadow_040a_); io.pod(shadow_040c_); io.pod(shadow_040d_);
        io.pod(irq_enable_); io.pod(irq_status_);
        io.pod(nmi_latch_);
        io.pod(reg_addr_);
        io.array(regs_);
        for (auto& c : ch_) {
            io.pod(c.pitch); io.pod(c.incr);
            io.pod(c.start); io.pod(c.length); io.pod(c.current);
            io.pod(c.end_addr); io.pod(c.fraction);
            io.pod(c.dma_flag); io.pod(c.vol_l); io.pod(c.vol_r);
            io.pod(c.one_shot); io.pod(c.active); io.pod(c.releasing);
            io.pod(c.attacking); io.pod(c.decaying); io.pod(c.release_level);
        }
        io.pod(timer_running_); io.pod(timer_phase_); io.pod(timer_left_);
        io.pod(irq_timer_); io.pod(irq_dma_);
        io.pod(sample_count_);
        io.pod(next_channel_);
        io.pod(mix_acc_l_);
        io.pod(mix_acc_r_);
        io.pod(sound_clock_count_);
        io.pod(mailbox_irq_);
        if (io.loading && io.ok) {
            io.require(valid_state());
            if (!io.ok)
                return;
            rebuild_dma_mask();
            pending_bloom_dirty_ = true;
            audio_.clear();
            next_event_ = compute_next_event();
            refresh_irq();
        }
    }

private:
    struct Channel {
        uint16_t pitch = 0;
        uint32_t incr = 0;
        uint16_t start = 0;
        uint16_t length = 0;
        uint16_t current = 0;
        uint16_t end_addr = 0;
        uint16_t fraction = 0;
        uint8_t dma_flag = 0;
        uint8_t vol_l = 0;
        uint8_t vol_r = 0;
        bool one_shot = false;
        bool active = false;
        bool releasing = false;
        bool attacking = false;
        bool decaying = false;
        uint32_t release_level = 0;
    };

    // Logical backing store, not a claim about the size or decode of the
    // console's external SRAM. CPU I/O is decoded before this lookup.
    std::array<uint8_t, 0x10000> sound_ram_{};
    std::array<uint8_t, 0x100> io_mem_{};
    M6502 cpu_;
    bool cpu_running_ = false;
    int32_t credit_ = 0;             // CPU clocks not yet turned into 65C02 cycles
    uint32_t sound_clock_count_ = 0;

    // Pad shift registers (parallel load plus serial output and the two
    // 8-bit result registers the 65C02 reads).
    uint16_t pad_serial_[2] = {0xFFFF, 0xFFFF};
    uint8_t pad_result_[2] = {0, 0};
    uint8_t pad_ctrl_ = 0;
    uint16_t raw_buttons_[2] = {0, 0};

    // $0404/$0405 host byte latches.
    uint8_t latch0_ = 0, latch1_ = 0;
    bool latch0_full_ = false, latch1_full_ = false;
    uint8_t shadow_040a_ = 0, shadow_040c_ = 0, shadow_040d_ = 0;
    uint8_t irq_enable_ = 0;
    uint8_t irq_status_ = 0;
    bool nmi_latch_ = false;

    // Indirect sampler register file.
    uint8_t reg_addr_ = 0;
    std::array<uint8_t, 256> regs_{};
    std::array<Channel, 16> ch_{};

    uint16_t active_mask_ = 0;       // derived: channel active
    uint16_t dma_active_mask_ = 0;   // derived: active && dma_flag != 0
    // A small Bloom filter over pending fetch addresses makes the common
    // "sound-RAM write that cannot affect a deferred voice" path O(1).
    // Collisions only cause a conservative full check.
    uint64_t pending_bloom_[4] = {};
    bool pending_bloom_dirty_ = true;
    bool timer_running_ = false;
    bool timer_phase_ = false;
    int32_t timer_left_ = 0;
    bool irq_timer_ = false;
    bool irq_dma_ = false;

    uint8_t sample_count_ = 0;
    // The mixer approximates the UM6619's sequential sampler with one
    // channel per five-clock slot of the 80-clock sample period.  This is a
    // scheduling model, not a measured ASIC fetch cadence.
    uint8_t next_channel_ = 0;       // first voice not yet mixed this period
    int next_event_ = 0;             // clocks until next timer/sample/enabled stream event
    int32_t mix_acc_l_ = 0;
    int32_t mix_acc_r_ = 0;
    bool mailbox_irq_ = false;
#ifdef FUNACAN_TEST
    bool eager_mixer_ = false;
    std::vector<uint32_t> irq_edges_;
#endif

    std::vector<int16_t> audio_;

    static uint8_t cpu_read_trampoline(void* ctx, uint16_t addr);
    static void cpu_write_trampoline(void* ctx, uint16_t addr, uint8_t value);

    void rebind_cpu();
    bool valid_state() const;
    uint8_t cpu_read(uint16_t addr);
    void cpu_write(uint16_t addr, uint8_t value);
    void advance_sound_clocks(int clocks);
    int cycles_to_wake_event() const;
    void update_timer_irq();
    void refresh_irq();
    void process_channel(int c);
    void start_mix();
    void finish_sample();
    void flush_channels_to_sample();
    void flush_all_channels();
    void flush_due_dma_channels();
    void write_sound_ram(uint16_t addr, uint8_t value);
    bool dma_irq_relevant() const;
    bool channel_will_raise_dma_irq(int c) const;
    int dma_slot_distance() const;
    int compute_next_event() const;
    int32_t timer_period() const {
        const int32_t n = (regs_[0x12] << 8) | regs_[0x11];
        return timing::SOUND_PER_TIMER_TICK * (0x10000 - n);
    }
    void sampler_write(uint8_t reg, uint8_t value);
    uint8_t sampler_read(uint8_t reg);
    bool dma_busy() const;
    void update_dma_mask(int c);
    void rebuild_dma_mask();
    void rebuild_pending_bloom();
    bool pending_bloom_may_contain(uint16_t addr) const;
    void pad_write(uint8_t value);

    static inline int16_t sat16(int32_t v) {
        if (v > 32767) return 32767;
        if (v < -32768) return -32768;
        return static_cast<int16_t>(v);
    }
};

} // namespace funacan
