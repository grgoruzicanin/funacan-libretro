// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "apu.h"

#include <algorithm>
#include <cstring>

namespace funacan {

APU::APU() {
    rebind_cpu();
}

uint8_t APU::cpu_read_trampoline(void* ctx, uint16_t addr) {
    return static_cast<APU*>(ctx)->cpu_read(addr);
}

void APU::cpu_write_trampoline(void* ctx, uint16_t addr, uint8_t value) {
    static_cast<APU*>(ctx)->cpu_write(addr, value);
}

void APU::rebind_cpu() {
    cpu_.read_fn = nullptr;
    cpu_.write_fn = nullptr;
    cpu_.fast_ctx = this;
    cpu_.fast_read = &APU::cpu_read_trampoline;
    cpu_.fast_write = &APU::cpu_write_trampoline;
}

void APU::reset(const std::vector<uint8_t>& sound_image) {
    sound_ram_.fill(0);
    // Compatibility preload for the startup samples, not a modeled
    // hardware ROM-to-SRAM transfer.
    std::copy_n(sound_image.begin(), std::min<size_t>(sound_image.size(), 0x4000),
                sound_ram_.begin());
    io_mem_.fill(0);
    cpu_ = M6502();
    rebind_cpu();
    cpu_.sp = 0xFD;
    cpu_.p = M6502::FLAG_U | M6502::FLAG_I;
    cpu_.pc = 0;
    cpu_running_ = false;
    credit_ = 0;
    sound_clock_count_ = 0;

    pad_serial_[0] = pad_serial_[1] = 0xFFFF;
    pad_result_[0] = pad_result_[1] = 0;
    pad_ctrl_ = 0;
    raw_buttons_[0] = raw_buttons_[1] = 0;

    latch0_ = latch1_ = 0;
    latch0_full_ = latch1_full_ = false;
    shadow_040a_ = shadow_040c_ = shadow_040d_ = 0;
    irq_enable_ = 0;
    irq_status_ = 0;
    nmi_latch_ = false;
    reg_addr_ = 0;
    regs_.fill(0);
    ch_.fill(Channel{});
    active_mask_ = 0;
    dma_active_mask_ = 0;
    pending_bloom_dirty_ = true;
    timer_running_ = false;
    timer_phase_ = false;
    timer_left_ = 0;
    irq_timer_ = false;
    irq_dma_ = false;
    sample_count_ = 0;
    next_channel_ = 0;
    next_event_ = 0;
    mix_acc_l_ = mix_acc_r_ = 0;
    mailbox_irq_ = false;
    audio_.clear();
#ifdef FUNACAN_TEST
    irq_edges_.clear();
#endif
    refresh_irq();
}

void APU::set_inputs(const Joypad& pads) {
    raw_buttons_[0] = pads.raw_buttons(0);
    raw_buttons_[1] = pads.raw_buttons(1);
}

void APU::set_cpu_running(bool running) {
    if (running == cpu_running_)
        return;
    cpu_running_ = running;
    if (running) {
        // Retail drivers upload the reset vector through the host window.
        cpu_.reset();
        nmi_latch_ = false;
    } else {
        nmi_latch_ = false;
        cpu_.clear_nmi();
    }
    refresh_irq();
}

void APU::vblank_nmi(bool enabled) {
    if (!cpu_running_) {
        nmi_latch_ = false;
        cpu_.clear_nmi();
        return;
    }
    if (enabled) {
        nmi_latch_ = true;
        cpu_.trigger_nmi();
    }
}

void APU::command_from_68k() {
    if (irq_enable_ & 0x20) {
        irq_status_ |= 0x20;
        refresh_irq();
    }
}

void APU::refresh_irq() {
    const uint8_t live = static_cast<uint8_t>(
        (irq_timer_ ? 0x80 : 0) | (irq_dma_ ? 0x40 : 0) | (irq_status_ & 0x3F));
    const bool irq = (live & irq_enable_) != 0;
#ifdef FUNACAN_TEST
    if (irq && !cpu_.irq_line)
        irq_edges_.push_back(sound_clock_count_);
#endif
    cpu_.set_irq(irq);
}

bool APU::valid_state() const {
    constexpr int mix_limit = 16 * 128 * 240;
    if (sample_count_ >= timing::SOUND_PER_SAMPLE ||
        next_channel_ > sample_count_ / timing::SOUND_PER_VOICE_SLOT + 1 ||
        (next_channel_ == 0 && (mix_acc_l_ != 0 || mix_acc_r_ != 0)) ||
        timer_left_ < 0 || timer_left_ > timing::SOUND_PER_TIMER_TICK * 65536 ||
        (timer_running_ && timer_left_ == 0) ||
        (cpu_.stopped && cpu_.waiting) || cpu_.nmi_line ||
        (cpu_.nmi_pending && (!nmi_latch_ || !cpu_running_)) ||
        (cpu_.p & (M6502::FLAG_U | M6502::FLAG_B)) != M6502::FLAG_U ||
        credit_ < -7 * timing::MAIN_PER_SOUND || credit_ >= timing::MAIN_PER_SOUND ||
        (irq_status_ & ~0x3Cu) != 0 ||
        cpu_.irq_line != ((irq_status() & irq_enable_) != 0) ||
        mix_acc_l_ < -mix_limit || mix_acc_l_ > mix_limit ||
        mix_acc_r_ < -mix_limit || mix_acc_r_ > mix_limit)
        return false;
    for (const auto& c : ch_) {
        if (c.incr != (static_cast<uint32_t>(c.pitch) << 6) ||
            (c.length && (c.length < 64 || c.length > 8192 ||
                          (c.length & (c.length - 1)) != 0)) ||
            ((c.vol_l | c.vol_r) & 15))
            return false;
    }
    return true;
}

void APU::update_timer_irq() {
    refresh_irq();
}

void APU::rebuild_pending_bloom() {
    pending_bloom_[0] = pending_bloom_[1] = 0;
    pending_bloom_[2] = pending_bloom_[3] = 0;
    uint16_t pending = static_cast<uint16_t>(
        active_mask_ & ~((1u << next_channel_) - 1u));
    while (pending != 0) {
        const int c = __builtin_ctz(static_cast<unsigned>(pending));
        pending = static_cast<uint16_t>(pending & (pending - 1));
        const uint16_t a = ch_[c].current;
        const unsigned h1 = (static_cast<unsigned>(a) * 0x9E37u) >> 8 & 0xFFu;
        const unsigned h2 = ((static_cast<unsigned>(a) >> 3) * 0x85EBu) >> 8 & 0xFFu;
        const unsigned h3 = (static_cast<unsigned>(a) ^ (a >> 8)) & 0xFFu;
        pending_bloom_[h1 >> 6] |= 1ull << (h1 & 63);
        pending_bloom_[h2 >> 6] |= 1ull << (h2 & 63);
        pending_bloom_[h3 >> 6] |= 1ull << (h3 & 63);
    }
    pending_bloom_dirty_ = false;
}

bool APU::pending_bloom_may_contain(uint16_t a) const {
    const unsigned h1 = (static_cast<unsigned>(a) * 0x9E37u) >> 8 & 0xFFu;
    const unsigned h2 = ((static_cast<unsigned>(a) >> 3) * 0x85EBu) >> 8 & 0xFFu;
    const unsigned h3 = (static_cast<unsigned>(a) ^ (a >> 8)) & 0xFFu;
    return (pending_bloom_[h1 >> 6] & (1ull << (h1 & 63))) != 0 &&
           (pending_bloom_[h2 >> 6] & (1ull << (h2 & 63))) != 0 &&
           (pending_bloom_[h3 >> 6] & (1ull << (h3 & 63))) != 0;
}

void APU::update_dma_mask(int c) {
    pending_bloom_dirty_ = true;
    const uint16_t bit = static_cast<uint16_t>(1u << c);
    if (ch_[c].active)
        active_mask_ = static_cast<uint16_t>(active_mask_ | bit);
    else
        active_mask_ = static_cast<uint16_t>(active_mask_ & ~bit);
    if (ch_[c].active && ch_[c].dma_flag != 0)
        dma_active_mask_ = static_cast<uint16_t>(dma_active_mask_ | bit);
    else
        dma_active_mask_ = static_cast<uint16_t>(dma_active_mask_ & ~bit);
}

void APU::rebuild_dma_mask() {
    active_mask_ = 0;
    dma_active_mask_ = 0;
    for (int c = 0; c < 16; ++c)
        update_dma_mask(c);
    pending_bloom_dirty_ = true;
}

bool APU::dma_busy() const {
    return dma_active_mask_ != 0;
}

void APU::host_write(uint16_t addr, uint8_t value) {
    write_sound_ram(addr, value);
    if (addr == 0x0404) {
        latch0_ = value;
        latch0_full_ = true;
        irq_status_ |= 0x08;
        refresh_irq();
    } else if (addr == 0x0405) {
        latch1_ = value;
        latch1_full_ = true;
        irq_status_ |= 0x04;
        refresh_irq();
    } else if (addr == 0x040A) {
        // The 68000 writes the sound command through the shared-RAM window;
        // the 65C02 reads it back at $040A and clears IRQ source 5.
        shadow_040a_ = value;
    }
}

void APU::pad_write(uint8_t value) {
    const uint8_t old = pad_ctrl_;
    pad_ctrl_ = value;
    const uint8_t falling = static_cast<uint8_t>(old & ~value);

    // Compatibility model in $0407 register space, not connector pin space.
    // Retail firmware uses 03->00 to latch, 04/08->00 to clock, and 30->00
    // during initialization. Keep these edges until the ASIC/board inversion
    // and clear wiring are established. The motherboard 74LS164 itself has
    // rising-edge CLK and level-sensitive active-low /CLR (TI SDLS061).
    if (falling & 0x01) pad_serial_[0] = Joypad::encode_buttons(raw_buttons_[0]);
    if (falling & 0x02) pad_serial_[1] = Joypad::encode_buttons(raw_buttons_[1]);
    if (falling & 0x04) {
        pad_result_[0] = static_cast<uint8_t>((pad_result_[0] << 1) | (pad_serial_[0] >> 15));
        pad_serial_[0] = static_cast<uint16_t>(pad_serial_[0] << 1);
    }
    if (falling & 0x08) {
        pad_result_[1] = static_cast<uint8_t>((pad_result_[1] << 1) | (pad_serial_[1] >> 15));
        pad_serial_[1] = static_cast<uint16_t>(pad_serial_[1] << 1);
    }
    if (falling & 0x10) pad_result_[0] = 0;
    if (falling & 0x20) pad_result_[1] = 0;
}

uint8_t APU::sampler_read(uint8_t reg) {
    // A lazy voice's end-of-stream or loop event belongs to its slot.  Make
    // that state visible before the 65C02 reads the status register.
    flush_channels_to_sample();
    if (reg == 0x16) {
        irq_dma_ = false;
        refresh_irq();
        return static_cast<uint8_t>((regs_[0x16] & ~0x40) | (dma_busy() ? 0x40 : 0x00));
    }
    if (reg == 0x14) {
        irq_timer_ = false;
        refresh_irq();
        return static_cast<uint8_t>((regs_[0x14] & 0x80) |
                                    (timer_phase_ ? 0x40 : 0x00) |
                                    (regs_[0x14] & 0x3F));
    }
    return regs_[reg];
}

uint8_t APU::cpu_read(uint16_t addr) {
    if ((addr & 0xFF00) == 0x0400) {
        const uint8_t reg = static_cast<uint8_t>(addr & 0xFF);
        switch (reg) {
        case 0x02: return pad_result_[0];
        case 0x03: return pad_result_[1];
        case 0x04: {
            irq_status_ &= static_cast<uint8_t>(~0x08);
            refresh_irq();
            const uint8_t v = latch0_full_ ? latch0_ : 0xCD;
            latch0_full_ = false;
            return v;
        }
        case 0x05: {
            irq_status_ &= static_cast<uint8_t>(~0x04);
            refresh_irq();
            const uint8_t v = latch1_full_ ? latch1_ : 0xCD;
            latch1_full_ = false;
            return v;
        }
        case 0x06: return 0;
        case 0x09:
            irq_status_ &= static_cast<uint8_t>(~0x10);
            refresh_irq();
            return 0;
        case 0x0A:
            irq_status_ &= static_cast<uint8_t>(~0x20);
            refresh_irq();
            return shadow_040a_;
        case 0x10: return irq_enable_;
        case 0x11:
            flush_channels_to_sample();
            return static_cast<uint8_t>((irq_timer_ ? 0x80 : 0) |
                                        (irq_dma_ ? 0x40 : 0) |
                                        (irq_status_ & 0x3F));
        case 0x12:
            nmi_latch_ = false;
            cpu_.clear_nmi();
            return 0;
        case 0x20: return 0;
        case 0x22: return sampler_read(reg_addr_);
        default: return io_mem_[reg];
        }
    }
    return sound_ram_[addr];
}

void APU::cpu_write(uint16_t addr, uint8_t value) {
    if ((addr & 0xFF00) == 0x0400) {
        const uint8_t reg = static_cast<uint8_t>(addr & 0xFF);
        switch (reg) {
        case 0x07:
            pad_write(value);
            break;
        case 0x0A:
            shadow_040a_ = value;
            mailbox_irq_ = true;      // held until the 68000 reads $E9000C
            break;
        case 0x0C:
            shadow_040c_ = value;
            io_mem_[reg] = value;
            break;
        case 0x0D:
            shadow_040d_ = value;
            io_mem_[reg] = value;
            break;
        case 0x10:
            // Enabling a source whose event already elapsed must expose the
            // held status immediately rather than at the next sample boundary.
            flush_channels_to_sample();
            irq_enable_ = value;
            next_event_ = compute_next_event();
            refresh_irq();
            break;
        case 0x20:
            reg_addr_ = value;
            break;
        case 0x22:
            sampler_write(reg_addr_, value);
            break;
        default:
            io_mem_[reg] = value;
            break;
        }
        return;
    }
    // A sound-RAM write must not be seen by a voice whose sample slot has
    // already elapsed, even if its fetch was deferred.  The I/O page above
    // is not sample memory, so it takes the cheaper path.
    write_sound_ram(addr, value);
}

void APU::sampler_write(uint8_t reg, uint8_t value) {
    // Voices are mixed lazily.  Before a register write is applied, mix the
    // voices whose five-clock slot has already passed; a write made between
    // slots must affect only the voices the model has not reached yet.
    flush_channels_to_sample();
    regs_[reg] = value;

    switch (reg) {
    case 0x14: {
        if ((value & 0xC0) == 0) {
            timer_running_ = false;
            irq_timer_ = false;
            refresh_irq();
        } else if (!timer_running_) {
            timer_running_ = true;
            timer_left_ = timer_period();
        }
        break;
    }
    case 0x16:
        break;
    case 0x17: {
        const int c = value & 0x0F;
        const bool ctrl1 = (regs_[0x40 + c] & 0x02) != 0;
        if ((value & 0xF0) != 0) {
            const uint8_t attack = regs_[0xA0 + c] & 0x1F;
            if (!ctrl1 || ch_[c].dma_flag != 0 || attack == 31)
                ch_[c].release_level = 0xFFFFFFFFu;
            else if (!ch_[c].active)
                ch_[c].release_level = 0;
            ch_[c].attacking = (attack != 31);
            ch_[c].decaying = true;
            ch_[c].releasing = false;
            ch_[c].current = static_cast<uint16_t>(ch_[c].start << 6);
            ch_[c].end_addr = static_cast<uint16_t>(ch_[c].current + ch_[c].length);
            ch_[c].fraction = 0;
            ch_[c].active = true;
        } else {
            if (ctrl1 && ch_[c].dma_flag == 0)
                ch_[c].releasing = true;
            else
                ch_[c].active = false;
        }
        update_dma_mask(c);
        break;
    }
    default:
        break;
    }

    const uint8_t upper = static_cast<uint8_t>(reg >> 4);
    const int c = reg & 0x0F;
    switch (upper) {
    case 0x2:
        ch_[c].pitch = static_cast<uint16_t>((ch_[c].pitch & 0xFF00) | value);
        ch_[c].incr = static_cast<uint32_t>(ch_[c].pitch) << 6;
        break;
    case 0x3:
        ch_[c].pitch = static_cast<uint16_t>((ch_[c].pitch & 0x00FF) | (value << 8));
        ch_[c].incr = static_cast<uint32_t>(ch_[c].pitch) << 6;
        break;
    case 0x5:
        ch_[c].length = static_cast<uint16_t>(0x40u << ((value >> 1) & 7));
        ch_[c].one_shot = (value & 1) != 0;
        break;
    case 0x6:
        ch_[c].start = static_cast<uint16_t>((ch_[c].start & 0x00FF) | (value << 8));
        break;
    case 0x7:
        ch_[c].start = static_cast<uint16_t>((ch_[c].start & 0xFF00) | value);
        break;
    case 0x9:
        ch_[c].dma_flag = value;
        update_dma_mask(c);
        break;
    case 0xE:
        ch_[c].vol_l = static_cast<uint8_t>(value & 0xF0);
        ch_[c].vol_r = static_cast<uint8_t>((value & 0x0F) << 4);
        break;
    default:
        break;
    }
    // Register writes can affect the timer, active mask, stream mode or
    // address progression. Publish the new prediction after all mutations.
    next_event_ = compute_next_event();
}

int APU::cycles_to_wake_event() const {
    // Only events that can assert the 6502's IRQ line can end WAI.  The
    // level-held timer interrupt wakes the CPU when it fires; a sample
    // boundary can raise the stream interrupt.  When neither source is
    // enabled the processor cannot wake on its own and the whole batch can
    // be advanced at once.
    if (!cpu_.waiting || cpu_.nmi_pending || cpu_.irq_line)
        return -1;
#ifdef FUNACAN_TEST
    if (eager_mixer_)
        return 1; // reference: never predict across an idle clock
#endif
    int limit = -1;
    if (timer_running_ && (irq_enable_ & 0x80)) {
        limit = timer_left_ <= 1 ? 1 : timer_left_;
    }
    // next_event_ reaches the first eligible slot, or stops no later than
    // the sample boundary. Advancing the channel address can make a stream
    // interrupt eligible in the following period even with no CPU writes.
    if (dma_irq_relevant() && (limit < 0 || next_event_ < limit))
        limit = std::max(1, next_event_);
    return limit;
}

void APU::advance_cpu_clocks(int cpu_clocks) {
    constexpr int divider = timing::MAIN_PER_SOUND;
    credit_ += cpu_clocks;
    if (credit_ < divider)
        return;
    if (!cpu_running_) {
        // With the sound CPU stopped the clocks are interchangeable, so all
        // complete sound cycles can be advanced at once.  Avoid a division
        // for the common one-cycle case.
        const int cycles = credit_ < 2 * divider ? 1 : credit_ / divider;
        credit_ -= cycles * divider;
        advance_sound_clocks(cycles);
        return;
    }
    while (credit_ >= divider) {
        // WAI and STP stop the CPU's internal clock.  The sampler, timer and
        // shared RAM keep running, but an enabled timer or stream interrupt
        // must be allowed to wake the processor at the clock it fires.
        if (cpu_.stopped) {
            const int cycles = credit_ / divider;
            credit_ -= cycles * divider;
            advance_sound_clocks(cycles);
            return;
        }
        if (cpu_.waiting && !cpu_.nmi_pending && !cpu_.irq_line) {
            int cycles = credit_ / divider;
            const int limit = cycles_to_wake_event();
            if (limit > 0 && limit < cycles)
                cycles = limit;
            credit_ -= cycles * divider;
            advance_sound_clocks(cycles);
            continue;
        }
        const int cycles = cpu_.step();
        if (cycles <= 0)
            return;
        advance_sound_clocks(cycles);
        credit_ -= cycles * divider;
    }
}

void APU::step_sound_cycles(int cycles) {
    if (cycles <= 0)
        return;
    advance_cpu_clocks(cycles * timing::MAIN_PER_SOUND);
}

} // namespace funacan
